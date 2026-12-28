// the engine functions of Session (see session.h) that are not the parser (parser.cpp): helpers of the commands
// storing bars, loops, lists and instruments, sending to score parts, pyo and audio
#include "quotes.h"
#include "session.h"
#include "system_command.h"
#include "clock.h"
#include <thread>
#include <sstream>
#include <algorithm>
#include <cmath>
#include <iostream>
#include <stack>
#include <regex>
#ifdef USEPYO
#include "pyo_classes.h"
#endif

//--------------------------------------------------------------
std::string Session::tieWarning(int loopNdx)
{
	auto loopIt = sharedData.loopData.find(loopNdx);
	if (loopIt == sharedData.loopData.end() || loopIt->second.empty()) return "";
	const std::vector<int>& loop = loopIt->second;
	std::vector<std::string> ignoredTies;
	// the last bar of a loop is followed by its first bar, and a bar that plays alone by itself
	for (size_t i = 0; i < loop.size(); i++) {
		int fromBar = loop[i];
		int toBar = loop[(i + 1) % loop.size()];
		for (auto& inst : sharedData.instruments) {
			if (tieAcrossBars(inst.second, fromBar, toBar) == 2) {
				std::string barName = (sharedData.barsOrdered.find(fromBar) != sharedData.barsOrdered.end() ? sharedData.barsOrdered[fromBar] : std::to_string(fromBar));
				std::string tie = "\\" + inst.second.getName() + " in " + barName;
				if (std::find(ignoredTies.begin(), ignoredTies.end(), tie) == ignoredTies.end()) ignoredTies.push_back(tie);
			}
		}
	}
	if (ignoredTies.empty()) return "";
	std::string warning = "the tie at the end of ";
	for (size_t i = 0; i < ignoredTies.size(); i++) {
		if (i > 0) warning += (i == ignoredTies.size() - 1 ? " and " : ", ");
		warning += ignoredTies[i];
	}
	warning += " will be ignored, as the next note is not the same";
	return warning;
}

//--------------------------------------------------------------
void Session::applyMutesNow()
{
	// while the sequencer plays, they apply at the start of the loop (see Sequencer::checkMute())
	if (sequencer.isThreadRunning()) return;
	for (auto& inst : sharedData.instruments) {
		if (inst.second.isToBeMuted()) inst.second.setMute(true);
		else if (inst.second.isToBeUnmuted()) inst.second.setMute(false);
	}
}

//--------------------------------------------------------------
std::string Session::operate(const std::string& operand1, bool isString1, const std::string& operand2, bool isString2, int operationType,
		std::string& result, bool& resultIsString)
{
	// operationType is 0 for multiplication, 1 for division, 2 for addition, and 3 for subtraction
	// a string joins with what is added to it (a number too, e.g. "a" + 1 is a1), and can't be in any other operation
	if (isString1 || isString2) {
		if (operationType != 2) return "a string can only be added to (joined with), not subtracted, multiplied, or divided";
		result = operand1 + operand2;
		resultIsString = true;
		return "";
	}
	std::pair<std::pair<std::string, std::string>, std::pair<int, double>> p = getArithmeticResult(operand1, operand2, operationType);
	if (!p.first.first.empty()) return p.first.first;
	result = stripValFromResult(p);
	// a name (e.g. of a bar) added to a number is joined, as before, and stays a name
	resultIsString = false;
	return "";
}

//--------------------------------------------------------------
std::string Session::quotedValue(const variable& var)
{
	// a string is given back in double quotes, as it is written, so that a command that takes a string (e.g. \editor.type) gets one
	return var.isString ? "\"" + var.varStr + "\"" : var.varStr;
}

//--------------------------------------------------------------
std::pair<std::pair<std::string, std::string>, std::pair<int, double>> Session::getArithmeticResult(std::string strOperand1, std::string strOperand2, int operationType)
{
	// operationType is 0 for multiplication, 1 for division, 2 for addition, and 3 for subtraction
	// the result is a pair of an error and a string result (for adding strings), and a pair of the result type (0 for int, 1 for float) and the result
	// integers are calculated as integers, so that they stay exact, and anything with a float is calculated as a float
	// isFloat() is true for integers too, as they are floats without a decimal point
	bool numeric1 = isFloat(strOperand1);
	bool numeric2 = isFloat(strOperand2);
	if (!numeric1 || !numeric2) {
		// only addition can handle strings, by joining them
		if (operationType == 2) {
			return std::make_pair(std::make_pair(std::string(""), strOperand1 + strOperand2), std::make_pair(0, 0.0));
		}
		return std::make_pair(std::make_pair(std::string("only addition is possible with non numbers"), std::string("")), std::make_pair(0, 0.0));
	}
	bool integers = (isNumber(strOperand1) && isNumber(strOperand2));
	if (integers) {
		long long operand1 = std::stoll(strOperand1);
		long long operand2 = std::stoll(strOperand2);
		switch (operationType) {
			case 0:
				return std::make_pair(std::make_pair(std::string(""), std::string("")), std::make_pair(0, (double)(operand1 * operand2)));
			case 1:
				if (operand2 == 0) {
					return std::make_pair(std::make_pair(std::string("division by zero"), std::string("")), std::make_pair(0, 0.0));
				}
				// an integer division that doesn't divide exactly gives a float (e.g. 7 / 2 is 3.5, not 3)
				if (operand1 % operand2 == 0) {
					return std::make_pair(std::make_pair(std::string(""), std::string("")), std::make_pair(0, (double)(operand1 / operand2)));
				}
				return std::make_pair(std::make_pair(std::string(""), std::string("")), std::make_pair(1, (double)operand1 / (double)operand2));
			case 2:
				return std::make_pair(std::make_pair(std::string(""), std::string("")), std::make_pair(0, (double)(operand1 + operand2)));
			default:
				return std::make_pair(std::make_pair(std::string(""), std::string("")), std::make_pair(0, (double)(operand1 - operand2)));
		}
	}
	double operand1 = std::stod(strOperand1);
	double operand2 = std::stod(strOperand2);
	double result = 0;
	switch (operationType) {
		case 0:
			result = operand1 * operand2;
			break;
		case 1:
			if (operand2 == 0) {
				return std::make_pair(std::make_pair(std::string("division by zero"), std::string("")), std::make_pair(1, 0.0));
			}
			result = operand1 / operand2;
			break;
		case 2:
			result = operand1 + operand2;
			break;
		default:
			result = operand1 - operand2;
			break;
	}
	return std::make_pair(std::make_pair(std::string(""), std::string("")), std::make_pair(1, result));
}

//--------------------------------------------------------------
std::string Session::formatNumber(double value, bool isFloatValue)
{
	// integers are written as they are, and floats with up to 15 significant digits and without trailing zeros
	// so that e.g. 3.14 + 2 is 5.14, and not 5.140000 or 5.1400000000000006
	if (!isFloatValue) return std::to_string(std::llround(value));
	std::ostringstream stream;
	stream << std::setprecision(15) << value;
	std::string str = stream.str();
	// very large or small floats are written with an exponent (e.g. 1e+20), which LiveLily doesn't read as a number
	if (str.find('e') != std::string::npos || str.find("inf") != std::string::npos || str.find("nan") != std::string::npos) {
		std::ostringstream fixedStream;
		fixedStream << std::fixed << std::setprecision(15) << value;
		str = fixedStream.str();
		if (str.find('.') != std::string::npos) {
			str.erase(str.find_last_not_of('0') + 1);
			if (str.back() == '.') str.pop_back();
		}
	}
	return str;
}

//--------------------------------------------------------------
std::string Session::stripValFromResult(std::pair<std::pair<std::string, std::string>, std::pair<int, double>> p)
{
	// the string result of adding strings, or the number result
	if (!p.first.second.empty()) return p.first.second;
	return formatNumber(p.second.second, p.second.first == 1);
}

//--------------------------------------------------------------
void Session::clearBars()
{
	for (auto it = sharedData.barsIndexes.begin(); it != sharedData.barsIndexes.end(); ++it) {
		{ auto keywordIt = std::find(keywords.begin(), keywords.end(), it->first); if (keywordIt != keywords.end()) keywords.erase(keywordIt); }
		commandsMap[livelily][it->first[1]].erase(it->first);
	}
	sharedData.barsIndexes.clear();
	sharedData.barsOrdered.clear();
	sharedData.barLines.clear();
}

//--------------------------------------------------------------
void Session::clearLoops()
{
	for (auto it = sharedData.loopsIndexes.begin(); it != sharedData.loopsIndexes.end(); ++it) {
		{ auto keywordIt = std::find(keywords.begin(), keywords.end(), it->first); if (keywordIt != keywords.end()) keywords.erase(keywordIt); }
		commandsMap[livelily][it->first[1]].erase(it->first);
	}
	sharedData.loopData.clear();
	sharedData.loopsIndexes.clear();
	sharedData.loopsOrdered.clear();
	sharedData.loopsVariants.clear();
	// the place where playback stopped belongs to the loops that are cleared, so the loops defined after them play from their start
	sharedData.loopIndex = sharedData.tempLoopIndex = 0;
	sharedData.thisBarIndex = 0;
}

//--------------------------------------------------------------
void Session::clearLists()
{
	for (auto it = listIndexes.begin(); it != listIndexes.end(); ++it) {
		{ auto keywordIt = std::find(keywords.begin(), keywords.end(), it->first); if (keywordIt != keywords.end()) keywords.erase(keywordIt); }
		commandsMap[livelily][it->first[1]].erase(it->first);
	}
	listIndexes.clear();
	listMap.clear();
}

//--------------------------------------------------------------
void Session::clearNamedObjects()
{
	// the kinds of names that are cleared here, and not by the functions above (see NameKindEntry)
	for (const NameKindEntry& entry : nameKinds()) {
		if (entry.clear != nullptr) entry.clear(*this);
	}
}

//--------------------------------------------------------------
std::vector<std::string> Session::envelopesIn(const std::string& token)
{
	// the names of the envelopes in an envelope or in arithmetic of envelopes (e.g. (\a*8) or ((\a*8)+\b)), with their backslash
	std::vector<std::string> names;
	if (envelopes.count(token)) return {token};
	if (token.size() < 3 || token.front() != '(') return names;
	for (size_t i = 0; i < token.size(); i++) {
		if (token[i] != '\\') continue;
		size_t end = i + 1;
		while (end < token.size() && (std::isalnum((unsigned char)token[end]) || token[end] == '_')) end++;
		std::string envName = token.substr(i, end - i);
		if (envelopes.count(envName)) names.push_back(envName);
		i = end - 1;
	}
	return names;
}

//--------------------------------------------------------------
bool Session::isNoteExpression(const std::string& token)
{
	// the note (the frequency of the note an instrument plays), or arithmetic of the note and numbers (see cmdArithmetic())
	// with only the word note, numbers, + - * /, and brackets, so that it can't run any other Python
	if (token == "note") return true;
	if (token.size() < 3 || token.front() != '(' || token.back() != ')') return false;
	if (token.find_first_not_of("note0123456789.()+-*/") != std::string::npos) return false;
	// every letter is of the word note
	bool hasNote = false;
	for (size_t i = 0; i < token.size(); i++) {
		if (!std::isalpha((unsigned char)token[i])) continue;
		if (token.compare(i, 4, "note") != 0) return false;
		hasNote = true;
		i += 3;
	}
	return hasNote;
}

//--------------------------------------------------------------
bool Session::isEnvelopeExpression(const std::string& token)
{
	// an envelope, or arithmetic of envelopes and numbers (see cmdArithmetic()), with only the names of envelopes, numbers, + - * /,
	// and brackets, so that it can't run any other Python
	if (envelopes.count(token)) return true;
	if (token.size() < 3 || token.front() != '(' || token.back() != ')') return false;
	if (token.find_first_not_of("\\ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_.()+-*/") != std::string::npos) return false;
	size_t backslashes = std::count(token.begin(), token.end(), '\\');
	return backslashes > 0 && envelopesIn(token).size() == backslashes;
}

//--------------------------------------------------------------
void Session::updateRecording()
{
	// the recording ends when the sequencer has stopped (after \score.stop, at the end of its bar, or \score.stopnow), and its tail
	// after it (see \score.record), but not between \score.play and the start of the sequencer (see App::update())
	if (!recorder.isRecording()) return;
	if (startSequencer || sequencer.isThreadRunning()) {
		// playing again during the tail goes on recording
		recordStopAtMs = 0;
		return;
	}
	if (recordStopAtMs == 0) recordStopAtMs = Clock::millis() + (uint64_t)recordTailMs;
	if (Clock::millis() >= recordStopAtMs) {
		recorder.stop();
		recordStopAtMs = 0;
	}
}

//--------------------------------------------------------------
bool Session::readyPyoHelpers()
{
#ifndef USEPYO
	return false;
#else
	initPyo();
	if (!pyoSet) return false;
	if (!pyoStackReady) {
		// the number of outputs of the audio, for the Mixer of the stacks (see pyoStackHelpers)
		sharedData.pyo.exec(("_livelily_outs_ = " + std::to_string(outChannels)).c_str());
		sharedData.pyo.exec(pyoStackHelpers);
		pyoStackReady = true;
	}
	return true;
#endif
}

//--------------------------------------------------------------
CmdOutput Session::checkEnvelopeShape(const std::string& kind, std::vector<std::string>& points, bool table)
{
	// the breakpoints are percentages of the duration, in order, and the sustain a percentage of the amplitude
	// e.g. adsr {15 30 65 90}: the attack until 15%, the decay until 30%, a sustain of 65%, and the release from 90% to the end
	// and linenv and expenv pairs of a percentage and a value, from 0% to 100%, e.g. {0 0 10 1 80 0.5 100 0}
	static const std::map<std::string, std::pair<std::vector<std::string>, std::string>> shapes = {
		{"adsr", {{"10", "20", "70", "90"}, "the end of the attack, the end of the decay, the sustain level, and the start of the release"}},
		{"ahdsr", {{"10", "20", "30", "70", "90"}, "the end of the attack, of the hold, of the decay, the sustain level, and the start of the release"}},
		{"hadsr", {{"10", "20", "30", "70", "90"}, "the end of the hold, of the attack, of the decay, the sustain level, and the start of the release"}},
		{"hahdsr", {{"10", "20", "30", "40", "70", "90"}, "the end of the first hold, of the attack, of the second hold, of the decay, the sustain level, and the start of the release"}},
		{"linenv", {{"0", "0", "10", "1", "100", "0"}, "pairs of a percentage of the duration and a value, from 0 to 100"}},
		{"expenv", {{"0", "0", "10", "1", "100", "0"}, "pairs of a percentage of the duration and a value, from 0 to 100"}},
		{"logenv", {{"0", "0", "10", "1", "100", "0"}, "pairs of a percentage of the duration and a value, from 0 to 100"}},
		// the tables made of pairs (see \table)
		{"cos", {{"0", "0", "50", "1", "100", "0"}, "pairs of a percentage of the table and a value, from 0 to 100"}},
		{"curve", {{"0", "0", "50", "1", "100", "0"}, "pairs of a percentage of the table and a value, from 0 to 100"}}
	};
	auto shape = shapes.find(kind);
	bool tableKind = (kind == "cos" || kind == "curve");
	if (shape == shapes.end() || tableKind != table) {
		if (table) return genErrorAt(kind, kind + ": unknown kind of table, the kinds are cos, curve, hann, and new");
		return genErrorAt(kind, kind + ": unknown kind of envelope, the kinds are adsr, ahdsr, hadsr, hahdsr, linenv, expenv, and logenv");
	}
	if (points.empty()) {
		points = shape->second.first;
		return CmdOutput();
	}
	std::string example;
	for (const std::string& p : shape->second.first) example += (example.empty() ? "" : " ") + p;
	example = kind + " {" + example + "}";
	for (const std::string& p : points) {
		if (!isNumber(p) && !isFloat(p)) return genErrorAt(p, "the breakpoints of " + kind + " are numbers, not " + p + ", e.g. " + example);
	}
	bool pairs = (kind == "linenv" || kind == "expenv" || kind == "logenv" || tableKind);
	if (pairs) {
		if (points.size() < 4 || points.size() % 2 != 0) {
			return genError(kind + " takes " + shape->second.second + ", at least two pairs, e.g. " + example);
		}
	}
	else if (points.size() != shape->second.first.size()) {
		return genError(kind + " takes " + std::to_string(shape->second.first.size()) + " breakpoints, " + shape->second.second + ", in percentages, e.g. " + example);
	}
	// the percentages of the duration, in order, and the sustain level (the one before the last) from 0 to 100
	std::vector<size_t> times;
	if (pairs) for (size_t i = 0; i < points.size(); i += 2) times.push_back(i);
	else for (size_t i = 0; i < points.size(); i++) if (i != points.size() - 2) times.push_back(i);
	double previous = 0;
	for (size_t i : times) {
		double pct = std::stod(points[i]);
		if (pct < 0 || pct > 100) return genErrorAt(points[i], "the breakpoints of " + kind + " are percentages, from 0 to 100, not " + points[i]);
		if (pct < previous) return genErrorAt(points[i], "the breakpoints of " + kind + " must be in order, " + points[i] + " comes after a greater one");
		previous = pct;
	}
	if (pairs) {
		if (std::stod(points.front()) != 0) return genErrorAt(points.front(), kind + " starts at 0%, not " + points.front() + "%");
		if (std::stod(points[points.size() - 2]) != 100) return genErrorAt(points[points.size() - 2], kind + " ends at 100%, not " + points[points.size() - 2] + "%");
	}
	else {
		const std::string& sustain = points[points.size() - 2];
		double level = std::stod(sustain);
		if (level < 0 || level > 100) return genErrorAt(sustain, "the sustain of " + kind + " is a percentage of the amplitude, from 0 to 100, not " + sustain);
	}
	return CmdOutput();
}

//--------------------------------------------------------------
void Session::clearFunctions()
{
	for (auto it = functionIndexes.begin(); it != functionIndexes.end(); ++it) {
		{ auto keywordIt = std::find(keywords.begin(), keywords.end(), it->first); if (keywordIt != keywords.end()) keywords.erase(keywordIt); }
		commandsMap[livelily][it->first[1]].erase(it->first);
	}
	{
		std::lock_guard<std::mutex> lock(sharedData.functionsMutex);
		functionIndexes.clear();
		sharedData.functions.clear();
		lastFunctionIndex = 0;
		storingFunctionIndex = 0;
	}
	storingFunction = false;
}

//--------------------------------------------------------------
void Session::clearInstruments()
{
	// the instruments merged to one staff go with the instruments
	mergeGroups.clear();
	for (auto it = sharedData.instruments.begin(); it != sharedData.instruments.end(); ++it) {
		std::string s = it->second.getName();
		{ auto keywordIt = std::find(keywords.begin(), keywords.end(), "\\"+s); if (keywordIt != keywords.end()) keywords.erase(keywordIt); }
		commandsMap[livelily][s[0]].erase("\\"+s);
	}
	sequencer.clearDelayedVisuals();
	// the slots of the SoundFonts that went through stacks are free again (see routeSoundFont())
	for (auto& it : sharedData.instruments) {
		freeSoundFontSlot(it.second);
		if (it.second.getSoundFontChannel() >= 0) sharedData.soundFonts.setPosition(it.second.getSoundFontChannel(), std::nan(""));
	}
	sharedData.instruments.clear();
	sharedData.instrumentIndexes.clear();
	sharedData.instrumentIndexesOrdered.clear();
	sharedData.numInstruments = 0;
	sharedData.grouppedOSCClients.clear();
	instrumentOSCHostPorts.clear();
	instGroups.clear();
	// what the front end shows of the instruments (e.g. the highlights of their notes in the editor)
	frontend->instrumentsCleared();
}

//--------------------------------------------------------------
int Session::msToBPM(unsigned long ms)
{
	return (int)((1000 / ms) * 60);
}

//--------------------------------------------------------------
bool Session::isQuoted(const std::string& s)
{
	return s.size() >= 2 && s.front() == '"' && s.back() == '"';
}

//--------------------------------------------------------------
void Session::sendToParts(OscMessage m, bool delay)
{
	for (auto it = sharedData.grouppedOSCClients.begin(); it != sharedData.grouppedOSCClients.end(); ++it) {
		if (sharedData.instruments[*it].hasDelay() && delay) {
			std::pair<OscMessage, unsigned long> p = std::make_pair(m, Clock::millis());
			sharedData.instruments[*it].oscFifo.push_back(p);
		}
		else {
			sharedData.instruments[*it].scorePartSender->send(m);
		}
	}
}

//--------------------------------------------------------------
const std::map<std::string, std::vector<std::string>>& Session::commandMethodNames()
{
	static const std::map<std::string, std::vector<std::string>> names = {
		{"\\score", {"animation", "beatsin", "beattype", "colors", "composer", "correct", "finish", "follow", "hide", "movex", "movey",
					 "export", "numbars", "play", "recenter", "record", "reset", "seqres", "seqstep", "show", "speed", "stop", "stopnow", "unfollow",
					 "update", "volume", "view"}},
		{"\\editor", {"alignment", "animation", "autobrackets", "autocomplete", "mode", "pane", "run", "type"}},
		{"\\monitor", {"follow", "midiport", "out", "setup"}},
		{"\\insts", {"add", "clear", "init", "remove"}},
		{"\\paths", {"append", "clear", "remove"}},
		{"\\python", {"send"}},
		{"\\clicktrack", {"out", "pan", "tune", "volume"}},
		{"\\sndfont", {"gain"}},
		{"\\scope", {"range"}},
		{"\\cluster", {"microtones"}},
		{"\\maestro", {"levareaddr", "mainaddr", "toggleaddr", "valndx", "valthresh"}},
		{"\\notedur", {"normal", "portato", "staccatissimo", "staccato", "tenuto"}},
		{"\\trill", {"speed", "to"}}
	};
	return names;
}

//--------------------------------------------------------------
const std::map<Session::NameKind, std::vector<std::string>>& Session::nameMethodNames()
{
	// from the kinds of names (see nameKinds() in parser.cpp), the stages of the stacks of ugens and instruments are added where they are
	// completed (see Workspace::getMethodCompletions())
	static const std::map<NameKind, std::vector<std::string>> names = [] {
		std::map<NameKind, std::vector<std::string>> m;
		for (const NameKindEntry& entry : nameKinds()) {
			if (!entry.methods.empty()) m[entry.kind] = entry.methods;
		}
		return m;
	}();
	return names;
}

//--------------------------------------------------------------
const std::vector<std::string>& Session::instrumentMethodNames()
{
	static const std::vector<std::string> names = {"accoffset", "ahead", "beatcolor", "bendrange", "brightness", "buffersize", "clear", "clicktrack", "cursor",
		"fullscreen", "level", "listaudiodev", "midichan", "midiport", "note", "numbars", "out", "remove", "rhythm", "samplerate", "sendmidi", "sendto", "setaudiodev",
		"setoutaudiodev", "size", "sndfont", "stack", "transpose", "ugen", "update", "volume", "pan", "xnote"};
	return names;
}

//--------------------------------------------------------------
CmdOutput Session::checkPyoClasses(const std::vector<std::string>& classes, std::vector<std::pair<std::string, std::string>>& stages)
{
	// the classes of a stack (\instname.stack) or of a ugen (\ugen), with the path of a class that loads a file
#ifndef USEPYO
	(void)classes;
	(void)stages;
	return genError("pyo is needed, which this LiveLily is built without");
#else
	// all the classes are checked before any of them is stacked, and a class that loads a file (whose build() has a path, e.g. samp)
	// takes its path after it, quoted or not, which can start with ~ for the home directory, or be relative to the data directory
	// e.g. \violin.stack samp "kick.wav" lowpass, as \instname.sndfont takes its path
	static const std::regex pathParameter("def build\\(self[^)]*\\bpath\\b");
	for (size_t i = 0; i < classes.size(); i++) {
		const std::string& name = classes[i];
		if (pyoClasses.find(name) == pyoClasses.end()) {
			std::string known;
			for (const auto& c : pyoClasses) known += (known.empty() ? "" : ", ") + c.first;
			return genErrorAt(name, name + ": unknown class, the classes are " + known);
		}
		const std::vector<std::string>& methods = instrumentMethodNames();
		if (std::find(methods.begin(), methods.end(), name) != methods.end()) {
			return genErrorAt(name, name + " is a method of instruments, so it can't be stacked");
		}
		std::string path;
		if (std::regex_search(pyoClasses.at(name), pathParameter)) {
			if (i + 1 >= classes.size()) {
				return genError(name + " takes the path of a sound file after it, e.g. " + name + " \"sound.wav\"");
			}
			path = classes[++i];
			if (path.size() > 1 && path.front() == '"' && path.back() == '"') path = path.substr(1, path.size()-2);
			if (path.empty()) return genError(name + " takes the path of a sound file after it, e.g. " + name + " \"sound.wav\"");
			if (startsWith(path, "~")) path = homeDirectory() + path.substr(1);
			else if (!std::filesystem::path(path).is_absolute()) path = (std::filesystem::path(dataDirectory) / path).string();
			if (!std::filesystem::is_regular_file(path)) return genErrorAt(path, path + ": no such file");
		}
		stages.push_back({name, path});
	}
	return CmdOutput();
#endif
}

//--------------------------------------------------------------
CmdOutput Session::addPyoStages(const std::string& name, std::vector<Instrument::PyoStage>& stack,
		const std::vector<std::pair<std::string, std::string>>& stages, int voices, bool ugen, std::string& summary)
{
	// the stages of the stack of an instrument, or of a ugen, a Python object named after it (see pyoStackHelpers)
#ifndef USEPYO
	(void)name;
	(void)stack;
	(void)stages;
	(void)voices;
	(void)ugen;
	(void)summary;
	return genError("pyo is needed, which this LiveLily is built without");
#else
	if (!readyPyoHelpers()) return genError("pyo couldn't start");
	for (const auto& [pyoClass, path] : stages) {
		const std::string& code = pyoClasses.at(pyoClass);
		if (pyoClassesDefined.find(pyoClass) == pyoClassesDefined.end()) {
			sharedData.pyo.exec(code.c_str());
			pyoClassesDefined.insert(pyoClass);
		}
		// the Python class, and the attribute of the object its build() returns, whose attributes the stage has
		std::smatch className, innerName;
		static const std::regex classPattern("class (\\w+)"), returnPattern("return self\\.(\\w+)");
		if (!std::regex_search(code, className, classPattern) || !std::regex_search(code, innerName, returnPattern)) {
			return genErrorAt(pyoClass, pyoClass + ": its class doesn't return an object of its own (return self.something)");
		}
		// the second stage of a class is called e.g. lowpass2
		int sameClass = 0;
		for (const Instrument::PyoStage& stage : stack) {
			if (stage.pyoClass == pyoClass) sameClass++;
		}
		std::string stageName = (sameClass == 0 ? pyoClass : pyoClass + std::to_string(sameClass + 1));
		// the path as a string of Python, with its backslashes and quotes escaped
		std::string pathArgument;
		if (!path.empty()) {
			pathArgument = ", '";
			for (char c : path) {
				if (c == '\\' || c == '\'') pathArgument += '\\';
				pathArgument += c;
			}
			pathArgument += "'";
		}
		// a ugen has one voice, and plays no notes (see _LiveLilyUgen)
		std::string answer = (ugen ?
				sharedData.pyo.eval("_livelily_ugen_add_('" + name + "', '" + stageName + "', " + className[1].str() + ", '" + innerName[1].str() + "'" + pathArgument + ")") :
				sharedData.pyo.eval("_livelily_stack_add_('" + name + "', '" + stageName + "', " + className[1].str() + ", '" +
				innerName[1].str() + "', " + std::to_string(voices) + pathArgument + ")"));
		if (startsWith(answer, "error: ")) return genErrorAt(stageName, stageName + ": " + answer.substr(7));
		std::vector<std::string> attributes = tokenizeString(answer, "\n");
		stack.push_back({stageName, pyoClass, attributes, path, {}});
		// the stage is a method of the instrument or the ugen, colored as a method only after a dot (see methodsMap), so that the name of its class
		// keeps the color of an argument of \instname.stack and \ugen, and its attributes are its arguments, which the editor colours and completes
		methodsMap[stageName] = Colors::violet;
		for (const std::string& attribute : attributes) {
			if (!attribute.empty() && commandsMap[livelily][attribute[0]].find(attribute) == commandsMap[livelily][attribute[0]].end()) {
				commandsMap[livelily][attribute[0]][attribute] = Colors::skyBlue;
			}
		}
		std::string list;
		for (const std::string& attribute : attributes) list += (list.empty() ? "" : ", ") + attribute;
		summary += (summary.empty() ? "" : "\n") + stageName + ": " + list;
	}
	return CmdOutput();
#endif
}

//--------------------------------------------------------------
CmdOutput Session::stackPyo(int instNdx, std::vector<std::string> classes, bool make)
{
	const std::string method = (make ? "ugen" : "stack");
#ifndef USEPYO
	(void)instNdx;
	(void)classes;
	return genError("\"" + method + "\" needs Python and pyo, which this LiveLily is built without");
#else
	Instrument& inst = sharedData.instruments[instNdx];
	const std::string instName = inst.getName();
	// the stack is made with \instname.ugen, or with \instname.stack after a SoundFont, which is its first stage (see routeSoundFont())
	// and \instname.stack adds to it
	bool hasSoundFont = (inst.getSoundFontChannel() >= 0);
	// a stack starts with a SoundFont or with ugen, so an instrument with a SoundFont adds to its stack with stack
	if (make && hasSoundFont) {
		return genError("\\" + instName + " plays a SoundFont, which its stack starts with, so classes are added after it with \\" + instName +
				".stack, e.g. \\" + instName + ".stack {freeverb}");
	}
	if (!make && inst.pyoStack.empty() && !hasSoundFont) {
		return genError("\\" + instName + " has nothing to stack on, which is made with \\" + instName + ".ugen, e.g. \\" + instName +
				".ugen {sineloop lowpass}, or a SoundFont, with \\" + instName + ".sndfont");
	}
	// the classes can be in curly brackets, as any arguments (e.g. \violin.ugen {sineloop lowpass 3})
	if (classes.size() >= 2 && classes.front() == "{" && classes.back() == "}") {
		classes = {classes.begin() + 1, classes.end() - 1};
		if (classes.empty()) return genError("\"" + method + "\" takes the names of classes of Pyo, and the most notes it plays at once, e.g. sineloop lowpass 3");
	}
	// the most notes it plays at once, a number after the classes, set when the stack is made
	int voices = (make || inst.pyoStack.empty() ? 1 : inst.pyoVoices);
	if (!classes.empty() && (isNumber(classes.back()) || isFloat(classes.back()))) {
		if (!isNumber(classes.back())) return genErrorAt(classes.back(), classes.back() + ": the most notes of a stack must be a whole number");
		int given = std::stoi(classes.back());
		if (given < 1 || given > 32) return genErrorAt(classes.back(), "the most notes of a stack must be between 1 and 32, not " + classes.back());
		if (!make && given != inst.pyoVoices) {
			return genErrorAt(classes.back(), instName + "'s stack plays " + std::to_string(inst.pyoVoices) + (inst.pyoVoices == 1 ? " note" : " notes") +
					" at most, which is set when it is made with \\" +
					instName + ".ugen");
		}
		voices = given;
		classes.pop_back();
		if (classes.empty()) return genError("\"" + method + "\" takes the names of classes of Pyo before the most notes, e.g. sineloop lowpass 3");
	}
	// a ugen stands for its classes, which are copied with the values of their stages (e.g. \violin.ugen \foo)
	ResolvedStages resolved;
	CmdOutput checked = resolveStackClasses(classes, resolved);
	if (checked.errorCode == 3) return checked;
	if (resolved.classes.empty()) return genError("\"" + method + "\" takes the names of classes of Pyo, or of ugens, e.g. sineloop lowpass");
	if (!readyPyoHelpers()) return genError("pyo couldn't start");
	// a stack made again replaces the one it has
	if (make && !inst.pyoStack.empty()) {
		sharedData.pyo.eval("_livelily_stack_remove_('" + instName + "')");
		inst.pyoStack.clear();
		inst.pyoEnvelopes = false;
		freeSoundFontSlot(inst);
	}
	// the SoundFont, the first stage of a stack made on it, whose attributes the note of the stack shows first
	std::string soundFontNote;
	if (!make && inst.pyoStack.empty()) {
		CmdOutput routed = routeSoundFont(inst);
		if (routed.errorCode == 3) return routed;
		soundFontNote = soundFontStageNote(inst);
	}
	// the stages copied from ugens with envelopes (see addResolvedStages())
	for (const auto& values : resolved.values) {
		for (const auto& value : values) {
			if (!envelopesIn(value.second).empty()) inst.pyoEnvelopes = true;
		}
	}
	CmdOutput built = addResolvedStages(instName, inst.pyoStack, resolved, voices, false);
	// the most notes are set with its first stage, also if a stage after it fails
	if (!inst.pyoStack.empty()) inst.pyoVoices = voices;
	if (built.errorCode == 3) return built;
	if (!soundFontNote.empty() && built.errorCode == 1) built.errorStr = soundFontNote + "\n" + built.errorStr;
	// where it plays and its position, if they were set before the stack was made (see \instname.out and \instname.pan)
	// or the ugen that moves it
	if (inst.out != 0) sharedData.pyo.eval("_livelily_stack_out_('" + instName + "', " + std::to_string(inst.out) + ")");
	if (!inst.panUgen.empty()) sharedData.pyo.eval("_livelily_stack_panugen_('" + instName + "', '" + inst.panUgen.substr(1) + "')");
	else if (inst.pan != 0) sharedData.pyo.eval("_livelily_stack_pan_('" + instName + "', " + std::to_string(inst.pan) + ")");
	// and its level, if it was set before (see \instname.level)
	if (inst.level >= 0) sharedData.pyo.eval("_livelily_stack_level_('" + instName + "', " + std::to_string(inst.level) + ")");
	// the sequencer sends the notes of the instrument to its stack, as with \instname.sendto python
	inst.setSendToPython(true);
	return built;
#endif
}

//--------------------------------------------------------------
std::string Session::panPosition(const std::string& arg, const std::string& owner, double& position)
{
	if (arg == "left") position = -1;
	else if (arg == "center") position = 0;
	else if (arg == "right") position = 1;
	else if (isNumber(arg) || isFloat(arg)) {
		position = std::stod(arg);
		if (position < -1 || position > 1) {
			// a whole number, as the channel pan took before out, is pointed to out
			if (isNumber(arg)) return "the position is from -1 (left) to 1 (right), not " + arg + ", and the channels it plays from are set with out, e.g. " +
				owner + ".out " + arg;
			return "the position is from -1 (left) to 1 (right), not " + arg;
		}
	}
	else return arg + " is not left, center, right, a position from -1 (left) to 1 (right), or a ugen";
	return "";
}

//--------------------------------------------------------------
std::string Session::outputChannels(std::vector<std::string> args, const std::string& owner, int& destination)
{
	if (args.size() >= 2 && args.front() == "{" && args.back() == "}") args = {args.begin() + 1, args.end() - 1};
	const std::string usage = "out takes a channel of the output, or two neighbouring ones, from 1, e.g. " + owner + ".out 3, or " + owner + ".out {3 4}";
	if (args.empty() || args.size() > 2) return usage;
	for (const std::string& arg : args) {
		if (!isNumber(arg)) return usage + ", not " + arg;
		int channel = std::stoi(arg);
		if (channel < 1 || channel > outChannels) {
			return "the audio output has " + std::to_string(outChannels) + " channel" + (outChannels == 1 ? "" : "s") +
				", from 1 to " + std::to_string(outChannels) + ", not " + arg + " (see \\outchannels)";
		}
	}
	int first = std::stoi(args[0]);
	if (args.size() == 1) {
		destination = first;
		return "";
	}
	if (std::stoi(args[1]) != first + 1) return "the two channels of out are neighbours, the left one first, e.g. {3 4}, not {" + args[0] + " " + args[1] + "}";
	destination = (first == 1 ? 0 : -first);
	return "";
}

//--------------------------------------------------------------
CmdOutput Session::setPan(int instNdx, const std::string& where)
{
	// the position between the two channels it plays from (see \instname.out), or the ugen that moves it (see updatePans())
	Instrument& inst = sharedData.instruments[instNdx];
	const std::string owner = "\\" + inst.getName();
	bool byUgen = (ugens.count(where) > 0);
	double position = 0;
	if (!byUgen) {
		std::string error = panPosition(where, owner, position);
		if (!error.empty()) return genErrorAt(where, "pan: " + error);
	}
	inst.pan = position;
	inst.panUgen = (byUgen ? where : std::string());
	// its SoundFont, if it has one, or when it loads one (see \instname.sndfont), which a SoundFont that goes through the stack is placed by
	// (see routeSoundFont())
	std::string placed = placeSoundFont(inst);
	if (!placed.empty()) return genErrorAt(where, "pan: " + placed);
#ifdef USEPYO
	// its stack, at once if it has one, or when it is made (see stackPyo())
	if (!inst.pyoStack.empty()) {
		std::string answer = (byUgen ? sharedData.pyo.eval("_livelily_stack_panugen_('" + inst.getName() + "', '" + where.substr(1) + "')") :
				sharedData.pyo.eval("_livelily_stack_pan_('" + inst.getName() + "', " + std::to_string(position) + ")"));
		if (startsWith(answer, "error: ")) return genError("pan: " + answer.substr(7));
	}
#endif
	return CmdOutput();
}

//--------------------------------------------------------------
CmdOutput Session::setOut(int instNdx, std::vector<std::string> args)
{
	// the channels it plays from, its stack and its SoundFont (see outputChannels())
	Instrument& inst = sharedData.instruments[instNdx];
	int destination = 0;
	std::string error = outputChannels(args, "\\" + inst.getName(), destination);
	if (!error.empty()) return genError("out: " + error);
	inst.out = destination;
	if (inst.getSoundFontChannel() >= 0 && inst.soundFontSlot < 0) {
		error = sharedData.soundFonts.setDestination(inst.getSoundFontChannel(), inst.out);
		if (!error.empty()) return genError("out: " + error);
	}
#ifdef USEPYO
	if (!inst.pyoStack.empty()) {
		std::string answer = sharedData.pyo.eval("_livelily_stack_out_('" + inst.getName() + "', " + std::to_string(inst.out) + ")");
		if (startsWith(answer, "error: ")) return genError("out: " + answer.substr(7));
	}
#endif
	return CmdOutput();
}

//--------------------------------------------------------------
CmdOutput Session::routeSoundFont(Instrument& inst)
{
#ifdef USEPYO
	if (inst.getSoundFontChannel() < 0 || inst.soundFontSlot >= 0) return CmdOutput();
	auto free = std::find(soundFontSlots.begin(), soundFontSlots.end(), false);
	if (free == soundFontSlots.end()) {
		return genError("the SoundFonts of " + std::to_string(SoundFontPlayer::stackSlots) + " instruments go through stacks already, which is the most");
	}
	int slot = (int)(free - soundFontSlots.begin());
	int channel = inst.getSoundFontChannel();
	// out of its pan slot, if it has one, as the stack places it
	sharedData.soundFonts.setPosition(channel, std::nan(""));
	std::string error = sharedData.soundFonts.setDestination(channel, SoundFontPlayer::toStack + slot);
	if (!error.empty()) return genError(error);
	int input = sharedData.pyo.soundFontInput() + slot * 2;
	int voices = (inst.pyoStack.empty() ? 1 : inst.pyoVoices);
	std::string answer = sharedData.pyo.eval("_livelily_stack_soundfont_('" + inst.getName() + "', " + std::to_string(input) + ", " + std::to_string(voices) + ")");
	if (startsWith(answer, "error: ")) {
		sharedData.soundFonts.setDestination(channel, inst.out);
		return genError("soundfont: " + answer.substr(7));
	}
	soundFontSlots[slot] = true;
	inst.soundFontSlot = slot;
	inst.pyoStack.insert(inst.pyoStack.begin(), {"soundfont", "soundfont", tokenizeString(answer, "\n"), "", {}});
	// its level and position are those of the stack (see \instname.level and \instname.pan), so the SoundFont's own are neutral
	sharedData.soundFonts.setLevel(channel, 100);
	sharedData.soundFonts.setPosition(channel, std::nan(""));
	// and the stack, made on it, gets them
	if (inst.out != 0) sharedData.pyo.eval("_livelily_stack_out_('" + inst.getName() + "', " + std::to_string(inst.out) + ")");
	if (!inst.panUgen.empty()) sharedData.pyo.eval("_livelily_stack_panugen_('" + inst.getName() + "', '" + inst.panUgen.substr(1) + "')");
	else if (inst.pan != 0) sharedData.pyo.eval("_livelily_stack_pan_('" + inst.getName() + "', " + std::to_string(inst.pan) + ")");
	if (inst.level >= 0) sharedData.pyo.eval("_livelily_stack_level_('" + inst.getName() + "', " + std::to_string(inst.level) + ")");
	inst.setSendToPython(true);
	return CmdOutput();
#else
	(void)inst;
	return genError("a SoundFont goes through a stack with Python and pyo, which this LiveLily is built without");
#endif
}

//--------------------------------------------------------------
std::string Session::soundFontStageNote(Instrument& inst)
{
	// the stage of the SoundFont and its attributes, as the note of a stack shows its stages (e.g. soundfont: add, mul)
	for (const Instrument::PyoStage& stage : inst.pyoStack) {
		if (stage.name != "soundfont") continue;
		// it has no attributes, as its level is the level of the instrument (see \instname.level)
		return "soundfont (its level is set with level)";
	}
	return "";
}

//--------------------------------------------------------------
bool Session::stackHasSource(const std::string& name)
{
#ifdef USEPYO
	return sharedData.pyo.eval("_livelily_stack_has_source_('" + name + "')") == "1";
#else
	(void)name;
	return false;
#endif
}

//--------------------------------------------------------------
std::string Session::noSourceWarning(const std::vector<Instrument::PyoStage>& stack, const std::string& owner, bool instrument)
{
	std::string names;
	for (const Instrument::PyoStage& stage : stack) names += (names.empty() ? "" : ", ") + stage.name;
	return names + (stack.size() == 1 ? " has" : " have") + " no sound to process, until a tone generator is added with " + owner + ".stack" +
		(instrument ? ", or a SoundFont with " + owner + ".sndfont, which goes first" : "");
}

//--------------------------------------------------------------
void Session::releaseSoundFont(Instrument& inst)
{
	// out of its stack slot, if it went through its stack, and out of the synthesizer, so the instrument plays no SoundFont
	int channel = inst.getSoundFontChannel();
	if (channel < 0) return;
	freeSoundFontSlot(inst);
	sharedData.soundFonts.release(channel);
	inst.setSoundFontChannel(-1);
	// it sends MIDI only to a MIDI port, if it has one
	if (inst.getMidiPort() < 0) inst.setMidi(false);
}

//--------------------------------------------------------------
CmdOutput Session::removeStackStage(int instNdx, const std::string& stageName)
{
	Instrument& inst = sharedData.instruments[instNdx];
	const std::string owner = "\\" + inst.getName();
	if (inst.pyoStack.empty()) return genError(owner + " has no stack to remove from (see " + owner + ".ugen, and " + owner + ".stack)");
	auto stage = std::find_if(inst.pyoStack.begin(), inst.pyoStack.end(), [&](const Instrument::PyoStage& s) { return s.name == stageName; });
	if (stage == inst.pyoStack.end()) {
		std::string names;
		for (const Instrument::PyoStage& s : inst.pyoStack) names += (names.empty() ? "" : ", ") + s.name;
		return genErrorAt(stageName, stageName + ": " + owner + " has no such stage in its stack, its stages are " + names);
	}
#ifdef USEPYO
	// the SoundFont, which the instrument doesn't play any more (its stage goes with it, see releaseSoundFont())
	bool soundFont = (stageName == "soundfont" && inst.soundFontSlot >= 0);
	std::string answer = sharedData.pyo.eval("_livelily_stack_remove_stage_('" + inst.getName() + "', '" + stageName + "')");
	if (startsWith(answer, "error: ")) return genError("remove: " + answer.substr(7));
	inst.pyoStack.erase(stage);
	if (soundFont) releaseSoundFont(inst);
	if (answer == "empty") {
		inst.pyoEnvelopes = false;
		inst.setSendToPython(false);
		return CmdOutput();
	}
	if (answer == "nosource") return genWarning(noSourceWarning(inst.pyoStack, owner, true));
	return CmdOutput();
#else
	return genError("remove needs Python and pyo, which this LiveLily is built without");
#endif
}

//--------------------------------------------------------------
CmdOutput Session::clearStack(int instNdx)
{
	// its stack, and its SoundFont, if it has one
	Instrument& inst = sharedData.instruments[instNdx];
	const std::string owner = "\\" + inst.getName();
	if (inst.pyoStack.empty() && inst.getSoundFontChannel() < 0) return genError(owner + " has no stack or SoundFont to clear");
#ifdef USEPYO
	if (!inst.pyoStack.empty()) {
		sharedData.pyo.eval("_livelily_stack_remove_('" + inst.getName() + "')");
		inst.pyoStack.clear();
		inst.pyoEnvelopes = false;
		inst.setSendToPython(false);
	}
#endif
	releaseSoundFont(inst);
	return CmdOutput();
}

//--------------------------------------------------------------
void Session::freeSoundFontSlot(Instrument& inst)
{
	if (inst.soundFontSlot < 0) return;
	if (inst.soundFontSlot < (int)soundFontSlots.size()) soundFontSlots[inst.soundFontSlot] = false;
	inst.soundFontSlot = -1;
	// the SoundFont plays from its own channels again, at its level and position
	int channel = inst.getSoundFontChannel();
	if (channel < 0) return;
	sharedData.soundFonts.setDestination(channel, inst.out);
	if (inst.level >= 0) sharedData.soundFonts.setLevel(channel, inst.level);
	placeSoundFont(inst);
}

//--------------------------------------------------------------
std::string Session::placeSoundFont(Instrument& inst)
{
	int channel = inst.getSoundFontChannel();
	if (channel < 0 || inst.soundFontSlot >= 0) return "";
	if (!inst.panUgen.empty()) return sharedData.soundFonts.setPosition(channel, 0);
	return sharedData.soundFonts.setPosition(channel, inst.pan != 0 ? inst.pan : std::nan(""));
}

//--------------------------------------------------------------
void Session::updatePans()
{
#ifdef USEPYO
	// the position of a SoundFont from -1 (left) to 1 (right), which the player moves to over a buffer (see SoundFontPlayer::setPosition())
	for (auto& it : sharedData.instruments) {
		Instrument& inst = it.second;
		if (inst.panUgen.empty() || inst.getSoundFontChannel() < 0 || inst.soundFontSlot >= 0) continue;
		std::string answer = sharedData.pyo.eval("_livelily_control_value_('" + inst.panUgen.substr(1) + "')");
		if (answer.empty() || startsWith(answer, "error: ")) continue;
		double value = std::clamp(std::stod(answer), -1.0, 1.0);
		sharedData.soundFonts.setPosition(inst.getSoundFontChannel(), value);
	}
#endif
}

//--------------------------------------------------------------
bool Session::isPyoStageName(const std::string& name)
{
#ifdef USEPYO
	size_t end = name.find_last_not_of("0123456789");
	return end != std::string::npos && pyoClasses.find(name.substr(0, end + 1)) != pyoClasses.end();
#else
	(void)name;
	return false;
#endif
}

//--------------------------------------------------------------
CmdOutput Session::setPyoStage(int instNdx, const std::string& stageName, std::vector<std::string> args)
{
	Instrument& inst = sharedData.instruments[instNdx];
	CmdOutput set = setStackStage(inst.getName(), inst.pyoStack, stageName, args, true);
	if (set.errorCode != 3 && std::any_of(args.begin(), args.end(), [&](const std::string& a) { return !envelopesIn(a).empty(); })) {
		inst.pyoEnvelopes = true;
	}
	return set;
}

//--------------------------------------------------------------
CmdOutput Session::setStackStage(const std::string& name, std::vector<Instrument::PyoStage>& stack, const std::string& stageName,
		std::vector<std::string> args, bool followsNotes)
{
#ifndef USEPYO
	(void)name;
	(void)stack;
	(void)args;
	(void)followsNotes;
	return genError("\"" + stageName + "\" needs Python and pyo, which this LiveLily is built without");
#else
	Instrument::PyoStage* stage = nullptr;
	for (Instrument::PyoStage& s : stack) {
		if (s.name == stageName) stage = &s;
	}
	if (stage == nullptr) return genErrorAt(stageName, stageName + ": no such stage in the stack of " + name);
	// the SoundFont of an instrument in its stack has no attributes, as its level is the level of the instrument
	if (stage->name == "soundfont" && stage->attributes.empty()) {
		return genErrorAt(stageName, "soundfont is the SoundFont of \\" + name + " in its stack, which has no attributes, its level is set with \\" +
				name + ".level");
	}
	std::string attributes;
	for (const std::string& attribute : stage->attributes) attributes += (attributes.empty() ? "" : ", ") + attribute;
	// the arguments can be in curly brackets, all of them, or the value after the attribute, as any arguments
	// e.g. \violin.lowpass {freq 1000}, or \violin.lowpass freq {note / 2}, as \violin.lowpass freq 1000
	if (args.size() >= 2 && args.front() == "{" && args.back() == "}") args = {args.begin() + 1, args.end() - 1};
	else if (args.size() >= 3 && args[1] == "{" && args.back() == "}") args.erase(args.end() - 1), args.erase(args.begin() + 1);
	if (args.size() < 2) {
		// the example is freq, if the stage has it (the attributes are in alphabetical order, and add would come first)
		std::string example = (std::find(stage->attributes.begin(), stage->attributes.end(), "freq") != stage->attributes.end() ? "freq" :
				(stage->attributes.empty() ? "" : stage->attributes.front()));
		return genError("\"" + stageName + "\" takes an attribute and a value, e.g. " + example + " 1000, its attributes are " + attributes);
	}
	const std::string& attribute = args[0];
	if (std::find(stage->attributes.begin(), stage->attributes.end(), attribute) == stage->attributes.end()) {
		return genErrorAt(attribute, attribute + ": " + stageName + " has no such attribute, its attributes are " + attributes);
	}
	// a value of \note follows the tempo (see trackNoteFollower())
	trackNoteFollower(name, stageName, attribute);
	// an envelope (see \env), or an envelope times a number (e.g. \foo.lowpass freq {\myenv * 2000}, or {2000 * \myenv})
	// a ugen takes it, and it is started on its own, and an instrument a copy of it, which its notes start
	// an envelope (see \env), or arithmetic of envelopes (e.g. \mult \myenv 8 gives (\myenv*8), see cmdArithmetic())
	// a ugen takes the envelopes, which are started on their own, and an instrument copies of them, which its notes start
	if (args.size() == 2 && isEnvelopeExpression(args[1])) {
		std::string expression = args[1];
		std::string names;
		for (const std::string& envName : envelopesIn(expression)) names += (names.empty() ? "'" : ", '") + envName.substr(1) + "'";
		// the names of Python of the envelopes, without their backslash
		expression.erase(std::remove(expression.begin(), expression.end(), '\\'), expression.end());
		std::string answer = sharedData.pyo.eval("_livelily_stack_env_('" + name + "', '" + stageName + "', '" + attribute + "', '" +
				expression + "', [" + names + "], " + (followsNotes ? "True" : "False") + ")");
		if (startsWith(answer, "error: ")) return genError(stageName + " " + attribute + ": " + answer.substr(7));
		// kept for a copy of the stage, as a number is
		auto kept = std::find_if(stage->values.begin(), stage->values.end(), [&](const auto& v) { return v.first == attribute; });
		if (kept != stage->values.end()) kept->second = args[1];
		else stage->values.push_back({attribute, args[1]});
		return CmdOutput();
	}
	for (size_t i = 1; i < args.size(); i++) {
		if (!envelopesIn(args[i]).empty()) {
			return genErrorAt(args[i], attribute + " takes an envelope alone, or in arithmetic in curly brackets, e.g. {\\mult \\myenv 8}");
		}
	}
	// one value: a number, or the note (see below), as an argument of LiveLily, so arithmetic is written with \mult, \div, \add, and \sub
	// (e.g. {\mult note 2}), and a value written as more than one token (e.g. note / 2) is an error
	const std::string example = (followsNotes ? "e.g. " + attribute + " {\\mult note 2}" : "e.g. " + attribute + " {\\mult \\myenv 8}");
	const std::string kinds = (followsNotes ? "a number, note, an envelope, or arithmetic of them" : "a number, an envelope, or arithmetic of envelopes");
	if (args.size() > 2) {
		std::string written;
		for (size_t i = 1; i < args.size(); i++) written += (i > 1 ? " " : "") + args[i];
		return genErrorAt(attribute, attribute + " takes one value, " + kinds + ", not " + written + ", " + example);
	}
	const std::string& value = args[1];
	// a value of arithmetic (e.g. (note*2) of \mult note 2) is not written as it is, so its error is of the attribute
	const std::string& cause = (startsWith(value, "(") ? attribute : value);
	std::string call;
	if (isNumber(value) || isFloat(value)) {
		call = "_livelily_stack_set_('" + name + "', '" + stageName + "', '" + attribute + "', " + value + ")";
	}
	else if (isNoteExpression(value)) {
		// the frequency of the note, alone or in arithmetic (e.g. \mult note 2 gives (note*2), see cmdArithmetic()), which a ugen doesn't have
		if (!followsNotes) {
			return genErrorAt(cause, attribute + ": a ugen plays no notes, so its values are numbers, envelopes, or arithmetic of envelopes, not " + value);
		}
		call = "_livelily_stack_follow_('" + name + "', '" + stageName + "', '" + attribute + "', '" + value + "')";
	}
	else {
		return genErrorAt(cause, attribute + " takes " + kinds + ", not " + value + ", " + example);
	}
	std::string answer = sharedData.pyo.eval(call);
	if (startsWith(answer, "error: ")) return genError(stageName + " " + attribute + ": " + answer.substr(7));
	// a number is kept, for a copy of the stage (see Instrument::PyoStage), and an expression of the note leaves it out
	auto kept = std::find_if(stage->values.begin(), stage->values.end(), [&](const auto& v) { return v.first == attribute; });
	if (isNumber(value) || isFloat(value)) {
		if (kept != stage->values.end()) kept->second = value;
		else stage->values.push_back({attribute, value});
	}
	else if (kept != stage->values.end()) {
		stage->values.erase(kept);
	}
	return CmdOutput();
#endif
}

//--------------------------------------------------------------
CmdOutput Session::resolveStackClasses(const std::vector<std::string>& tokens, ResolvedStages& resolved)
{
	// the classes between the names of ugens are checked together, as a class that loads a file takes the path after it
	std::vector<std::string> pending;
	auto flush = [&]() {
		if (pending.empty()) return CmdOutput();
		std::vector<std::pair<std::string, std::string>> stages;
		CmdOutput checked = checkPyoClasses(pending, stages);
		pending.clear();
		if (checked.errorCode == 3) return checked;
		for (const auto& stage : stages) {
			resolved.classes.push_back(stage);
			resolved.values.push_back({});
		}
		return CmdOutput();
	};
	for (const std::string& token : tokens) {
		auto ugen = ugens.find(token);
		if (ugen == ugens.end()) {
			// a name with a backslash that is not a ugen (e.g. an instrument)
			if (startsWith(token, "\\")) {
				return genErrorAt(token, token + " is not a ugen, a stack takes the names of classes of Pyo, or of ugens (see \\ugen)");
			}
			pending.push_back(token);
			continue;
		}
		CmdOutput flushed = flush();
		if (flushed.errorCode == 3) return flushed;
		// a ugen with no stages has nothing to copy (see cmdUgen())
		for (const Instrument::PyoStage& stage : ugen->second.stages) {
			resolved.classes.push_back({stage.pyoClass, stage.path});
			resolved.values.push_back(stage.values);
		}
	}
	return flush();
}

//--------------------------------------------------------------
CmdOutput Session::addResolvedStages(const std::string& name, std::vector<Instrument::PyoStage>& stack, const ResolvedStages& resolved,
		int voices, bool ugen)
{
	size_t first = stack.size();
	std::string summary;
	CmdOutput built = addPyoStages(name, stack, resolved.classes, voices, ugen, summary);
	if (built.errorCode == 3) return built;
	// the stages copied from ugens are set as their stages are (e.g. \foo.sineloop feedback 0.3)
	for (size_t i = 0; i < resolved.values.size() && first + i < stack.size(); i++) {
		std::string stageName = stack[first + i].name;
		for (const auto& [attribute, value] : resolved.values[i]) {
			// a value of more than one token is an envelope times a number (e.g. \myenv * 2000)
			std::vector<std::string> args = {attribute};
			for (const std::string& token : tokenizeString(value, " ")) args.push_back(token);
			CmdOutput set = setStackStage(name, stack, stageName, args, !ugen);
			if (set.errorCode == 3) return set;
		}
	}
	return genNote(summary);
}

//--------------------------------------------------------------
CmdOutput Session::askPart(int instNdx, const std::string& line)
{
	Instrument& inst = sharedData.instruments[instNdx];
	if (!inst.sendToPart) {
		return genErrorAt(inst.getName(), inst.getName() + " has no part, see \\" + inst.getName() + ".sendto");
	}
	if (!partReplies) {
		partReplies = makeOscReceiver();
		if (!partReplies->setup(0)) {
			partReplies.reset();
			return genError("can't receive the answers of the parts");
		}
	}
	// an answer to an earlier question that came too late
	OscMessage m;
	while (partReplies->hasWaitingMessages()) partReplies->getNextMessage(m);
	OscMessage question;
	question.setAddress("/command");
	question.addStringArg(line);
	question.addIntArg(partReplies->port());
	inst.scorePartSender->send(question);
	uint64_t start = Clock::millis();
	while (Clock::millis() - start < 2000) {
		while (partReplies->hasWaitingMessages()) {
			if (!partReplies->getNextMessage(m) || m.getAddress() != "/reply" || m.getNumArgs() < 2) continue;
			std::string text = m.getArgAsString(1);
			switch (m.getArgAsInt32(0)) {
				case 1: return genNote(text);
				case 2: return genWarning(text);
				case 3: return genError(text);
				default: return CmdOutput();
			}
		}
		std::this_thread::sleep_for(std::chrono::milliseconds(5));
	}
	return genError("the part of " + inst.getName() + " didn't answer (is LiveLily-part running?)");
}

//--------------------------------------------------------------
void Session::sendRhythmToPart(int instNdx)
{
	// the part of a rhythm staff (see \instname rhythm) draws one too, and reads the lines of its bars (durations) as one does
	auto instIt = sharedData.instruments.find(instNdx);
	if (instIt == sharedData.instruments.end() || !instIt->second.sendToPart || !instIt->second.isRhythm()) return;
	OscMessage m;
	m.setAddress("/rhythm");
	m.addStringArg("\\" + instIt->second.getName());
	instIt->second.scorePartSender->send(m);
}

//--------------------------------------------------------------
void Session::sendBarToParts(int barIndex)
{
	OscMessage m;
	// the name of the bar, and its index, which the loops (/loop) and the loop that plays (/loopndx) refer to
	m.setAddress("/bar");
	m.addStringArg(sharedData.barsOrdered[barIndex]);
	m.addIntArg(barIndex);
	sendToParts(m, false);
	m.clear();
	// the lines of the bar that belong to all its instruments, as they are written in it (its meter, tempo and beats)
	// which a part parses before the line of its instrument, as LiveLily does (see LiveLily-part)
	for (const std::string& line : tokenizeString(sharedData.barLines[sharedData.barsOrdered[barIndex]], "\n")) {
		size_t start = line.find_first_not_of(" \t");
		if (start == std::string::npos) continue;
		std::string statement = line.substr(start);
		std::string command = statement.substr(0, statement.find_first_of(" \t"));
		if (command == "\\time" || command == "\\tempo" || command == "\\beatat") {
			m.setAddress("/line");
			m.addStringArg(statement);
			sendToParts(m, false);
			m.clear();
		}
	}
	for (auto inst = sharedData.instruments.begin(); inst != sharedData.instruments.end(); ++inst) {
		if (inst->second.sendToPart) {
			m.setAddress("/line");
			m.addStringArg(inst->second.barLines[barIndex]);
			inst->second.scorePartSender->send(m);
			m.clear();
		}
	}
	m.setAddress("/bar");
	m.addIntArg(0); // add an int argument to separate it from any possible bar name
	sendToParts(m, false);
}

//--------------------------------------------------------------
void Session::sendLoopToParts()
{
	int lastLoopNdx = getLastLoopIndex();
	OscMessage m;
	m.setAddress("/loop");
	m.addStringArg(sharedData.loopsOrdered[lastLoopNdx]);
	m.addIntArg(lastLoopNdx);
	for (unsigned i = 0; i < sharedData.loopData[lastLoopNdx].size(); i++) {
		m.addIntArg(sharedData.loopData[lastLoopNdx].at(i));
	}
	sendToParts(m, false);
}

//--------------------------------------------------------------
void Session::sendSizeToPart(int instNdx, int size)
{
	OscMessage m;
	m.setAddress("/size");
	m.addIntArg(size);
	sharedData.instruments[instNdx].scorePartSender->send(m);
}

//--------------------------------------------------------------
void Session::sendNumBarsToPart(int instNdx, int numBars)
{
	OscMessage m;
	m.setAddress("/numbars");
	m.addIntArg(numBars);
	sharedData.instruments[instNdx].scorePartSender->send(m);
}

//--------------------------------------------------------------
void Session::sendAccOffsetToPart(int instNdx, float accOffset)
{
	OscMessage m;
	m.setAddress("/accoffset");
	m.addFloatArg(accOffset);
	sharedData.instruments[instNdx].scorePartSender->send(m);
}

//--------------------------------------------------------------
void Session::sendLoopIndexToParts()
{
	OscMessage m;
	m.setAddress("/loopndx");
	m.addIntArg(sharedData.loopIndex);
	sendToParts(m, false);
	m.clear();
}

//--------------------------------------------------------------
void Session::sendScoreChangeToPart(int instNdx, bool scoreChange)
{
	OscMessage m;
	m.setAddress("/scorechange");
	m.addBoolArg(scoreChange);
	sharedData.instruments[instNdx].scorePartSender->send(m);
	m.clear();
}

//--------------------------------------------------------------
void Session::sendScoreBelowToPart(int instNdx, bool below)
{
	// whether the part shows what comes in a row below the bars that play (\instname.update below, see Views::scoreBelow)
	OscMessage m;
	m.setAddress("/scorebelow");
	m.addBoolArg(below);
	sharedData.instruments[instNdx].scorePartSender->send(m);
	m.clear();
}

//--------------------------------------------------------------
void Session::sendChangeBeatColorToPart(int instNdx, bool changeBeatColor)
{
	OscMessage m;
	m.setAddress("/beatcolor");
	m.addBoolArg(changeBeatColor);
	sharedData.instruments[instNdx].scorePartSender->send(m);
	m.clear();
}

//--------------------------------------------------------------
void Session::sendFullscreenToPart(int instNdx, bool fullscreen)
{
	OscMessage m;
	m.setAddress("/fullscreen");
	m.addBoolArg(fullscreen);
	sharedData.instruments[instNdx].scorePartSender->send(m);
	m.clear();
}

//--------------------------------------------------------------
void Session::sendCursorToPart(int instNdx, bool cursor)
{
	OscMessage m;
	m.setAddress("/cursor");
	m.addBoolArg(cursor);
	sharedData.instruments[instNdx].scorePartSender->send(m);
	m.clear();
}

//--------------------------------------------------------------
void Session::printVector(std::vector<int> v)
{
	for (int elem : v) {
		std::cout << elem << " ";
	}
	std::cout << std::endl;
}

//--------------------------------------------------------------
void Session::printVector(std::vector<std::string> v)
{
	for (std::string elem : v) {
		std::cout << elem << " ";
	}
	std::cout << std::endl;
}

//--------------------------------------------------------------
void Session::printVector(std::vector<float> v)
{
	for (float elem : v) {
		std::cout << elem << " ";
	}
	std::cout << std::endl;
}

//--------------------------------------------------------------
bool Session::isNumber(const std::string& str)
{
	if (str.empty()) return false;
	// first check if there is a hyphen in the beginning
	int loopStart = 0;
	if (str[0] == '-') loopStart = 1;
	// a hyphen alone is not a number
	if (loopStart >= (int)str.length()) return false;
	for (int i = loopStart; i < (int)str.length(); i++) {
		if (!isdigit(str[i])) {
			return false;
		}
	}
	return true;
}

//--------------------------------------------------------------
bool Session::isFloat(const std::string& str)
{
	if (str.empty()) return false;
	// first check if there is a hyphen in the beginning
	int loopStart = 0;
	int dotCounter = 0;
	if (str[0] == '-') loopStart = 1;
	for (int i = loopStart; i < (int)str.length(); i++) {
		if (!isdigit(str[i])) {
			if (str[i] == '.') {
				if (dotCounter == 0) dotCounter++;
				else return false;
			}
			else return false;
		}
	}
	// a hyphen or a dot alone, or both, is not a number
	bool hasDigit = false;
	for (char c : str) {
		if (isdigit(c)) hasDigit = true;
	}
	return hasDigit;
}

//-------------------------------------------------------------
std::vector<int> Session::findRepetitionInt(std::string str, int multIndex)
{
	std::vector<int> numRepNumDigits(2);
	int index = findNextStrCharIdx(str, " ", multIndex);
	int numDigits = index - multIndex - 1;
	if (isNumber(str.substr(multIndex+1, numDigits))) {
		numRepNumDigits[0] = stoi(str.substr(multIndex+1, numDigits));
		numRepNumDigits[1] = numDigits;
	}
	return numRepNumDigits;
}

//--------------------------------------------------------------
int Session::findNextStrCharIdx(std::string str, std::string compareStr, int index)
{
	while (index < (int)str.size()) {
		if (str.substr(index, 1).compare(compareStr) == 0) {
			break;
		}
		index++;
	}
	return index;
}

//---------------------------------------------------------------
std::vector<int> Session::findIndexesOfCharInStr(std::string str, std::string charToFind)
{
	size_t pos = str.find(charToFind, 0);
	std::vector<int> tokensIndexes;
	while (pos != std::string::npos) {
		tokensIndexes.push_back((int)pos);
		pos = str.find(charToFind, pos+1);
	}
	return tokensIndexes;
}

//--------------------------------------------------------------
int Session::findMatchingBrace(const std::string& s, size_t openPos)
{
	int depth = 0;
	for (size_t i = openPos; i < s.length(); ++i) {
		if (s[i] == '{') ++depth;
		else if (s[i] == '}') {
			--depth;
			if (depth == 0) return i;
		}
	}
	return -1;
}

//--------------------------------------------------------------
std::string Session::genStrFromVec(const std::vector<std::string>& vec)
{
	// the items are joined with a space, but not where an item ends or the next one starts with a line break or a tab
	// as the tokens of a definition in many lines (e.g. the lines of a bar, see tokenizeLine()) keep these
	// e.g. "c'4\n" and "}" are joined to "c'4\n}", and not "c'4\n }"
	auto isLineSpace = [](char c) { return c == '\n' || c == '\t'; };
	std::string result;
	for (size_t i = 0; i < vec.size(); i++) {
		if (i > 0 && !(result.size() > 0 && isLineSpace(result.back())) && !(vec[i].size() > 0 && isLineSpace(vec[i].front()))) {
			result += ' ';
		}
		result += vec[i];
	}
	return result;
}

//---------------------------------------------------------------
std::vector<std::string> Session::tokenizeString(const std::string& str, const std::string& delimiter, bool addDelimiter)
{
	size_t prev = 0, pos;
	std::vector<std::string> tokens;
	while ((pos = str.find_first_of(delimiter, prev)) != std::string::npos)
	{
		if (pos > prev) {
			tokens.push_back(str.substr(prev, pos-prev));
		}
		if (addDelimiter) tokens.push_back(str.substr(pos, 1));
		prev = pos+1;
	}
	if (prev < str.length()) {
		tokens.push_back(str.substr(prev, std::string::npos));
	}
	return tokens;
}

//---------------------------------------------------------------
std::map<size_t, std::string> Session::tokenizeStringWithNdxs(std::string str, std::string delimiter)
{
	size_t start = 0;
	size_t end = str.find(delimiter);
	std::map<size_t, std::string> m;
	std::vector<std::string> tokens;
	std::vector<size_t> ndxs;
	while (end != std::string::npos) {
		m[start] = str.substr(start,end);
		start += end + 1;
		end = str.substr(start).find(delimiter);
	}
	// the last token is not extracted in the loop above because end has reached std::string::npos
	// so we extract it here by simply passing a substd::string from the last start point to the end
	m[start] = str.substr(start);
	return m;
}

//--------------------------------------------------------------
std::vector<std::string> Session::tokenizeChord(std::string input, bool includeAngleBrackets)
{
	bool isString = false;
	int quotesCounter = 0;
	// whether the chord is open, for a > after a hyphen (see chordClosesAt())
	bool insideChord = false;
	std::vector<std::string> tokens;
	std::string token;
	for (size_t i = 0; i < input.size(); i++) {
		if (isspace(input[i])) {
			if (!token.empty() && !isString) {
				tokens.push_back(token);
				token.clear();
			}
			else {
				token += input[i];
			}
		}
		// we continue when we run into the chord opening and closing characters
		// so that they are not concatenated to the token
		// a '<' after a backslash is a crescendo (\<), not a chord opening, even if a dynamic follows it (e.g. \<\mp)
		else if (input[i] == '<' && (i == 0 || input[i-1] != '\\')) {
			insideChord = true;
			if (includeAngleBrackets) token += input[i];
			continue;
		}
		else if (input[i] == '>' && i > 0 && chordClosesAt(input, i, insideChord)) {
			insideChord = false;
			if (includeAngleBrackets) token += input[i];
			continue;
		}
		else {
			token += input[i];
			if (input[i] == '"') {
				quotesCounter++;
				if (quotesCounter == 1) {
					isString = true;
				}
				else {
					isString = false;
					quotesCounter = 0;
				}
			}
		}
	}
	if (!token.empty()) tokens.push_back(token);
	return tokens;
}

//--------------------------------------------------------------
// the following function and its overloaded version is inspired by
// https://www.geeksforgeeks.org/check-for-balanced-parentheses-in-an-expression/
bool Session::areBracketsBalanced(std::string str)
{
	// Declare a stack to hold the previous brackets.
	size_t i;
	std::stack<char> temp;
	for (i = 0; i < str.length(); i++) {
		if (str[i] == '{' || str[i] == '[' || str[i] == '(' || str[i] == '<') {
			if (str[i] == '<') {
				if (i == 0 || (i > 0 && str[i-1] != '\\')) {
					temp.push(str[i]);
				}
			}
			else {
				temp.push(str[i]);
			}
		}
		else if (str[i] == '}' || str[i] == ']' || str[i] == ')' || str[i] == '>') {
			// a > after - is an accent (e.g. c4->), but inside a chord a - after a digit lowers a tone of a chord by its name (e.g. <c'm.5->)
			bool closesChord = (str[i] == '>' && i > 0 && str[i-1] != '\\' &&
					(str[i-1] != '-' || (!temp.empty() && temp.top() == '<' && i >= 2 && isdigit((unsigned char)str[i-2]))));
			if (str[i] == '>') {
				if ((i == 0 || closesChord) && temp.empty()) {
					return false;
				}
			}
			else if (temp.empty()) {
				return false;
			}
			if (!temp.empty() && ((temp.top() == '{' && str[i] == '}')
					|| (temp.top() == '[' && str[i] == ']')
					|| (temp.top() == '(' && str[i] == ')')
					|| (temp.top() == '<' && str[i] == '>'))) {
				if (str[i] == '>') {
					if (closesChord) temp.pop();
				}
				else {
					temp.pop();
				}
			}
		}
		else if (str[i] == '%') {
			break;
		}
	}
	if (temp.empty()) {
		// If stack is empty return true
		return true;
	}
	return false;
}

//--------------------------------------------------------------
bool Session::areBracketsBalanced(std::vector<std::string> v)
{
	// Declare a stack to hold the previous brackets.
	size_t i, j;
	std::stack<std::string> strStack;
	// first check for curly brackets, as these are tokenized and are separate strings in the vector
	for (i = 0; i < v.size(); i++) {
		if (v[i] == "{") {
			strStack.push(v[i]);
		}
		else if (v[i] == "}") {
			if (strStack.empty()) {
				return false;
			}
			if (strStack.top() == "{" && v[i] == "}") {
				strStack.pop();
			}
		}
	}
	if (!strStack.empty()) {
		return false;
	}
	// a boolean to break a nested loop from the inner loop
	bool breakLoop = false;
	std::stack<char> charStack;
	// then check for square and angle brackets, as these are included in a string of a vector with other characters
	// round brackets are slurs, which can start in a bar and stop in the next one, so they don't have to be balanced in a line
	for (i = 0; i < v.size(); i++) {
		for (j = 0; j < v[i].length(); j++) {
			if (v[i][j] ==  '[' || v[i][j] == '<') {
				if (v[i][j] == '<') {
					if (j == 0 || (j > 0 && v[i][j-1] != '\\')) {
						charStack.push(v[i][j]);
					}
				}
				else {
					charStack.push(v[i][j]);
				}
			}
			else if (v[i][j] == ']' || v[i][j] == '>') {
				// as in the string variant above
				bool closesChord = (v[i][j] == '>' && j > 0 && v[i][j-1] != '\\' &&
						(v[i][j-1] != '-' || (!charStack.empty() && charStack.top() == '<' && j >= 2 && isdigit((unsigned char)v[i][j-2]))));
				if (v[i][j] == '>') {
					if ((j == 0 || closesChord) && charStack.empty()) {
						return false;
					}
				}
				else if (charStack.empty()) {
					return false;
				}
				if (!charStack.empty() && ((charStack.top() == '[' && v[i][j] == ']')
						|| (charStack.top() == '<' && v[i][j] == '>'))) {
					if (v[i][j] == '>') {
						if (closesChord) charStack.pop();
					}
					else {
						charStack.pop();
					}
				}
			}
			else if (v[i][j] == '%') {
				breakLoop = true;
				break;
			}
		}
		if (breakLoop) break;
	}
	if (charStack.empty()) {
		// If stack is empty return true
		return true;
	}
	return false;
}

//--------------------------------------------------------------
// a line of a traverse with its $ replaced by the item, and inside a string, {$} by the item without its quotes, as in an f-string
// of Python (any other $ in a string stays as it is)
static std::string traverseLine(const std::string& line, const std::string& item)
{
	std::string itemText = (item.size() >= 2 && item.front() == '"' && item.back() == '"' ? item.substr(1, item.size() - 2) : item);
	std::string out;
	bool inString = false;
	int quoteDepth = 0;
	for (size_t i = 0; i < line.size(); i++) {
		if (line[i] == '"') inString = stepQuotes(line, i, quoteDepth);
		if (inString) {
			if (line.compare(i, 3, "{$}") == 0) {
				out += itemText;
				i += 2;
			}
			else out += line[i];
		}
		else if (line[i] == '$') out += item;
		else out += line[i];
	}
	return out;
}

//--------------------------------------------------------------
CmdOutput Session::traverseList(int numLines)
{
	// executes the lines of \list.traverse (see isList() and parseString()) once for every item of the list, in turn
	// with every $ replaced by the item, and stops at the first error, which is shown at the line it occurs
	CmdOutput cmdOutput = CmdOutput();
	// the lines are copied, as executing them might start another \list.traverse
	std::vector<std::pair<int, std::string>> lines = traverseLines;
	// the items of the list, or the arguments of the function the lines are in, with $.traverse (see traverseArgs())
	std::list<std::string> items = (traverseOverArgs ? std::list<std::string>(traverseArgItems.begin(), traverseArgItems.end()) : listMap[lastListIndex]);
	traverseOverArgs = false;
	traverseLines.clear();
	// it is a loop, for \break and \continue in its lines
	struct LoopGuard {
		Session& session;
		LoopGuard(Session& s) : session(s) { session.enterLoop(); }
		~LoopGuard() { session.leaveLoop(); }
	} loopGuard(*this);
	// every line shows what it outputs (e.g. \print) for every item, or the first error
	for (const std::pair<int, std::string>& line : lines) releaseEditorTraceback(line.first);
	// the lines show what every item prints, below each other, as the rounds of \repeat do (see lineNotes)
	for (const std::string& item : items) {
		// the item, a stored value in the lines that have it in place of $ (see checkQuotedStrings())
		struct ItemGuard {
			std::vector<std::string>& stack;
			ItemGuard(std::vector<std::string>& s, const std::string& item) : stack(s) { stack.push_back(item); }
			~ItemGuard() { stack.pop_back(); }
		} itemGuard(runningTraverseItems, item);
		for (const std::pair<int, std::string>& line : lines) {
			std::string strToExecute = traverseLine(line.second, item);
			// as in parseString(), the command at the start of the line gets the whole line, and evaluates its arguments when it runs
			// ($[x] among them, see argIndexValue()), and a line without curly brackets gives all its values to its command
			std::vector<std::string> tokens = tokenizeLine(strToExecute);
			if (tokens.empty()) continue;
			CmdInput cmdInput = {tokens, std::vector<std::string>(), false, true};
			cmdInput.writtenWithoutBrackets = writtenWithoutBrackets(strToExecute);
			cmdOutput = parseCommand(cmdInput, line.first, numLines);
			if (cmdOutput.errorCode == 3) {
				setEditorTraceback(cmdOutput.errorCode, cmdOutput.errorStr, line.first);
				// a \break or \continue of this loop is left with it
				while (takeBreak()) {}
				takeContinue();
				return cmdOutput;
			}
			if (cmdOutput.errorCode > 0) setEditorTraceback(cmdOutput.errorCode, cmdOutput.errorStr, line.first);
			// \break and \continue stop the lines of this item (see cmdBreak())
			if (loopInterrupted()) break;
		}
		if (takeContinue()) continue;
		if (takeBreak()) break;
		if (functionReturned()) break;
	}
	// the notes of the lines are at their lines already (see setEditorTraceback()), so only a warning is given again
	if (cmdOutput.errorCode < 2) return CmdOutput();
	return cmdOutput;
}

//--------------------------------------------------------------
std::string Session::storeList(std::string str, int lineNum, int numLines)
{
	// the items of a line of a list, separated by white space, without the curly brackets of the list around them
	// a quoted item is one item, with its quotes, and its spaces and curly brackets are part of it (e.g. "one {1}")
	// and an expression in curly brackets in it is replaced by its value, as in any string (e.g. "one {\\x}", see interpolateArgIndexes())
	std::string item, error;
	bool inQuotes = false;
	// the values true and false are 1 and 0, as anywhere a value is written (see truthValue() in parser.cpp)
	auto endItem = [&]() {
		if (item == "true") item = "1";
		else if (item == "false") item = "0";
		CmdOutput interpolated = interpolateArgIndexes(item, lineNum, numLines);
		if (interpolated.errorCode == 3 && error.empty()) error = interpolated.errorStr;
		// *\l is the items of the list \l, each one an item (see expandListStars())
		std::vector<std::string> items = {item};
		std::string cause;
		std::string starError = expandListStars(items, cause);
		if (!starError.empty() && error.empty()) error = starError;
		if (starError.empty()) {
			for (const std::string& i : items) if (!i.empty()) listMap[lastListIndex].push_back(i);
		}
		item.clear();
	};
	// a command (e.g. \system "ls", or \add {1 2}) is evaluated, with its argument, or what is in the curly brackets after it, as anywhere
	// a command is an argument, and its values are items (e.g. the lines of \system, see cmdSystem()), while names of every kind stay as
	// they are written (e.g. a bar, a function, or a variable, whose value is read when the item is used)
	auto commandAt = [this](const std::string& token) {
		if (token.size() < 2 || token[0] != '\\') return false;
		std::string base = token.substr(0, token.find('.'));
		return commandTable().count(base) > 0 && nameKind(base) == NameKind::none;
	};
	std::vector<std::string> tokens = tokenizeLine(str);
	for (size_t t = 0; t < tokens.size(); t++) {
		if (!commandAt(tokens[t])) continue;
		std::vector<std::string> command = {tokens[t]};
		size_t end = t + 1;
		if (end < tokens.size() && tokens[end] == "{") {
			int depth = 0;
			size_t close = end;
			for (; close < tokens.size(); close++) {
				if (tokens[close] == "{") depth++;
				else if (tokens[close] == "}" && --depth == 0) break;
			}
			if (close >= tokens.size()) break;
			command.insert(command.end(), tokens.begin() + end, tokens.begin() + close + 1);
			end = close + 1;
		}
		else if (end < tokens.size() && tokens[end] != "}") {
			command.push_back(tokens[end]);
			end++;
		}
		CmdOutput evaluated = evalArgs(command, lineNum, numLines);
		if (evaluated.errorCode == 3) return evaluated.errorStr;
		tokens.erase(tokens.begin() + t, tokens.begin() + end);
		tokens.insert(tokens.begin() + t, evaluated.outputVec.begin(), evaluated.outputVec.end());
		t += evaluated.outputVec.size();
		t--;
	}
	// the items, separated by white space and curly brackets, a string being one item with its quotes
	for (const std::string& token : tokens) {
		if (token == "{" || token == "}") continue;
		item = token;
		endItem();
	}
	(void)inQuotes;
	return error;
}

//--------------------------------------------------------------
int Session::storeNewBar(std::string barName)
{
	// a bar that is defined again keeps its index (see cmdBar())
	bool redefining = (redefiningIndex >= 0);
	int barIndex = (redefining ? redefiningIndex : getLastLoopIndex() + 1);
	// and the score takes its new notes, as it doesn't replace the notes of a bar it has (see Notes::setNotes())
	if (redefining) {
		for (auto& inst : sharedData.instruments) inst.second.deleteNotesBar(barIndex);
		// if it has played in the performance, what it was is kept as a copy, which the performance plays (see \score.export)
		if (!restoringBar) {
			std::lock_guard<std::mutex> lock(sharedData.performanceMutex);
			bool played = std::any_of(sharedData.performance.begin(), sharedData.performance.end(),
					[barIndex](const SharedData::PlayedBar& p) { return p.bar == barIndex; });
			if (played) {
				int copyIndex = sharedData.nextCopyIndex++;
				for (auto& inst : sharedData.instruments) inst.second.copyBar(barIndex, copyIndex);
				auto copy = [barIndex, copyIndex](auto& map) {
					auto it = map.find(barIndex);
					if (it != map.end()) map[copyIndex] = it->second;
				};
				copy(sharedData.numerator); copy(sharedData.denominator); copy(sharedData.numBeats); copy(sharedData.tempoMs);
				copy(sharedData.BPMTempi); copy(sharedData.BPMMultiplier); copy(sharedData.beatAtDifferentThanDivisor);
				copy(sharedData.beatAtValues); copy(sharedData.tempoBaseForScore); copy(sharedData.BPMDisplayHasDot);
				copy(sharedData.tempo); copy(sharedData.PPQNPerUs);
				for (SharedData::PlayedBar& p : sharedData.performance) if (p.bar == barIndex) p.bar = copyIndex;
			}
		}
	}
	if (sharedData.numerator.find(barIndex) == sharedData.numerator.end()) {
		sharedData.numerator[barIndex] = 4;
		sharedData.denominator[barIndex] = 4;
	}
	sharedData.barsIndexes[barName] = barIndex;
	sharedData.loopsIndexes[barName] = barIndex;
	sharedData.loopsOrdered[barIndex] = barName;
	sharedData.barsOrdered[barIndex] = barName;
	sharedData.loopsVariants[barIndex] = 0;
	sharedData.tempLoopIndex = barIndex;
	int prevBarIndex = getPrevBarIndex();
	if (prevBarIndex < 0) {
		sharedData.numerator[barIndex] = 4;
		sharedData.denominator[barIndex] = 4;
		sharedData.numBeats[barIndex] = sharedData.numerator[barIndex] * (MINDUR / sharedData.denominator[barIndex]);
		sharedData.tempoMs[barIndex] = 500;
		sharedData.BPMTempi[barIndex] = 120;
		sharedData.BPMMultiplier[barIndex] = 1;
		sharedData.beatAtDifferentThanDivisor[barIndex] = false;
		sharedData.beatAtValues[barIndex] = {1};
		sharedData.tempoBaseForScore[barIndex] = 4;
		sharedData.BPMDisplayHasDot[barIndex] = false;
		sharedData.tempo[barIndex] = sharedData.tempoMs[barIndex] / (MINDUR / sharedData.denominator[barIndex]);
		sharedData.PPQNPerUs[barIndex] = (uint64_t)(sharedData.tempoMs[barIndex] / (float)sharedData.PPQN) * 1000;
	}
	else {
		sharedData.numerator[barIndex] = sharedData.numerator[prevBarIndex];
		sharedData.denominator[barIndex] = sharedData.denominator[prevBarIndex];
		sharedData.numBeats[barIndex] = sharedData.numBeats[prevBarIndex];
		sharedData.tempoMs[barIndex] = sharedData.tempoMs[prevBarIndex];
		sharedData.BPMTempi[barIndex] = sharedData.BPMTempi[prevBarIndex];
		sharedData.BPMMultiplier[barIndex] = sharedData.BPMMultiplier[prevBarIndex];
		sharedData.beatAtDifferentThanDivisor[barIndex] = sharedData.beatAtDifferentThanDivisor[prevBarIndex];
		sharedData.beatAtValues[barIndex] = sharedData.beatAtValues[prevBarIndex];
		sharedData.tempoBaseForScore[barIndex] = sharedData.tempoBaseForScore[prevBarIndex];
		sharedData.BPMDisplayHasDot[barIndex] = sharedData.BPMDisplayHasDot[prevBarIndex];
		sharedData.tempo[barIndex] = sharedData.tempo[prevBarIndex];
		sharedData.PPQNPerUs[barIndex] = sharedData.PPQNPerUs[prevBarIndex];
	}
	// a bar that is defined again from its old text, after an error in its new definition (see parseLines())
	// gets the meter and tempo it had, as its text doesn't have them if it took them from the bar before it
	// (not a bar of \bars, which is restored from the text of all of its bars, see cmdBars())
	if (restoringBar && redefining && !parsingBars) {
		const BarTiming& t = redefiningOldTiming;
		sharedData.numerator[barIndex] = t.numerator;
		sharedData.denominator[barIndex] = t.denominator;
		sharedData.numBeats[barIndex] = t.numBeats;
		sharedData.tempoMs[barIndex] = t.tempoMs;
		sharedData.BPMTempi[barIndex] = t.BPMTempi;
		sharedData.BPMMultiplier[barIndex] = t.BPMMultiplier;
		sharedData.beatAtDifferentThanDivisor[barIndex] = t.beatAtDifferentThanDivisor;
		sharedData.beatAtValues[barIndex] = t.beatAtValues;
		sharedData.tempoBaseForScore[barIndex] = t.tempoBaseForScore;
		sharedData.BPMDisplayHasDot[barIndex] = t.BPMDisplayHasDot;
		sharedData.tempo[barIndex] = t.tempo;
		sharedData.PPQNPerUs[barIndex] = t.PPQNPerUs;
	}
	for (auto it = sharedData.instruments.begin(); it != sharedData.instruments.end(); ++it) {
		it->second.setMeter(barIndex, sharedData.numerator[barIndex],
				sharedData.denominator[barIndex], sharedData.numBeats[barIndex]);
	}
	if (!redefining) keywords.push_back(barName);
	// store the bar name
	// the rest of the bar data will be stored in parseMelodicLine()
	// sharedData.barLines is a map of string and string, so the key is the bar name
	sharedData.barLines[barName] = "\\bar " + barName.substr(1) + " {\n";
	return barIndex;
}

//--------------------------------------------------------------
void Session::storeNewLoop(std::string loopName)
{
	// a loop that is defined again keeps its index (see cmdLoop())
	bool redefining = (redefiningIndex >= 0);
	int loopIndex = (redefining ? redefiningIndex : getLastLoopIndex() + 1);
	sharedData.loopsIndexes[loopName] = loopIndex;
	sharedData.loopsOrdered[loopIndex] = loopName;
	sharedData.loopsVariants[loopIndex] = 0;
	sharedData.tempLoopIndex = loopIndex;
	partsReceivedOKCounters[loopIndex] = 0;
	if (!redefining) keywords.push_back(loopName);
}

//--------------------------------------------------------------
int Session::barsSetCount(const std::string& name)
{
	// a \bars has its text (see barsTexts), and its loop has its bars, name-1, name-2, etc., in order (unless \loop defined it again)
	if (barsTexts.find(name) == barsTexts.end()) return 0;
	auto loop = sharedData.loopsIndexes.find("\\" + name);
	if (loop == sharedData.loopsIndexes.end()) return 0;
	auto data = sharedData.loopData.find(loop->second);
	if (data == sharedData.loopData.end() || data->second.empty()) return 0;
	for (size_t i = 0; i < data->second.size(); i++) {
		auto bar = sharedData.barsIndexes.find("\\" + name + "-" + std::to_string(i + 1));
		if (bar == sharedData.barsIndexes.end() || bar->second != data->second[i]) return 0;
	}
	return (int)data->second.size();
}

//--------------------------------------------------------------
bool Session::inPlayingLoop(int index)
{
	if (!sequencer.isThreadRunning()) return false;
	auto loopIt = sharedData.loopData.find(sharedData.loopIndex);
	if (loopIt == sharedData.loopData.end()) return false;
	if (sharedData.loopIndex == index) return true;
	return std::find(loopIt->second.begin(), loopIt->second.end(), index) != loopIt->second.end();
}

//--------------------------------------------------------------
void Session::deleteLastBar()
{
	//if (barError) return; // if a bar error has been raised, nothing has been stored
	deleteBar(getLastBarIndex(), true);
	sharedData.tempLoopIndex = getLastLoopIndex();
	if (!sequencer.isThreadRunning()) {
		sharedData.loopIndex = sharedData.tempLoopIndex;
	}
}

//--------------------------------------------------------------
void Session::deleteBar(int bar, bool onlyPassed)
{
	if (bar < 0) return;
	for (std::map<int, Instrument>::iterator it = sharedData.instruments.begin(); it != sharedData.instruments.end(); ++it) {
		if ((!onlyPassed || it->second.hasPassed()) && it->second.notes.find(bar) != it->second.notes.end()) {
			it->second.notes.erase(bar);
			it->second.midiNotes.erase(bar);
			it->second.durs.erase(bar);
			it->second.dursWithoutSlurs.erase(bar);
			it->second.midiDursWithoutSlurs.erase(bar);
			it->second.pitchBendVals.erase(bar);
			it->second.dynamics.erase(bar);
			it->second.midiVels.erase(bar);
			it->second.dynamicsRamps.erase(bar);
			it->second.glissandi.erase(bar);
			it->second.midiGlissDurs.erase(bar);
			it->second.midiDynamicsRampDurs.erase(bar);
			it->second.articulations.erase(bar);
			it->second.midiArticulationVals.erase(bar);
			it->second.isSlurred.erase(bar);
			it->second.text.erase(bar);
			it->second.textIndexes.erase(bar);
			it->second.slurIndexes.erase(bar);
			it->second.isWholeBarSlurred.erase(bar);
			it->second.tieIndexes.erase(bar);
			it->second.scoreNotes.erase(bar);
			it->second.scoreDurs.erase(bar);
			it->second.scoreDotIndexes.erase(bar);
			it->second.scoreDotsCounter.erase(bar);
			it->second.scoreAccidentals.erase(bar);
			it->second.scoreNaturalSignsNotWritten.erase(bar);
			it->second.scoreOctaves.erase(bar);
			it->second.scoreOttavas.erase(bar);
			it->second.scoreGlissandi.erase(bar);
			it->second.scoreHarmonics.erase(bar);
			it->second.scoreArticulations.erase(bar);
			it->second.scoreDynamics.erase(bar);
			it->second.scoreDynamicsIndexes.erase(bar);
			it->second.scoreDynamicsRampStart.erase(bar);
			it->second.scoreDynamicsRampEnd.erase(bar);
			it->second.scoreDynamicsRampDir.erase(bar);
			it->second.scoreTupletRatios.erase(bar);
			it->second.scoreTupletStartStop.erase(bar);
			it->second.scoreBeams.erase(bar);
			it->second.scoreTexts.erase(bar);
			it->second.passed = false;
			it->second.deleteNotesBar(bar);
		}
	}
	if (sharedData.barsIndexes.find(sharedData.loopsOrdered[bar]) != sharedData.barsIndexes.end()) {
		sharedData.barsIndexes.erase(sharedData.loopsOrdered[bar]);
	}
	if (sharedData.loopsIndexes.find(sharedData.loopsOrdered[bar]) != sharedData.loopsIndexes.end()) {
		sharedData.loopsIndexes.erase(sharedData.loopsOrdered[bar]);
	}
	if (sharedData.numerator.find(bar) != sharedData.numerator.end()) {
		sharedData.numerator.erase(bar);
		sharedData.denominator.erase(bar);
	}
	if (sharedData.tempo.find(bar) != sharedData.tempo.end()) {
		sharedData.tempo.erase(bar);
	}
	if (sharedData.tempoMs.find(bar) != sharedData.tempoMs.end()) {
		sharedData.tempoMs.erase(bar);
	}
	if (sharedData.BPMTempi.find(bar) != sharedData.BPMTempi.end()) {
		sharedData.BPMTempi.erase(bar);
	}
	if (sharedData.BPMMultiplier.find(bar) != sharedData.BPMMultiplier.end()) {
		sharedData.BPMMultiplier.erase(bar);
	}
	if (sharedData.beatAtDifferentThanDivisor.find(bar) != sharedData.beatAtDifferentThanDivisor.end()) {
		sharedData.beatAtDifferentThanDivisor.erase(bar);
	}
	if (sharedData.beatAtValues.find(bar) != sharedData.beatAtValues.end()) {
		sharedData.beatAtValues.erase(bar);
	}
	commandsMap[livelily][sharedData.loopsOrdered[bar].substr(1)[0]].erase(sharedData.loopsOrdered[bar]);
	sharedData.loopsOrdered.erase(bar);
	sharedData.loopsVariants.erase(bar);
	// sharedData.barLines is a map<string, string> so we get the correct key
	// from the sharedData.barsOrdered map using the bar index as the key
	sharedData.barLines.erase(sharedData.barsOrdered[bar]);
	sharedData.barsOrdered.erase(bar);
	sharedData.loopData.erase(bar);
}

//--------------------------------------------------------------
void Session::deleteLastLoop()
{
	if (sharedData.loopsOrdered.empty()) return;
	// the index and the name are copied, as erasing the loop from loopsOrdered invalidates an iterator to it
	int index = sharedData.loopsOrdered.rbegin()->first;
	std::string name = sharedData.loopsOrdered.rbegin()->second;
	commandsMap[livelily][name.substr(1)[0]].erase(name);
	sharedData.loopsIndexes.erase(name);
	sharedData.loopsOrdered.erase(index);
	sharedData.loopsVariants.erase(index);
	sharedData.tempLoopIndex = getLastLoopIndex();
	if (!sequencer.isThreadRunning()) {
		sharedData.loopIndex = sharedData.tempLoopIndex;
	}
	//sendPushPopPattern();
}

//--------------------------------------------------------------
int Session::getBaseDurValue(std::string str, int denominator)
{
	int base = 0;
	int val;
	if (str.find(".") != std::string::npos) {
		base = stoi(str.substr(0, str.find(".")));
		val = denominator / base;
		// get the number of dots, copied from
		// https://stackoverflow.com/questions/3867890/count-character-occurrences-in-a-std::string-in-c#3871346
		std::string::difference_type n = std::count(str.begin(), str.end(), '.');
		int half = val / 2;
		for (int i = 0; i < (int)n; i++) {
			val += half;
			half /= 2;
		}
	}
	else {
		base = stoi(str);
		val = denominator / base;
	}
	return val;
}

//--------------------------------------------------------------
std::pair<int, std::string> Session::getBaseDurError(std::string str)
{
	if (!isNumber(str)) {
		if (str.find(".") == std::string::npos) {
			return std::make_pair(3, str + " is not a number");
		}
		else {
			if (!isNumber(str.substr(0, str.find(".")))) {
				return std::make_pair(3, str + " is not a number");
			}
		}
	}
	if (stoi(str) == 0) {
		return std::make_pair(3, "got zero duration");
	}
	return std::make_pair(0, "");
}

//--------------------------------------------------------------
CmdOutput Session::genError(std::string str)
{
	CmdOutput error = {3, str, false, std::vector<std::string>()};
	return error;
}

//--------------------------------------------------------------
CmdOutput Session::genWarning(std::string str)
{
	CmdOutput warning = {2, str, false, std::vector<std::string>()};
	return warning;
}

//--------------------------------------------------------------
CmdOutput Session::genNote(std::string str)
{
	CmdOutput note = {1, str, false, std::vector<std::string>()};
	return note;
}

//--------------------------------------------------------------
CmdOutput Session::genOutput(std::string str, bool keepArgs)
{
	CmdOutput output = {0, "", keepArgs, std::vector<std::string>({str})};
	return output;
}

//--------------------------------------------------------------
CmdOutput Session::genOutput(std::vector<std::string> v, bool keepArgs)
{
	CmdOutput output = {0, "", keepArgs, v};
	return output;
}

//--------------------------------------------------------------
CmdOutput Session::genOutputFuncs(std::pair<int, std::string> p)
{
	switch (p.first) {
		case 0:
			return genOutput(p.second);
		case 1:
			return genNote(p.second);
		case 2:
			return genWarning(p.second);
		case 3:
			return genError(p.second);
		default:
			CmdOutput cmdOutput = CmdOutput();
			return cmdOutput;
	}
}

//--------------------------------------------------------------
CmdInput Session::genCmdInput(std::string str)
{
	std::vector<std::string> v = tokenizeString(str, " ");
	CmdInput cmdInput = {v, std::vector<std::string>(), false, true};
	return cmdInput;
}

//--------------------------------------------------------------
CmdInput Session::genCmdInput(std::vector<std::string> v)
{
	CmdInput cmdInput = {v, std::vector<std::string>(), false, true};
	return cmdInput;
}

//--------------------------------------------------------------
void Session::initPyo()
{
	if (pyoSet) return;
#ifdef USEPYO
	// initialize a pyo server
	sharedData.pyo.setup(inChannels, outChannels, bufferSize, sampleRate);
	// empty the first comment about wxPython
	sharedData.pyo.getStdout();
	// then set the debug flag to 1
	sharedData.pyo.setDebug(1);
	// the audio stream, with the input device if one is set, but without input channels, as before
	// (pyo's input, audioIn(), is not used)
	AudioSettings settings = audioSettings();
	settings.inDeviceSet = inSoundDeviceSet;
	settings.inDevice = inSoundDevice;
	// the click track might have set up a stream without input, which pyo replaces
	if (soundStreamSet) audioStream->close();
	audioStream->setup(settings, audioCallback);
	soundStreamSet = true;
	// the SoundFonts render at the sample rate of the new stream, to its channels (see SoundFontPlayer::setOutputs())
	sharedData.soundFonts.setOutputs(audioStream->sampleRate(), outChannels);
#endif
	pyoSet = true;
}

//--------------------------------------------------------------
CmdOutput Session::functionFuncs(std::vector<std::string>& originalCommands)
{
	// the initial command is \functionname which might be followed by a method
	// to separate the method we create a new vector that will copy the originalCommands vector
	// except from the first item where we trim the \functionname. part
	bool hasDot = false;
	CmdOutput cmdOutput = CmdOutput();
	std::vector<std::string> commands;
	for (unsigned i = 0; i < originalCommands.size(); i++) {
		if (!i) {
			// separate the name of the function from a possible method
			std::vector<std::string> tokens = tokenizeString(originalCommands[i], ".");
			for (unsigned j = 0; j < tokens.size(); j++) {
				commands.push_back(tokens[j]);
			}
			if (tokens.size() > 1) hasDot = true;
		}
		else {
			commands.push_back(originalCommands[i]);
		}
	}
	for (unsigned i = 1; i < commands.size(); i++) {
		if (commands[i].compare("setargs") == 0) {
			if (commands.size() < i+2) {
				return genError("\"setargs\" method takes at least one argument");
			}
			if (!hasDot) {
				return genError("setargs must be concatenated to the function name with a dot");
			}
			sharedData.functions[lastFunctionIndex].resetArgumentIndex();
			for (unsigned j = i+1; j < commands.size(); j++) {
				sharedData.functions[lastFunctionIndex].setArgument(commands[j]);
				if (sharedData.functions[lastFunctionIndex].getArgError() > 0) {
					switch (sharedData.functions[lastFunctionIndex].getArgError()) {
						case 1:
							return genErrorAt(commands[j], "setargs takes up to 50 arguments, and " + commands[j] + " is the 51st");
						case 2:
							return genErrorAt(commands[j], "an argument of setargs is up to 20 characters, not " + commands[j]);
						default:
							return genError("something went wrong");
					}
				}
			}
			return genOutput("noexec");
		}
		else if (commands[i].compare("bind") == 0) {
			if (commands.size() < i+2) {
				return genError("\"bind\" method takes at least one argument");
			}
			if (!hasDot) {
				return genError("setargs must be concatenated to the function name with a dot");
			}
			if (sharedData.instrumentIndexes.find(commands[i+1]) == sharedData.instrumentIndexes.end() && \
				!(commands[i+1].compare("beat") == 0 || commands[i+1].compare("barstart") == 0 || \
				  commands[i+1].compare("framerate") == 0 || commands[i+1].compare("fr") == 0 || \
				  commands[i+1].compare("loopstart") == 0 || commands[i+1].compare("step") == 0)) {
				return genErrorAt(commands[i+1], commands[i+1] + (std::string)" is not a defined instrument");
			}
			bool boundToInstrument = (sharedData.instrumentIndexes.find(commands[i+1]) != sharedData.instrumentIndexes.end());
			int instNdx = -1;
			int callingStep = 1;
			int everyOtherStep = 0;
			int numTimes = 0;
			int startAt = 1;
			bool callingStepSet = false;
			bool settingEvery = false;
			bool settingStartAt = false;
			bool settingTimes = false;
			bool sendValWarning = false;
			if (commands.size() >= i+2) {
				if (commands[i+1].compare("beat") == 0) {
					instNdx = (int)sharedData.instruments.size();
				}
				else if (commands[i+1].compare("barstart") == 0) {
					instNdx = (int)sharedData.instruments.size() + 1;
				}
				else if (commands[i+1].compare("framerate") == 0 || commands[i+1].compare("fr") == 0) {
					instNdx = (int)sharedData.instruments.size() + 2;
				}
				else if (commands[i+1].compare("loopstart") == 0) {
					instNdx = (int)sharedData.instruments.size() + 3;
				}
				// every step of the sequencer, of \score.seqres (see Sequencer::callStepFunctions())
				else if (commands[i+1].compare("step") == 0) {
					instNdx = (int)sharedData.instruments.size() + 4;
				}
				// an instrument, whatever follows it (see below for its step, every, and times)
				else {
					instNdx = sharedData.instrumentIndexes[commands[i+1]];
				}
			}
			if (commands.size() > i+2) {
				for (unsigned j = i+2; j < commands.size(); j++) {
					if (isNumber(commands[j])) {
						int val = stoi(commands[j]);
						if (val < 0) return genErrorAt(commands[j], "the value must be 0 or more, not " + commands[j]);
						if (val == 0) sendValWarning = true;
						if (settingEvery) {
							everyOtherStep = val;
							settingEvery = false;
						}
						else if (settingTimes) {
							numTimes = val;
							settingTimes = false;
						}
						else if (settingStartAt) {
							startAt = std::max(1, val);
							settingStartAt = false;
						}
						else {
							callingStep = val;
							callingStepSet = true;
						}
					}
					else if (commands[j].compare("every") == 0) {
						if (commands.size() < j + 2) {
							return genError("argument \"every\" to \"bind\" takes a number after it");
						}
						if (!isNumber(commands[j+1])) {
							return genError("argument \"every\" to \"bind\" takes a number after it");
						}
						if (!callingStepSet) callingStep = 1;
						settingEvery = true;
					}
					// the event of the first call, for the binds that are not to an instrument (e.g. the third bar with barstart)
					else if (commands[j].compare("startat") == 0) {
						if (boundToInstrument) {
							return genError("argument \"startat\" to \"bind\" works with beat, barstart, loopstart, step, and framerate, not with an instrument");
						}
						if (commands.size() < j + 2 || !isNumber(commands[j+1])) {
							return genError("argument \"startat\" to \"bind\" takes a number after it");
						}
						settingStartAt = true;
					}
					else if (commands[j].compare("times") == 0) {
						if (commands.size() < j + 2) {
							return genError("argument \"times\" to \"bind\" takes a number after it");
						}
						if (!isNumber(commands[j+1])) {
							return genError("argument \"times\" to \"bind\" takes a number after it");
						}
						if (!callingStepSet) callingStep = 1;
						settingTimes = true;
					}
					else {
						return genErrorAt(commands[j], commands[j] + ": unknown argument");
					}
				}
			}
			// bound to an instrument, the function is called at every note of it, unless a step or every is given
			// (e.g. \name.bind \inst1 times 2 calls it at the first two notes, and \name.bind \inst1 1 times 2 at the first note of two bars)
			if (boundToInstrument && !callingStepSet && everyOtherStep == 0) everyOtherStep = 1;
			sharedData.functions[lastFunctionIndex].setBind(instNdx, callingStep, everyOtherStep, numTimes, startAt);
			if (sendValWarning) {
				return genWarning("starting step must be 1 or greater, setting to 1");
			}
			else return genOutput("noexec");
		}
		else if (commands[i].compare("unbind") == 0) {
			if (commands.size() > i+1) {
				return genError("\"unbind\" method takes no arguments");
			}
			if (!hasDot) {
				return genError("setargs must be concatenated to the function name with a dot");
			}
			// the function set with .onrelease runs when the function is unbound, as when its bind ends after its times
			// but only after the lock of the functions is released, so isFunction() runs it (see onReleaseFuncNdx)
			// (a function that isn't bound isn't released, so nothing runs)
			bool wasBound = (sharedData.functions[lastFunctionIndex].getBoundInst() > -1);
			int onRelease = sharedData.functions[lastFunctionIndex].releaseBind();
			if (wasBound) onReleaseFuncNdx = onRelease;
			// unbinding doesn't run the function, like the other methods
			return genOutput("noexec");
		}
		else if (commands[i].compare("onrelease") == 0) {
			if (commands.size() < i+2) {
				return genError("\"onrelease\" method takes at least one argument");
			}
			if (!hasDot) {
				return genError("setargs must be concatenated to the function name with a dot");
			}
			if (isNumber(commands[i+1])) {
				sharedData.functions[lastFunctionIndex].onUnbindFunc(stoi(commands[i+1]));
			}
			else if (commands[i+1].compare("release") == 0) {
				sharedData.functions[lastFunctionIndex].onUnbindFunc(-1);
			}
			else if (functionIndexes.find(commands[i+1]) == functionIndexes.end()) {
				return genErrorAt(commands[i+1], commands[i+1] + " is not a defined function");
			}
			else {
				sharedData.functions[lastFunctionIndex].onUnbindFunc(functionIndexes[commands[i+1]]);
			}
			return genOutput("noexec");
		}
	}
	return cmdOutput;
}

//--------------------------------------------------------------
int Session::getLastLoopIndex()
{
	// while a bar or loop is defined again, it is the one that is being defined, which the parser asks for with this
	if (redefiningIndex >= 0) return redefiningIndex;
	int loopIndex = -1;
	// since every bar is copied to the loops map, but loops are not copied to the bars map
	// we query the loopsIndexes map instead of the barIndexes map
	// so that the keys between bars and loops are the same
	if (sharedData.loopsOrdered.size() > 0) {
		std::map<int, std::string>::reverse_iterator it = sharedData.loopsOrdered.rbegin();
		loopIndex = it->first;
	}
	return loopIndex;
}

//--------------------------------------------------------------
int Session::getLastBarIndex()
{
	int barIndex = -1;
	int lastLoopIndex = getLastLoopIndex();
	// since loop indexes are not stored as bar indexes, once we get the last loop index
	// we query whether this is also a bar index, and if not, we subtract one until we find a bar index
	// (the bars have indexes from 0, and -1 means that no bar is defined)
	while (lastLoopIndex >= 0) {
		auto name = sharedData.loopsOrdered.find(lastLoopIndex);
		if (name != sharedData.loopsOrdered.end() && sharedData.barsIndexes.find(name->second) != sharedData.barsIndexes.end()) {
			barIndex = lastLoopIndex;
			break;
		}
		lastLoopIndex--;
	}
	return barIndex;
}

//--------------------------------------------------------------
int Session::getPrevBarIndex()
{
	// the bar defined before the last one, or -1 if there is none
	int prevBarIndex = getLastBarIndex() - 1;
	while (prevBarIndex >= 0) {
		auto name = sharedData.loopsOrdered.find(prevBarIndex);
		if (name != sharedData.loopsOrdered.end() && sharedData.barsIndexes.find(name->second) != sharedData.barsIndexes.end()) break;
		prevBarIndex--;
	}
	return prevBarIndex;
}

//--------------------------------------------------------------
int Session::getPlayingBarIndex()
{
	if (sharedData.loopData.find(sharedData.loopIndex) == sharedData.loopData.end()) {
		return -1;
	}
	if (sharedData.thisBarIndex >= sharedData.loopData[sharedData.loopIndex].size()) {
		return -1;
	}
	return sharedData.loopData[sharedData.loopIndex][sharedData.thisBarIndex];
}

//--------------------------------------------------------------
CmdOutput Session::stripLineFromBar(std::vector<std::string> tokens, int lineNum, int numLines)
{
	// the output of calling a bar is a vector of strings with single tokens
	// so we run through it to determine which strings we'll use to assemble a new string vector
	bool startPushing = false;
	std::vector<std::string> newTokens;
	for (auto it = tokens.begin(); it != tokens.end(); ++it) {
		size_t newlineNdx = (*it).find("\n");
		size_t tabNdx = (*it).find("\t");
		if (startPushing) {
			// don't include the newline character
			if (newlineNdx != std::string::npos) {
				if (!(*it).substr(0, newlineNdx).empty() && sharedData.instrumentIndexes.find((*it).substr(0, newlineNdx)) == sharedData.instrumentIndexes.end()) {
					newTokens.push_back((*it).substr(0, newlineNdx));
				}
				startPushing = false;
				break;
			}
			else {
				if (!(*it).empty() && sharedData.instrumentIndexes.find(*it) == sharedData.instrumentIndexes.end()) {
					newTokens.push_back(*it);
				}
			}
		}
		if (tabNdx != std::string::npos && (*it).substr(tabNdx+1) == "\\" + sharedData.instruments[lastInstrumentIndex].getName()) {
			newTokens.push_back((*it).substr(tabNdx+1));
			startPushing = true;
		}
	}
	return evaluateTokens(newTokens, lineNum, numLines);
}

std::vector<std::string> Session::detectRepetitions(std::vector<std::string> tokens)
{
	// join the tokens back into one expression.
	std::string expression;

	for (size_t i = 0; i < tokens.size(); ++i) {
		if (i > 0) expression += " ";
		expression += tokens[i];
	}
	size_t pos = 0;
	// skip whitespace
	auto skipWhitespace = [&]() {
		while (pos < expression.size() &&
			   std::isspace(static_cast<unsigned char>(expression[pos]))) {
			++pos;
		}
	};
	// whether a '*' follows (after white space), so a group is repeated, and otherwise it is a beam
	auto hasMultiplier = [&]() -> bool {
		size_t p = pos;
		while (p < expression.size() && std::isspace(static_cast<unsigned char>(expression[p]))) ++p;
		return p < expression.size() && expression[p] == '*';
	};
	// parse an integer coefficient following '*'.
	auto parseMultiplier = [&]() -> int {
		skipWhitespace();
		if (pos >= expression.size() || expression[pos] != '*') return 1;
		++pos;
		skipWhitespace();
		size_t start = pos;
		while (pos < expression.size() &&
			   std::isdigit(static_cast<unsigned char>(expression[pos]))) {
			++pos;
		}
		if (start == pos) return 1;
		return std::stoi(expression.substr(start, pos - start));
	};
	// parse a sequence until ']' (or until the end).
	std::function<std::vector<std::string>(bool)> parseSequence;
	// Parse one item: [ ... ]*N or token* N
	std::function<std::vector<std::string>()> parseItem;

	parseSequence = [&](bool stopAtClosingBracket)
			-> std::vector<std::string> {
		std::vector<std::string> result;
		while (pos < expression.size()) {
			skipWhitespace();
			if (pos >= expression.size()) break;
			if (expression[pos] == ']') {
				if (stopAtClosingBracket) break;
				// unmatched closing bracket.
				++pos;
				continue;
			}
			// a beam whose opening bracket is attached to the note before it, as in LilyPond (e.g. c8[ d e f]), starts at that note
			bool attached = (expression[pos] == '[' && pos > 0 && !std::isspace(static_cast<unsigned char>(expression[pos-1])) &&
					expression[pos-1] != '[' && expression[pos-1] != ']');
			std::vector<std::string> item = parseItem();
			if (attached && !item.empty() && item.front() == "[" && !result.empty() && result.back() != "[" && result.back() != "]") {
				result.insert(result.end() - 1, "[");
				item.erase(item.begin());
			}
			result.insert(
				result.end(),
				item.begin(),
				item.end()
			);
		}
		return result;
	};

	parseItem = [&]() -> std::vector<std::string> {
		std::vector<std::string> item;
		skipWhitespace();
		if (pos >= expression.size()) return item;
		// bracketed group
		if (expression[pos] == '[') {
			++pos; // move pointer on opening square bracket
			// recursively parse everything inside the brackets.
			std::vector<std::string> contents = parseSequence(true);
			// move pointer on closing square bracket
			if (pos < expression.size() && expression[pos] == ']') ++pos;
			// without a multiplier, the notes in the brackets are beamed together, as in LilyPond (see parseMelodicLine())
			if (!hasMultiplier()) {
				item.push_back("[");
				item.insert(item.end(), contents.begin(), contents.end());
				item.push_back("]");
				return item;
			}
			// read the multiplier immediately following ']'.
			int repetitions = parseMultiplier();
			for (int i = 0; i < repetitions; ++i) {
				item.insert(
					item.end(),
					contents.begin(),
					contents.end()
				);
			}
			return item;
		}
		// regular token or chord
		size_t start = pos;
		std::string token;
		//if (expression[pos] == '<') {
		//	// a chord: keep everything from '<' through '>'
		//	// as one token, including internal whitespace.
		//	++pos;
		//	while (pos < expression.size() && expression[pos] != '>') {
		//		++pos;
		//	}
		//	if (pos < expression.size()) {
		//		++pos; // move pointer on closing angle bracket
		//		// include the duration and any following suffix,
		//		// e.g. <c' e'>2 or <c' e'>4.
		//		while (pos < expression.size() &&
		//				!std::isspace(static_cast<unsigned char>(expression[pos])) &&
		//				expression[pos] != '[' &&
		//				expression[pos] != ']') {
		//			++pos;
		//		}
		//	}
		//	token = expression.substr(start, pos - start);
		//}
		//else {
		//	// ordinary token
		//	while (pos < expression.size() &&
		//			!std::isspace(static_cast<unsigned char>(expression[pos])) &&
		//			expression[pos] != '[' &&
		//			expression[pos] != ']') {
		//		++pos;
		//	}
		//	token = expression.substr(start, pos - start);
		//}
		//// handle multipliers on regular tokens, while preserving
		//// chords as single tokens.
		//size_t star = token.find('*');
		//if (star != std::string::npos &&
		//		star + 1 < token.size() &&
		//		isNumber(token.substr(star + 1))) {
		//	int repetitions = std::stoi(token.substr(star + 1));
		//	token = token.substr(0, star);
		//	for (int i = 0; i < repetitions; ++i)
		//		item.push_back(token);
		//}
		//else {
		//	item.push_back(token);
		//}
		//return item;
		bool insideQuotes = false;
		int angleBracketDepth = 0;
		while (pos < expression.size()) {
			char c = expression[pos];
			// toggle quoted-string state.
			if (c == '"') {
				insideQuotes = !insideQuotes;
				++pos;
				continue;
			}
			// ignore whitespace and bracket delimiters inside quotes.
			if (!insideQuotes) {
				// preserve chords, including spaces inside <...>.
				// a '<' after a backslash is a crescendo (\<), and a '>' after a backslash or a hyphen
				// is a diminuendo (\>) or an accent (->), so they don't open or close a chord
				// otherwise a crescendo after a note would merge all the following tokens into one chord token
				bool notChordBracket = (pos > 0 && (expression[pos-1] == '\\' || (c == '>' && !chordClosesAt(expression, pos, angleBracketDepth > 0))));
				if (c == '<' && !notChordBracket) {
					++angleBracketDepth;
					++pos;
					continue;
				}
				if (c == '>' && angleBracketDepth > 0 && !notChordBracket) {
					--angleBracketDepth;
					++pos;
					continue;
				}
				// stop at whitespace or repetition-group delimiters
				// only when outside chords and quoted strings.
				if (angleBracketDepth == 0) {
					if (std::isspace(static_cast<unsigned char>(c)) || c == '[' || c == ']') {
						break;
					}
				}
			}
			++pos;
		}
		token = expression.substr(start, pos - start);
		// ------------------------------------------------------------
		// handle token multipliers, e.g.:
		//
		// c'2*3
		// c'2^"foo bar"*2
		// <c' e'>2*2
		// ------------------------------------------------------------
		size_t star = token.find_last_of('*');
		if (star != std::string::npos &&
				star + 1 < token.size() &&
				isNumber(token.substr(star + 1))) {
			int repetitions = std::stoi(token.substr(star + 1));
			token = token.substr(0, star);
			for (int i = 0; i < repetitions; ++i)
				item.push_back(token);
		}
		else {
			item.push_back(token);
		}
		return item;
	};
	return parseSequence(false);
}

//--------------------------------------------------------------
CmdOutput Session::scoreCommands(std::vector<std::string>& originalCommands, int lineNum, int numLines)
{
	CmdOutput cmdOutput = CmdOutput();
	// the initial command is \score. followed by a method
	// to separate the method we create a new vector that will copy the originalCommands vector
	// except from the first item where we trim the \score. part
	std::vector<std::string> commands;
	for (unsigned i = 0; i < originalCommands.size(); i++) {
		if (!i) {
			// remove the "\score." part of the command so we isolate the method
			std::string thisCommand = originalCommands[i].substr(originalCommands[i].find(".")+1);
			commands.push_back(thisCommand);
		}
		else {
			commands.push_back(originalCommands[i]);
		}
	}

	// the methods that concern only what is shown go to the front end (see scoreViewCommand())
	// a command given as their argument (e.g. \score.movex \rand 1 10) is evaluated first, and the method gets its value
	static const std::vector<std::string> viewMethods = {"colors", "show", "hide", "beattype", "movex", "movey", "recenter", "numbars", "update", "view"};
	if (std::find(viewMethods.begin(), viewMethods.end(), commands[0]) != viewMethods.end()) {
		const std::string& method = commands[0];
		if ((method == "movex" || method == "movey" || method == "numbars") && commands.size() >= 2 && !isNumber(commands[1])) {
			std::vector<std::string> v = {commands.begin()+1, commands.end()};
			cmdOutput = parseCommand(genCmdInput(v), lineNum, numLines);
			if (cmdOutput.errorCode > 0) return cmdOutput;
			if (!isNumber(cmdOutput.outputVec[0])) return genErrorAt(commands[1], "\"" + method + "\" takes a number as an argument");
			commands = {commands[0], cmdOutput.outputVec[0]};
		}
		std::string error = frontend->scoreViewCommand(commands);
		if (!error.empty()) {
			// the view writes its errors as the argument that causes them and what is wrong (e.g. bogus: unknown argument to method "show")
			size_t colon = error.find(':');
			std::string cause = (colon == std::string::npos ? std::string() : error.substr(0, colon));
			if (std::find(commands.begin() + 1, commands.end(), cause) != commands.end()) return genErrorAt(cause, error);
			return genError(error);
		}
		return cmdOutput;
	}

	if (commands[0].compare("play") == 0) {
		if (commands.size() > 1) {
			return genError("\"play\" subcommand takes no arguments");
		}
		// there is nothing to play before a bar is defined
		if (sharedData.loopData.find(sharedData.loopIndex) == sharedData.loopData.end() || sharedData.loopData[sharedData.loopIndex].empty()) {
			return genError("there are no bars to play, define a bar first");
		}
		// reset animation in case it is on
		if (sharedData.setAnimation) {
			for (std::map<int, Instrument>::iterator it = sharedData.instruments.begin(); it != sharedData.instruments.end(); ++it) {
				it->second.setAnimation(true);
			}
			sharedData.animate = true;
		}
		// following a performer without a countdown, the score waits for them to play, so their instrument must start with a note
		// (see Sequencer::startWithPerformer()), and with a countdown, it starts at once, with the countdown
		bool waitsForPerformer = false;
		int followed = sequencer.followedInstrument();
		if (followed >= 0 && !sequencer.hasCountdown() && !sequencer.isThreadRunning()) {
			const std::vector<int>& loop = sharedData.loopData[sharedData.loopIndex];
			int bar = loop[sharedData.thisBarIndex < loop.size() ? sharedData.thisBarIndex : 0];
			Instrument& inst = sharedData.instruments[followed];
			auto notesIt = inst.notes.find(bar);
			bool startsWithNote = (notesIt != inst.notes.end() && !notesIt->second.empty() && !notesIt->second[0].empty() && notesIt->second[0][0] >= 0);
			if (!startsWithNote) {
				return genError("\\" + inst.getName() + " starts with a rest, so the score can't wait for it to start, set a countdown with \\score.beatsin");
			}
			waitsForPerformer = true;
		}
		// a recording armed with \score.record starts with the playback, with the audio output running (see updateRecording())
		if (recorder.isArmed() && !recorder.isRecording()) {
			startSoundStream();
			std::string error = recorder.start(soundStreamSet ? audioStream->sampleRate() : 0, outChannels);
			if (!error.empty()) return genError("record: " + error);
		}
		startSequencer = true;
		// ties at the end of bars that are followed by other notes are ignored
		std::string warning = tieWarning(sharedData.loopIndex);
		if (!warning.empty()) return genWarning(warning);
		if (waitsForPerformer) return genNote("the score waits for \\" + sharedData.instruments[followed].getName() + " to start");
	}

	else if (commands[0].compare("stop") == 0) {
		if (commands.size() > 1) {
			return genError("\"stop\" subcommand takes no arguments");
		}
		sequencer.stop();
	}

	else if (commands[0].compare("record") == 0) {
		// \score.record "file.wav" records all that reaches the speakers from the next \score.play until the sequencer stops
		// (\score.stop or \score.stopnow), once, so it is given again for the next recording; the path can start with ~, and
		// a path that isn't full is relative to the folder of the file of the pane, or to the home folder if it has no file, as of \export
		// tail and a number of milliseconds after it keep the recording that long after the sequencer stops (e.g. for a reverb to end)
		const std::string example = "e.g. \\score.record \"take1.wav\", or \\score.record \"take1.wav\" tail 2000";
		if (commands.size() != 2 && commands.size() != 4) {
			return genError("\"record\" takes the path of a WAV file in double quotes, and optionally tail and milliseconds, " + example);
		}
		long tailMs = 0;
		if (commands.size() == 4) {
			if (commands[2] != "tail") return genErrorAt(commands[2], "record takes tail after the path of the file, not " + commands[2] + ", " + example);
			if (!isNumber(commands[3]) || std::stol(commands[3]) < 0) {
				return genErrorAt(commands[3], "the tail of a recording is a whole number of milliseconds, 0 or more, not " + commands[3]);
			}
			tailMs = std::stol(commands[3]);
		}
		const std::string& arg = commands[1];
		if (!isQuoted(arg)) return genErrorAt(arg, "record takes a string, the path of a WAV file in double quotes, not " + arg + ", " + example);
		std::string path = arg.substr(1, arg.size() - 2);
		if (path.empty()) return genErrorAt(arg, "record takes the path of a WAV file, " + example);
		std::string extension = std::filesystem::path(path).extension().string();
		std::transform(extension.begin(), extension.end(), extension.begin(), [](unsigned char c) { return (char)std::tolower(c); });
		if (extension != ".wav") return genErrorAt(arg, "record writes a WAV file, whose path ends with .wav, not " + path);
		if (startsWith(path, "~")) path = homeDirectory() + path.substr(1);
		else if (!std::filesystem::path(path).is_absolute()) {
			std::string paneFile = frontend->paneFilePath(whichPane);
			std::filesystem::path folder = (paneFile.empty() ? std::filesystem::path(homeDirectory()) : std::filesystem::path(paneFile).parent_path());
			path = (folder / path).lexically_normal().string();
		}
		std::string error = recorder.arm(path);
		if (!error.empty()) return genErrorAt(arg, "record: " + error);
		recordTailMs = tailMs;
		return genNote("records to " + path + " from the next \\score.play until \\score.stop" +
				(tailMs > 0 ? ", and " + std::to_string(tailMs) + " milliseconds after it" : std::string()));
	}

	else if (commands[0].compare("stopnow") == 0) {
		if (commands.size() > 1) {
			return genError("\"stopnow\" subcommand takes no arguments");
		}
		sequencer.stopNow();
		if (sharedData.animate) {
			for (std::map<int, Instrument>::iterator it = sharedData.instruments.begin(); it != sharedData.instruments.end(); ++it) {
				it->second.setAnimation(false);
			}
			sharedData.animate = false;
			sharedData.setAnimation = true;
		}
		OscMessage m;
		m.setAddress("/play");
		m.addIntArg(0);
		sendToParts(m, true);
		m.clear();
	}

	else if (commands[0].compare("reset") == 0) {
		if (commands.size() > 1) {
			return genError("\"reset\" subcommand takes no arguments");
		}
		for (auto it = sharedData.instruments.begin(); it != sharedData.instruments.end(); ++it) {
			it->second.resetBarDataCounter();
		}
		sequencer.setSequencerRunning(false);
	}

	else if (commands[0].compare("finish") == 0) {
		if (commands.size() > 1) {
			return genError("\"finish\" subcommand takes no arguments");
		}
		sequencer.setFinish(true);
	}

	else if (commands[0].compare("export") == 0) {
		// what the sequencer has played since it started, every bar as it played, with the instruments that were silent in it
		// (muted, or not soloed), and the bars that were defined again since they played as they were then (see SharedData::performance)
		std::vector<ExportBar> bars;
		{
			std::lock_guard<std::mutex> lock(sharedData.performanceMutex);
			for (const SharedData::PlayedBar& played : sharedData.performance) bars.push_back({played.bar, played.silent});
		}
		if (bars.empty()) return genError("nothing has played yet, start the score with \\score.play");
		return exportScore(bars, "performance", {commands.begin() + 1, commands.end()});
	}

	else if (commands[0].compare("volume") == 0) {
		// the overall volume of LiveLily, from 0 to 1, of all that its audio output plays (see App::onAudioOut())
		// pyo (the instruments that play with it, and the objects of the Python panes), the SoundFonts, and the click track, after the limiter
		if (commands.size() != 2) {
			return genError("\"volume\" takes one argument, the volume of the instruments from 0 to 1");
		}
		if (!isNumber(commands[1]) && !isFloat(commands[1])) {
			return genErrorAt(commands[1], commands[1] + " is not a number");
		}
		double volume = std::stod(commands[1]);
		if (volume < 0 || volume > 1) {
			return genErrorAt(commands[1], "the volume must be between 0 and 1, not " + commands[1]);
		}
		this->volume = (float)volume;
	}

	else if (commands[0].compare("follow") == 0) {
		// \score.follow \instname [chan channel] or \score.follow \instname midi [channel]: the score follows the performer of an instrument
		// from a channel of the audio input (from 1, the first channel by default), or from the notes played into the MIDI in ports
		// (on a channel from 1 to 16, or on any channel), after the countdown of \score.beatsin, and LiveLily doesn't play the instrument
		// (see Sequencer::follow())
		if (commands.size() < 2) {
			return genError("\"follow\" takes the instrument the score follows, e.g. \\score.follow \\violin, or \\score.follow \\violin midi");
		}
		auto instIt = sharedData.instrumentIndexes.find(commands[1]);
		if (instIt == sharedData.instrumentIndexes.end()) {
			return genErrorAt(commands[1], commands[1] + " is not an instrument");
		}
		if (commands.size() > 2 && commands[2] != "midi" && commands[2] != "chan") {
			return genErrorAt(commands[2], commands[2] + ": unknown argument to \"follow\", which takes chan and the audio input channel, or midi and the MIDI channel");
		}
		if (commands.size() > 4) {
			return genError("\"follow\" takes the instrument, and chan or midi with a channel, not more");
		}
		bool midiInput = (commands.size() > 2 && commands[2] == "midi");
		if (commands.size() == 3 && !midiInput) {
			return genError("\"chan\" takes the channel of the audio input, from 1");
		}
		if (midiInput) {
			int channel = 0;
			if (commands.size() == 4) {
				if (!isNumber(commands[3]) || stoi(commands[3]) < 1 || stoi(commands[3]) > 16) {
					return genErrorAt(commands[3], "the MIDI channel must be a number from 1 to 16, not " + commands[3]);
				}
				channel = stoi(commands[3]);
			}
			noteInput.disable();
			sequencer.follow(instIt->second, channel, false);
			// without an open MIDI in port, nothing can be followed yet
			bool inPortOpen = false;
			for (size_t i = 0; i < midiInPorts.size(); i++) {
				if (midiIn->isOpen((int)i)) inPortOpen = true;
			}
			if (!inPortOpen) {
				return genWarning("no MIDI in port is open, open one with \\openmidiport or \\openinmidiport (see \\listmidiports)");
			}
			return cmdOutput;
		}
		// the audio input, on the first channel unless one is given
		int channel = 1;
		if (commands.size() == 4) {
			if (!isNumber(commands[3]) || stoi(commands[3]) < 1) {
				return genErrorAt(commands[3], "the audio input channel must be a number from 1, not " + commands[3]);
			}
			channel = stoi(commands[3]);
		}
		if (channel > inChannels) {
			return genErrorAt(std::to_string(channel), "the audio input has " + std::to_string(inChannels) + " channels (see \\inchannels), not " + std::to_string(channel));
		}
		// the range of the notes of the instrument, in which the pitches played are looked for
		int lowest = 128, highest = -1;
		const Instrument& inst = sharedData.instruments[instIt->second];
		for (const auto& bar : inst.midiNotes) {
			for (const std::vector<int>& chord : bar.second) {
				for (int note : chord) {
					if (note < 0) continue;
					lowest = std::min(lowest, note);
					highest = std::max(highest, note);
				}
			}
		}
		if (highest < 0) {
			lowest = 36;
			highest = 96;
		}
		// in test mode, the test file plays the audio input (see test_run.cpp), not the audio stream
		if (!testMode) openAudioInput();
		// the sample rate the stream runs at, or the one set, if the stream doesn't tell it
		double rate = (soundStreamSet && audioStream->sampleRate() > 0 ? audioStream->sampleRate() : sampleRate);
		noteInput.configure(channel, rate, lowest, highest, !testMode);
		sequencer.follow(instIt->second, 0, true);
	}

	else if (commands[0].compare("composer") == 0) {
		// \score.composer "name": the name of the composer, which the MusicXML export writes (see ScoreExporter)
		// as a string, in double quotes, and an empty string ("") removes it
		if (commands.size() != 2 || commands[1].size() < 2 || commands[1].front() != '"' || commands[1].back() != '"') {
			return genError("\"composer\" takes the name of the composer as a string, in double quotes, e.g. \\score.composer \"Name Surname\"");
		}
		sharedData.composer = commands[1].substr(1, commands[1].size() - 2);
	}

	else if (commands[0].compare("speed") == 0) {
		// \score.speed rate: the score plays slower or faster than its tempo (e.g. 0.8 for 80% of it), as when it follows a performer
		// (see Sequencer::setSpeed()), and the tempo written stays as it is (also as \score.show tempo shows it)
		if (commands.size() != 2) {
			return genError("\"speed\" takes one argument, the speed as a rate of the tempo, e.g. 0.8 or 1.5");
		}
		if (!isNumber(commands[1]) && !isFloat(commands[1])) {
			return genErrorAt(commands[1], commands[1] + " is not a number");
		}
		double newSpeed = std::stod(commands[1]);
		if (newSpeed < 0.01 || newSpeed > 100) {
			return genErrorAt(commands[1], "the speed must be from 0.01 to 100, not " + commands[1]);
		}
		sequencer.setSpeed(newSpeed);
		int followed = sequencer.followedInstrument();
		if (followed >= 0) {
			return genWarning("the score follows \\" + sharedData.instruments[followed].getName() + ", the speed applies after \\score.unfollow");
		}
	}

	else if (commands[0].compare("unfollow") == 0) {
		if (commands.size() > 1) {
			return genError("\"unfollow\" takes no arguments");
		}
		sequencer.follow(-1, 0);
		noteInput.disable();
	}

	else if (commands[0].compare("beatsin") == 0) {
		if (commands.size() < 2) {
			return genError("\"beatsin\" takes a number for beat countdown");
		}
		else if (commands.size() > 2) {
			return genError("\"beatsin\" takes one argument only");
		}
		if (!isNumber(commands[1])) {
			return genError("\"beatsin\" takes a number as an argument");
		}
		int countdown = stoi(commands[1]);
		if (countdown < 0) {
			return genErrorAt(commands[1], "the countdown must be 0 or more, not " + commands[1]);
		}
		sequencer.setCountdown(countdown);
	}

	else if (commands[0].compare("animation") == 0) {
		if (commands.size() != 2 || (commands[1] != "on" && commands[1] != "off")) {
			return genError("\\score.animation takes one argument, \"on\" or \"off\"");
		}
		bool animationState = (commands[1] == "on");
		if (animationState) {
			if (sequencer.isThreadRunning()) {
				for (std::map<int, Instrument>::iterator it = sharedData.instruments.begin(); it != sharedData.instruments.end(); ++it) {
					it->second.setAnimation(animationState);
				}
				sharedData.animate = animationState;
			}
			else {
				sharedData.setAnimation = animationState;
			}
		}
		else {
			for (std::map<int, Instrument>::iterator it = sharedData.instruments.begin(); it != sharedData.instruments.end(); ++it) {
				it->second.setAnimation(animationState);
			}
			sharedData.animate = animationState;
			sharedData.setAnimation = animationState;
		}
	}

	else if (commands[0].compare("seqres") == 0) {
		if (commands.size() != 2) {
			return genError("\"seqres\" takes one argument, the sequencer resolution");
		}
		if (!isNumber(commands[1])) {
			return genError("\"seqres\" takes a number as argument, the sequencer resolution");
		}
		int res = std::stoi(commands[1]);
		if (res <= 0) {
			return genErrorAt(commands[1], "the sequencer resolution must be greater than 0, not " + commands[1]);
		}
		// an array to test against durations
		std::vector<int> dursArr{1, 2, 4, 8, 16, 32, 64};
		if (find(dursArr.begin(), dursArr.end(), res) == dursArr.end()) {
			return genErrorAt(std::to_string(res), std::to_string(res) + " is not a valid resolution, which is 1, 2, 4, 8, 16, 32, or 64");
		}
		seqResolution = res;
		sharedData.seqResolution = res;
	}

	else if (commands[0].compare("seqstep") == 0) {
		// the step of the bar the sequencer is at, from 1, which starts again at every bar (see Sequencer::callStepFunctions())
		if (commands.size() > 1) {
			return genError("\"seqstep\" takes no arguments");
		}
		return genOutput(std::to_string(sharedData.seqStep));
	}

	else if (commands[0].compare("correct") == 0) {
		if (commands.size() != 2) {
			return genError("\"correct\" takes one argument, \"onoctave\" or \"all\"");
		}
		if (commands[1].compare("onoctave") == 0) {
			correctOnSameOctaveOnly = true;
		}
		else if (commands[1].compare("all") == 0) {
			correctOnSameOctaveOnly = false;
		}
		else {
			return genErrorAt(commands[1],  commands[1] + (std::string)": unknown argument to \"correct\"");
		}
	}

	else {
		return genErrorAt(commands[0], commands[0] + ": unknown method of \\score");
	}
	return cmdOutput;
}

//--------------------------------------------------------------
CmdOutput Session::maestroCommands(std::vector<std::string>& originalCommands, int lineNum, int numLines)
{
	CmdOutput cmdOutput = CmdOutput();
	// the initial command is \maestro. followed by a method
	// to separate the method we create a new vector that will copy the originalCommands vector
	// except from the first item where we trim the \maestro. part
	std::vector<std::string> commands;
	for (unsigned i = 0; i < originalCommands.size(); i++) {
		if (!i) {
			// remove the "\maestro." part of the command so we isolate the method
			std::string thisCommand = originalCommands[i].substr(originalCommands[i].find(".")+1);
			commands.push_back(thisCommand);
		}
		else {
			commands.push_back(originalCommands[i]);
		}
	}

	for (unsigned i = 0; i < commands.size(); i++) {
		if (commands[i].compare("mainaddr") == 0) {
			if (commands.size() < i + 2) {
				return genError("\"mainaddr\" takes one argument, the OSC address to receive sensor data");
			}
			maestroAddress = commands[i+1];
			if (!maestroToggleSet) receivingMaestro = true;
			if (!oscReceiverIsSet) {
				oscReceiver->setup(OSCPORT);
				oscReceiverIsSet = true;
			}
			i++;
		}

		else if (commands[i].compare("toggleaddr") == 0) {
			if (commands.size() < i + 2) {
				return genError("\"toggleaddr\" takes one argument, the OSC address to receive a 0 or 1");
			}
			maestroToggleAddress = commands[i+1];
			maestroToggleSet = true;
			if (!oscReceiverIsSet) {
				oscReceiver->setup(OSCPORT);
				oscReceiverIsSet = true;
			}
			i++;
		}

		else if (commands[i].compare("levareaddr") == 0) {
			if (commands.size() < i + 2) {
				return genError("\"reset\" takes one argument, the OSC address to receive sensor data");
			}
			maestroLevareAddress = commands[i+1];
			if (!oscReceiverIsSet) {
				oscReceiver->setup(OSCPORT);
				oscReceiverIsSet = true;
			}
			i++;
		}

		else if (commands[i].compare("valndx") == 0) {
			if (commands.size() < i + 2) {
				return genError("\"valndx\" takes one argument, the index of the OSC data packet");
			}
			if (!isNumber(commands[i+1])) {
				return genError("argument to \"valndx\" must be a number");
			}
			int val = stoi(commands[i+1]);
			if (val < 0) {
				return genErrorAt(commands[i+1], "the index of the OSC data must be 0 or more, not " + commands[i+1]);
			}
			maestroValNdx = val;
			if (!oscReceiverIsSet) {
				oscReceiver->setup(OSCPORT);
				oscReceiverIsSet = true;
			}
			i++;
		}

		else if (commands[i].compare("valthresh") == 0) {
			if (commands.size() < i + 2) {
				return genError("\"valthresh\" takes one argument, the threshold for triggering beats");
			}
			if (!isFloat(commands[i+1])) {
				return genError("argument to \"valthresh\" must be a number");
			}
			float val = stof(commands[i+1]);
			if (val < 0) {
				return genErrorAt(commands[i+1], "the beat threshold of the maestro must be 0 or more, not " + commands[i+1]);
			}
			maestroValThresh = val;
			if (!oscReceiverIsSet) {
				oscReceiver->setup(OSCPORT);
				oscReceiverIsSet = true;
			}
			i++;
		}
	}
	return cmdOutput;
}

//--------------------------------------------------------------
void Session::initializeInstrument(std::string instName)
{
	int maxInstIndex = (int)sharedData.instruments.size();
	sharedData.instrumentIndexes[instName] = maxInstIndex;
	sharedData.instruments[maxInstIndex] = Instrument();
	sharedData.instruments[maxInstIndex].setID(maxInstIndex);
	sharedData.instruments[maxInstIndex].setName(instName.substr(1)); // remove the back slash at the beginning
	sharedData.instruments[maxInstIndex].setMute(false);
	sharedData.instruments[maxInstIndex].setColor(colorNameMap[instrumentColors[maxInstIndex%(int)instrumentColors.size()]]);

	// score part OSC stuff
	sharedData.instruments[maxInstIndex].sendToPart = false;

	// an instrument added while the score is animated (e.g. with \insts.add while the sequencer plays) is animated too
	if (sharedData.animate) sharedData.instruments[maxInstIndex].setAnimation(true);
	// so does an instrument created after \notedur or \accoffset was called
	for (const auto& noteDur : noteDurSettings) sharedData.instruments[maxInstIndex].setDuration(noteDur.first, noteDur.second);
	if (accOffsetSet) sharedData.instruments[maxInstIndex].setAccidentalsOffsetCoef(accOffsetCoef);
	sharedData.instrumentIndexesOrdered[maxInstIndex] = maxInstIndex;
	sharedData.numInstruments++;
	keywords.push_back(instName);
	// what the front end shows of the instrument (e.g. its name left of the score, and its staff)
	frontend->instrumentCreated(maxInstIndex);
}

//--------------------------------------------------------------
void Session::addedInstruments(int numInstsBefore)
{
	int numInsts = (int)sharedData.instruments.size();
	int numAdded = numInsts - numInstsBefore;
	if (numAdded <= 0) return;
	// functions bound to the beat, the start of the bar, etc. are bound to the number of instruments and above (see functionFuncs())
	// so these bindings move with the number of instruments
	{
		std::lock_guard<std::mutex> lock(sharedData.functionsMutex);
		for (auto& func : sharedData.functions) {
			int bound = func.second.getBoundInst();
			if (bound >= numInstsBefore) func.second.setBoundInst(bound + numAdded);
		}
	}
	// an empty bar (a whole rest) for every bar defined before the new instruments, for the sequencer and the score
	// only the new instruments are laid out, the bars of the other instruments don't change
	for (auto barIt = sharedData.barsOrdered.begin(); barIt != sharedData.barsOrdered.end(); ++barIt) {
		int bar = barIt->first;
		for (int instNdx = numInstsBefore; instNdx < numInsts; instNdx++) {
			Instrument& inst = sharedData.instruments[instNdx];
			inst.createEmptyMelody(bar);
			inst.setPassed(false);
			if (sharedData.numerator.find(bar) == sharedData.numerator.end()) continue;
			inst.setMeter(bar, sharedData.numerator[bar], sharedData.denominator[bar], sharedData.numBeats[bar]);
			frontend->layoutInstrumentBar(instNdx, bar);
		}
	}
}

//--------------------------------------------------------------
void Session::removeInstrument(int instNdx)
{
	auto removedIt = sharedData.instruments.find(instNdx);
	if (removedIt == sharedData.instruments.end()) return;
	int numInsts = (int)sharedData.instruments.size();
	std::string name = "\\" + removedIt->second.getName();
	int removedGroup = removedIt->second.getGroup();
	sequencer.silenceInstrument(removedIt->second);
	// the slot of its SoundFont, if it went through its stack, and its pan slot, are free again (see routeSoundFont())
	freeSoundFontSlot(removedIt->second);
	if (removedIt->second.getSoundFontChannel() >= 0) sharedData.soundFonts.setPosition(removedIt->second.getSoundFontChannel(), std::nan(""));
	// the highlights of instruments with a delay that haven't been shown yet refer to the indexes of the instruments, which change
	sequencer.clearDelayedVisuals();
	// its name is not a command any more
	auto mapIt = commandsMap[livelily].find(name[1]);
	if (mapIt != commandsMap[livelily].end()) mapIt->second.erase(name);
	auto keywordIt = std::find(keywords.begin(), keywords.end(), name);
	if (keywordIt != keywords.end()) keywords.erase(keywordIt);
	// the indexes of the instruments after it go one down, in everything that refers to instruments by their index
	auto newIndex = [instNdx](int ndx) { return (ndx > instNdx ? ndx - 1 : ndx); };
	// the SoundFont of its twin in the monitor (see monitorBarLoop())
	{
		std::map<int, int> twins, slots;
		for (auto& twin : monitorSoundFontTwins) {
			if (twin.first == instNdx) sharedData.soundFonts.release(twin.second);
			else twins[newIndex(twin.first)] = twin.second;
		}
		monitorSoundFontTwins = std::move(twins);
		for (auto& slot : monitorStackSlots) {
			if (slot.first == instNdx) soundFontSlots[slot.second] = false;
			else slots[newIndex(slot.first)] = slot.second;
		}
		monitorStackSlots = std::move(slots);
		// and its sound of its own in the monitor (see monitorSetup())
		std::map<int, int> setupSoundFonts;
		for (auto& handle : monitorSetupSoundFonts) {
			if (handle.first == instNdx) sharedData.soundFonts.release(handle.second);
			else setupSoundFonts[newIndex(handle.first)] = handle.second;
		}
		monitorSetupSoundFonts = std::move(setupSoundFonts);
		std::map<int, int> setupSlots;
		for (auto& slot : monitorSetupSlots) {
			if (slot.first == instNdx) soundFontSlots[slot.second] = false;
			else setupSlots[newIndex(slot.first)] = slot.second;
		}
		monitorSetupSlots = std::move(setupSlots);
		std::map<int, MonitorSetup> setups;
		for (auto& setup : monitorSetups) {
			if (setup.first != instNdx) setups[newIndex(setup.first)] = setup.second;
		}
		monitorSetups = std::move(setups);
		// and the copy of its stack
		auto pyoTwin = monitorPyoTwins.find(monitorTwinName(removedIt->second.getName()));
		if (pyoTwin != monitorPyoTwins.end()) {
#ifdef USEPYO
			sharedData.pyo.eval("_livelily_stack_remove_('" + *pyoTwin + "')");
#endif
			monitorPyoTwins.erase(pyoTwin);
		}
	}
	// groups of instruments (\group), by their names
	for (auto groupIt = instGroups.begin(); groupIt != instGroups.end();) {
		auto& members = groupIt->second;
		members.erase(std::remove(members.begin(), members.end(), name), members.end());
		if (members.size() < 2) {
			auto groupMapIt = commandsMap[livelily].find(groupIt->first[1]);
			if (groupMapIt != commandsMap[livelily].end()) groupMapIt->second.erase(groupIt->first);
			groupIt = instGroups.erase(groupIt);
		}
		else {
			++groupIt;
		}
	}
	// instruments merged to one staff (\merge)
	for (auto& group : mergeGroups) {
		group.erase(std::remove(group.begin(), group.end(), instNdx), group.end());
		for (int& member : group) member = newIndex(member);
	}
	mergeGroups.erase(std::remove_if(mergeGroups.begin(), mergeGroups.end(), [](const std::vector<int>& group) { return group.size() < 2; }), mergeGroups.end());
	// functions bound to it are unbound, and the bindings to the beat, bars, etc. (the number of instruments and above) move too
	{
		std::lock_guard<std::mutex> lock(sharedData.functionsMutex);
		for (auto& func : sharedData.functions) {
			int bound = func.second.getBoundInst();
			if (bound == instNdx) func.second.setBoundInst(-1);
			else if (bound > instNdx) func.second.setBoundInst(bound - 1);
		}
	}
	// the instruments themselves, with their IDs and the IDs their staves are connected to (\group)
	sharedData.instruments.erase(removedIt);
	for (int ndx = instNdx + 1; ndx < numInsts; ndx++) {
		auto nodeHolder = sharedData.instruments.extract(ndx);
		if (nodeHolder.empty()) continue;
		nodeHolder.key() = ndx - 1;
		sharedData.instruments.insert(std::move(nodeHolder));
		sharedData.instruments[ndx - 1].setID(ndx - 1);
	}
	for (auto& inst : sharedData.instruments) {
		int group = inst.second.getGroup();
		// the instrument after the removed one connects to the instrument the removed one was connected to
		if (group == instNdx) inst.second.setGroup(removedGroup >= 0 ? newIndex(removedGroup) : -1);
		else if (group > instNdx) inst.second.setGroup(group - 1);
	}
	// the indexes by name, and in the order of the score parts
	sharedData.instrumentIndexes.clear();
	for (auto& inst : sharedData.instruments) sharedData.instrumentIndexes["\\" + inst.second.getName()] = inst.first;
	std::map<int, int> ordered;
	int order = 0;
	for (auto& entry : sharedData.instrumentIndexesOrdered) {
		if (entry.second == instNdx) continue;
		ordered[order++] = newIndex(entry.second);
	}
	sharedData.instrumentIndexesOrdered = ordered;
	std::vector<int> oscClients;
	for (int client : sharedData.grouppedOSCClients) {
		if (client != instNdx) oscClients.push_back(newIndex(client));
	}
	sharedData.grouppedOSCClients = oscClients;
	if (lastInstrumentIndex == instNdx) lastInstrumentIndex = 0;
	else lastInstrumentIndex = newIndex(lastInstrumentIndex);
	sharedData.numInstruments = (int)sharedData.instruments.size();
	// what the front end shows of the instruments (e.g. their names, the highlights in the editor, and the staves)
	frontend->instrumentRemoved(instNdx);
}

//--------------------------------------------------------------
void Session::fillInMissingInsts(int barIndex)
{
	for (auto it = sharedData.instruments.begin(); it != sharedData.instruments.end(); ++it) {
		if (!it->second.hasPassed()) {
			it->second.createEmptyMelody(barIndex);
			it->second.setPassed(true);
			// since all instruments need to set the boolean below to true
			// for parseStrings() to know that ;all bars of a \bars commands have finished
			// it's ok to set it to true for missing instruments right from the start
			if (parsingBars) it->second.setMultiBarsDone(true);
		}
	}
}

//--------------------------------------------------------------
bool Session::isReservedName(const std::string& name)
{
	return reservedNames.find(name) != reservedNames.end();
}

//--------------------------------------------------------------
int Session::mergeHostOf(int instNdx)
{
	for (const auto& group : mergeGroups) {
		if (group.size() < 2) continue;
		if (std::find(group.begin() + 1, group.end(), instNdx) != group.end()) return group.front();
	}
	return instNdx;
}

//--------------------------------------------------------------
void Session::updateMergedVoices()
{
	for (auto& inst : sharedData.instruments) inst.second.setVoice(1, 1);
	for (const auto& group : mergeGroups) {
		for (size_t v = 0; v < group.size(); v++) {
			auto it = sharedData.instruments.find(group[v]);
			if (it != sharedData.instruments.end()) it->second.setVoice((int)v + 1, (int)group.size());
		}
	}
	// the stems and the positions of the notes change, so all bars are laid out again
	for (auto barIt = sharedData.barsIndexes.begin(); barIt != sharedData.barsIndexes.end(); ++barIt) {
		frontend->setNotePositions(barIt->second);
	}
	if (!sharedData.barsIndexes.empty()) frontend->calculateStaffPositions(getLastBarIndex(), false);
}

//--------------------------------------------------------------
void Session::startSoundStream()
{
	// the click track plays through the sound stream of pyo, and if pyo hasn't started, through a stream of its own
	// which pyo replaces when it starts (see initPyo())
	if (soundStreamSet) return;
	soundStreamSet = audioStream->setup(audioSettings(), audioCallback);
	// the SoundFonts render at the sample rate the stream runs at, to its channels (see SoundFontPlayer::setOutputs())
	sharedData.soundFonts.setOutputs(audioStream->sampleRate(), outChannels);
}

//--------------------------------------------------------------
void Session::openAudioInput()
{
	// the stream is opened again with the input channels, unless it has them already
	if (audioInputOn && soundStreamSet) return;
	audioInputOn = true;
	if (soundStreamSet) {
		AudioSettings settings = audioSettings();
		// pyo's stream keeps its input device (see initPyo())
		if (pyoSet) {
			settings.inDeviceSet = inSoundDeviceSet;
			settings.inDevice = inSoundDevice;
		}
		audioStream->close();
		soundStreamSet = audioStream->setup(settings, audioCallback);
		sharedData.soundFonts.setOutputs(audioStream->sampleRate(), outChannels);
	}
	else startSoundStream();
}

//--------------------------------------------------------------
AudioSettings Session::audioSettings()
{
	AudioSettings settings;
	settings.outDeviceSet = outSoundDeviceSet;
	settings.outDevice = outSoundDevice;
	// the input channels only when the score follows the audio input (see openAudioInput()), as nothing else uses them
	settings.inChannels = (audioInputOn ? inChannels : 0);
	settings.inDeviceSet = (audioInputOn && inSoundDeviceSet);
	if (settings.inDeviceSet) settings.inDevice = inSoundDevice;
	settings.outChannels = outChannels;
	settings.sampleRate = sampleRate;
	settings.bufferSize = bufferSize;
	settings.numBuffers = 4;
	return settings;
}

//--------------------------------------------------------------
void Session::finishBarSwaps()
{
	// the swaps the sequencer has done (and, when it doesn't play, all the swaps that are ready, which are done here), whose bar
	// now has the data of its next version: its text, its score, its parts, the lines of the panes its notes highlight, and the
	// bars of the performance that played it before, which play it as it was, and then the next version, which is deleted
	std::vector<SharedData::BarSwap> finished;
	{
		std::lock_guard<std::mutex> lock(sharedData.barSwapsMutex);
		bool playing = sequencer.isThreadRunning();
		for (auto it = sharedData.barSwaps.begin(); it != sharedData.barSwaps.end();) {
			if (!it->done && it->ready && !playing) {
				sharedData.copyBar(it->from, it->to);
				std::lock_guard<std::mutex> performanceLock(sharedData.performanceMutex);
				it->playedBefore = sharedData.performance.size();
				it->done = true;
			}
			if (it->done) {
				finished.push_back(*it);
				it = sharedData.barSwaps.erase(it);
			}
			else ++it;
		}
	}
	for (const SharedData::BarSwap& swap : finished) {
		auto targetName = sharedData.barsOrdered.find(swap.to);
		auto nextName = sharedData.barsOrdered.find(swap.from);
		if (targetName == sharedData.barsOrdered.end() || nextName == sharedData.barsOrdered.end()) continue;
		// the text of the next version, with the name of the bar
		std::string text = sharedData.barLines[nextName->second];
		std::string nextHead = "\\bar " + nextName->second.substr(1);
		if (text.compare(0, nextHead.size(), nextHead) == 0) text = "\\bar " + targetName->second.substr(1) + text.substr(nextHead.size());
		sharedData.barLines[targetName->second] = text;
		{
			std::lock_guard<std::mutex> performanceLock(sharedData.performanceMutex);
			for (size_t i = 0; i < swap.playedBefore && i < sharedData.performance.size(); i++) {
				if (sharedData.performance[i].bar == swap.to && swap.copyIndex >= 0) sharedData.performance[i].bar = swap.copyIndex;
			}
		}
		// the score of the bar: its meter and its clef, which the staff of every instrument keeps for every bar (copyBar() copies
		// them to the instrument, not to its staff), and its notes
		for (auto& inst : sharedData.instruments) {
			inst.second.deleteNotesBar(swap.to);
			if (sharedData.numerator.find(swap.to) != sharedData.numerator.end()) {
				inst.second.setMeter(swap.to, sharedData.numerator[swap.to], sharedData.denominator[swap.to], sharedData.numBeats[swap.to]);
			}
			inst.second.setClef(swap.to, inst.second.getClef(swap.to));
		}
		frontend->setScoreNotes(swap.to);
		frontend->setNotePositions(swap.to);
		frontend->calculateStaffPositions(swap.to, false);
		frontend->moveBarOfEditors(swap.from, swap.to);
		sendBarToParts(swap.to);
		deleteBar(swap.from, false);
	}
}
