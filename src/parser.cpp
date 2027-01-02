#include "quotes.h"
#include <set>
// the parser of LiveLily: functions of Session (see session.h), which reach the user interface only through FrontendHost
#include "session.h"
#include "score_export.h"
#include "codetext.h"
#include "tokens.h"
#include <string>
#include <vector>
#include <map>
#include <deque>
#include <ctype.h> // to add isdigit()
#include <algorithm> // for replacing characters in a string
#include <cmath> // to add abs()
#include <utility> // to add pair and make_pair
#include <sstream> // to create a string from vector<string>
#include "system_command.h"
#include "paths.h"
#include <filesystem>
#include "clock.h"
#include <fstream>
#include <numeric> // std::lcm
#include <iostream>
#include <thread>
#include <chrono>

// name of the bound function currently being called by callBoundFunction() on this thread, empty if none
// thread_local, as bound functions are called from both the sequencer thread and the main thread
static thread_local std::string currentBoundFunction;
// the functions whose bodies are running on this thread, the innermost last, with the line each was called from
// the lines of a body get their distance from the \function line as their line numbers (see Function::appendLine())
// so a traceback set while a body runs goes to its line in the definition, and the call line is in the line numbers
// of the body that called it, or of the editor (see setTracebackAt())
struct BodyFrame {
	std::string funcName;
	int callLine;
};
static thread_local std::vector<BodyFrame> bodyFrames;
// the command (or the unknown word) whose error a line gives, the innermost one, which the editor highlights if the message
// names nothing of the line itself (see Editor::findErrorSpan()), set again for every line that runs from the top
static thread_local std::string errorHint;
// the cause of an error that a command names itself (see genErrorAt()), the characters of the line the editor highlights, which come
// before what the message names, and \x02 for an error of the whole line (e.g. of the durations of a bar), which highlights nothing
static thread_local std::string errorCause;
// the characters of the line the editor highlights for an error, found from the places of the tokens (see TokenPos and setErrorTarget()):
// the text, which of its occurrences in the line it is (as the same text can be written more than once, and the editor shows the line
// with its indentation and its comment), and the line it was found in, as an error of a line of a function, given to the line that
// calls it too, is not found in that line
static thread_local std::string errorTarget;
static thread_local int errorTargetIndex = -1;
static thread_local std::string errorTargetLine;
// the commands that run, the innermost last, whose tokens and their places name the cause of an error (see setErrorTarget())
static thread_local std::vector<const CmdInput*> commandContexts;
// the hint the editor gets for an error: the cause, after \x01, if there is one, and otherwise the command that gave it (see errorHint)
// and, after \x03, the occurrence of the text to highlight and the text, when the error is of the line given (see errorTarget)
static std::string errorHintForEditor(const std::string& lineText)
{
	// (and after the cause, and another \x01, the command, which the editor highlights if the cause is not in the line, e.g. the value of
	// a variable)
	std::string hint = (errorCause.empty() ? errorHint : "\x01" + errorCause + "\x01" + errorHint);
	if (errorTargetIndex >= 0 && lineText == errorTargetLine) hint += "\x03" + std::to_string(errorTargetIndex) + "\x03" + errorTarget;
	return hint;
}
// a name as it is written after its command (e.g. foo of \loop foo), which the session stores with a backslash (\foo)
static std::string withoutBackslash(const std::string& name)
{
	return (startsWith(name, "\\") ? name.substr(1) : name);
}
// the hint of the first error of every line that runs from the editor, kept until its error is shown at the end of the lines
// that run together, after the lines after it have run (see parseLines())
static thread_local std::map<int, std::string> lineErrorHints;
// the token a melodic line is parsing, for the hint of its error (see parseMelodicLine())
static thread_local std::string melodicToken;
// a string is written in double quotes, which make it one value in the language, and it leaves the language (printed, sent, typed,
// yanked, run by the system or by Python) without them, with the pairs of quotes nested in it after ^ or _ (see stepQuotes())
static std::string plainText(const std::string& token)
{
	if (token.size() >= 2 && token.front() == '"' && token.back() == '"') return token.substr(1, token.size() - 2);
	return token;
}
// the notes a command writes (e.g. \euclide, \apply), as they are written by hand: a duration only where it changes, as a note takes
// the duration of the one before it, and a dynamic only where it changes, as a dynamic lasts until the next one; the first ones stay
// (the notes before the command can have others), and so does a token that is only a duration (e.g. the 8 that ties to a note)
static void compactNotes(std::vector<std::string>& tokens)
{
	static const std::vector<std::string> dynamics = {"\\ppp", "\\pp", "\\p", "\\mp", "\\mf", "\\f", "\\ff", "\\fff"};
	std::string lastDuration, lastDynamic;
	bool first = true;
	for (std::string& token : tokens) {
		// the duration (the first digits, with their dots, outside a chord and a text) and the dynamic, where they are in the token
		size_t durationStart = std::string::npos, durationEnd = std::string::npos;
		size_t dynamicStart = std::string::npos, dynamicEnd = std::string::npos;
		int chordDepth = 0;
		bool inText = false;
		for (size_t i = 0; i < token.size(); i++) {
			char c = token[i];
			if (c == '"') inText = !inText;
			if (inText) continue;
			if (c == '<' && (i == 0 || token[i-1] != '\\')) chordDepth++;
			else if (c == '>' && chordDepth > 0 && chordClosesAt(token, i, true)) chordDepth--;
			else if (chordDepth == 0 && durationStart == std::string::npos && isdigit((unsigned char)c) && (i == 0 || token[i-1] != '-')) {
				durationStart = i;
				durationEnd = token.find_first_not_of("0123456789.", i);
				if (durationEnd == std::string::npos) durationEnd = token.size();
				i = durationEnd - 1;
			}
			else if (chordDepth == 0 && c == '\\' && dynamicStart == std::string::npos) {
				size_t end = i + 1;
				while (end < token.size() && isalpha((unsigned char)token[end])) end++;
				if (std::find(dynamics.begin(), dynamics.end(), token.substr(i, end - i)) != dynamics.end()) {
					dynamicStart = i;
					dynamicEnd = end;
				}
				i = end - 1;
			}
		}
		std::string duration = (durationStart == std::string::npos ? "" : token.substr(durationStart, durationEnd - durationStart));
		std::string dynamic = (dynamicStart == std::string::npos ? "" : token.substr(dynamicStart, dynamicEnd - dynamicStart));
		bool durationOnly = (durationStart == 0);
		bool dropDuration = (!first && !durationOnly && !duration.empty() && duration == lastDuration);
		bool dropDynamic = (!first && !dynamic.empty() && dynamic == lastDynamic);
		if (!duration.empty()) lastDuration = duration;
		if (!dynamic.empty()) lastDynamic = dynamic;
		// the later of the two first, so the place of the other stays
		std::vector<std::pair<size_t, size_t>> drops;
		if (dropDuration) drops.push_back({durationStart, durationEnd});
		if (dropDynamic) drops.push_back({dynamicStart, dynamicEnd});
		std::sort(drops.rbegin(), drops.rend());
		for (const auto& drop : drops) token.erase(drop.first, drop.second - drop.first);
		first = false;
	}
}
// the values of a command joined by single spaces, as they leave the language (see plainText())
static std::string plainTexts(const std::vector<std::string>& tokens, size_t first)
{
	std::string text;
	for (size_t i = first; i < tokens.size(); i++) {
		if (i > first) text += ' ';
		text += plainText(tokens[i]);
	}
	return text;
}

// transposes the notes of a token of a melodic line by a number of quarter tones (see \transpose and \instname.transpose)
static std::string transposeNotesOfToken(const std::string& token, int quarterTonesArg)
{
	// the notes of chords and clusters too (e.g. <c e g>4 or \c<c' c''>4)
	// a note is its letter, its accidentals (is, es, ih, eh, which can be combined, e.g. isih), and its octave marks (' and ,)
	// its pitch is calculated in quarter tones, transposed, and spelled again, with sharps when transposing up and flats when transposing down
	// the octave marks are absolute, so transposing a note across a c changes its octave marks
	static const std::map<char, int> noteSemitones = {{'c', 0}, {'d', 2}, {'e', 4}, {'f', 5}, {'g', 7}, {'a', 9}, {'b', 11}};
	static const std::map<int, char> naturalNotes = {{0, 'c'}, {2, 'd'}, {4, 'e'}, {5, 'f'}, {7, 'g'}, {9, 'a'}, {11, 'b'}};
	bool up = quarterTonesArg > 0;
	// spells a semitone from 0 to 11 as a natural note, or with a sharp or a flat
	auto spellSemitone = [&](int semitone) {
		auto it = naturalNotes.find(semitone);
		if (it != naturalNotes.end()) return std::string(1, it->second);
		if (up) return std::string(1, naturalNotes.at(semitone - 1)) + "is";
		return std::string(1, naturalNotes.at(semitone + 1)) + "es";
	};
	// transposes the note that starts at index start of str, and returns the index after it
	auto transposeNote = [&](std::string& str, size_t start) {
		size_t ndx = start + 1;
		int quarterTones = noteSemitones.at(str[start]) * 2;
		while (ndx + 1 < str.size() && (str[ndx] == 'i' || str[ndx] == 'e') && (str[ndx+1] == 's' || str[ndx+1] == 'h')) {
			int step = (str[ndx+1] == 's' ? 2 : 1);
			quarterTones += (str[ndx] == 'i' ? step : -step);
			ndx += 2;
		}
		while (ndx < str.size() && (str[ndx] == '\'' || str[ndx] == ',')) {
			quarterTones += (str[ndx] == '\'' ? 24 : -24);
			ndx++;
		}
		quarterTones += quarterTonesArg;
		// floor division, so that notes below the octave without octave marks get commas
		int octave = (quarterTones >= 0 ? quarterTones / 24 : -((-quarterTones + 23) / 24));
		int pitchClass = quarterTones - (octave * 24);
		std::string newNote;
		if (pitchClass % 2 == 0) {
			newNote = spellSemitone(pitchClass / 2);
		}
		// a quarter tone is spelled from a natural note next to it, so it needs one accidental (e.g. aih and not beseh)
		// one of the two semitones next to a quarter tone is always a natural note
		// the one below it is preferred when transposing up (with ih), and the one above it when transposing down (with eh)
		else {
			int below = (pitchClass - 1) / 2;
			int above = (pitchClass + 1) / 2;
			bool belowIsNatural = naturalNotes.find(below) != naturalNotes.end();
			bool aboveIsNatural = (above == 12 || naturalNotes.find(above) != naturalNotes.end());
			if (belowIsNatural && (up || !aboveIsNatural)) {
				newNote = std::string(1, naturalNotes.at(below)) + "ih";
			}
			else {
				if (above == 12) {
					above = 0;
					octave++;
				}
				newNote = std::string(1, naturalNotes.at(above)) + "eh";
			}
		}
		for (int j = 0; j < std::abs(octave); j++) newNote += (octave > 0 ? '\'' : ',');
		str.replace(start, ndx - start, newNote);
		return start + newNote.size();
	};
	std::string s = token;
	{
		if (quarterTonesArg != 0 && !s.empty() && s[0] != '\\') {
			// a note starts a token, or follows a space or a < inside a chord
			// letters inside quotes are text, not notes
			bool inQuotes = false;
			int quoteDepth = 0;
			size_t j = 0;
			while (j < s.size()) {
				if (s[j] == '"') inQuotes = stepQuotes(s, j, quoteDepth);
				bool noteStart = (j == 0 || s[j-1] == ' ' || s[j-1] == '<');
				if (!inQuotes && noteStart && noteSemitones.find(s[j]) != noteSemitones.end()) {
					j = transposeNote(s, j);
				}
				else {
					j++;
				}
			}
		}
		// a cluster starts with \c
		else if (quarterTonesArg != 0 && startsWith(s, "\\c<")) {
			size_t j = 3;
			bool inQuotes = false;
			int quoteDepth = 0;
			while (j < s.size()) {
				if (s[j] == '"') inQuotes = stepQuotes(s, j, quoteDepth);
				bool noteStart = (s[j-1] == ' ' || s[j-1] == '<');
				if (!inQuotes && noteStart && noteSemitones.find(s[j]) != noteSemitones.end()) {
					j = transposeNote(s, j);
				}
				else {
					j++;
				}
			}
		}
	}
	return s;
}

// the letters of a string from a position (e.g. harm in c''4\harm\f, from after the backslash)
static std::string letterWord(const std::string& str, size_t pos)
{
	size_t end = pos;
	while (end < str.size() && std::isalpha((unsigned char)str[end])) end++;
	return str.substr(pos, end - pos);
}

// whether the word at a position (after a backslash) is \harm or \harmonic, as a whole word (not \harmful)
static bool isHarmonicWord(const std::string& str, size_t pos)
{
	std::string word = letterWord(str, pos);
	return word == "harm" || word == "harmonic";
}

// a dynamic written as a token of its own (e.g. \f in \euclide {16 5 4 c' \f \p}), which is not a command
static bool isDynamicToken(const std::string& token)
{
	static const std::vector<std::string> dynamicTokens = {"\\ppp", "\\pp", "\\p", "\\mp", "\\mf", "\\f", "\\ff", "\\fff"};
	return std::find(dynamicTokens.begin(), dynamicTokens.end(), token) != dynamicTokens.end();
}

// a command is a token that starts with a backslash, other than a dynamic
static bool isCommandToken(const std::string& token)
{
	return !token.empty() && token[0] == '\\' && !isDynamicToken(token);
}

// the return values of the functions that are running, the innermost last (see \return)
// one stack per thread, as bound functions run in the sequencer thread while lines run in the main thread
struct FunctionReturn {
	bool returned = false;
	std::vector<std::string> value;
};
static thread_local std::vector<FunctionReturn> functionReturns;
// adds a return value for a call of a function, which is removed when the call ends, however it ends
struct FunctionReturnFrame {
	FunctionReturnFrame() { functionReturns.emplace_back(); }
	~FunctionReturnFrame() { functionReturns.pop_back(); }
};

// the loops that run (\repeat and traverse), by the thread they run in, as the functions they are in: how many are around the line
// that runs, and what \break and \continue ask for, which stops the lines of the loop until it is taken (see Session::takeBreak())
struct LoopState {
	int depth = 0;
	int breakLevels = 0;
	bool continueLoop = false;
};
static thread_local LoopState loopState;
// the arguments of the calls of functions, the last of which $n and $.traverse use (see Session::cmdRepeat())
static thread_local std::vector<std::vector<std::string>> functionArgs;
// the variables of the calls of functions, the last of which is of the function that runs: the variables defined in it (\var)
// which are local to its call, and dropped when it ends, and the names it declares global (\global), whose variables it changes
// (see Session::findVariable() and variableScopeFor()), one stack per thread, as bound functions run in the sequencer thread
struct VariableFrame {
	std::unordered_map<std::string, variable> locals;
	std::unordered_set<std::string> globals;
	// the frame of a call of a function (not of a bar, see openBarScope()), whose lists are local to it, as its variables are:
	// the lists made in it (their names and indexes, see cmdList()), which stand for their names in listIndexes while it runs
	// (hidden while it calls another function, see FunctionListsFrame), and what the names stood for before (-1 for nothing)
	// and the variables \global defined in it, which a list of the same name made in it after them replaces (\global l, \list l {...})
	bool isFunction = false;
	std::map<std::string, int> lists;
	std::map<std::string, int> shadowed;
	std::set<std::string> globalsDefined;
};
static thread_local std::vector<VariableFrame> variableFrames;
// a call of a function, with its arguments, which starts with no loops around it (a \break in a function doesn't end a loop of
// the lines that call it), and gives back the loops of the lines that call it when it ends, however it ends
// and with no variables of its own, which it drops when it ends
struct FunctionCallFrame {
	LoopState saved;
	FunctionCallFrame(const std::vector<std::string>& args) : saved(loopState) {
		functionArgs.push_back(args);
		loopState = LoopState();
		variableFrames.emplace_back();
		variableFrames.back().isFunction = true;
	}
	~FunctionCallFrame() {
		functionArgs.pop_back();
		loopState = saved;
		variableFrames.pop_back();
	}
};
// the frame of the function that called the one that runs (the last function frame before the last one), or nullptr
static VariableFrame* callerFunctionFrame()
{
	for (size_t i = variableFrames.size(); i-- > 1; ) {
		if (variableFrames[i-1].isFunction) return &variableFrames[i-1];
	}
	return nullptr;
}
// the local lists of a function frame: shown (their names stand for them in listIndexes, over what the names stood for before)
// or hidden (the names stand for what they stood for before), as only the function that runs sees its own lists, as in Python
static void showFrameLists(Session& s, VariableFrame& frame)
{
	for (const auto& list : frame.lists) {
		auto it = s.listIndexes.find(list.first);
		frame.shadowed[list.first] = (it != s.listIndexes.end() ? it->second : -1);
		s.listIndexes[list.first] = list.second;
		s.commandsMap[Session::livelily][list.first[1]][list.first] = Colors::lightSeaGreen;
		if (std::find(s.keywords.begin(), s.keywords.end(), list.first) == s.keywords.end()) s.keywords.push_back(list.first);
	}
}
static void hideFrameLists(Session& s, VariableFrame& frame)
{
	for (const auto& list : frame.lists) {
		auto it = frame.shadowed.find(list.first);
		if (it != frame.shadowed.end() && it->second >= 0) s.listIndexes[list.first] = it->second;
		else {
			s.listIndexes.erase(list.first);
			s.forgetName(list.first);
		}
	}
	frame.shadowed.clear();
}
// the lists of a call of a function: the caller's lists are hidden while it runs, and its own lists are removed when it ends
// however it ends, and the caller's are shown again (it is made after FunctionCallFrame, so it ends before it)
struct FunctionListsFrame {
	Session& session;
	FunctionListsFrame(Session& s) : session(s) {
		VariableFrame* caller = callerFunctionFrame();
		if (caller != nullptr) hideFrameLists(session, *caller);
	}
	~FunctionListsFrame() {
		VariableFrame& frame = variableFrames.back();
		hideFrameLists(session, frame);
		for (const auto& list : frame.lists) session.listMap.erase(list.second);
		frame.lists.clear();
		VariableFrame* caller = callerFunctionFrame();
		if (caller != nullptr) showFrameLists(session, *caller);
	}
};

// a loop that runs, for \break and \continue in its lines
struct LoopFrame {
	LoopFrame() { loopState.depth++; }
	~LoopFrame() { loopState.depth--; }
};

// how many curly brackets a string opens, minus the ones it closes, outside strings
static int curlyBracketBalance(const std::string& str)
{
	int depth = 0;
	bool inQuotes = false;
	int quoteDepth = 0;
	for (size_t i = 0; i < str.size(); i++) {
		char c = str[i];
		if (c == '"') inQuotes = stepQuotes(str, i, quoteDepth);
		else if (!inQuotes && c == '{') depth++;
		else if (!inQuotes && c == '}') depth--;
	}
	return depth;
}

/********************* parsing functions **********************/

//--------------------------------------------------------------
std::vector<std::pair<int, std::string>> Session::normalizeDefinitionLines(const std::vector<std::pair<int, std::string>>& lines)
{
	// a comment starts at a % that is not inside a string
	auto stripComment = [](const std::string& str) {
		bool inQuotes = false;
		int quoteDepth = 0;
		for (size_t i = 0; i < str.size(); i++) {
			if (str[i] == '"') inQuotes = stepQuotes(str, i, quoteDepth);
			else if (!inQuotes && str[i] == '%') return str.substr(0, i);
		}
		return str;
	};
	auto trim = [](const std::string& str) {
		size_t first = str.find_first_not_of(" \t");
		if (first == std::string::npos) return std::string();
		return str.substr(first, str.find_last_not_of(" \t") - first + 1);
	};
	// how many curly brackets a line opens (minus the ones it closes), outside strings
	auto bracketDepth = [](const std::string& str) {
		int depth = 0;
		bool inQuotes = false;
		int quoteDepth = 0;
		for (size_t i = 0; i < str.size(); i++) {
			char c = str[i];
			if (c == '"') inQuotes = stepQuotes(str, i, quoteDepth);
			else if (!inQuotes && c == '{') depth++;
			else if (!inQuotes && c == '}') depth--;
		}
		return depth;
	};
	auto firstWord = [](const std::string& str) { return str.substr(0, str.find_first_of(" \t{")); };
	std::string indent(std::max(1, frontend->tabSize(whichPane)), ' ');
	// the words that start a statement inside a bar: the names of instruments and of groups of instruments
	// (also with a method, e.g. \violin.transpose), and the commands of a bar
	auto startsStatement = [&](const std::string& word) {
		if (word == "\\time" || word == "\\tempo" || word == "\\beatat") return true;
		if (word.size() < 2 || word[0] != '\\') return false;
		std::string name = word.substr(1, word.find('.') == std::string::npos ? std::string::npos : word.find('.') - 1);
		return sharedData.instrumentIndexes.find("\\" + name) != sharedData.instrumentIndexes.end() || instGroups.find("\\" + name) != instGroups.end();
	};
	std::vector<std::pair<int, std::string>> out;
	// the first word of a line as it is written: from its first character that is not a white space, up to a white space, a curly
	// bracket, or a comment (as the first word of the line without its comment, trimmed, see firstWord())
	auto writtenFirstWord = [](const std::string& str) {
		size_t first = str.find_first_not_of(" \t");
		if (first == std::string::npos) return std::string_view();
		size_t last = str.find_first_of(" \t{%", first);
		return std::string_view(str).substr(first, (last == std::string::npos ? str.size() : last) - first);
	};
	out.reserve(lines.size());
	for (size_t i = 0; i < lines.size(); i++) {
		int lineNum = lines[i].first;
		// a line that doesn't start a definition stays as it is (most lines, so its comment isn't stripped first)
		std::string_view written = writtenFirstWord(lines[i].second);
		if (written != "\\loop" && written != "\\list" && written != "\\bar" && written != "\\bars" && written != "\\function") {
			out.push_back(lines[i]);
			continue;
		}
		std::string code = trim(stripComment(lines[i].second));
		std::string word = firstWord(code);
		// the opening curly bracket can be on the next line, e.g. \loop name and then { \1 \2 } (or { alone, with the body below it)
		size_t next = i + 1;
		if (code.find('{') == std::string::npos) {
			while (next < lines.size() && trim(stripComment(lines[next].second)).empty()) next++;
			if (next < lines.size() && startsWith(trim(stripComment(lines[next].second)), "{")) {
				std::string nextCode = trim(stripComment(lines[next].second));
				code += " {";
				std::string rest = trim(nextCode.substr(1));
				i = next;
				// whatever follows the bracket in that line is parsed as the next line
				if (!rest.empty()) {
					std::vector<std::pair<int, std::string>> remaining = {std::make_pair(lines[next].first, rest)};
					remaining.insert(remaining.end(), lines.begin() + next + 1, lines.end());
					std::vector<std::pair<int, std::string>> normalizedRest;
					// the definition and the rest are normalized together, as the rest might close it
					std::vector<std::pair<int, std::string>> withHeader = {std::make_pair(lineNum, code)};
					withHeader.insert(withHeader.end(), remaining.begin(), remaining.end());
					normalizedRest = normalizeDefinitionLines(withHeader);
					out.insert(out.end(), normalizedRest.begin(), normalizedRest.end());
					return out;
				}
			}
		}
		if (word == "\\loop" || word == "\\list") {
			// a loop or a list in more lines is joined into one line, which is how they are parsed
			int depth = bracketDepth(code);
			std::string joined = code;
			size_t j = i + 1;
			while (depth > 0 && j < lines.size()) {
				std::string lineCode = trim(stripComment(lines[j].second));
				if (!lineCode.empty()) {
					joined += " " + lineCode;
					depth += bracketDepth(lineCode);
				}
				j++;
			}
			out.push_back(std::make_pair(lineNum, joined));
			i = j - 1;
			continue;
		}
		if ((word == "\\bar" || word == "\\bars") && code.find('{') != std::string::npos) {
			// a bar (or bars) in one line is split into one line per statement, which is how bars in many lines are parsed
			// its body is in the last curly brackets outside others, as its name can be an expression with curly brackets of its own
			// (e.g. \bar \add {\n 1} {\inst1 c'4}, see CommandSpec::evaluatesName)
			size_t open = code.find('{');
			{
				int topDepth = 0;
				bool inStr = false;
				int quoteDepth = 0;
				for (size_t k = 0; k < code.size(); k++) {
					if (code[k] == '"') inStr = stepQuotes(code, k, quoteDepth);
					if (inStr) continue;
					if (code[k] == '{' && topDepth++ == 0) open = k;
					else if (code[k] == '}') topDepth--;
				}
			}
			size_t close = std::string::npos;
			int depth = 0;
			bool inQuotes = false;
			int quoteDepth = 0;
			for (size_t k = open; k < code.size(); k++) {
				if (code[k] == '"') inQuotes = stepQuotes(code, k, quoteDepth);
				if (inQuotes) continue;
				if (code[k] == '{') depth++;
				else if (code[k] == '}' && --depth == 0) {
					close = k;
					break;
				}
			}
			if (close != std::string::npos) {
				out.push_back(std::make_pair(lineNum, trim(code.substr(0, open)) + " {"));
				std::string body = code.substr(open + 1, close - open - 1);
				// a statement starts at a word that starts one (see startsStatement()), outside strings and curly brackets
				std::string statement;
				size_t k = 0;
				int bodyDepth = 0;
				inQuotes = false;
				quoteDepth = 0;
				while (k < body.size()) {
					bool wordStart = (k == 0 || body[k-1] == ' ' || body[k-1] == '\t') && body[k] != ' ' && body[k] != '\t';
					if (wordStart && !inQuotes && bodyDepth == 0) {
						size_t wordEnd = body.find_first_of(" \t", k);
						std::string w = body.substr(k, wordEnd == std::string::npos ? std::string::npos : wordEnd - k);
						if (startsStatement(w) && !trim(statement).empty()) {
							out.push_back(std::make_pair(lineNum, indent + trim(statement)));
							statement.clear();
						}
					}
					char c = body[k];
					if (c == '"') inQuotes = stepQuotes(body, k, quoteDepth);
					else if (!inQuotes && c == '{') bodyDepth++;
					else if (!inQuotes && c == '}') bodyDepth--;
					statement += c;
					k++;
				}
				if (!trim(statement).empty()) out.push_back(std::make_pair(lineNum, indent + trim(statement)));
				out.push_back(std::make_pair(lineNum, "}"));
				// anything after the bar, e.g. calling it right away
				std::string after = trim(code.substr(close + 1));
				if (!after.empty()) out.push_back(std::make_pair(lineNum, after));
				continue;
			}
		}
		out.push_back(std::make_pair(lineNum, code));
	}
	return out;
}

//--------------------------------------------------------------
std::pair<int, std::string> Session::parseLines(const std::vector<std::pair<int, std::string>>& inputLines, int numLines, bool stopOnError, bool nextBarsPass)
{
	// parses a chunk of lines, either from the editor (see parseStrings()) or from a function body (see isFunction())
	// and finishes any bar, set of bars, or loop they define
	// definitions with curly brackets are first brought to the form the parser expects (see normalizeDefinitionLines())
	std::vector<std::pair<int, std::string>> lines = normalizeDefinitionLines(inputLines);
	if (lines.empty()) return std::make_pair(0, "");
	int index = lines.front().first;
	// the variables of a bar (see openBarScope()) end when the bar does, with these lines (however they end), and the lines of \bars
	// are read again for every bar of it, so each bar starts with none (a global one keeps its value)
	if (nextBarsPass && barScopeOpen && !variableFrames.empty()) variableFrames.back() = VariableFrame();
	struct BarScopeGuard {
		Session& session;
		~BarScopeGuard() {
			if (session.barScopeOpen && !session.parsingBar && !session.parsingBars) {
				if (!variableFrames.empty()) variableFrames.pop_back();
				session.barScopeOpen = false;
			}
		}
	} barScopeGuard{*this};
	// if we are called while a bar, loop or list is being parsed (e.g. a function called inside a bar definition)
	// the lines are part of that, so we only parse them, and leave the rest to the call that started it
	// except when \bars parses its lines again for its next bar, which must be finished like the first one
	if (!nextBarsPass && (parsingBar || parsingBars || parsingLoop || storingList || traversingList)) {
		std::pair<int, std::string> p = std::make_pair(0, "");
		for (const std::pair<int, std::string>& line : lines) {
			p = parseString(line.second, line.first, numLines);
			if (p.first == 3 && stopOnError) break;
			// \break and \continue stop the lines of their loop (see cmdBreak())
			if (loopInterrupted()) break;
		}
		return p;
	}
	bool noErrors = true;
	barError = false;
	// a chain of \if, \elseif, and \else is in the lines that run together (see cmdIf())
	ifChainActive = false;
	ifAwaitingThen = false;
	// lines that run outside any loop have no \break or \continue left from lines before them
	if (loopState.depth == 0) loopState = LoopState();
	// the first error, or the result of the last line if there is no error
	std::pair<int, std::string> result = std::make_pair(0, "");
	std::vector<std::pair<int, std::string>> errors;
	if (parseDepth == 0) {
		lineErrorHints.clear();
		// a run of lines starts with the methods of \editor acting on its own pane (see editorPaneTarget)
		editorPaneTarget = -1;
	}
	for (const std::pair<int, std::string>& line : lines) {
		// parseString() returns a pair of int and string, where the int determines the error type
		// 0 for nothing, 1 for note, 2 for warning, and 3 for error
		errors.push_back(parseString(line.second, line.first, numLines));
		if (errors.back().first == 3 && lineErrorHints.find(line.first) == lineErrorHints.end()) lineErrorHints[line.first] = errorHintForEditor(line.second);
		if (errors.back().first == 3 && stopOnError) break;
		if (loopInterrupted()) break;
	}
	// an \if or \elseif in the last line, whose \then is not in its line, has no \then (see cmdIf())
	if (ifAwaitingThen) {
		ifAwaitingThen = false;
		for (size_t i = 0; i < errors.size(); i++) {
			if (lines[i].first == ifConditionLine && errors[i].first < 3) {
				errors[i] = std::make_pair(3, "\\then must come after the condition, in its line or in the next");
				break;
			}
		}
	}
	// a definition in one line (e.g. \bar 1 { \inst c'1 }) is parsed as more lines with the same line number (see normalizeDefinitionLines())
	// so the first error is shown again, in case a line after it, which had no error, released the traceback of that line number
	for (size_t i = 0; i < errors.size(); i++) {
		if (errors[i].first == 3) {
			setEditorTraceback(errors[i].first, errors[i].second, lines[i].first);
			break;
		}
	}
	// the text of a bar that is defined again with an error, which is defined from it as it was (see below)
	std::string restoreText;
	for (auto error : errors) {
		if (error.first == 3) {
			if (parsingBar) {
				// must clear bars from all passed instruments
				// and entries in barsIndexes and loopsIndexes std::maps
				if (parsingBars && redefiningBarsCount > 0) {
					// a \bars that is defined again isn't deleted, but defined as it was, from its text (see below)
					if (!restoringBar) restoreText = redefiningBarsOldText;
					barsIterCounter = 0;
					numBarsToParse = 0;
					numBarsToParseSet = false;
					barsCmdNumBars = 0;
					parsingBars = false;
					firstInstForBarsSet = false;
				}
				else if (parsingBars) {
					for (int i = 0; i < barsIterCounter; i++) {
						// when an error occurs not in the first bar of all the bars in the \bars command
						// only in the first iteration of deleting the last bar we must leave the passed
						// booleans of the instruments intact
						// for all the other iterations, we must set them to true, as they have all passed
						// all the previous bars, up until the error occured
						if (i > 0) {
							for (auto it = sharedData.instruments.begin(); it != sharedData.instruments.end(); ++it) {
								it->second.setPassed(true);
							}
						}
						deleteLastBar();
					}
					barsIterCounter = 0;
					numBarsToParse = 0;
					numBarsToParseSet = false;
					barsCmdNumBars = 0;
					parsingBars = false;
					firstInstForBarsSet = false;
				}
				else if (redefiningIndex >= 0) {
					// a bar that is defined again isn't deleted, but defined as it was, from its text (see below)
					// (once: its old text is not restored again, if it has an error too)
					if (!restoringBar) restoreText = redefiningOldText;
				}
				else {
					deleteLastBar();
				}
				parsingBar = false;
				checkIfAllPartsReceivedBarData = false;
			}
			if (parsingLoop) {
				parsingLoop = false;
			}
			if (parsingBars) {
				// an error before the bar of this pass is made (e.g. a bar more than a \bars defined again has, see cmdBars())
				if (redefiningBarsCount > 0 && !restoringBar && restoreText.empty()) restoreText = redefiningBarsOldText;
				barsIterCounter = 0;
				numBarsToParse = 0;
				numBarsToParseSet = false;
				barsCmdNumBars = 0;
				parsingBars = false;
				firstInstForBarsSet = false;
			}
			redefiningBarsCount = 0;
			if (storingList) storingList = false;
			collectingIf = false;
			ifLines.clear();
			collectingRepeat = false;
			repeatLines.clear();
			repeatAfterMs = -1;
			redefiningIndex = -1;
			noErrors = false;
			result = error;
		}
		if (!noErrors) break;
	}
	// a bar (or \bars) defined again with an error is defined from its text as it was, at its index, so it stays as it was
	// without messages at the lines of the editor (which it doesn't come from) and without connecting them to it (see restoringBar)
	if (!restoreText.empty()) {
		std::vector<std::pair<int, std::string>> oldLines;
		// the lines of the text of a bar are indented with tabs (see parseMelodicLine()), and the editor indents them with spaces
		for (std::string line : tokenizeString(restoreText, "\n")) {
			std::replace(line.begin(), line.end(), '\t', ' ');
			oldLines.push_back(std::make_pair((int)oldLines.size(), line));
		}
		restoringBar = true;
		parseLines(oldLines, (int)oldLines.size(), false);
		restoringBar = false;
	}
	if (noErrors && !errors.empty()) result = errors.back();
	// the next version of a bar that plays, with an error, is as it was: a swap it had is ready again, and one it hadn't is not made
	// (the hidden bar that was defined is deleted with the error, see above), and the loop that plays next is as it was
	if (!noErrors && deferredTarget >= 0) {
		std::lock_guard<std::mutex> lock(sharedData.barSwapsMutex);
		for (SharedData::BarSwap& swap : sharedData.barSwaps) if (swap.to == deferredTarget) swap.ready = true;
		sharedData.tempLoopIndex = deferredSavedTempLoop;
		deferredTarget = -1;
	}
	// if we have parsed at least one melodic line
	if (noErrors && (parsingBar || parsingLoop)) {
		// the bar index has already been stored with the \bar command
		int barIndex = getLastLoopIndex();
		// first send the parsed lines to any connected instruments (the next version of a bar that plays is sent when it is copied
		// to the bar, see finishBarSwaps())
		if (parsingBar && !parsingBars && deferredTarget < 0) {
			sendBarToParts(barIndex);
		}
		if (!parsingLoop) {
			// store the closing curly bracket in the bar lines std::map
			// sharedData.barLines is a map<string, string> so we get the key with
			// sharedData.barsOrdered[barIndex]
			sharedData.barLines[sharedData.barsOrdered[barIndex]] += "}";
			// then add a rest for any instrument that is not included in the bar
			fillInMissingInsts(barIndex);
			// if we create a bar, create a loop with this bar only
			sharedData.loopData[barIndex] = {barIndex};
			// check if no time has been specified and set the default 4/4
			if (sharedData.numerator.find(barIndex) == sharedData.numerator.end()) {
				sharedData.numerator[barIndex] = 4;
				sharedData.denominator[barIndex] = 4;
			}
			frontend->setScoreNotes(barIndex);
			if (!parsingBars) {
				// then set the note positions and calculate the staff positions
				frontend->setNotePositions(barIndex);
				frontend->calculateStaffPositions(barIndex, false);
			}
			barError = false;
			for (auto it = sharedData.instruments.begin(); it != sharedData.instruments.end(); ++it) {
				it->second.setPassed(false);
			}
		}
		// the next version of a bar that plays is ready to be copied to it (see SharedData::BarSwap), and it doesn't change the loop
		// that plays next, as a bar that is defined does
		if (deferredTarget >= 0 && parsingBar && !parsingLoop) {
			std::lock_guard<std::mutex> lock(sharedData.barSwapsMutex);
			auto swap = std::find_if(sharedData.barSwaps.begin(), sharedData.barSwaps.end(),
					[this](const SharedData::BarSwap& s) { return s.to == deferredTarget; });
			if (swap == sharedData.barSwaps.end()) {
				SharedData::BarSwap newSwap;
				newSwap.from = barIndex;
				newSwap.to = deferredTarget;
				// the bar as it is, which the bars of the performance that play it before the swap play (see \score.export)
				newSwap.copyIndex = sharedData.nextCopyIndex++;
				sharedData.copyBar(deferredTarget, newSwap.copyIndex);
				sharedData.barSwaps.push_back(newSwap);
				swap = sharedData.barSwaps.end() - 1;
			}
			swap->from = barIndex;
			swap->ready = true;
			sharedData.tempLoopIndex = deferredSavedTempLoop;
			deferredTarget = -1;
		}
		if (!sequencer.isThreadRunning()) {
			sharedData.loopIndex = sharedData.tempLoopIndex;
			//sendLoopIndexToParts();
		}
		parsingBar = false;
		parsingLoop = false;
		// a bar or loop defined again is done, and the next one that is defined gets a new index
		if (!parsingBars) redefiningIndex = -1;
	}
	if (storingFunction) {
		storingFunction = false;
	}
	if (storingList) storingList = false;
	if (traversingList) traversingList = false;
	// an \if or \repeat left open at the end of the lines (or after an error) doesn't collect the lines that come after them
	if (collectingIf) {
		collectingIf = false;
		ifLines.clear();
	}
	if (collectingRepeat) {
		collectingRepeat = false;
		repeatLines.clear();
		repeatAfterMs = -1;
	}
	if (noErrors && parsingBars) {
		// check if all instruments are done parsing all their bars
		bool parsingBarsDone = true;
		for (auto it = sharedData.instruments.begin(); it != sharedData.instruments.end(); ++it) {
			if (!it->second.getMultiBarsDone()) {
				parsingBarsDone = false;
				break;
			}
		}
		// call this function recursively, until all instruments are done parsing their bars
		if (!parsingBarsDone) {
			return parseLines(lines, numLines, stopOnError, true);
		}
		else if (redefiningBarsCount > 0 && barsIterCounter != redefiningBarsCount) {
			// a \bars defined again with fewer bars than it has, which is defined as it was (see cmdBars())
			std::string error = "\\bars " + multiBarsName + " has " + std::to_string(redefiningBarsCount) + " bars, and can be defined again only with " +
				std::to_string(redefiningBarsCount);
			setEditorTraceback(3, error, index);
			barsIterCounter = 0;
			parsingBars = false;
			firstInstForBarsSet = false;
			redefiningIndex = -1;
			redefiningBarsCount = 0;
			if (!restoringBar) {
				std::vector<std::pair<int, std::string>> oldLines;
				for (std::string line : tokenizeString(redefiningBarsOldText, "\n")) oldLines.push_back(std::make_pair((int)oldLines.size(), line));
				restoringBar = true;
				parseLines(oldLines, (int)oldLines.size(), false);
				restoringBar = false;
			}
			return std::make_pair(3, error);
		}
		else {
			int barIndex = sharedData.barsIndexes["\\"+multiBarsName+"-1"];
			frontend->setNotePositions(barIndex, barsIterCounter);
			for (int i = 0; i < barsIterCounter; i++) {
				barIndex = sharedData.barsIndexes["\\"+multiBarsName+"-"+std::to_string(i+1)];
				sendBarToParts(barIndex);
				frontend->calculateStaffPositions(barIndex, false);
			}
			parsingBars = false;
			firstInstForBarsSet = false;
			// once done, create a string to create a loop with all the separate bars
			std::string multiBarsLoop = "\\loop " + multiBarsName + " {";
			for (int i = 0; i < barsIterCounter-1; i++) {
				multiBarsLoop += ("\\" + multiBarsName + "-" + std::to_string(i+1) + " ");
			}
			// last iteration outside of the loop so that we don't add the extra white space
			// and we close the curly brackets
			multiBarsLoop += ("\\" + multiBarsName + "-" + std::to_string(barsIterCounter) + "}");
			// the loop is sent to the parts as it is parsed (see parseBarLoop()), so it isn't sent again here
			// (where the parts would get it twice, and say that it already exists)
			// a \bars defined again defines its loop again too, which keeps its index (see cmdLoop())
			parseCommand(genCmdInput(multiBarsLoop), index, 1);
			redefiningIndex = -1;
			redefiningBarsCount = 0;
			// the text it is defined with, to define it as it was if it is defined again with an error, without a call after its closing
			// curly bracket (see below)
			std::string text;
			for (const std::pair<int, std::string>& line : lines) {
				std::string str = line.second;
				if (&line == &lines.back() && startsWith(str, "}")) str = "}";
				text += (text.empty() ? "" : "\n") + str;
			}
			barsTexts[multiBarsName] = text;
			barsIterCounter = 0;
			// lastly, check if we're calling the loop to be played, in case the sequencer is already running
			int lineNdx = lines.back().first;
			std::string lastLine = lines.back().second;
			if (startsWith(lastLine, "}") && lastLine.size() > 1) {
				lastLine = lastLine.substr(1);
				parseCommand(genCmdInput(lastLine), lineNdx, 1);
			}
		}
	}
	// if we're creating a pattern out of patterns
	// the posCalculator.calculateAllStaffPositions() function
	// is called from parseString() below, after the block that checks if
	// a line starts with a quotation mark
	return result;
}

//--------------------------------------------------------------
void Session::callBoundFunction(const std::string& funcName, const std::string& args)
{
	// any traceback set while this function runs (including by functions it calls)
	// is queued with this name, so it can go to the line where this function is defined
	// args are the arguments to the function, e.g. the values of an OSC message mapped to it, separated by spaces
	// the line number of a traceback is counted from that line, so the call itself gets 0, and the lines of the body
	// get their distance from it (see isFunction()), and the editor puts each traceback on its line (see Workspace::applyPendingTracebacks())
	currentBoundFunction = funcName;
	parseString(args.empty() ? funcName : funcName + " " + args, 0, 1); // dummy 3rd argument
	currentBoundFunction.clear();
}

//--------------------------------------------------------------
void Session::setEditorTraceback(int errorCode, std::string errorStr, int lineNum)
{
	// a bar that is restored after an error in its new definition doesn't come from the lines of the editor (see parseLines())
	if (restoringBar) return;
	setTracebackAt((int)bodyFrames.size() - 1, errorCode, errorStr, lineNum);
}

//--------------------------------------------------------------
// the function whose line numbers a traceback is in: that of a running body (see bodyFrames), or with no body (level -1)
// the bound function called (whose line numbers are counted from its \function line too, see callBoundFunction()), or none, for the editor
static const std::string& tracebackFunction(int level)
{
	return level < 0 ? currentBoundFunction : bodyFrames[level].funcName;
}

// the notes of a run are kept by the function whose line numbers they are in, and the line (see lineNotes), which is a line of the editor
// so that the call of a bound function (which is its \function line) keeps the notes its body sets at that line (e.g. \function f { \print 1 })
static std::string lineNoteKey(int level, int lineNum)
{
	return tracebackFunction(level) + " " + std::to_string(lineNum);
}

//--------------------------------------------------------------
void Session::setTracebackAt(int level, int errorCode, const std::string& message, int lineNum)
{
	// the lines of an imported file are not lines of the editor, so their first error (or warning) is kept, for the line of \import
	// (see importFile()), and their notes are dropped
	if (!importStates.empty() && level < (int)importStates.back().bodyLevel) {
		ImportState& state = importStates.back();
		if (errorCode > state.firstError.first && errorCode >= 2) {
			state.firstError = std::make_pair(errorCode, message);
			state.errorLine = lineNum;
		}
		if (errorCode == 1 && state.keepNotes) state.notes += (state.notes.empty() ? "" : "\n") + message;
		return;
	}
	// a note of a line that has printed before in this run of a line goes below the notes it has printed (e.g. two \print in a function)
	// and any other message replaces them
	std::string errorStr = message;
	std::string key = lineNoteKey(level, lineNum);
	if (errorCode == 1) {
		auto noted = lineNotes.find(key);
		if (noted != lineNotes.end()) errorStr = noted->second + "\n" + errorStr;
		lineNotes[key] = errorStr;
	}
	else lineNotes.erase(key);
	// an error, with the hint of its cause, which the editor highlights
	if (errorCode == 3) {
		auto kept = (level < 0 ? lineErrorHints.find(lineNum) : lineErrorHints.end());
		frontend->setLineError(whichPane, lineNum, errorStr, (kept != lineErrorHints.end() ? kept->second : errorHintForEditor(currentLine)), tracebackFunction(level));
	}
	else frontend->setLineMessage(whichPane, lineNum, errorCode, errorStr, tracebackFunction(level));
	// a note of a body shows at the line of the call too, and so on up to the editor, except at the \function line of a bound function
	// (an error is given at the call by the function that returns it, see isFunction())
	if (errorCode == 1 && level >= 0 && (level > 0 || currentBoundFunction.empty())) {
		setTracebackAt(level - 1, errorCode, message, bodyFrames[level].callLine);
	}
}

//--------------------------------------------------------------
void Session::releaseEditorTraceback(int lineNum)
{
	if (restoringBar) return;
	int level = (int)bodyFrames.size() - 1;
	if (!importStates.empty() && level < (int)importStates.back().bodyLevel) return;
	// the notes printed in this run of a line stay (see setEditorTraceback())
	if (lineNotes.find(lineNoteKey(level, lineNum)) != lineNotes.end()) return;
	frontend->clearLineMessage(whichPane, lineNum, tracebackFunction(level));
}

//--------------------------------------------------------------
int Session::editorLine(int lineNum)
{
	// the line of the editor that runs a line, which for the lines of a function body is the line that calls the function
	// and none for a bound function, which is called by the sequencer or a message, not by a line
	if (!currentBoundFunction.empty()) return -1;
	// nor for code that is not in the pane, of \eval and of an imported file
	if (codeOutsideEditor > 0) return -1;
	return bodyFrames.empty() ? lineNum : bodyFrames.front().callLine;
}

//--------------------------------------------------------------
std::pair<int, std::string> Session::storeFunctionLine(const std::string& str, int lineNum, int numLines)
{
	// stores a line of the body of the function being defined
	// the curly brackets are tracked, so that definitions inside the function (e.g. a bar) are stored with their brackets
	// and only the bracket that closes the function ends its definition
	// brackets inside strings are ignored (comments have already been stripped by parseString())
	std::string lineToStore;
	bool inString = false;
	int quoteDepth = 0;
	bool functionClosed = false;
	size_t i;
	for (i = 0; i < str.size(); i++) {
		char c = str[i];
		if (c == '"') {
			inString = stepQuotes(str, i, quoteDepth);
		}
		else if (!inString && c == '{') {
			functionBodyDepth++;
			// the opening bracket of the function is not part of its body
			if (functionBodyDepth == 1) continue;
		}
		else if (!inString && c == '}') {
			// a closing bracket before the function is opened is ignored
			if (functionBodyDepth == 0) continue;
			functionBodyDepth--;
			// the closing bracket of the function is not part of its body
			if (functionBodyDepth == 0) {
				functionClosed = true;
				break;
			}
		}
		if (functionBodyDepth > 0) lineToStore += c;
	}
	// strip white space at the edges
	size_t first = lineToStore.find_first_not_of(" \t");
	if (first != std::string::npos) {
		size_t last = lineToStore.find_last_not_of(" \t");
		std::lock_guard<std::mutex> lock(sharedData.functionsMutex);
		sharedData.functions[storingFunctionIndex].appendLine(lineToStore.substr(first, last - first + 1), lineNum - storingFunctionLine);
	}
	// the line is now part of the function, so an error it had from an earlier attempt is cleared
	// (e.g. an unmatched curly bracket that has since been closed), as with any other line that is parsed without errors
	releaseEditorTraceback(lineNum);
	if (functionClosed) {
		storingFunction = false;
		// parse anything after the closing bracket of the function as usual
		std::string rest = str.substr(i+1);
		if (rest.find_first_not_of(" \t") != std::string::npos) {
			return parseString(rest, lineNum, numLines);
		}
	}
	return std::make_pair(0, "");
}

//--------------------------------------------------------------
std::pair<int, std::string> Session::parseString(std::string str, int lineNum, int numLines)
{
	// a line run from the top starts with no notes of this run (see lineNotes), and the lines it runs (e.g. of a function) add to them
	// and with no hint of the cause of an error (see errorHint)
	if (parseDepth == 0) {
		lineNotes.clear();
		errorHint.clear();
		errorCause.clear();
		errorTarget.clear();
		errorTargetIndex = -1;
		errorTargetLine.clear();
	}
	// the line, and whether \note is evaluated in it, for the attributes that follow the tempo (see trackNoteFollower()), restored
	// after it, for the line that runs it (e.g. a function in a line), which has used \note if this line has
	struct LineGuard {
		Session& session;
		std::string line;
		bool note;
		LineGuard(Session& s, const std::string& str) : session(s), line(s.currentLine), note(s.noteInLine) { s.currentLine = str; s.noteInLine = false; }
		~LineGuard() { session.currentLine = line; session.noteInLine = note || session.noteInLine; }
	} lineGuard(*this, str);
	struct DepthGuard {
		int& depth;
		DepthGuard(int& d) : depth(d) { depth++; }
		~DepthGuard() { depth--; }
	} depthGuard(parseDepth);
	if (str.length() == 0) return std::make_pair(0, "");
	if (startsWith(str, "%")) return std::make_pair(0, "");
	// strip white spaces
	while (startsWith(str, " ")) {
		str = str.substr(1);
	}
	// then check again if the std::string is empty
	if (str.length() == 0) return std::make_pair(0, "");
	size_t commentIndex = str.find("%");
	if (commentIndex != std::string::npos) {
		str = str.substr(0, commentIndex);
	}
	// check if there's a trailing white space
	if (endsWith(str, " ")) {
		str = str.substr(0, str.size()-1);
	}
	// lines of a function body are stored before any curly brackets are stripped below
	// as a function can include definitions (e.g. a bar) whose brackets must be stored too
	if (storingFunction) {
		return storeFunctionLine(str, lineNum, numLines);
	}
	// the lines of \list.traverse in many lines are collected until its closing curly bracket, and then executed for every item
	if (traversingList) {
		traverseDepth += curlyBracketBalance(str);
		if (traverseDepth > 0) {
			traverseLines.push_back(std::make_pair(lineNum, str));
			return std::make_pair(0, "");
		}
		// the line that closes \list.traverse, which might have code before its closing bracket
		size_t closing = str.rfind('}');
		std::string beforeClosing = (closing == std::string::npos ? str : str.substr(0, closing));
		while (!beforeClosing.empty() && isspace(beforeClosing.back())) beforeClosing.pop_back();
		if (!beforeClosing.empty()) traverseLines.push_back(std::make_pair(lineNum, beforeClosing));
		traversingList = false;
		CmdOutput cmdOutput = traverseList(numLines);
		return std::make_pair(cmdOutput.errorCode, cmdOutput.errorStr);
	}
	// the lines of \repeat in many lines are collected until its closing curly bracket, and then run (see cmdRepeat())
	if (collectingRepeat) {
		int depth = repeatDepth;
		size_t closing = std::string::npos;
		bool inString = false;
		int quoteDepth = 0;
		for (size_t i = 0; i < str.size(); i++) {
			if (str[i] == '"') inString = stepQuotes(str, i, quoteDepth);
			if (inString) continue;
			if (str[i] == '{') depth++;
			else if (str[i] == '}' && --depth == 0) {
				closing = i;
				break;
			}
		}
		if (closing == std::string::npos) {
			repeatDepth = depth;
			repeatLines.push_back(std::make_pair(lineNum, str));
			return std::make_pair(0, "");
		}
		std::string beforeClosing = str.substr(0, closing);
		while (!beforeClosing.empty() && isspace(beforeClosing.back())) beforeClosing.pop_back();
		if (!beforeClosing.empty()) repeatLines.push_back(std::make_pair(lineNum, beforeClosing));
		collectingRepeat = false;
		if (str.find_first_not_of(" \t", closing + 1) != std::string::npos) return std::make_pair(3, "nothing can come after the lines of \\repeat");
		CmdOutput cmdOutput = runRepeat(numLines);
		return std::make_pair(cmdOutput.errorCode, cmdOutput.errorStr);
	}
	// the lines of \if in many lines are collected until its closing curly bracket, and then run if its condition holds (see cmdIf())
	if (collectingIf) {
		// the curly bracket that closes the lines, if it is in this line (not in a string)
		int depth = ifDepth;
		size_t closing = std::string::npos;
		bool inString = false;
		int quoteDepth = 0;
		for (size_t i = 0; i < str.size(); i++) {
			if (str[i] == '"') inString = stepQuotes(str, i, quoteDepth);
			if (inString) continue;
			if (str[i] == '{') depth++;
			else if (str[i] == '}' && --depth == 0) {
				closing = i;
				break;
			}
		}
		if (closing == std::string::npos) {
			ifDepth = depth;
			ifLines.push_back(std::make_pair(lineNum, str));
			return std::make_pair(0, "");
		}
		// the line that closes them, which might have code before its closing bracket, and the next branch after it
		// (e.g. } \else {)
		std::string beforeClosing = str.substr(0, closing);
		while (!beforeClosing.empty() && isspace(beforeClosing.back())) beforeClosing.pop_back();
		if (!beforeClosing.empty()) ifLines.push_back(std::make_pair(lineNum, beforeClosing));
		std::string afterClosing = str.substr(closing + 1);
		afterClosing.erase(0, std::min(afterClosing.size(), afterClosing.find_first_not_of(" \t")));
		collectingIf = false;
		CmdOutput cmdOutput = finishIfBranch(numLines);
		if (cmdOutput.errorCode == 3 || afterClosing.empty()) return std::make_pair(cmdOutput.errorCode, cmdOutput.errorStr);
		return parseString(afterClosing, lineNum, numLines);
	}
	// if we're left with a closing bracket only, which closes a definition without an error, so an error it had from an earlier
	// attempt is cleared (e.g. an unmatched closing curly bracket, after the line that opens its definition has been corrected)
	if (str.compare("}") == 0) {
		releaseEditorTraceback(lineNum);
		return std::make_pair(0, "");
	}
	if (startsWith(str, "{")) {
		str = str.substr(1);
		// again strip white spaces
		while (startsWith(str, " ")) {
			str = str.substr(1);
		}
	}
	// check if the std::string starts with a closing bracket but has more stuff after it
	if (startsWith(str, "}")) {
		str = str.substr(1);
		// and check for a trailing white space
		if (startsWith(str, " ")) {
			str = str.substr(1);
		}
	}
	// last check if std::string is empty (a line of a curly bracket only), whose error from an earlier attempt is cleared too
	if (str.length() == 0) {
		releaseEditorTraceback(lineNum);
		return std::make_pair(0, "");
	}
	// ignore comments
	if (startsWith(str, "%")) {
		releaseEditorTraceback(lineNum);
		return std::make_pair(0, "");
	}
	else {
		if (parsingLoop) {
			std::pair<int, std::string> error = parseBarLoop(str, lineNum, numLines);
			if (error.first > 0) {
				setEditorTraceback(error.first, error.second, lineNum);
				// a loop that is defined again keeps its bars, as they are replaced only once it is parsed (see parseBarLoop())
				if (redefiningIndex >= 0) redefiningIndex = -1;
				else deleteLastLoop();
			}
			else {
				releaseEditorTraceback(lineNum);
				if (!sequencer.isThreadRunning()) {
					sharedData.loopIndex = sharedData.tempLoopIndex;
					sendLoopIndexToParts();
				}
			}
			return error;
		}
		else if (storingList) {
			std::string error = storeList(str, lineNum, numLines);
			if (!error.empty()) return std::make_pair(3, error);
			return std::make_pair(0, "");
		}
		else {
			// the command at the start of the line gets the whole line as it is written
			// and evaluates its arguments when it runs (see CommandSpec and parseCommand()), $[x] among them (see argIndexValue())
			std::vector<TokenPos> positions;
			std::vector<std::string> tokens = tokenizeLine(str, &positions);
			// the places of the tokens in the line as it came (see TokenPos), whose white spaces and comment have been stripped above
			{
				size_t offset = currentLine.find(str);
				if (offset == std::string::npos) positions.clear();
				else if (offset > 0) for (TokenPos& p : positions) p.col += (int)offset;
			}
			if (tokens.empty()) {
				releaseEditorTraceback(lineNum);
				return std::make_pair(0, "");
			}
			// a line other than \elseif and \else ends the chain of \if (see cmdIf())
			if (tokens[0] != "\\elseif" && tokens[0] != "\\else") ifChainActive = false;
			// and an \if or \elseif whose \then is not in its line must have it in the next
			if (ifAwaitingThen && tokens[0] != "\\then") {
				ifAwaitingThen = false;
				setEditorTraceback(3, "\\then must come after the condition, in its line or in the next", ifConditionLine);
			}
			CmdInput cmdInput = {tokens, std::vector<std::string>(), false, true};
			cmdInput.positions = std::move(positions);
			// a line without curly brackets, as it is written, gives all its values to its command (see takeLineArgs())
			cmdInput.writtenWithoutBrackets = writtenWithoutBrackets(str);
			// $.traverse goes through the arguments of the function the line is in, as \list.traverse through a list
			CmdOutput cmdOutput = (tokens[0] == "$.traverse" ? traverseArgs(tokens, lineNum, numLines) : parseCommand(cmdInput, lineNum, numLines));
			if (cmdOutput.errorCode > 0) {
				setEditorTraceback(cmdOutput.errorCode, cmdOutput.errorStr, lineNum);
			}
			else {
				releaseEditorTraceback(lineNum);
			}
			return std::make_pair(cmdOutput.errorCode, cmdOutput.errorStr);
		}
	}
	return std::make_pair(0, "");
}

//--------------------------------------------------------------
std::vector<std::string> Session::tokenizeLine(const std::string& input, std::vector<TokenPos>* positions)
{
	bool isString = false;
	bool isChord = false;
	// a string ends at its closing quote, and a pair of quotes after ^ or _ inside it is part of it (see stepQuotes())
	int quoteDepth = 0;
	std::vector<std::string> tokens;
	tokens.reserve(input.size() / 4 + 2);
	std::string token;
	// the column where the token being read starts, and the place of every token pushed (see TokenPos), if they are asked for
	size_t tokenStart = 0;
	auto pushToken = [&](size_t end) {
		if (positions != nullptr) positions->push_back(TokenPos{(int)tokenStart, (int)(end - tokenStart)});
		tokens.push_back(std::move(token));
		token.clear();
	};
	if (positions != nullptr) positions->reserve(input.size() / 4 + 2);
	for (size_t i = 0; i < input.size(); i++) {
		if (token.empty()) tokenStart = i;
		// $[x], the argument at the index x (see argIndexValue()), is one token, with what is in its square brackets
		if (!isString && input[i] == '$' && i + 1 < input.size() && input[i+1] == '[') {
			int depth = 0;
			size_t j = i + 1;
			for (; j < input.size(); j++) {
				if (input[j] == '[') depth++;
				else if (input[j] == ']' && --depth == 0) break;
			}
			if (j < input.size()) {
				token += input.substr(i, j - i + 1);
				i = j;
				continue;
			}
		}
		if (isspace((unsigned char)input[i])) {
			if (input[i] == '\t' || input[i] == '\n') {
				token += input[i];
			}
			else {
				if (!token.empty()) {
					if (!isString && !isChord) {
						pushToken(i);
					}
					else {
						token += input[i];
					}
				}
			}
		}
		// a curly bracket is a token of its own, unless it is in a string, where it is part of the string (e.g. \print "a { b }")
		else if ((input[i] == '{' || input[i] == '}') && !isString) {
			if (!token.empty()) pushToken(i);
			if (positions != nullptr) positions->push_back(TokenPos{(int)i, 1});
			tokens.emplace_back(1, input[i]);
		}
		else {
			token += input[i];
			if (input[i] == '"') {
				isString = stepQuotes(input, i, quoteDepth);
			}
			// a '<' after a backslash is a crescendo (\<), not a chord opening, even if a dynamic follows it (e.g. \<\mp)
			else if (input[i] == '<' && (i < input.size()-1 && !isspace((unsigned char)input[i+1])) && (i == 0 || input[i-1] != '\\')) {
				isChord = true;
			}
			// a '>' after a backslash or a hyphen is a diminuendo (\>) or an accent (->), not a chord closing, but in a chord a hyphen after
			// a digit lowers a tone of a chord by its name (e.g. <c'm.5->)
			else if (input[i] == '>' && chordClosesAt(input, i, isChord)) {
				isChord = false;
			}
		}
	}
	if (!token.empty()) pushToken(input.size());
	return tokens;
}

//--------------------------------------------------------------
// true and false, as values, are 1 and 0 (e.g. \var x true, or \if {\x} ...), and a string in double quotes stays as it is ("true")
static void truthValue(std::string& token)
{
	if (token == "true") token = "1";
	else if (token == "false") token = "0";
}

//--------------------------------------------------------------
// whether a token is a curly bracket (compared as a character, as evaluateTokens() checks many tokens)
static inline bool isBracket(const std::string& token, char bracket)
{
	return token.size() == 1 && token[0] == bracket;
}

//--------------------------------------------------------------
// the tokens of a line that evaluateTokens() has gone through, right to left, whose front is the token after the command it
// evaluates: a vector in reverse, so that taking from and putting at the front, which it does for every command, is at its end
class FrontQueue
{
	public:
		// with tracking, every item has its place in the line (see TokenPos), which follows it
		explicit FrontQueue(bool track) : tracking(track) {}
		size_t size() const { return items.size(); }
		void reserve(size_t n)
		{
			items.reserve(n);
			if (tracking) places.reserve(n);
		}
		// the item at i from the front, and its place
		std::string& operator[](size_t i) { return items[items.size() - 1 - i]; }
		TokenPos place(size_t i) const { return (tracking ? places[places.size() - 1 - i] : TokenPos()); }
		void push_front(std::string item, TokenPos p)
		{
			items.push_back(std::move(item));
			if (tracking) places.push_back(p);
		}
		void pop_front()
		{
			items.pop_back();
			if (tracking) places.pop_back();
		}
		void eraseFront(size_t n)
		{
			size_t k = std::min(n, items.size());
			items.resize(items.size() - k);
			if (tracking) places.resize(places.size() - k);
		}
		// puts values at the front, in their order, moving them, with their places, or all at one place (e.g. the values a command gives
		// are at the place of the command)
		void insertFront(std::vector<std::string>& values, const std::vector<TokenPos>& valuePlaces)
		{
			items.insert(items.end(), std::make_move_iterator(values.rbegin()), std::make_move_iterator(values.rend()));
			if (!tracking) return;
			if (valuePlaces.size() == values.size()) places.insert(places.end(), valuePlaces.rbegin(), valuePlaces.rend());
			else places.insert(places.end(), values.size(), TokenPos());
		}
		void insertFront(std::vector<std::string>& values, TokenPos p)
		{
			items.insert(items.end(), std::make_move_iterator(values.rbegin()), std::make_move_iterator(values.rend()));
			if (tracking) places.insert(places.end(), values.size(), p);
		}
		// a copy of the first n items, in their order, and of their places
		std::vector<std::string> front(size_t n) const
		{
			std::vector<std::string> out;
			out.reserve(std::min(n, items.size()));
			for (size_t i = 0; i < n && i < items.size(); i++) out.push_back(items[items.size() - 1 - i]);
			return out;
		}
		std::vector<TokenPos> frontPlaces(size_t n) const
		{
			std::vector<TokenPos> out;
			if (!tracking) return out;
			out.reserve(std::min(n, places.size()));
			for (size_t i = 0; i < n && i < places.size(); i++) out.push_back(places[places.size() - 1 - i]);
			return out;
		}
		// all the items, in their order, moved to the end of out, and their places to the end of outPlaces
		void moveTo(std::vector<std::string>& out, std::vector<TokenPos>& outPlaces)
		{
			out.insert(out.end(), std::make_move_iterator(items.rbegin()), std::make_move_iterator(items.rend()));
			items.clear();
			if (tracking) outPlaces.insert(outPlaces.end(), places.rbegin(), places.rend());
			places.clear();
		}
	private:
		bool tracking;
		std::vector<std::string> items;
		std::vector<TokenPos> places;
};

//--------------------------------------------------------------
CmdOutput Session::evaluateTokens(std::vector<std::string> tokens, int lineNum, int numLines, std::vector<TokenPos> positions)
{
	// the places of the tokens in the line, which follow them, and the values of the commands, at the places of the commands, when
	// they are given (see TokenPos), so that the cause of an error is found where it is (see setErrorTarget())
	const bool tracking = (!positions.empty() && positions.size() == tokens.size());
	auto posAt = [&](size_t i) { return (tracking ? positions[i] : TokenPos()); };
	// the values true and false are 1 and 0 (see truthValue()), the first token being the command
	for (size_t i = 1; i < tokens.size(); i++) truthValue(tokens[i]);
	size_t index = tokens.size() - 1;
	size_t firstCmdNdx = 0;
	bool hasBrackets = false;
	// initialize a CmdOutput structure with the first command of the string
	// (all executable lines in LiveLily start with a command)
	CmdOutput cmdOutput = CmdOutput();
	if (tokens.empty()) return cmdOutput;
	// check if there are white spaces (probably a horizontal tab) at the beginning of the input vector
	for (const std::string& s : tokens) {
		if (s.empty() || s == " ") firstCmdNdx++;
		else break;
	}
	cmdOutput.outputVec = {tokens[firstCmdNdx]};
	if (tracking) cmdOutput.outputPos = {positions[firstCmdNdx]};
	FrontQueue outputDeque(tracking);
	outputDeque.reserve(tokens.size() + 4);

	// the arguments of the commands are left as they are written, and each command's arguments are evaluated when it runs (see CommandSpec)
	// the arguments of a command are the token after it, the contents of the curly brackets after it, or both (e.g. \apply \1.\inst {c' e'})
	// for each token, whether it is left as written, and the signature of a command token, looked up once (see commandSpec())
	// as it is needed more than once below (in one array, as this runs for every line and every command in it)
	struct TokenInfo {
		bool asWritten = false;
		bool specKnown = false;
		CommandSpec spec;
	};
	std::vector<TokenInfo> info(tokens.size());
	auto specAt = [&](size_t i) -> const CommandSpec& {
		if (!info[i].specKnown) {
			info[i].spec = commandSpec(tokens[i]);
			info[i].specKnown = true;
		}
		return info[i].spec;
	};
	for (size_t p = firstCmdNdx + 1; p < tokens.size(); p++) {
		if (info[p].asWritten || !isCommandToken(tokens[p])) continue;
		size_t q = p + 1;
		// a command that takes no arguments takes nothing written after it (see CommandSpec::takesNothing)
		const CommandSpec& spec = specAt(p);
		if (spec.takesNothing) continue;
		// a command that takes arguments, written as the argument of a command whose arguments are values, runs first with its own
		// arguments, and the command gets its value (e.g. \mstohz \note 4 is \mstohz {\note 4}), so it is not left as written
		if (spec.args == ArgsMode::values && q < tokens.size() && isCommandToken(tokens[q]) && !specAt(q).takesNothing) {
			continue;
		}
		// (a closing curly bracket is never an argument, as it closes the brackets the command is in)
		if (q < tokens.size() && !isBracket(tokens[q], '{') && !isBracket(tokens[q], '}')) info[q++].asWritten = true;
		if (q < tokens.size() && isBracket(tokens[q], '{')) {
			int depth = 0;
			for (size_t r = q; r < tokens.size(); r++) {
				if (isBracket(tokens[r], '{')) depth++;
				else if (isBracket(tokens[r], '}')) depth--;
				if (depth == 0) break;
				if (r > q) info[r].asWritten = true;
			}
		}
	}
	while (index > firstCmdNdx) {
		const std::string& token = tokens[index];
		if (info[index].asWritten) {
			outputDeque.push_front(std::move(tokens[index]), posAt(index));
			index--;
			continue;
		}
		// if the token is a command
		if (isCommandToken(token)) {
			size_t dequeNdx = 0;
			std::vector<std::string> cmd;
			std::vector<TokenPos> cmdPos;
			cmd.push_back(token); // this is the command taken from the original tokens vector
			if (tracking) cmdPos.push_back(posAt(index));
			// a command that takes no arguments takes nothing written after it, which stays in the line after its output
			// (e.g. \print \mousex \mousey, or \print \mousex 3, see CommandSpec::takesNothing)
			const CommandSpec& spec = specAt(index);
			if (dequeNdx >= outputDeque.size() || spec.takesNothing) {
				// empty curly brackets after a command that takes nothing are its arguments, none, as after any command (e.g. \ugenname.freq {}
				// as \tablename.dur {}), so they don't stay in the line
				if (spec.takesNothing && outputDeque.size() >= 2 && outputDeque[0] == "{" && outputDeque[1] == "}") {
					outputDeque.pop_front();
					outputDeque.pop_front();
				}
				CmdInput cmdInput = {std::move(cmd), std::vector<std::string>(), false, false};
				cmdInput.positions = std::move(cmdPos);
				CmdOutput cmdOutputLocal = parseCommand(std::move(cmdInput), lineNum, numLines);
				if (cmdOutputLocal.errorCode == 3) return cmdOutputLocal;
				// a warning of a command (e.g. \euclide) is kept, and returned with the output
				if (cmdOutputLocal.errorCode == 2 && cmdOutput.errorCode == 0) {
					cmdOutput.errorCode = 2;
					cmdOutput.errorStr = cmdOutputLocal.errorStr;
				}
				// it has no arguments, so its output replaces only the command
				outputDeque.insertFront(cmdOutputLocal.outputVec, posAt(index));
			}
			else {
				cmd.reserve(std::min<size_t>(outputDeque.size() + 1, 16));
				if (tracking) cmdPos.reserve(cmd.capacity());
				// the arguments of the command: the item after it in the deque, the items inside the curly brackets after it, or both
				// collected up to the limit (the size of the deque, or of its evaluated arguments, see below)
				// some commands that are expanded return items that contain curly brackets (e.g. a bar name inside \transpose {\barname 12})
				// so the bracket pairs are counted
				// a closing curly bracket is never an argument, as it closes the brackets the command is in (e.g. \print \expand {\song.\one})
				auto collectArgs = [&](size_t limit) -> std::string {
					// a command that takes the rest of the line takes every item up to the end, or to the curly bracket that closes
					// the brackets it is in, unless its arguments are in curly brackets right after it (see CommandSpec::takesRest)
					// curly brackets after its first item are those of a command among its items (e.g. \and \equal {\x 3} 1), so it takes them too
					if (spec.takesRest && dequeNdx < limit && !isBracket(outputDeque[dequeNdx], '{')) {
						while (dequeNdx < limit && !isBracket(outputDeque[dequeNdx], '}')) {
							if (isBracket(outputDeque[dequeNdx], '{')) {
								int depth = 0;
								while (dequeNdx < limit) {
									if (isBracket(outputDeque[dequeNdx], '{')) depth++;
									else if (isBracket(outputDeque[dequeNdx], '}')) depth--;
									{ if (tracking) cmdPos.push_back(outputDeque.place(dequeNdx)); cmd.push_back(outputDeque[dequeNdx++]); }
									if (depth == 0) break;
								}
								continue;
							}
							{ if (tracking) cmdPos.push_back(outputDeque.place(dequeNdx)); cmd.push_back(outputDeque[dequeNdx++]); }
						}
						return "";
					}
					if (dequeNdx < limit && !isBracket(outputDeque[dequeNdx], '{') && !isBracket(outputDeque[dequeNdx], '}')) {
						{ if (tracking) cmdPos.push_back(outputDeque.place(dequeNdx)); cmd.push_back(outputDeque[dequeNdx++]); }
					}
					if (dequeNdx < limit && isBracket(outputDeque[dequeNdx], '{')) {
						hasBrackets = true;
						int openBracketsCounter = 1;
						int closeBracketsCounter = 0;
						dequeNdx++; // skip open curly bracket
						while (dequeNdx < limit) {
							if (isBracket(outputDeque[dequeNdx], '{')) openBracketsCounter++;
							if (isBracket(outputDeque[dequeNdx], '}')) closeBracketsCounter++;
							if (closeBracketsCounter == openBracketsCounter) break;
							else {
								if (tracking) cmdPos.push_back(outputDeque.place(dequeNdx));
								cmd.push_back(outputDeque[dequeNdx]);
							}
							dequeNdx++;
						}
						// a tuplet is written in one line, with its closing curly bracket
						if (closeBracketsCounter != openBracketsCounter && (token == "\\tuplet" || token == "\\tup")) {
							return "a tuplet must be written in one line, with its notes and its closing curly bracket";
						}
						// move to point to the item after the closing bracket, if there is one
						if (dequeNdx < limit) dequeNdx++;
					}
					return "";
				};
				std::string collectError = collectArgs(outputDeque.size());
				if (!collectError.empty()) return genError(collectError);
				// the arguments of a command with values or names are left as they are written until here (see CommandSpec)
				// they are evaluated where they are, in the deque, and collected again, so that the command gets them evaluated
				// counts the items it takes out of the deque as evaluated, and leaves any items it doesn't take evaluated
				// only its own arguments are evaluated, once, so nothing is evaluated twice
				ArgsMode argsMode = spec.args;
				bool argsEvaluated = false;
				if (argsMode == ArgsMode::values) {
					CmdOutput evaluated = evalArgs(outputDeque.front(dequeNdx), lineNum, numLines, outputDeque.frontPlaces(dequeNdx));
					if (evaluated.errorCode == 3) return evaluated;
					outputDeque.eraseFront(dequeNdx);
					outputDeque.insertFront(evaluated.outputVec, evaluated.outputPos);
					cmd.resize(1);
					if (tracking) cmdPos.resize(1);
					dequeNdx = 0;
					hasBrackets = false;
					collectError = collectArgs(evaluated.outputVec.size());
					if (!collectError.empty()) return genError(collectError);
					argsEvaluated = true;
				}
				// the second argument to the data structure initialization below
				// is the tokens after the command and its argumets
				// (what follows the arguments, of which only whether there is any is used, see cmdOttava())
				std::vector<std::string> after;
				if (outputDeque.size() > dequeNdx) after.push_back(outputDeque[dequeNdx]);
				CmdInput cmdInput = {std::move(cmd), std::move(after), hasBrackets, false};
				cmdInput.argsEvaluated = argsEvaluated;
				cmdInput.positions = std::move(cmdPos);
				CmdOutput cmdOutputLocal = parseCommand(std::move(cmdInput), lineNum, numLines);
				if (cmdOutputLocal.errorCode == 3) return cmdOutputLocal;
				// a warning of a command (e.g. \euclide) is kept, and returned with the output
				if (cmdOutputLocal.errorCode == 2 && cmdOutput.errorCode == 0) {
					cmdOutput.errorCode = 2;
					cmdOutput.errorStr = cmdOutputLocal.errorStr;
				}
				// the output replaces the command and its arguments (the dequeNdx items collected above), unless the command keeps them (see genOutput())
				if (!cmdOutputLocal.keepsArgs) {
					outputDeque.eraseFront(dequeNdx);
				}
				if (hasBrackets) hasBrackets = false;
				// the arguments of a command with raw arguments are not evaluated for it (see CommandSpec)
				// so if it keeps them, they are evaluated, as they would have been, had they not been its arguments
				if (argsMode == ArgsMode::raw && cmdOutputLocal.keepsArgs && dequeNdx > 0) {
					size_t numLeft = std::min(dequeNdx, outputDeque.size());
					CmdOutput evaluated = evalArgs(outputDeque.front(numLeft), lineNum, numLines, outputDeque.frontPlaces(numLeft));
					if (evaluated.errorCode == 3) return evaluated;
					outputDeque.eraseFront(numLeft);
					outputDeque.insertFront(evaluated.outputVec, evaluated.outputPos);
				}
				outputDeque.insertFront(cmdOutputLocal.outputVec, posAt(index));
			}
		}
		else {
			outputDeque.push_front(std::move(tokens[index]), posAt(index));
		}
		index--;
	}
	outputDeque.moveTo(cmdOutput.outputVec, cmdOutput.outputPos);
	return cmdOutput;
}

//--------------------------------------------------------------
// \apply {\bar[.\inst] notes...} or \apply {\bar[.\inst] durations...}, in a melodic line (see the \apply command)
// the line of the bar (of the instrument after the dot, or of this instrument) is read from its parsed data
// with notes: the notes go to onsets of the line (its notes, not its rests or notes tied from the previous note)
// spread over them as evenly as possible in time, each on the onset closest to equal parts of the bar
// a note lasts until the next note or rest of the line, and an onset without a note after a rest is a rest
// the rests of the line stay as they are, and every note gets the dynamic and the articulations of its onset
// unless it has its own (e.g. c'\f->), there can't be more notes than onsets, and rhythm staffs can't take notes
// with durations: the notes of the onsets of the line go to the durations in turn, wrapping around if there are more durations
// a duration can have a dynamic and articulations (e.g. 8\f), and a rest (e.g. r8) takes no note
// a melodic line can't take the notes of a rhythm staff, and a rhythm staff takes the durations as they are
std::pair<std::string, std::vector<std::string>> Session::applyToLine(const std::vector<std::string>& args)
{
	std::vector<std::string> output;
	auto fail = [&output](const std::string& error) { return std::make_pair(error, output); };
	// the bar, and the instrument after a dot (with or without its backslash), or the instrument of this line
	const std::string& source = args[0];
	std::string barName = source.substr(0, source.find('.'));
	auto barIt = sharedData.barsIndexes.find(barName);
	if (barIt == sharedData.barsIndexes.end()) return fail(source + " is not a bar");
	int sourceBar = barIt->second;
	int sourceInst = lastInstrumentIndex;
	if (source.find('.') != std::string::npos) {
		std::string instName = source.substr(source.find('.') + 1);
		if (!startsWith(instName, "\\")) instName = "\\" + instName;
		auto instIt = sharedData.instrumentIndexes.find(instName);
		if (instIt == sharedData.instrumentIndexes.end()) return fail(instName + ": unknown instrument");
		sourceInst = instIt->second;
	}
	Instrument& src = sharedData.instruments[sourceInst];
	// in the bar that is defined, a line can apply the line of another instrument written before it, which is parsed already, but not
	// itself, nor a line written after it
	if (sourceBar == getLastBarIndex()) {
		if (sourceInst == lastInstrumentIndex) return fail("a line can't apply itself, " + source + " is this line");
		// (an instrument has passed once its line in the bar being defined has been parsed, see fillInMissingInsts(), as a bar defined
		// again keeps the notes of its last definition until then)
		if (!src.hasPassed() || src.durs.find(sourceBar) == src.durs.end() || src.durs[sourceBar].empty()) {
			return fail(source + " is written after this line in the bar, and a line can apply only the lines written before it");
		}
	}
	if (src.durs.find(sourceBar) == src.durs.end() || src.durs[sourceBar].empty()) return fail(source + " has no line");
	const std::vector<int>& durs = src.durs[sourceBar];
	const std::vector<std::vector<float>>& notes = src.notes[sourceBar];
	const std::vector<int>& ties = src.tieIndexes[sourceBar];
	bool targetRhythm = sharedData.instruments[lastInstrumentIndex].isRhythm();
	bool sourceRhythm = src.isRhythm();
	// the events of the line: an onset, a note tied from the previous note, or a rest
	size_t numEvents = durs.size();
	auto isRest = [&](size_t i) { return i >= notes.size() || notes[i].empty() || notes[i][0] < 0; };
	auto isTiedFromPrev = [&](size_t i) { return i > 0 && i - 1 < ties.size() && ties[i-1] > -1 && !isRest(i); };
	std::vector<size_t> onsets;
	for (size_t i = 0; i < numEvents; i++) {
		if (!isRest(i) && !isTiedFromPrev(i)) onsets.push_back(i);
	}
	// a duration is a number with dots, maybe followed by a dynamic or articulations (e.g. 4. or 8\f), and a rest starts with r
	auto isDurationArg = [](const std::string& str) { return !str.empty() && (isdigit(str[0]) || (str[0] == 'r' && (str.size() == 1 || isdigit(str[1])))); };
	// the arguments after the bar: durations, or notes, which can be followed by durations for them (one for all of them, or one for
	// each), and at the end by norests, and by wrap, in any order, which give the notes to all the onsets, in turn, from the first
	// again after the last, when there are fewer notes than onsets
	std::vector<std::string> values(args.begin() + 1, args.end());
	bool noRests = false, wrap = false;
	while (!values.empty() && (values.back() == "norests" || values.back() == "wrap")) {
		bool& flag = (values.back() == "norests" ? noRests : wrap);
		if (flag) return fail(values.back() + " is written twice");
		flag = true;
		values.pop_back();
	}
	if (values.empty()) return fail(std::string(noRests ? "norests" : "wrap") + " goes after the notes");
	bool durationsMode = isDurationArg(values[0]);
	size_t numNoteArgs = values.size();
	if (durationsMode) {
		if (noRests) return fail("norests goes with notes, not with durations");
		if (wrap) return fail("wrap goes with notes, not with durations, which go round the notes of the line already");
		for (const std::string& value : values) {
			if (!isDurationArg(value)) return fail("the arguments after the bar must be either notes or durations, not both");
		}
	}
	else {
		for (size_t i = 0; i < values.size(); i++) {
			if (isDurationArg(values[i])) {
				numNoteArgs = i;
				break;
			}
		}
		for (size_t i = numNoteArgs; i < values.size(); i++) {
			if (!isDurationArg(values[i])) return fail("the durations of the notes come after all the notes");
			if (values[i][0] == 'r') return fail(values[i] + ": the durations of the notes can't be rests");
		}
		if (noRests && numNoteArgs < values.size()) return fail("norests goes with notes without durations, as it gives them their durations");
	}

	if (durationsMode) {
		// a rhythm staff takes the durations as they are
		if (targetRhythm) {
			output = {args.begin()+1, args.end()};
			return std::make_pair(std::string(), (compactNotes(output), output));
		}
		if (sourceRhythm) return fail("a melodic line can't apply the notes of a rhythm staff (" + source + ") to durations");
		if (onsets.empty()) return fail(source + " has no notes");
		// the notes of the onsets, spelled with the names of the notes as they are written, their accidentals, and their octaves
		static const char noteNames[] = {'c', 'd', 'e', 'f', 'g', 'a', 'b'};
		static const int noteSemitones[] = {0, 2, 4, 5, 7, 9, 11};
		auto spell = [&](size_t i) {
			std::vector<std::string> chordNotes;
			for (size_t j = 0; j < notes[i].size(); j++) {
				int natural = 0;
				if (src.scoreNotes.count(sourceBar) && i < src.scoreNotes[sourceBar].size() && j < src.scoreNotes[sourceBar][i].size()) {
					natural = src.scoreNotes[sourceBar][i][j];
				}
				if (natural < 0 || natural > 6) natural = 0;
				// c without octave marks is MIDI note 48
				double fromC = notes[i][j] - 48.0 - noteSemitones[natural];
				int octave = (int)std::lround(fromC / 12.0);
				int quarterTones = (int)std::lround((fromC - octave * 12.0) * 2.0);
				std::string note(1, noteNames[natural]);
				for (int q = 0; q < std::abs(quarterTones) / 2; q++) note += (quarterTones > 0 ? "is" : "es");
				if (std::abs(quarterTones) % 2 == 1) note += (quarterTones > 0 ? "ih" : "eh");
				for (int o = 0; o < std::abs(octave); o++) note += (octave > 0 ? "'" : ",");
				chordNotes.push_back(note);
			}
			if (chordNotes.size() == 1) return chordNotes[0];
			std::string chord = "<";
			for (size_t j = 0; j < chordNotes.size(); j++) chord += (j > 0 ? " " : "") + chordNotes[j];
			return chord + ">";
		};
		size_t noteNdx = 0;
		for (const std::string& value : values) {
			if (value[0] == 'r') {
				output.push_back(value);
				continue;
			}
			output.push_back(spell(onsets[noteNdx % onsets.size()]) + value);
			noteNdx++;
		}
		return std::make_pair(std::string(), (compactNotes(output), output));
	}

	// notes
	if (targetRhythm) return fail("a rhythm staff can't apply notes, only durations");
	if (src.scoreTupletRatios.count(sourceBar) && !src.scoreTupletRatios[sourceBar].empty()) {
		return fail("the durations of a line with tuplets can't be applied");
	}
	// every note is its pitch (a note, or a chord in angle brackets), and what follows it (dynamics, articulations, etc.)
	std::vector<std::pair<std::string, std::string>> argNotes;
	for (size_t i = 0; i < numNoteArgs; i++) {
		const std::string& arg = values[i];
		size_t pitchEnd;
		if (arg[0] == '<') {
			pitchEnd = arg.find('>');
			if (pitchEnd == std::string::npos) return fail(arg + ": unclosed chord");
			pitchEnd++;
		}
		else {
			if (arg[0] < 'a' || arg[0] > 'g') return fail(arg + ": not a note");
			pitchEnd = 1;
			// accidentals (is, es, ih, eh, which can be combined), and octave marks
			while (pitchEnd + 1 < arg.size() && (arg[pitchEnd] == 'i' || arg[pitchEnd] == 'e') && (arg[pitchEnd+1] == 's' || arg[pitchEnd+1] == 'h')) pitchEnd += 2;
			while (pitchEnd < arg.size() && (arg[pitchEnd] == '\'' || arg[pitchEnd] == ',')) pitchEnd++;
		}
		std::string rest = arg.substr(pitchEnd);
		if (!rest.empty() && isdigit(rest[0])) return fail(arg + ": the notes of \\apply take their durations from " + source);
		argNotes.push_back(std::make_pair(arg.substr(0, pitchEnd), rest));
	}
	if (onsets.empty()) return fail(source + " has no notes");
	if (argNotes.size() > onsets.size()) {
		return fail(std::to_string(argNotes.size()) + " notes are more than the " + std::to_string(onsets.size()) + " onsets of " + source);
	}
	// the durations of the notes, one for all of them, or one for each, as lengths (with their dots), and the marks after them
	// (e.g. 4\f), which the notes take, unless they have their own
	size_t numDurations = values.size() - numNoteArgs;
	if (numDurations > 1 && numDurations != argNotes.size()) {
		return fail(std::to_string(numDurations) + " durations for " + std::to_string(argNotes.size()) + " notes, there can be one for all of them, or one for each");
	}
	std::vector<int> wantedLengths;
	for (size_t i = numNoteArgs; i < values.size(); i++) {
		const std::string& value = values[i];
		size_t end = 0;
		while (end < value.size() && isdigit((unsigned char)value[end])) end++;
		int base = std::stoi(value.substr(0, end));
		if (base <= 0 || base > MINDUR || (base & (base - 1)) != 0) return fail(value + ": not a duration");
		int length = MINDUR / base, addition = length;
		while (end < value.size() && value[end] == '.') {
			addition /= 2;
			length += addition;
			end++;
		}
		wantedLengths.push_back(length);
		std::string marks = value.substr(end);
		// one duration for all the notes gives its articulations to all of them, and its dynamic (or hairpin) to the first
		std::string articulationMarks;
		for (size_t c = 0; c + 1 < marks.size(); c++) {
			if ((marks[c] == '-' || marks[c] == '^' || marks[c] == '_') && std::string("^+-!>._").find(marks[c+1]) != std::string::npos) {
				articulationMarks += marks.substr(c, 2);
				c++;
			}
		}
		for (size_t k = 0; k < argNotes.size(); k++) {
			if (numDurations == 1) argNotes[k].second += (k == 0 ? marks : articulationMarks);
			else if (k == i - numNoteArgs) argNotes[k].second += marks;
		}
	}
	if (wantedLengths.size() == 1) wantedLengths.assign(argNotes.size(), wantedLengths[0]);
	// with wrap, fewer notes than onsets go to all the onsets, in turn, from the first again after the last, with their durations
	// (with which every onset has a note, so they are not spread over the bar, see below)
	if (wrap && argNotes.size() < onsets.size()) {
		size_t given = argNotes.size();
		for (size_t k = given; k < onsets.size(); k++) {
			argNotes.push_back(argNotes[k % given]);
			if (!wantedLengths.empty()) wantedLengths.push_back(wantedLengths[k % given]);
		}
	}
	// the start of every event in the bar
	std::vector<int> starts(numEvents, 0);
	int barLength = 0;
	for (size_t i = 0; i < numEvents; i++) {
		starts[i] = barLength;
		barLength += durs[i];
	}
	// the onset of every note, the one closest to an equal part of the bar, leaving enough onsets for the notes after it
	size_t numNotes = argNotes.size();
	std::vector<int> noteOfEvent(numEvents, -1);
	std::vector<size_t> eventOfNote(numNotes, 0);
	int prevOnset = -1;
	for (size_t k = 0; k < numNotes; k++) {
		double target = (double)barLength * k / numNotes;
		int first = prevOnset + 1;
		int last = (int)(onsets.size() - (numNotes - k));
		int best = first;
		for (int o = first; o <= last; o++) {
			if (std::fabs(starts[onsets[o]] - target) < std::fabs(starts[onsets[best]] - target)) best = o;
		}
		noteOfEvent[onsets[best]] = (int)k;
		eventOfNote[k] = onsets[best];
		prevOnset = best;
	}
	// the durations, plain and dotted, in units of the minimum duration, from the longest to the shortest
	std::vector<std::pair<int, std::string>> durations;
	for (int d : {1, 2, 4, 8, 16, 32, 64}) {
		int length = MINDUR / d;
		durations.push_back(std::make_pair(length, std::to_string(d)));
		if (length % 2 == 0) durations.push_back(std::make_pair(length * 3 / 2, std::to_string(d) + "."));
	}
	std::sort(durations.begin(), durations.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
	auto durationsOf = [&](int length, std::vector<std::string>& result) {
		for (const auto& d : durations) {
			while (length >= d.first) {
				result.push_back(d.second);
				length -= d.first;
			}
		}
		return length == 0;
	};
	static const std::vector<std::string> dynamicNames = {"\\ppp", "\\pp", "\\p", "\\mp", "\\mf", "\\f", "\\ff", "\\fff"};
	static const std::string articulationChars = " ^+-!>._";
	// the dynamic that holds at an event of the line, the last one written at or before it in the bar, or -1
	auto dynamicAt = [&](size_t i) {
		int dynamic = -1;
		if (!src.scoreDynamics.count(sourceBar)) return dynamic;
		const std::vector<int>& written = src.scoreDynamics[sourceBar];
		for (size_t e = 0; e <= i && e < written.size(); e++) {
			if (written[e] >= 0) dynamic = written[e];
		}
		return dynamic;
	};
	auto hasDynamic = [](const std::string& str) {
		for (size_t c = 0; c + 1 < str.size(); c++) {
			if (str[c] == '\\' && (str[c+1] == 'p' || str[c+1] == 'm' || str[c+1] == 'f')) return true;
		}
		return false;
	};
	auto hasArticulation = [](const std::string& str) {
		for (size_t c = 0; c + 1 < str.size(); c++) {
			if ((str[c] == '-' || str[c] == '^' || str[c] == '_') && std::string("^+-!>._").find(str[c+1]) != std::string::npos) return true;
		}
		return false;
	};
	// the notes and rests of the new line, with their lengths, before they are written with durations
	struct Segment {
		int note; // the index of the note, or -1 for a rest
		int length;
		size_t event; // the onset of a note
	};
	std::vector<Segment> segments;
	if (!wantedLengths.empty()) {
		// with durations, every note lasts its duration, or until the onset of the next note, if that comes first, as the onsets
		// don't move, and a rest fills the rest of the time until then (as before the first note)
		int firstStart = starts[eventOfNote[0]];
		if (firstStart > 0) segments.push_back({-1, firstStart, 0});
		for (size_t k = 0; k < numNotes; k++) {
			int start = starts[eventOfNote[k]];
			int next = (k + 1 < numNotes ? starts[eventOfNote[k+1]] : barLength);
			int length = std::min(wantedLengths[k], next - start);
			segments.push_back({(int)k, length, eventOfNote[k]});
			if (next - start > length) segments.push_back({-1, next - start - length, 0});
		}
	}
	int activeNote = -1;
	for (size_t i = 0; i < numEvents && wantedLengths.empty(); i++) {
		if (noteOfEvent[i] >= 0) {
			activeNote = noteOfEvent[i];
			segments.push_back({activeNote, durs[i], i});
		}
		// (with norests, a note lasts until the next one, also over the rests of the line)
		else if ((isRest(i) && !noRests) || activeNote < 0) {
			// a rest of the line, or an onset without a note after a rest, which ends the note before it
			activeNote = -1;
			if (!segments.empty() && segments.back().note < 0) segments.back().length += durs[i];
			else segments.push_back({-1, durs[i], i});
		}
		else {
			// an onset without a note, or a note tied from the previous note, lengthens the note before it
			segments.back().length += durs[i];
		}
	}
	// the beats of the bar (see \beatat), in units of the minimum duration, so that the durations follow them: a note or rest that
	// starts between two beats is written up to the next beat, and then from there, e.g. a quarter on the last 16th of a beat
	// is written 16~ 8. (one that starts on a beat is written with the longest durations it can, also over more beats)
	int thisBar = getLastBarIndex();
	int beatBar = (sharedData.denominator.count(thisBar) ? thisBar : sourceBar);
	int beatUnit = MINDUR / std::max(1, sharedData.denominator[beatBar]);
	std::vector<int> beatValues = sharedData.beatAtValues[beatBar];
	if (beatValues.empty()) beatValues = {1};
	std::vector<int> beatStarts;
	for (int pos = 0, b = 0; pos < barLength; b++) {
		beatStarts.push_back(pos);
		pos += std::max(1, beatValues[b % beatValues.size()]) * beatUnit;
	}
	auto beatParts = [&](int start, int length, std::vector<std::string>& result) {
		while (length > 0) {
			int chunk = length;
			bool onBeat = (std::find(beatStarts.begin(), beatStarts.end(), start) != beatStarts.end());
			if (!onBeat) {
				auto nextBeat = std::upper_bound(beatStarts.begin(), beatStarts.end(), start);
				if (nextBeat != beatStarts.end()) chunk = std::min(length, *nextBeat - start);
			}
			if (!durationsOf(chunk, result)) return false;
			start += chunk;
			length -= chunk;
		}
		return true;
	};
	int lastDynamic = -2;
	int segmentStart = 0;
	for (const Segment& seg : segments) {
		std::vector<std::string> parts;
		bool written = beatParts(segmentStart, seg.length, parts);
		segmentStart += seg.length;
		if (!written) return fail("the durations of " + source + " can't be applied");
		if (seg.note < 0) {
			for (const std::string& part : parts) output.push_back("r" + part);
			continue;
		}
		const std::string& pitch = argNotes[seg.note].first;
		std::string after = argNotes[seg.note].second;
		// the dynamic and the articulations of the onset, unless the note has its own, and a dynamic only when it changes
		std::string carried;
		if (!hasDynamic(after)) {
			int dynamic = dynamicAt(seg.event);
			if (dynamic >= 0 && dynamic < (int)dynamicNames.size() && dynamic != lastDynamic) carried += dynamicNames[dynamic];
			if (dynamic >= 0) lastDynamic = dynamic;
		}
		else {
			lastDynamic = -2;
		}
		if (!hasArticulation(after) && src.articulations.count(sourceBar) && seg.event < src.articulations[sourceBar].size()) {
			for (int a : src.articulations[sourceBar][seg.event]) {
				if (a > 0 && a < (int)articulationChars.size()) carried += std::string("-") + articulationChars[a];
			}
		}
		// a length that one duration can't write (or that goes over a beat) is written with ties, where the parts after the first
		// are durations only, as a duration after a tie is the note it is tied from (e.g. d'16~ 8.)
		for (size_t p = 0; p < parts.size(); p++) {
			std::string token = (p == 0 ? pitch : "") + parts[p];
			if (p == 0) token += carried + after;
			if (p + 1 < parts.size()) token += "~";
			output.push_back(token);
		}
	}
	return std::make_pair(std::string(), (compactNotes(output), output));
}

//--------------------------------------------------------------
Session::NameKind Session::nameKind(const std::string& name)
{
	// the kind of a name defined in a session, which decides both its signature (see commandSpec()) and its dispatcher (see parseCommand())
	// the names are stored with their backslash, and if a name is defined as more than one kind, the first kind of nameKinds() is the one it is
	for (const NameKindEntry& entry : nameKinds()) {
		if (entry.has(*this, name)) return entry.kind;
	}
	return NameKind::none;
}

//--------------------------------------------------------------
const std::vector<Session::NameKindEntry>& Session::nameKinds()
{
	// every kind of name defined in a session (see NameKindEntry in session.h), in the order a name is looked up
	// (functionIndexes is read without its lock, as the list of function names it replaced was, and it changes only when a function is defined)
	using A = ArgsMode;
	using S = ArgsShape;
	// a method or a name that takes no arguments takes nothing written after it inside a line, a value either (e.g. \add {\l.len 1})
	// and empty curly brackets after it are none (e.g. \l.len {}); what follows it at the start of a line is given to it, which says
	// it takes no arguments (see CommandSpec::takesNothing)
	const CommandSpec takesNone{A::values, true};
	const CommandSpec standsForItself{A::values, true};
	static const std::vector<NameKindEntry> kinds = {
		// a variable gives its value, and takes no arguments, other than an assignment or an operation (e.g. \x = 5, or \x += 2)
		// and its set method takes its value as it is written, as \var does (see Session::variableValue())
		// a variable holds a value, a number or a string, and never stands for another name (see isVariable())
		{NameKind::variable, "a variable", false, {"add", "div", "mod", "mul", "set", "sub", "val", "yank"},
			{{"", takesNone}, {"*", {A::values}}, {"set", {A::raw}}, {"yank", takesNone}}, false,
			[](Session& s, const std::string& n) { return s.findVariable(n) != nullptr; },
			[](Session& s, CmdInput& in, int l, int n) { return s.isVariable(in.inputVec, in.isMainCmd, l, n); }, nullptr},
		// instruments take melodic lines (inside bars, which are not evaluated, see parseCommand()) and methods with values, and their
		// stacks take the names of classes of Pyo as lists (see stackPyo()); their methods are instrumentMethodNames()
		{NameKind::instrument, "an instrument", true, {},
			{{"", standsForItself}, {"*", {A::values}}, {"ugen", {A::values, false, false, S::list}}, {"stack", {A::values, false, false, S::list}},
			 {"bendrange", {A::values, false, false, S::list}}}, false,
			[](Session& s, const std::string& n) { return s.sharedData.instrumentIndexes.count(n) > 0; },
			[](Session& s, CmdInput& in, int l, int n) { return s.isInstrument(in.inputVec, l, n); }, nullptr},
		// a bar or loop name gives its bars, and with an instrument after a dot, the line of that instrument, and it takes no arguments
		// goto and locate take a bar or loop name, check takes a number, and insert and change a melodic line as it is written (see addLineToBar())
		{NameKind::loop, "a bar or loop", false, {"change", "export", "goto", "insert", "locate"},
			{{"", takesNone}, {"*", takesNone}, {"goto", {A::raw}}, {"locate", {A::raw}}, {"insert", {A::raw}}, {"change", {A::raw}}}, false,
			[](Session& s, const std::string& n) { return s.sharedData.loopsIndexes.count(n) > 0; },
			[](Session& s, CmdInput& in, int l, int n) { return s.isBarLoop(in.inputVec, in.isMainCmd, l, n); }, nullptr},
		// a function called takes its arguments evaluated, as any command (e.g. \myfunc \random {1 4} gets a number, \myfunc \x the value
		// of the variable x, and \myfunc \1 the bar, while an instrument stands for itself), and its methods store their data (e.g.
		// \myfunc.setargs 2), but bind, which takes its arguments evaluated (e.g. \myfunc.bind \random {\kick beat})
		{NameKind::function, "a function", false, {"bind", "onrelease", "setargs", "unbind"},
			{{"", {A::values}}, {"*", {A::raw}}, {"bind", {A::values}}}, false,
			[](Session& s, const std::string& n) { return s.functionIndexes.count(n) > 0; },
			[](Session& s, CmdInput& in, int l, int n) { return s.isFunction(in.inputVec, l, n); }, nullptr},
		// an item of a list takes no arguments, traverse runs its lines later, and append, insert, index, and remove take their values
		// evaluated, but for the names of bars, loops, functions, and lists, which are kept as they are written (see listMethod())
		{NameKind::list, "a list", false, {"append", "clear", "index", "insert", "len", "remove", "traverse"},
			{{"", takesNone}, {"*", takesNone}, {"traverse", {A::raw}}, {"append", {A::raw}}, {"insert", {A::raw}}, {"index", {A::raw}}, {"remove", {A::raw}},
			 {"clear", takesNone}, {"len", takesNone}}, false,
			[](Session& s, const std::string& n) { return s.listIndexes.count(n) > 0; },
			[](Session& s, CmdInput& in, int l, int n) { return s.isList(in.inputVec, l, n); }, nullptr,
			// an item of a list that is a name stands for it, with what follows its index (e.g. \waves.1.cycles is \wave1.cycles, where
			// \waves.1 is \wave1), the index a number or a variable that holds one (e.g. \waves.\i.rec); \waves.1 alone is the item
			// but for an item that is a function, which \fs.1 alone stands for, so that it takes the arguments of the function
			// (e.g. \print \fs.1 {5}), while a wrong index is left to the errors of the list (see isList())
			[](Session& s, const std::string& name, const std::string& part, size_t numParts) {
				if (numParts < 3) {
					std::string index = part;
					if (startsWith(index, "\\")) {
						variable* var = s.findVariable(index);
						if (var == nullptr) return std::make_pair(0, std::string());
						index = var->varStr;
					}
					if (!s.isNumber(index)) return std::make_pair(0, std::string());
					const std::list<std::string>& items = s.listMap[s.listIndexes.at(name)];
					long n = std::stol(index);
					if (n < 1 || n > (long)items.size()) return std::make_pair(0, std::string());
					const std::string& item = *std::next(items.begin(), n - 1);
					if (item.find('.') == std::string::npos && s.functionIndexes.count(item)) return std::make_pair(1, item);
					return std::make_pair(0, std::string());
				}
				std::string index = part;
				if (startsWith(index, "\\")) {
					variable* var = s.findVariable(index);
					if (var == nullptr || !s.isNumber(var->varStr)) {
						return std::make_pair(3, "the index of " + name + " is a whole number, or a variable that holds one, not " + part);
					}
					index = var->varStr;
				}
				if (!s.isNumber(index)) return std::make_pair(3, "the index of " + name + " is a whole number, from 1, not " + part);
				const std::list<std::string>& items = s.listMap[s.listIndexes.at(name)];
				long n = std::stol(index);
				if (n < 1 || n > (long)items.size()) {
					return std::make_pair(3, name + " has " + std::to_string(items.size()) + (items.size() == 1 ? " item" : " items") + ", not " + index);
				}
				const std::string& item = *std::next(items.begin(), n - 1);
				std::string itemName = item.substr(0, item.find('.'));
				if (!startsWith(item, "\\") || s.nameKind(itemName) == NameKind::none) {
					return std::make_pair(3, "item " + index + " of " + name + " is " + item + ", which is not a name, so it has no methods");
				}
				return std::make_pair(1, item);
			}},
		{NameKind::oscClient, "an OSC client", true, {"send", "setup"},
			{{"", standsForItself}, {"*", {A::values}}}, false,
			[](Session& s, const std::string& n) { return s.oscClients.count(n) > 0; },
			[](Session& s, CmdInput& in, int l, int n) { return s.isOscClient(in.inputVec, l, n); }, nullptr},
		{NameKind::oscServer, "an OSC server", true, {"map", "setup"},
			{{"", standsForItself}, {"*", {A::values}}}, false,
			[](Session& s, const std::string& n) { return s.oscServers.count(n) > 0; },
			[](Session& s, CmdInput& in, int l, int n) { return s.isOscServer(in.inputVec, l, n); }, nullptr},
		// groups take the methods of instruments
		{NameKind::group, "a group", true, {},
			{{"", standsForItself}, {"*", {A::values}}}, false,
			[](Session& s, const std::string& n) { return s.instGroups.count(n) > 0; },
			[](Session& s, CmdInput& in, int l, int n) { return s.isGroup(in.inputVec, l, n); }, nullptr},
		// a ugen's methods take values (e.g. \foo.sineloop freq 220), play and stop take nothing, and stack takes a list of classes
		// (its other methods are the stages of its stack, see isUgen())
		{NameKind::ugen, "a ugen", true, {"amp", "clear", "freq", "out", "pan", "play", "rec", "remove", "stack", "stop"},
			{{"", standsForItself}, {"*", {A::values}}, {"play", takesNone}, {"stop", takesNone}, {"freq", takesNone}, {"stack", {A::values, false, false, S::list}}}, true,
			[](Session& s, const std::string& n) { return s.ugens.count(n) > 0; },
			[](Session& s, CmdInput& in, int, int) { return s.isUgen(in.inputVec); },
			[](Session& s) {
				for (const auto& ugen : s.ugens) {
					s.forgetName(ugen.first);
#ifdef USEPYO
					if (s.pyoSet) s.sharedData.pyo.eval("_livelily_ugen_remove_('" + ugen.first.substr(1) + "')");
#endif
				}
				s.ugens.clear();
			}},
		// an envelope's shape is a list of numbers, dur and range take numbers, and play and stop take nothing
		{NameKind::envelope, "an envelope", true, {"dur", "play", "range", "shape", "stop"},
			{{"", standsForItself}, {"*", {A::values}}, {"play", takesNone}, {"stop", takesNone}, {"shape", {A::values, false, false, S::list}}}, true,
			[](Session& s, const std::string& n) { return s.envelopes.count(n) > 0; },
			[](Session& s, CmdInput& in, int, int) { return s.isEnvelope(in.inputVec); },
			[](Session& s) {
				for (const auto& envelope : s.envelopes) {
					s.forgetName(envelope.first);
#ifdef USEPYO
					if (s.pyoSet) s.sharedData.pyo.eval("_livelily_env_call_('" + envelope.first.substr(1) + "', 'stop')");
#endif
				}
				s.envelopes.clear();
			}},
		// a table's methods take values, get gives one (e.g. \print \mytable.get 1), shape is a list, and bars takes the names of bars and
		// loops as they are written, as goto does, which would otherwise give their notes (the methods of each kind are in isTable())
		{NameKind::table, "a table", true, {"bars", "bias", "cycles", "dur", "get", "len", "rec", "shape", "tension"},
			{{"", standsForItself}, {"*", {A::values}}, {"shape", {A::values, false, false, S::list}}, {"bars", {A::raw, false, false, S::list}},
			 // len and dur take a length like any command, or give it without one, e.g. \add {\wave.dur {} 50}
			 }, true,
			[](Session& s, const std::string& n) { return s.tables.count(n) > 0; },
			[](Session& s, CmdInput& in, int, int) { return s.isTable(in.inputVec); },
			[](Session& s) {
				for (const auto& table : s.tables) s.forgetName(table.first);
				s.tables.clear();
			}},
		// a map takes the value it maps (e.g. \x 0.5, or \x \v.val), and has no methods
		{NameKind::mapping, "a map", false, {},
			{{"", {A::values}}, {"*", {A::values}}}, false,
			[](Session& s, const std::string& n) { return s.mappings.count(n) > 0; },
			[](Session& s, CmdInput& in, int, int) { return s.isMapping(in.inputVec); },
			[](Session& s) {
				for (const auto& mapping : s.mappings) s.forgetName(mapping.first);
				s.mappings.clear();
			}},
	};
	return kinds;
}

//--------------------------------------------------------------
const Session::NameKindEntry* Session::nameKindEntry(NameKind kind)
{
	for (const NameKindEntry& entry : nameKinds()) {
		if (entry.kind == kind) return &entry;
	}
	return nullptr;
}

//--------------------------------------------------------------
std::string Session::resolveChain(const std::string& token, std::string& error)
{
	// left to right, as far as the parts stand for names (a chain no deeper than the number of its parts)
	error.clear();
	std::string resolved = token;
	for (int depth = 0; depth < 64; depth++) {
		if (resolved.size() < 2 || resolved[0] != '\\') break;
		size_t dot = resolved.find('.');
		if (dot == std::string::npos) break;
		// only some kinds of names stand for others (see NameKindEntry::resolve), so the chain is split only for those
		const NameKindEntry* entry = nameKindEntry(nameKind(resolved.substr(0, dot)));
		if (entry == nullptr || entry->resolve == nullptr) break;
		std::vector<std::string> parts = tokenizeString(resolved, ".");
		if (parts.size() < 2) break;
		std::pair<int, std::string> step = entry->resolve(*this, parts[0], parts[1], parts.size());
		if (step.first == 3) {
			error = step.second;
			return token;
		}
		if (step.first != 1) break;
		resolved = step.second;
		for (size_t i = 2; i < parts.size(); i++) resolved += "." + parts[i];
	}
	return resolved;
}

//--------------------------------------------------------------
std::string Session::methodsOf(NameKind kind, const std::vector<std::string>& more)
{
	std::string list;
	const NameKindEntry* entry = nameKindEntry(kind);
	if (entry != nullptr) for (const std::string& m : entry->methods) list += (list.empty() ? "" : ", ") + m;
	for (const std::string& m : more) list += (list.empty() ? "" : ", ") + m;
	return list;
}

//--------------------------------------------------------------
CmdOutput Session::checkNewName(const std::string& plainName, NameKind kind)
{
	const NameKindEntry* entry = nameKindEntry(kind);
	const std::string article = (entry != nullptr ? entry->article : "a name");
	if (plainName.empty() || plainName == "{" || plainName == "}" || startsWith(plainName, "\\")) {
		return genErrorAt(plainName, "the name of " + article + " is written without its backslash when it is made, not " + plainName);
	}
	if (entry != nullptr && entry->pythonName) {
		// the rules of names of Python (letters of other languages are left out, as LiveLily's names are written in ASCII)
		static const std::vector<std::string> keywords = {"False", "None", "True", "and", "as", "assert", "async", "await", "break", "class", "continue",
			"def", "del", "elif", "else", "except", "finally", "for", "from", "global", "if", "import", "in", "is", "lambda", "nonlocal", "not",
			"or", "pass", "raise", "return", "try", "while", "with", "yield"};
		bool identifier = (!std::isdigit((unsigned char)plainName[0]) &&
				std::all_of(plainName.begin(), plainName.end(), [](char c) { return std::isalnum((unsigned char)c) || c == '_'; }));
		if (!identifier) {
			return genErrorAt(plainName, plainName + " can't be the name of " + article + ", which is letters, digits, and _, starting with a letter or _, "
					"as it is the name of a Python object too");
		}
		if (std::find(keywords.begin(), keywords.end(), plainName) != keywords.end()) {
			return genErrorAt(plainName, plainName + " can't be the name of " + article + ", it is a word of Python, and the name of a Python object too");
		}
	}
	else if (isNumber(plainName) || isFloat(plainName) || isQuoted(plainName) || plainName.find('.') != std::string::npos) {
		return genErrorAt(plainName, plainName + " can't be the name of " + article + ", which is not a number, nor in double quotes, and has no dot");
	}
	std::string name = "\\" + plainName;
	if (isReservedName(name)) {
		return genErrorAt(plainName, plainName + " can't be the name of " + article + ", " + name + " is a command");
	}
	std::string taken = nameTakenError(name, kind);
	if (!taken.empty()) return genError(taken);
	return CmdOutput();
}

//--------------------------------------------------------------
CmdOutput Session::checkArgsShape(CmdInput& cmdInput, ArgsShape shape)
{
	// the arguments of a list are all in one pair of curly brackets, or none of them is, after the name, for nameThenList
	std::vector<std::string>& v = cmdInput.inputVec;
	const std::string& command = v[0];
	size_t first = 1;
	if (shape == ArgsShape::nameThenList) {
		if (v.size() > 1 && (v[1] == "{" || v[1] == "}")) {
			return genErrorAt(v[1], command + " takes a name first, outside the curly brackets, and then its arguments");
		}
		first = 2;
	}
	if (first >= v.size()) return CmdOutput();
	const std::string after = (shape == ArgsShape::nameThenList ? " after the name" : "");
	bool bracketed = (v[first] == "{");
	if (bracketed && v.back() != "}") {
		return genErrorAt(v[first], command + ": unbalanced curly brackets, the arguments" + after + " go together in curly brackets, or are all written without them");
	}
	size_t end = (bracketed ? v.size() - 1 : v.size());
	for (size_t i = first + (bracketed ? 1 : 0); i < end; i++) {
		if (v[i] == "{" || v[i] == "}") {
			return genErrorAt(v[i], command + ": the arguments" + after + " go together in curly brackets, or are all written without them");
		}
	}
	if (bracketed) {
		// (the places of the tokens follow them, see TokenPos)
		if (cmdInput.positions.size() == v.size()) {
			cmdInput.positions.erase(cmdInput.positions.end() - 1);
			cmdInput.positions.erase(cmdInput.positions.begin() + first);
		}
		else cmdInput.positions.clear();
		v.erase(v.end() - 1);
		v.erase(v.begin() + first);
	}
	return CmdOutput();
}

//--------------------------------------------------------------
void Session::forgetName(const std::string& name)
{
	auto keywordIt = std::find(keywords.begin(), keywords.end(), name);
	if (keywordIt != keywords.end()) keywords.erase(keywordIt);
	if (name.size() > 1) commandsMap[livelily][name[1]].erase(name);
}

//--------------------------------------------------------------
CmdOutput Session::evalArgs(std::vector<std::string> args, int lineNum, int numLines, std::vector<TokenPos> positions)
{
	// the arguments are evaluated as the arguments of a command, after a placeholder for that command, which evaluateTokens() leaves as it is
	// ($n is replaced in the lines of \repeat, so it is an error anywhere else, and {$[x]} and {\\expression} in a string are replaced, see interpolateArgIndexes())
	std::string strayRound = strayRoundError(args);
	if (!strayRound.empty()) {
		for (const std::string& arg : args) {
			if (startsWith(arg, "$n")) return genErrorAt(arg, strayRound);
		}
		return genError(strayRound);
	}
	// *\listname is the items of the list, as if they were written in its place (see expandListStars())
	std::vector<std::string>& interpolated = args;
	std::string starCause;
	size_t numWritten = interpolated.size();
	std::string starError = expandListStars(interpolated, starCause);
	if (!starError.empty()) return genErrorAt(starCause, starError);
	// the places of the arguments in the line follow them (see TokenPos), unless the items of a list took the place of one
	if (positions.size() != numWritten || interpolated.size() != numWritten) positions.clear();
	for (std::string& arg : interpolated) {
		// $[x] is the argument at the index x, evaluated as an argument is
		if (arg.size() > 3 && arg.compare(0, 2, "$[") == 0 && arg.back() == ']') {
			CmdOutput value = argIndexValue(arg, lineNum, numLines);
			if (value.errorCode == 3) return value;
			if (value.outputVec.size() == 1) arg = value.outputVec[0];
			continue;
		}
		CmdOutput error = interpolateArgIndexes(arg, lineNum, numLines);
		if (error.errorCode == 3) return error;
		truthValue(arg);
	}
	bool hasCommand = std::any_of(interpolated.begin(), interpolated.end(), isCommandToken);
	CmdOutput result = CmdOutput();
	if (!hasCommand) {
		result.outputVec = std::move(interpolated);
		result.outputPos = std::move(positions);
		return result;
	}
	interpolated.insert(interpolated.begin(), "\\");
	if (!positions.empty()) positions.insert(positions.begin(), TokenPos());
	result = evaluateTokens(std::move(interpolated), lineNum, numLines, std::move(positions));
	if (result.errorCode == 3) return result;
	if (!result.outputVec.empty()) result.outputVec.erase(result.outputVec.begin());
	if (!result.outputPos.empty()) result.outputPos.erase(result.outputPos.begin());
	return result;
}

//--------------------------------------------------------------
std::string Session::nameTakenError(const std::string& name, NameKind kind)
{
	// a name can be defined as one kind only (e.g. a list and a bar can't have the same name), as it is called the same way for every kind
	// redefining a name as its own kind is left to the command that defines it (e.g. a function gets a new body)
	NameKind existing = nameKind(name);
	if (existing == NameKind::none || existing == kind) return "";
	if (errorCause.empty()) errorCause = name.substr(1);
	return name.substr(1) + " can't be the name of " + nameKindEntry(kind)->article + ", " + name + " is " + nameKindEntry(existing)->article;
}

//--------------------------------------------------------------
bool Session::functionTakesArgs(const std::string& name)
{
	// read without the lock of the functions, as nameKind() reads functionIndexes, since this is called while parsing
	// which can happen while that lock is held, and the functions change only when they are defined
	auto indexIt = functionIndexes.find(name);
	if (indexIt == functionIndexes.end()) return true;
	auto funcIt = sharedData.functions.find(indexIt->second);
	if (funcIt == sharedData.functions.end()) return true;
	// arguments set with .setargs are used instead of the ones a function is called with
	if (funcIt->second.getNumArgs() > 0) return false;
	// an argument is a $ followed by a number from 1 (see isFunction()), and $# is the number of its arguments
	std::string body = funcIt->second.printStr();
	for (size_t i = 0; i + 1 < body.size(); i++) {
		if (body[i] == '$' && ((body[i+1] >= '1' && body[i+1] <= '9') || body[i+1] == '#')) return true;
	}
	return false;
}

//--------------------------------------------------------------
Session::CommandSpec Session::commandSpec(const std::string& written)
{
	// a command without a method, the most common token, straight from the table
	bool dotted = (written.find('.') != std::string::npos);
	if (!dotted) {
		auto commandIt = commandTable().find(written);
		if (commandIt != commandTable().end()) return commandIt->second.spec;
	}
	// the signature of what a chain stands for (e.g. \waves.1.rec takes the arguments of \wave1.rec, see resolveChain())
	std::string chainError;
	const std::string token = (dotted ? resolveChain(written, chainError) : written);
	size_t dot = token.find('.');
	std::string name = token.substr(0, dot);
	std::string method = (dot == std::string::npos ? "" : token.substr(dot + 1));
	auto commandIt = commandTable().find(name);
	if (commandIt != commandTable().end()) {
		auto methodIt = commandMethodSpecs.find(token);
		return (methodIt != commandMethodSpecs.end() ? methodIt->second : commandIt->second.spec);
	}
	NameKind kind = nameKind(name);
	if (kind == NameKind::none) return CommandSpec();
	const std::map<std::string, CommandSpec>& specs = nameKindEntry(kind)->specs;
	// a function called without a method takes as many arguments as its body uses, which can be none
	if (kind == NameKind::function && method.empty() && !functionTakesArgs(name)) {
		CommandSpec spec = specs.at("*");
		spec.takesNothing = true;
		return spec;
	}
	auto methodIt = specs.find(method);
	if (methodIt != specs.end()) return methodIt->second;
	methodIt = specs.find("*");
	if (methodIt != specs.end()) return methodIt->second;
	return CommandSpec();
}

//--------------------------------------------------------------
// \time, \tempo, and \beatat take only their own values, so that they can be followed by more statements in the same line
// (e.g. in a bar written in one line), and these are returned to be parsed after the command
// \time takes a time signature (e.g. 4/4), \tempo a tempo (e.g. 120) or a duration, = and a tempo (e.g. 4 = 120)
// and \beatat one or more durations (e.g. 4. 4.), and in \bars all of them can have values for every bar, separated by | (e.g. 4/4 | 3/4)
std::vector<std::string> Session::splitBarCommandArgs(CmdInput& cmdInput)
{
	const std::vector<std::string>& v = cmdInput.inputVec;
	auto onlyChars = [](const std::string& str, const char* chars) { return !str.empty() && str.find_first_not_of(chars) == std::string::npos; };
	size_t end = 1;
	if (v[0] == "\\time") {
		while (end < v.size() && onlyChars(v[end], "0123456789/|")) end++;
	}
	else if (v[0] == "\\tempo") {
		while (end < v.size() && (onlyChars(v[end], "0123456789.|") || v[end] == "=")) end++;
	}
	else {
		while (end < v.size() && onlyChars(v[end], "0123456789.|")) end++;
	}
	std::vector<std::string> rest(v.begin() + std::min(end, v.size()), v.end());
	cmdInput.inputVec.resize(std::min(end, v.size()));
	return rest;
}

//--------------------------------------------------------------
size_t Session::expressionEnd(const std::vector<std::string>& tokens, size_t start)
{
	// one argument is one expression: a value, a name, or a command with its argument, which is the token after it (or another
	// command with its own argument, for a command with values, see evaluateTokens()), and the curly brackets after that
	if (start >= tokens.size()) return start;
	auto closing = [&](size_t open) {
		int depth = 0;
		for (size_t i = open; i < tokens.size(); i++) {
			if (tokens[i] == "{") depth++;
			else if (tokens[i] == "}" && --depth == 0) return i + 1;
		}
		return tokens.size();
	};
	if (tokens[start] == "{") return closing(start);
	if (!isCommandToken(tokens[start])) return start + 1;
	CommandSpec spec = commandSpec(tokens[start]);
	// (empty curly brackets after a command that takes nothing are its arguments, none, see CommandSpec::takesNothing)
	if (spec.takesNothing) return (start + 2 < tokens.size() && tokens[start+1] == "{" && tokens[start+2] == "}" ? start + 3 : start + 1);
	// a command that takes the rest takes everything up to the curly bracket that closes what it is in, or to the end, unless
	// its arguments are in curly brackets right after it (see CommandSpec::takesRest, e.g. \print \and \equal {\x 3} \less {\x 5})
	if (spec.takesRest && start + 1 < tokens.size() && tokens[start+1] != "{") {
		int depth = 0;
		for (size_t i = start + 1; i < tokens.size(); i++) {
			if (tokens[i] == "{") depth++;
			else if (tokens[i] == "}" && --depth < 0) return i;
		}
		return tokens.size();
	}
	size_t end = start + 1;
	if (end < tokens.size() && tokens[end] != "{" && tokens[end] != "}") {
		bool nested = (spec.args == ArgsMode::values && isCommandToken(tokens[end]) && !commandSpec(tokens[end]).takesNothing);
		end = (nested ? expressionEnd(tokens, end) : end + 1);
		if (nested) return end;
	}
	if (end < tokens.size() && tokens[end] == "{") end = closing(end);
	return end;
}

//--------------------------------------------------------------
CmdOutput Session::takeLineArgs(std::vector<std::string>& tokens, size_t first, const std::string& command, bool& grouped,
		std::vector<TokenPos>* positions)
{
	// the arguments of a command at the start of a line: a line without curly brackets gives all its values to its command (the one
	// exception of the language, e.g. \print "foo" "bar"), and a line with them follows the rule of the arguments of any command, as
	// evaluateTokens() collects them inside a line: one argument (a value, a name, or a command with its own arguments), the items in
	// curly brackets, or one argument followed by curly brackets (e.g. \print {"foo" "bar"}, or \print \random {1 6}), whose curly
	// brackets only group them, so they are dropped; anything after them is an error, as it is not an argument of the command
	grouped = false;
	if (std::none_of(tokens.begin() + std::min(first, tokens.size()), tokens.end(),
				[](const std::string& t) { return t == "{" || t == "}"; })) return CmdOutput();
	auto dropGroup = [&](size_t open) {
		size_t end = expressionEnd(tokens, open);
		if (end <= open + 1 || tokens[end-1] != "}") return end;
		// (the places of the tokens follow them, see TokenPos)
		if (positions != nullptr && positions->size() == tokens.size()) {
			positions->erase(positions->begin() + end - 1);
			positions->erase(positions->begin() + open);
		}
		tokens.erase(tokens.begin() + end - 1);
		tokens.erase(tokens.begin() + open);
		grouped = true;
		return end - 2;
	};
	size_t end = first;
	if (first < tokens.size()) {
		if (tokens[first] == "{") end = dropGroup(first);
		else {
			end = expressionEnd(tokens, first);
			if (end < tokens.size() && tokens[end] == "{") end = dropGroup(end);
		}
	}
	if (end < tokens.size()) {
		return genErrorAt(tokens[end], command + ": " + tokens[end] + " is left after its arguments; in a line with curly brackets, a command "
				"takes one argument, curly brackets, or one argument and curly brackets, e.g. " + command + " {1 2 3}");
	}
	return CmdOutput();
}

//--------------------------------------------------------------
CmdOutput Session::argIndexValue(const std::string& token, int lineNum, int numLines)
{
	// $[x], one token as it is written (see tokenizeLine()), is the argument at the index x of the function it is in, as \arg {x}
	// gives it, with x evaluated as any argument (e.g. $[\add \i 1]), and its value takes its place among the arguments
	std::vector<std::string> tokens = {"\\arg", "{"};
	for (std::string& t : tokenizeLine(token.substr(2, token.size() - 3))) tokens.push_back(std::move(t));
	tokens.push_back("}");
	return evalArgs(std::move(tokens), lineNum, numLines);
}

//--------------------------------------------------------------
bool Session::writtenWithoutBrackets(const std::string& line)
{
	// whether a line is written without curly brackets, outside its strings, so that its command takes all of it (see takeLineArgs())
	int quoteDepth = 0;
	bool inQuotes = false;
	for (size_t q = 0; q < line.size(); q++) {
		if (line[q] == '"') inQuotes = stepQuotes(line, q, quoteDepth);
		else if (!inQuotes && (line[q] == '{' || line[q] == '}')) return false;
	}
	return true;
}

//--------------------------------------------------------------
CmdOutput Session::checkQuotedStrings(const CmdInput& cmdInput)
{
	// the arguments of the command, as they are written, one expression at a time (see expressionEnd()): a command, with its own
	// arguments, which are its own (e.g. \random {a b}), a name, or a value written in the line, which is a number, a string in
	// double quotes, or true or false, and any other word is an error, as a string is written in quotes (e.g. \print "foo bar")
	const std::vector<std::string>& v = cmdInput.inputVec;
	size_t i = 1;
	while (i < v.size()) {
		size_t end = expressionEnd(v, i);
		const std::string& token = v[i];
		// (and the arguments of a function, $1, $n of \repeat, $ of traverse, $[x], and *\list, and the values they stand for in the
		// lines that run, which are stored values, as a variable holds one: the arguments of the function that runs, and the item of
		// the traverse that runs)
		bool stored = (!functionArgs.empty() && std::find(functionArgs.back().begin(), functionArgs.back().end(), token) != functionArgs.back().end()) ||
				(!runningTraverseItems.empty() && runningTraverseItems.back() == token);
		bool value = (stored || token == "{" || token == "}" || isCommandToken(token) || isQuoted(token) || isFloat(token) ||
				token == "true" || token == "false" || startsWith(token, "$") || startsWith(token, "*\\"));
		if (!value) {
			return genErrorAt(token, token + ": a string is written in double quotes, e.g. " + v[0] + " \"" + token + "\"");
		}
		i = std::max(end, i + 1);
	}
	return CmdOutput();
}

//--------------------------------------------------------------
CmdOutput Session::evaluateName(CmdInput& cmdInput, int lineNum, int numLines)
{
	// the name of a bar, a loop, a function, or a list, written without its backslash, is the name (e.g. \bar intro {...})
	// and an expression in its place gives the name (e.g. \bar \n {...} with \var n 5 is bar 5), one value, without its quotes
	// if it is a string; the expression runs once, when the definition is made, so the name stays (a variable doesn't stand for it)
	std::vector<std::string>& v = cmdInput.inputVec;
	if (v.size() < 2 || !isCommandToken(v[1])) return CmdOutput();
	size_t end = expressionEnd(v, 1);
	std::string definition = v[0].substr(1);
	std::vector<std::string> expression(v.begin() + 1, v.begin() + end);
	std::string written = genStrFromVec(expression);
	CmdOutput value = evalArgs(expression, lineNum, numLines);
	if (value.errorCode == 3) return value;
	if (value.outputVec.size() != 1 || value.outputVec[0].empty()) {
		return genErrorAt(v[1], "the name of " + std::string(definition == "list" ? "a list" : "a " + definition) + " is one value, and " +
				written + " gives " + (value.outputVec.empty() ? "none" : std::to_string(value.outputVec.size()) + " values"));
	}
	std::string name = value.outputVec[0];
	if (isQuoted(name)) name = name.substr(1, name.size() - 2);
	if (name.empty() || name.find_first_of(" \t\n{}") != std::string::npos) {
		return genErrorAt(v[1], written + " gives " + value.outputVec[0] + ", which can't be the name of " +
				std::string(definition == "list" ? "a list" : "a " + definition));
	}
	// the name takes the place of the expression (see TokenPos), from its first token to its last
	std::vector<TokenPos>& places = cmdInput.positions;
	if (places.size() == v.size()) {
		TokenPos span = places[1];
		if (places[end-1].col >= span.col) span.len = places[end-1].col + places[end-1].len - span.col;
		places.erase(places.begin() + 1, places.begin() + end);
		places.insert(places.begin() + 1, span);
	}
	else places.clear();
	v.erase(v.begin() + 1, v.begin() + end);
	v.insert(v.begin() + 1, name);
	return CmdOutput();
}

//--------------------------------------------------------------
CmdOutput Session::prepareArgs(CmdInput& cmdInput, const CommandSpec& spec, int lineNum, int numLines)
{
	// evaluates the arguments of a command, according to its mode (see CommandSpec), before parseCommand() runs its code
	// the arguments of a command inside a line have been evaluated already (see evaluateTokens())
	// and a line of a bar definition that starts with a command is not evaluated (melodic lines are evaluated in parseMelodicLine())
	// (in a bar, a melodic line, of an instrument, is read by the parser of melodic lines, and other commands, e.g. \print, as anywhere)
	if (cmdInput.argsEvaluated || cmdInput.inputVec.size() < 2) return CmdOutput();
	if (cmdInput.isMainCmd && parsingBar) {
		const std::string& first = cmdInput.inputVec[0];
		if (commandHandler(first) == nullptr || nameKind(first.substr(0, first.find('.'))) == NameKind::instrument) return CmdOutput();
		static const std::vector<std::string> barCommands = {"\\time", "\\tempo", "\\beatat", "\\clef", "\\ottava", "\\ott", "\\tuplet", "\\tup"};
		if (std::find(barCommands.begin(), barCommands.end(), first) != barCommands.end()) return CmdOutput();
	}
	if (spec.evaluatesName) return evaluateName(cmdInput, lineNum, numLines);
	if (spec.args == ArgsMode::raw) return CmdOutput();
	// the arguments of a command at the start of a line (see takeLineArgs()), unless the command declares a shape, which checks its
	// curly brackets itself (see checkArgsShape())
	if (spec.shape == ArgsShape::any && !cmdInput.writtenWithoutBrackets) {
		bool grouped = false;
		CmdOutput taken = takeLineArgs(cmdInput.inputVec, 1, cmdInput.inputVec[0], grouped, &cmdInput.positions);
		if (taken.errorCode == 3) return taken;
		if (grouped) cmdInput.hasBrackets = true;
	}
	// strings written in quotes, for a command that takes them so (see CommandSpec::quotedStrings)
	if (spec.quotedStrings) {
		CmdOutput words = checkQuotedStrings(cmdInput);
		if (words.errorCode == 3) return words;
	}
	// with values, all the arguments are evaluated (a name that has no value of its own stands for itself, see nameKinds())
	std::vector<std::string> args(std::make_move_iterator(cmdInput.inputVec.begin()+1), std::make_move_iterator(cmdInput.inputVec.end()));
	cmdInput.inputVec.resize(1);
	// the places of the arguments go with them, and come back as the places of their values (see TokenPos)
	std::vector<TokenPos> argPositions;
	if (cmdInput.positions.size() == args.size() + 1) argPositions.assign(cmdInput.positions.begin() + 1, cmdInput.positions.end());
	if (!cmdInput.positions.empty()) cmdInput.positions.resize(1);
	CmdOutput evaluated = evalArgs(std::move(args), lineNum, numLines, std::move(argPositions));
	if (evaluated.errorCode == 3) return evaluated;
	cmdInput.inputVec.insert(cmdInput.inputVec.end(), std::make_move_iterator(evaluated.outputVec.begin()), std::make_move_iterator(evaluated.outputVec.end()));
	if (cmdInput.positions.size() == 1 && evaluated.outputPos.size() == evaluated.outputVec.size()) {
		cmdInput.positions.insert(cmdInput.positions.end(), evaluated.outputPos.begin(), evaluated.outputPos.end());
	}
	else cmdInput.positions.clear();
	cmdInput.argsEvaluated = true;
	return CmdOutput();
}

//--------------------------------------------------------------
CmdOutput Session::parseCommand(CmdInput cmdInput, int lineNum, int numLines)
{
	// the command that runs, whose tokens name the cause of an error (see setErrorTarget())
	struct ContextGuard {
		ContextGuard(const CmdInput* in) { commandContexts.push_back(in); }
		~ContextGuard() { commandContexts.pop_back(); }
	} contextGuard(&cmdInput);
	// a chain of names stands for the name it leads to, e.g. \waves.1.rec for \wave1.rec (see resolveChain())
	if (!cmdInput.inputVec.empty() && cmdInput.inputVec[0].find('.') != std::string::npos) {
		std::string chainError;
		std::string resolved = resolveChain(cmdInput.inputVec[0], chainError);
		if (!chainError.empty()) return genErrorAt(cmdInput.inputVec[0], chainError);
		cmdInput.inputVec[0] = std::move(resolved);
	}
	// the arguments arrive prepared for the mode of the command (see CommandSpec), and the handlers of the commands follow
	// (its signature is looked up once, for its arguments and for their shape)
	const CommandSpec spec = commandSpec(cmdInput.inputVec[0]);
	CmdOutput prepared = prepareArgs(cmdInput, spec, lineNum, numLines);
	if (prepared.errorCode == 3) return prepared;
	// the shape of the arguments, of the commands and methods that declare one (see ArgsShape)
	ArgsShape shape = spec.shape;
	if (shape != ArgsShape::any) {
		CmdOutput shaped = checkArgsShape(cmdInput, shape);
		if (shaped.errorCode == 3) return shaped;
	}

	// the handler of the command (see commandHandler()), then a variable definition (e.g. x = 5)
	// and then the names defined in a session (instruments, bars and loops, functions, etc.)
	CommandHandler handler = commandHandler(cmdInput.inputVec[0]);
	if (handler != nullptr) {
		CmdOutput output = (this->*handler)(cmdInput, lineNum, numLines);
		if (output.errorCode == 3 && errorHint.empty()) {
			errorHint = cmdInput.inputVec[0];
			if (errorCause.empty()) setErrorTarget("");
		}
		return output;
	}
	// (a melodic line of a rhythm staff can start with a hold, =, which is an error of its own, see translateSteps())
	if (cmdInput.inputVec.size() >= 2 && cmdInput.inputVec[1].compare("=") == 0 &&
			nameKind(cmdInput.inputVec[0].substr(0, cmdInput.inputVec[0].find('.'))) != NameKind::instrument) {
		return genError("a variable is defined, and given a value, with \\var, e.g. \\var x 5, or \\var s \"foo\"");
	}
	// a name defined in a session goes to the dispatcher of its kind (see nameKind()), which returns a pair of whether it handled it and its output
	std::string name = cmdInput.inputVec[0].substr(0, cmdInput.inputVec[0].find('.'));
	// a name that has no value of its own (an instrument, a group, an OSC client or server), inside a line, without a method
	// and with nothing after it, stands for itself, as a variable stands for its value (see nameKinds())
	const NameKindEntry* entry = nameKindEntry(nameKind(name));
	if (!cmdInput.isMainCmd && cmdInput.inputVec.size() == 1 && cmdInput.inputVec[0].find('.') == std::string::npos && entry != nullptr && entry->standsForItself) {
		return genOutput(cmdInput.inputVec[0]);
	}
	std::pair<bool, CmdOutput> p = std::make_pair(false, CmdOutput());
	if (entry != nullptr) p = entry->dispatch(*this, cmdInput, lineNum, numLines);
	if (p.first) {
		// an error of a name (e.g. of a method of a bar or of a variable) is of the name with its method, as an error of a command is
		if (p.second.errorCode == 3 && errorHint.empty()) {
			errorHint = cmdInput.inputVec[0];
			if (errorCause.empty()) setErrorTarget("");
		}
		return std::move(p.second);
	}
	if (errorHint.empty()) errorHint = cmdInput.inputVec[0];
	return genErrorAt(cmdInput.inputVec[0], cmdInput.inputVec[0] + ": unknown command");
}

//--------------------------------------------------------------
const std::map<std::string, std::vector<std::string>>& Session::melodicKeywords()
{
	static const std::map<std::string, std::vector<std::string>> keywords = {
		{"\\apply", {"norests", "wrap"}},
		{"\\expand", expandWords()},
		{"\\arp", arpeggioDirections()},
		{"\\arpeggio", arpeggioDirections()},
	};
	return keywords;
}

//--------------------------------------------------------------
const std::unordered_map<std::string, Session::CommandEntry>& Session::commandTable()
{
	// every command of LiveLily: its name, its handler, its signature (the mode of its arguments, and whether it takes none, see CommandSpec)
	// and whether it also takes methods (e.g. \insts.init), with the handler of the name before the dot
	// e.g. {"\\numinsts", {&Session::cmdNuminsts, {ArgsMode::values, true}}} for a command with values that takes no arguments
	// a handler can be shared by more names (e.g. \tuplet and \tup), and it can tell them apart by cmdInput.inputVec[0]
	static const std::unordered_map<std::string, CommandEntry> commands = {
		// commands that store or read their arguments as they are written, or evaluate them themselves
		{"\\insts", {&Session::cmdInsts, {ArgsMode::raw}, true}},
		{"\\bar", {&Session::cmdBar, {ArgsMode::raw, false, false, ArgsShape::any, true}}},
		{"\\bars", {&Session::cmdBars, {ArgsMode::raw, false, false, ArgsShape::any, true}}},
		{"\\loop", {&Session::cmdLoop, {ArgsMode::raw, false, false, ArgsShape::any, true}}},
		{"\\if", {&Session::cmdIf, {ArgsMode::raw}}},
		{"\\elseif", {&Session::cmdIf, {ArgsMode::raw}}},
		{"\\else", {&Session::cmdIf, {ArgsMode::raw}}},
		{"\\then", {&Session::cmdIf, {ArgsMode::raw}}},
		{"\\equal", {&Session::cmdCompare, {ArgsMode::values}}},
		{"\\greater", {&Session::cmdCompare, {ArgsMode::values}}},
		{"\\less", {&Session::cmdCompare, {ArgsMode::values}}},
		{"\\startswith", {&Session::cmdCompare, {ArgsMode::values}}},
		{"\\endswith", {&Session::cmdCompare, {ArgsMode::values}}},
		{"\\repeat", {&Session::cmdRepeat, {ArgsMode::raw}}},
		{"\\break", {&Session::cmdBreak, {ArgsMode::values}}},
		{"\\continue", {&Session::cmdContinue, {ArgsMode::values, true}}},
		{"\\group", {&Session::cmdGroup, {ArgsMode::raw}}},
		{"\\function", {&Session::cmdFunction, {ArgsMode::raw, false, false, ArgsShape::any, true}}},
		{"\\help", {&Session::cmdHelp, {ArgsMode::raw}}},
		{"\\commands", {&Session::cmdCommands, {ArgsMode::raw}}},
		{"\\merge", {&Session::cmdMerge, {ArgsMode::raw}}},
		{"\\unmerge", {&Session::cmdMerge, {ArgsMode::raw}}},
		{"\\apply", {&Session::cmdApply, {ArgsMode::raw}}},
		{"\\list", {&Session::cmdList, {ArgsMode::raw, false, false, ArgsShape::any, true}}},
		// commands with values (on, off, numbers, notes, etc.)
		{"\\print", {&Session::cmdPrint, {ArgsMode::values, false, false, ArgsShape::any, false, true}}},
		{"\\transpose", {&Session::cmdTranspose, {ArgsMode::values}}},
		{"\\euclide", {&Session::cmdEuclide, {ArgsMode::values}}},
		{"\\accoffset", {&Session::cmdAccoffset, {ArgsMode::values}}},
		{"\\active", {&Session::cmdActive, {ArgsMode::values, true}}},
		{"\\inactive", {&Session::cmdInactive, {ArgsMode::values, true}}},
		{"\\buffersize", {&Session::cmdBuffersize, {ArgsMode::values}}},
		{"\\clicktrack", {&Session::cmdClicktrack, {ArgsMode::values}, true}},
		{"\\sndfont", {&Session::cmdSndfont, {ArgsMode::values}, true}},
		{"\\trill", {&Session::cmdTrill, {ArgsMode::values}, true}},
		{"\\closeserialport", {&Session::cmdCloseserialport, {ArgsMode::values, true}}},
		{"\\cursor", {&Session::cmdCursor, {ArgsMode::values}}},
		{"\\framerate", {&Session::cmdFramerate, {ArgsMode::values}}},
		{"\\inchannels", {&Session::cmdInchannels, {ArgsMode::values}}},
		{"\\outchannels", {&Session::cmdOutchannels, {ArgsMode::values}}},
		{"\\nchannels", {&Session::cmdNchannels, {ArgsMode::values}}},
		{"\\listaudiodev", {&Session::cmdListaudiodev, {ArgsMode::values, true}}},
		{"\\listmidiports", {&Session::cmdListmidiports, {ArgsMode::values, true}}},
		{"\\listserialports", {&Session::cmdListserialports, {ArgsMode::values, true}}},
		{"\\midiclock", {&Session::cmdMidiclock, {ArgsMode::values}}},
		{"\\ppqn", {&Session::cmdPpqn, {ArgsMode::values}}},
		{"\\samplerate", {&Session::cmdSamplerate, {ArgsMode::values}}},
		{"\\tune", {&Session::cmdTune, {ArgsMode::values}}},
		// commands that return values inside other commands
		{"\\mtol", {&Session::cmdMtol, {ArgsMode::values}}},
		{"\\ltom", {&Session::cmdLtom, {ArgsMode::values}}},
		{"\\round", {&Session::cmdRound, {ArgsMode::values}}},
		{"\\note", {&Session::cmdNote, {ArgsMode::values}}},
		{"\\mstohz", {&Session::cmdMsHz, {ArgsMode::values}}},
		{"\\hztoms", {&Session::cmdMsHz, {ArgsMode::values}}},
		{"\\map", {&Session::cmdMap, {ArgsMode::values, false, false, ArgsShape::nameThenList}}},
		{"\\rand", {&Session::cmdRandom, {ArgsMode::values}}},
		{"\\random", {&Session::cmdRandom, {ArgsMode::values}}},
		{"\\barnum", {&Session::cmdBarnum, {ArgsMode::values, true}}},
		{"\\beatcount", {&Session::cmdBeatcount, {ArgsMode::values, true}}},
		{"\\mouse", {&Session::cmdMouse, {ArgsMode::values, true}}},
		{"\\mousex", {&Session::cmdMousex, {ArgsMode::values, true}}},
		{"\\mousey", {&Session::cmdMousey, {ArgsMode::values, true}}},
		{"\\expand", {&Session::cmdExpand, {ArgsMode::values}}},
		{"\\system", {&Session::cmdSystem, {ArgsMode::values}}},
		{"\\pystr", {&Session::cmdPystr, {ArgsMode::values}}},
		// \remaining takes the name of a bar, as it is written
		{"\\remaining", {&Session::cmdRemaining, {ArgsMode::raw}}},
		// commands inside bars (\time, \tempo, and \beatat start a line of a bar, which is not evaluated, see parseCommand())
		{"\\time", {&Session::cmdTime, {ArgsMode::values}}},
		{"\\tempo", {&Session::cmdTempo, {ArgsMode::values}}},
		{"\\beatat", {&Session::cmdBeatat, {ArgsMode::values}}},
		{"\\clef", {&Session::cmdClef, {ArgsMode::values}}},
		{"\\ottava", {&Session::cmdOttava, {ArgsMode::values}}},
		{"\\ott", {&Session::cmdOttava, {ArgsMode::values}}},
		{"\\tuplet", {&Session::cmdTuplet, {ArgsMode::values}}},
		{"\\tup", {&Session::cmdTuplet, {ArgsMode::values}}},
		{"\\cluster", {&Session::cmdCluster, {ArgsMode::values}, true}},
		{"\\arpeggio", {&Session::cmdArpeggio, {ArgsMode::values}}},
		{"\\monitor", {&Session::cmdMonitor, {ArgsMode::raw}, true}},
		{"\\arp", {&Session::cmdArpeggio, {ArgsMode::values}}},
		// commands of playback and state, with instrument names, or values
		{"\\mute", {&Session::cmdMute, {ArgsMode::values}}},
		{"\\all", {&Session::cmdAll, {ArgsMode::values, true}}},
		{"\\unmute", {&Session::cmdUnmute, {ArgsMode::values}}},
		{"\\solo", {&Session::cmdSolo, {ArgsMode::values}}},
		{"\\mutenow", {&Session::cmdMutenow, {ArgsMode::values}}},
		{"\\unmutenow", {&Session::cmdUnmutenow, {ArgsMode::values}}},
		{"\\solonow", {&Session::cmdSolonow, {ArgsMode::values}}},
		{"\\instorder", {&Session::cmdInstorder, {ArgsMode::values}}},
		{"\\score", {&Session::cmdScore, {ArgsMode::values}, true}},
		{"\\editor", {&Session::cmdEditor, {ArgsMode::values}, true}},
		{"\\notedur", {&Session::cmdNotedur, {ArgsMode::values}, true}},
		// commands of input and output (OSC, serial, MIDI, audio devices, and the languages of a pane)
		{"\\osc", {&Session::cmdOsc, {ArgsMode::values}}},
		{"\\oscclient", {&Session::cmdOsc, {ArgsMode::values}}},
		{"\\oscserver", {&Session::cmdOscserver, {ArgsMode::values}}},
		// a name, and then the rest as a list (see ArgsShape)
		{"\\ugen", {&Session::cmdUgen, {ArgsMode::values, false, false, ArgsShape::nameThenList}}},
		{"\\env", {&Session::cmdEnv, {ArgsMode::values, false, false, ArgsShape::nameThenList}}},
		{"\\table", {&Session::cmdTable, {ArgsMode::values, false, false, ArgsShape::nameThenList}}},
		{"\\fromosc", {&Session::cmdFromosc, {ArgsMode::values}}},
		{"\\sendkeys", {&Session::cmdSendkeys, {ArgsMode::values}}},
		{"\\sendlines", {&Session::cmdSendlines, {ArgsMode::values}}},
		{"\\serialprint", {&Session::cmdSerialprint, {ArgsMode::values}}},
		{"\\serialwrite", {&Session::cmdSerialwrite, {ArgsMode::values}}},
		{"\\openserialport", {&Session::cmdOpenserialport, {ArgsMode::values}}},
		{"\\openmidiport", {&Session::cmdOpenmidiport, {ArgsMode::values}}},
		{"\\openinmidiport", {&Session::cmdOpeninmidiport, {ArgsMode::values}}},
		// \shellbind takes the code to bind as it is written, so a function or a command in it runs only when its keys are pressed
		{"\\shellbind", {&Session::cmdShellbind, {ArgsMode::raw}}},
		// \variable takes its name as it is written, and evaluates its value itself (see cmdVariable())
		{"\\variable", {&Session::cmdVariable, {ArgsMode::raw}}},
		{"\\var", {&Session::cmdVariable, {ArgsMode::raw}}},
		// \global name [value]: inside a function, the global variable of that name (see cmdGlobal())
		{"\\global", {&Session::cmdGlobal, {ArgsMode::raw}}},
		// \import and \from take the names of files and of functions as they are written (see cmdImport())
		{"\\import", {&Session::cmdImport, {ArgsMode::raw}}},
		{"\\scope", {&Session::cmdScope, {ArgsMode::values}, true}},
		{"\\after", {&Session::cmdAfter, {ArgsMode::raw}}},
		{"\\reload", {&Session::cmdReload, {ArgsMode::raw}}},
		// \eval runs the code of a string (see cmdEval())
		{"\\eval", {&Session::cmdEval, {ArgsMode::raw}}},
		{"\\from", {&Session::cmdFrom, {ArgsMode::raw}}},
		{"\\paths", {&Session::cmdPaths, {ArgsMode::values}, true}},
		// the arithmetic, of everything written after it in a line (see CommandSpec::takesRest)
		{"\\add", {&Session::cmdArithmetic, {ArgsMode::values, false, true}}},
		{"\\subtract", {&Session::cmdArithmetic, {ArgsMode::values, false, true}}},
		{"\\sub", {&Session::cmdArithmetic, {ArgsMode::values, false, true}}},
		{"\\multiply", {&Session::cmdArithmetic, {ArgsMode::values, false, true}}},
		{"\\mult", {&Session::cmdArithmetic, {ArgsMode::values, false, true}}},
		{"\\divide", {&Session::cmdArithmetic, {ArgsMode::values, false, true}}},
		{"\\div", {&Session::cmdArithmetic, {ArgsMode::values, false, true}}},
		{"\\modulo", {&Session::cmdArithmetic, {ArgsMode::values, false, true}}},
		{"\\mod", {&Session::cmdArithmetic, {ArgsMode::values, false, true}}},
		// they take everything written after them in a line, or the items in the curly brackets after them, as the arithmetic
		{"\\min", {&Session::cmdMinMax, {ArgsMode::values, false, true}}},
		{"\\max", {&Session::cmdMinMax, {ArgsMode::values, false, true}}},
		{"\\abs", {&Session::cmdAbs, {ArgsMode::values, false, true}}},
		{"\\wait", {&Session::cmdWait, {ArgsMode::values}}},
		// the logic, and the bitwise operations, of everything written after them in a line, as the arithmetic (see cmdLogic())
		// \arg x, the argument at an index, which $[x] is written as (see rewriteArgIndexes())
		{"\\arg", {&Session::cmdArg, {ArgsMode::values}}},
		{"\\and", {&Session::cmdLogic, {ArgsMode::values, false, true}}},
		// \not and \bitnot take one value, the item after them, as most commands do, so they can be values of \and and the others
		{"\\not", {&Session::cmdLogic, {ArgsMode::values}}},
		{"\\bitnot", {&Session::cmdLogic, {ArgsMode::values}}},
		{"\\or", {&Session::cmdLogic, {ArgsMode::values, false, true}}},
		{"\\xor", {&Session::cmdLogic, {ArgsMode::values, false, true}}},
		{"\\bitand", {&Session::cmdLogic, {ArgsMode::values, false, true}}},
		{"\\bitor", {&Session::cmdLogic, {ArgsMode::values, false, true}}},
		{"\\bitxor", {&Session::cmdLogic, {ArgsMode::values, false, true}}},
		{"\\bitleft", {&Session::cmdLogic, {ArgsMode::values, false, true}}},
		{"\\bitright", {&Session::cmdLogic, {ArgsMode::values, false, true}}},
		{"\\shellunbind", {&Session::cmdShellunbind, {ArgsMode::raw}}},
		{"\\openoutmidiport", {&Session::cmdOpenoutmidiport, {ArgsMode::values}}},
		{"\\ctlchange", {&Session::cmdCtlchange, {ArgsMode::values}}},
		{"\\pgmchange", {&Session::cmdPgmchange, {ArgsMode::values}}},
		{"\\setaudiodev", {&Session::cmdSetaudiodev, {ArgsMode::values}}},
		{"\\setinaudiodev", {&Session::cmdSetinaudiodev, {ArgsMode::values}}},
		{"\\setoutaudiodev", {&Session::cmdSetoutaudiodev, {ArgsMode::values}}},
		{"\\python", {&Session::cmdPython, {ArgsMode::values}, true}},
		{"\\livelily", {&Session::cmdLivelily, {ArgsMode::values}}},
		{"\\maestro", {&Session::cmdMaestro, {ArgsMode::values}, true}},
		{"\\numinsts", {&Session::cmdNuminsts, {ArgsMode::values, true}}},
		{"\\numpanes", {&Session::cmdNumpanes, {ArgsMode::values, true}}},
		// \return gives the value of the function whose body it is in
		{"\\return", {&Session::cmdReturn, {ArgsMode::values}}}
	};
	return commands;
}

//--------------------------------------------------------------
Session::CommandHandler Session::commandHandler(const std::string& name)
{
	// the handler of a command, by its name, or by the name before the dot, if the command takes methods (see commandTable())
	auto it = commandTable().find(name);
	if (it != commandTable().end()) return it->second.handler;
	size_t dot = name.find('.');
	if (dot != std::string::npos) {
		auto methodIt = commandTable().find(name.substr(0, dot));
		if (methodIt != commandTable().end() && methodIt->second.takesMethods) return methodIt->second.handler;
	}
	return nullptr;
}

//--------------------------------------------------------------
CmdOutput Session::cmdTime(CmdInput& cmdInput, int lineNum, int numLines)
{
	CmdOutput cmdOutput = CmdOutput();
	if (barError) return cmdOutput;
	if (!parsingBar && !parsingBars) {
		return genError("\\time command must be placed inside a bar(s) definition");
	}
	// the rest of the line after the values of the command is parsed after it (see splitBarCommandArgs())
	std::vector<std::string> restOfLine = splitBarCommandArgs(cmdInput);
	if (parsingBars) {
		CmdOutput barsOutput = selectBarOfBarsCommand(cmdInput);
		if (barsOutput.errorCode == 3) return barsOutput;
	}
	if (cmdInput.inputVec.size() > 2) {
		barError = true;
		return genError("\\time command takes one argument only");
	}
	else if (cmdInput.inputVec.size() < 2) {
		barError = true;
		return genError("\\time command needs one arguments");
	}
	int divisionSym = cmdInput.inputVec[1].find("/");
	std::string numeratorStr = cmdInput.inputVec[1].substr(0, divisionSym);
	std::string denominatorStr = cmdInput.inputVec[1].substr(divisionSym+1);
	int numeratorLocal = 0;
	int denominatorLocal = 0;
	if (isNumber(numeratorStr)) {
		numeratorLocal = stoi(numeratorStr);
	}
	else {
		barError = true;
		return genErrorAt(numeratorStr, numeratorStr + " is not an int");
	}
	if (isNumber(denominatorStr)) {
		denominatorLocal = stoi(denominatorStr);
	}
	else {
		barError = true;
		return genErrorAt(denominatorStr, denominatorStr + " is not an int");
	}
	if (numeratorLocal == 0 || denominatorLocal == 0) {
		barError = true;
		return genError("numerator or denominator can't be zero");
	}
	// a \time command must be placed inside a bar definition
	// and the bar index has already been stored, so we can safely query the last bar index
	int bar = getLastBarIndex();
	// a new bar takes the meter and the tempo of the previous bar (see storeNewBar())
	int prevDenominator = (sharedData.denominator.find(bar) != sharedData.denominator.end() ? sharedData.denominator[bar] : denominatorLocal);
	sharedData.numerator[bar] = numeratorLocal;
	sharedData.denominator[bar] = denominatorLocal;
	sharedData.numBeats[bar] = sharedData.numerator[bar] * (MINDUR / sharedData.denominator[bar]);
	// the sequencer counts the beats of the meter with tempoMs, the duration of a beat (the denominator), in ms
	// so it follows the denominator, and the tempo stays the same, as tempo is the duration of the minimum duration (see \tempo)
	// e.g. after a bar of 4/4 with a quarter at 120 BPM, a bar of 5/8 has eighths of 250ms, and not of 500ms
	// a \tempo after \time in the same bar sets them again
	if (sharedData.tempo.find(bar) != sharedData.tempo.end()) {
		sharedData.tempoMs[bar] = sharedData.tempo[bar] * (double)(MINDUR / sharedData.denominator[bar]);
		sharedData.PPQNPerUs[bar] = (uint64_t)(sharedData.tempoMs[bar] / (float)sharedData.PPQN) * 1000;
		if (prevDenominator != denominatorLocal) {
			// the base of \tempo in beats of the new meter (e.g. a quarter is 2 eighths), if it is a whole number of them
			long scaled = (long)sharedData.BPMMultiplier[bar] * denominatorLocal;
			if (scaled > 0 && scaled % prevDenominator == 0) sharedData.BPMMultiplier[bar] = (int)(scaled / prevDenominator);
			// the values of \beatat of the previous bar are in beats of its meter, so the beats are pulsed one by one
			// until a \beatat in this bar sets them (e.g. \beatat 4. 4 after \time 5/8)
			sharedData.beatAtValues[bar] = {1};
			sharedData.beatAtDifferentThanDivisor[bar] = true;
		}
	}
	if (sharedData.BPMMultiplier.find(bar) == sharedData.BPMMultiplier.end()) {
		sharedData.BPMMultiplier[bar] = 1;
		sharedData.beatAtValues[bar] = {1};
		sharedData.beatAtDifferentThanDivisor[bar] = true;
	}
	for (auto it = sharedData.instruments.begin(); it != sharedData.instruments.end(); ++it) {
		it->second.setMeter(bar, sharedData.numerator[bar],
				sharedData.denominator[bar], sharedData.numBeats[bar]);
		//if (it->second.sendToPart) {
		//	sendBarIndexBeatMeterToPart(it->first, bar);
		//}
		OscMessage m;
		m.setAddress("/time");
		m.addIntArg(bar);
		m.addIntArg(sharedData.numerator[bar]);
		m.addIntArg(sharedData.denominator[bar]);
		m.addIntArg(sharedData.numBeats[bar]);
		sendToParts(m, false);
	}
	// store the time information to the barLines string
	int barIndex = getLastLoopIndex();
	//for (int i = 0; i < editors[whichPane].getTabSize()-1; i++) {
	//	sharedData.barLines[sharedData.barsOrdered[barIndex]] += " ";
	//}
	sharedData.barLines[sharedData.barsOrdered[barIndex]] += '\t';
	for (size_t i = 0; i < cmdInput.inputVec.size(); i++) {
		sharedData.barLines[sharedData.barsOrdered[barIndex]] += cmdInput.inputVec[i];
		if (i < cmdInput.inputVec.size()-1) sharedData.barLines[sharedData.barsOrdered[barIndex]] += " ";
	}
	sharedData.barLines[sharedData.barsOrdered[barIndex]] += '\n';
	if (!restOfLine.empty()) {
		std::pair<int, std::string> p = parseString(genStrFromVec(restOfLine), lineNum, numLines);
		if (p.first == 3) return genError(p.second);
	}
	return cmdOutput;
}

//--------------------------------------------------------------
CmdOutput Session::cmdTempo(CmdInput& cmdInput, int lineNum, int numLines)
{
	CmdOutput cmdOutput = CmdOutput();
	if (barError) return cmdOutput;
	if (!parsingBar && !parsingBars) {
		return genError("\\tempo command must be placed inside a bar(s) definition");
	}
	// the rest of the line after the values of the command is parsed after it (see splitBarCommandArgs())
	std::vector<std::string> restOfLine = splitBarCommandArgs(cmdInput);
	if (parsingBars) {
		CmdOutput barsOutput = selectBarOfBarsCommand(cmdInput);
		if (barsOutput.errorCode == 3) return barsOutput;
	}
	if (cmdInput.inputVec.size() > 4) {
		barError = true;
		return genError("\\tempo command takes maximum three arguments");
	}
	if (cmdInput.inputVec.size() < 2) {
		barError = true;
		return genError("\\tempo command needs at least one argument");
	}
	// a duration and = without a tempo (e.g. \tempo 4 =), or two values without = (e.g. \tempo 4 120)
	if (cmdInput.inputVec.size() == 3) {
		barError = true;
		return genError("\\tempo command takes either \"tempo\" or \"duration = tempo\" as argument");
	}
	// a \tempo command must be placed inside a bar definition
	// and the bar index has already been stored, so we can safely query the last bar index
	int bar = getLastBarIndex();
	if (cmdInput.inputVec.size() == 4) {
		if (cmdInput.inputVec[2].compare("=") != 0) {
			barError = true;
			return genError("\\tempo command takes either \"tempo\" or \"duration = tempo\" as argument");
		}
		else {
			std::pair<int, std::string> err = getBaseDurError(cmdInput.inputVec[1]);
			if (err.first > 0) {
				barError = true;
				return genError(err.second);
			}
			if (!isNumber(cmdInput.inputVec[3])) {
				barError = true;
				return genErrorAt(cmdInput.inputVec[3], cmdInput.inputVec[3] + " is not a number");
			}
			int tempoVal = stoi(cmdInput.inputVec[3]);
			if (tempoVal <= 0) {
				barError = true;
				return genErrorAt(cmdInput.inputVec[3], "the tempo must be greater than 0, not " + cmdInput.inputVec[3]);
			}
			sharedData.BPMMultiplier[bar] = getBaseDurValue(cmdInput.inputVec[1], sharedData.denominator[bar]);
			sharedData.beatAtValues[bar] = {sharedData.BPMMultiplier[bar]};
			sharedData.beatAtDifferentThanDivisor[bar] = true;
			sharedData.BPMTempi[bar] = tempoVal;
			// the tempo of the minimum duration, from the length of the unit of the tempo in it (e.g. 96 for 4.), with its dots
			// and the duration of a beat of the meter (BPMMultiplier is a whole number of beats, for the beats of the bar, see \beatat
			// so it can't be the length of the unit, e.g. 4. in 3/4 is a beat and a half)
			const std::string& unit = cmdInput.inputVec[1];
			int unitBase = stoi(unit.substr(0, unit.find('.')));
			int numDots = (int)std::count(unit.begin(), unit.end(), '.');
			double unitTicks = ((double)MINDUR / unitBase) * (2.0 - 1.0 / (double)(1 << numDots));
			sharedData.tempo[bar] = 60000.0 / ((double)sharedData.BPMTempi[bar] * unitTicks);
			sharedData.tempoMs[bar] = sharedData.tempo[bar] * (MINDUR / sharedData.denominator[bar]);
			// get the usec duration of the PPQM
			sharedData.PPQNPerUs[bar] = (uint64_t)(sharedData.tempoMs[bar] / (float)sharedData.PPQN) * 1000;
			if (cmdInput.inputVec[1].find(".") != std::string::npos) {
				sharedData.tempoBaseForScore[bar] = stoi(cmdInput.inputVec[1].substr(0, cmdInput.inputVec[1].find(".")));
				sharedData.BPMDisplayHasDot[bar] = true;
			}
			else {
				sharedData.tempoBaseForScore[bar] = stoi(cmdInput.inputVec[1]);
				sharedData.BPMDisplayHasDot[bar] = false;
			}
		}
	}
	else {
		if (isNumber(cmdInput.inputVec[1])) {
			int tempoVal = stoi(cmdInput.inputVec[1]);
			if (tempoVal <= 0) {
				barError = true;
				return genErrorAt(cmdInput.inputVec[1], "the tempo must be greater than 0, not " + cmdInput.inputVec[1]);
			}
			sharedData.BPMTempi[bar] = tempoVal;
			// convert BPM to ms
			sharedData.tempoMs[bar] = 1000.0 / ((float)sharedData.BPMTempi[bar] / 60.0);
			// get the tempo of the minimum duration
			sharedData.tempo[bar] = sharedData.tempoMs[bar] / (MINDUR / sharedData.denominator[bar]);
			// get the usec duration of the PPQM
			sharedData.PPQNPerUs[bar] = (uint64_t)(sharedData.tempoMs[bar] / (float)sharedData.PPQN) * 1000;
			sharedData.BPMMultiplier[bar] = 1;
			sharedData.beatAtValues[bar] = {1};
			sharedData.beatAtDifferentThanDivisor[bar] = true;
			sharedData.tempoBaseForScore[bar] = 4;
			sharedData.BPMDisplayHasDot[bar] = false;
		}
		else {
			barError = true;
			return genErrorAt(cmdInput.inputVec[1], cmdInput.inputVec[1] + " is not a number");
		}
	}
	// store the tempo information to the barLines string
	int barIndex = getLastLoopIndex();
	//for (int i = 0; i < editors[whichPane].getTabSize()-1; i++) {
	//	sharedData.barLines[sharedData.barsOrdered[barIndex]] += " ";
	//}
	sharedData.barLines[sharedData.barsOrdered[barIndex]] += '\t';
	for (size_t i = 0; i < cmdInput.inputVec.size(); i++) {
		sharedData.barLines[sharedData.barsOrdered[barIndex]] += cmdInput.inputVec[i];
		if (i < cmdInput.inputVec.size()-1) sharedData.barLines[sharedData.barsOrdered[barIndex]] += " ";
	}
	sharedData.barLines[sharedData.barsOrdered[barIndex]] += '\n';
	if (!restOfLine.empty()) {
		std::pair<int, std::string> p = parseString(genStrFromVec(restOfLine), lineNum, numLines);
		if (p.first == 3) return genError(p.second);
	}
	return cmdOutput;
}

//--------------------------------------------------------------
CmdOutput Session::cmdBeatat(CmdInput& cmdInput, int lineNum, int numLines)
{
	CmdOutput cmdOutput = CmdOutput();
	if (barError) return cmdOutput;
	if (!parsingBar && !parsingBars) {
		return genError("\\beatat command must be placed inside a bar(s) definition");
	}
	// the rest of the line after the values of the command is parsed after it (see splitBarCommandArgs())
	std::vector<std::string> restOfLine = splitBarCommandArgs(cmdInput);
	if (parsingBars) {
		CmdOutput barsOutput = selectBarOfBarsCommand(cmdInput);
		if (barsOutput.errorCode == 3) return barsOutput;
	}
	if (cmdInput.inputVec.size() == 1) {
		barError = true;
		return genError("\\beatat command takes at least one argument");
	}
	int bar = getLastBarIndex();
	// the values are collected first and stored only if they are all valid
	// so that an error doesn't leave the bar with some of the new values and some of the old ones
	// they replace any values set earlier (e.g. by \tempo), and they don't assume that there are such values
	std::vector<int> beatAtVals;
	for (size_t i = 1; i < cmdInput.inputVec.size(); i++) {
		std::pair<int, std::string> err = getBaseDurError(cmdInput.inputVec[i]);
		if (err.first > 0) {
			barError = true;
			return genError(err.second);
		}
		beatAtVals.push_back(getBaseDurValue(cmdInput.inputVec[i], sharedData.denominator[bar]));
	}
	sharedData.beatAtValues[bar] = beatAtVals;
	sharedData.beatAtDifferentThanDivisor[bar] = true;
	// store the beatat information to the barLines string
	int barIndex = getLastLoopIndex();
	//for (int i = 0; i < editors[whichPane].getTabSize()-1; i++) {
	//	sharedData.barLines[sharedData.barsOrdered[barIndex]] += " ";
	//}
	sharedData.barLines[sharedData.barsOrdered[barIndex]] += '\t';
	for (size_t i = 0; i < cmdInput.inputVec.size(); i++) {
		if (i > 0) sharedData.barLines[sharedData.barsOrdered[barIndex]] += " ";
		sharedData.barLines[sharedData.barsOrdered[barIndex]] += cmdInput.inputVec[i];
	}
	sharedData.barLines[sharedData.barsOrdered[barIndex]] += '\n';
	if (!restOfLine.empty()) {
		std::pair<int, std::string> p = parseString(genStrFromVec(restOfLine), lineNum, numLines);
		if (p.first == 3) return genError(p.second);
	}
	return cmdOutput;
}

//--------------------------------------------------------------
CmdOutput Session::cmdTuplet(CmdInput& cmdInput, int lineNum, int numLines)
{
	CmdOutput cmdOutput = CmdOutput();
	if (cmdInput.isMainCmd) {
		return genError("stray tuplet");
	}
	// a tuplet is part of a melodic line, so it can only be written inside a bar
	if (!parsingBar && !parsingBars) {
		return genError("a tuplet can only be written inside a bar");
	}
	if (cmdInput.inputVec.size() < 2) {
		return genError("\\tuplet takes its ratio, and its notes in curly brackets, e.g. \\tuplet 3/2 { c8 d e }");
	}
	if (!cmdInput.hasBrackets) {
		return genError("the notes of a tuplet are written in curly brackets after its ratio, e.g. \\tuplet 3/2 { c8 d e }");
	}
	std::pair<int, int> ratio = tupletRatio(cmdInput.inputVec[1]);
	if (ratio.first == 0) {
		return genErrorAt(cmdInput.inputVec[1], "badly formatted tuplet ratio " + cmdInput.inputVec[1] + ", it must be two numbers greater than zero, e.g. 3/2");
	}
	// the tuplet stays in the melodic line as it is, with its notes inside curly brackets (e.g. \tuplet 3/2 { c8 d e })
	// and parseMelodicLine() determines which notes it includes, so tuplets can be nested to any depth
	// the notes inside the brackets have already been expanded (e.g. a variable or another tuplet)
	cmdOutput.outputVec.push_back(cmdInput.inputVec[0]);
	cmdOutput.outputVec.push_back(cmdInput.inputVec[1]);
	cmdOutput.outputVec.push_back("{");
	cmdOutput.outputVec.insert(cmdOutput.outputVec.end(), cmdInput.inputVec.begin()+2, cmdInput.inputVec.end());
	cmdOutput.outputVec.push_back("}");
	// the output replaces the tuplet and its arguments, with its curly brackets (see genOutput())
	return cmdOutput;
}

//--------------------------------------------------------------
CmdOutput Session::cmdOttava(CmdInput& cmdInput, int lineNum, int numLines)
{
	CmdOutput cmdOutput = CmdOutput();
	if (cmdInput.isMainCmd || !parsingBar) {
		return genError("stray ottava");
	}
	if (cmdInput.inputVec.size() < 2) {
		return genError("no argument to \\ottava");
	}
	if (cmdInput.afterCmdVec.empty()) {
		return genError("no item to apply \\ottava to");
	}
	std::pair<bool, int> ottava = ottavaValue(cmdInput.inputVec[1]);
	if (!ottava.first) {
		return genErrorAt(cmdInput.inputVec[1], "argument to \\ottava must be a number between -2 and 2, not " + cmdInput.inputVec[1]);
	}
	// the ottava stays in the melodic line as it is, and applies to all the notes after it, until the next \ottava
	// parseMelodicLine() stores it with the notes
	cmdOutput.outputVec.push_back(cmdInput.inputVec[0]);
	cmdOutput.outputVec.push_back(cmdInput.inputVec[1]);
	// the output (the command and its argument) replaces the command and its argument (see genOutput())
	return cmdOutput;
}

//--------------------------------------------------------------
// a note of a chord: its letter and accidentals as written (e.g. ees), its pitch in quarter tones from c (without octave marks, as
// transposeNotesOfToken() counts them), and its octave marks (' counted up and , down)
struct ChordTone {
	std::string name;
	int quarterTones = 0;
	int marks = 0;
};

//--------------------------------------------------------------
// a note at pos (e.g. ees' of ees'-.), with the index after it, or false if there is no note at pos
static bool readChordPitch(const std::string& str, size_t& pos, ChordTone& tone)
{
	static const std::map<char, int> semitones = {{'c', 0}, {'d', 2}, {'e', 4}, {'f', 5}, {'g', 7}, {'a', 9}, {'b', 11}};
	if (pos >= str.size() || semitones.find(str[pos]) == semitones.end()) return false;
	tone.name = std::string(1, str[pos]);
	tone.quarterTones = semitones.at(str[pos]) * 2;
	pos++;
	while (pos + 1 < str.size() && (str[pos] == 'i' || str[pos] == 'e') && (str[pos+1] == 's' || str[pos+1] == 'h')) {
		int step = (str[pos+1] == 's' ? 2 : 1);
		tone.quarterTones += (str[pos] == 'i' ? step : -step);
		tone.name += str.substr(pos, 2);
		pos += 2;
	}
	tone.marks = 0;
	while (pos < str.size() && (str[pos] == '\'' || str[pos] == ',')) {
		tone.quarterTones += (str[pos] == '\'' ? 24 : -24);
		tone.marks += (str[pos] == '\'' ? 1 : -1);
		pos++;
	}
	return true;
}

//--------------------------------------------------------------
// the notes of a chord written by its name inside angle brackets: a root and a quality after it (e.g. c'm7dim5 of <c'm7dim5>16), spelled
// from the root, or an error (the part of the quality that is wrong, and why); named is false when inner is not a name, but notes
// written out (e.g. c' e' g', or a single note, c', with marks of its own, c'-.), which are left as they are
// the quality: m (minor), maj alone (a major triad, as <c'> is a single note), an extension (6, 7, 9, 11, or 13, with its 7th and the
// extensions below it), maj with a 7th or an extension (a major 7th), sus2 or sus4 (in place of the 3rd), add9, add11, or add13, dim
// and aug with a tone (5, the default, 7 for dim, and 9, 11, or 13), which can be more than one, no with a tone it leaves out (3, 5, 7,
// 9, 11, or 13), which can be more than one, and inv with the number of the inversion
static std::string namedChordTones(const std::string& inner, std::vector<ChordTone>& notes, bool& named)
{
	named = false;
	notes.clear();
	// the name, and the octaves the chord spans after it (e.g. <cminadd9 2>), 1 by default
	std::istringstream items(inner);
	std::vector<std::string> words;
	std::string word;
	while (items >> word) words.push_back(word);
	if (words.empty() || words.size() > 2) return "";
	const std::string& name = words[0];
	size_t pos = 0;
	ChordTone root;
	if (!readChordPitch(name, pos, root)) return "";
	// a single note, alone or with its marks, or notes written out (^ followed by a tone is a quality, e.g. <c'^5>, and by a text a mark)
	if (pos >= name.size() || std::string("-\\_").find(name[pos]) != std::string::npos) return "";
	if (name[pos] == '^' && !(pos + 1 < name.size() && isdigit((unsigned char)name[pos+1]))) return "";
	bool numbered = (words.size() == 2 && words[1].find_first_not_of("0123456789") == std::string::npos);
	if (words.size() == 2 && !numbered) return "";
	named = true;
	int octaves = 1;
	if (numbered) {
		octaves = (words[1].size() <= 2 ? std::stoi(words[1]) : 0);
		if (octaves < 1 || octaves > 10) return words[1] + " is not a number of octaves, which the chord spans after its name, from 1, e.g. <" + name + " 2>";
	}
	// the quality, and the bass note after a / (e.g. c'm7/ees), whose name counts, without its octave
	std::string quality = name.substr(pos);
	std::string bassName;
	size_t slash = quality.find('/');
	if (slash != std::string::npos) {
		bassName = quality.substr(slash + 1);
		quality = quality.substr(0, slash);
		if (bassName.empty()) return "/ takes the bass note after it, e.g. <c'm7/ees>";
	}
	bool minor = false, majorSeventh = false, majorTriad = false, power = false;
	int extension = 0, suspended = 0, inversion = 0;
	std::set<int> added, omitted;
	// the alterations of tones, in semitones (e.g. 5 -> -1 for dim5), and a diminished 7th
	std::map<int, int> altered;
	bool diminishedSeventh = false;
	auto numberAt = [&quality](size_t& at) {
		size_t numberEnd = quality.find_first_not_of("0123456789", at);
		if (numberEnd == std::string::npos) numberEnd = quality.size();
		int value = (numberEnd > at && numberEnd - at <= 2 ? std::stoi(quality.substr(at, numberEnd - at)) : -1);
		at = numberEnd;
		return value;
	};
	// the modifiers, separated by dots, as in LilyPond (e.g. m.5-.9), where a dot can be left out if nothing else can be read (e.g. m7)
	size_t at = 0;
	bool firstModifier = true;
	while (at < quality.size()) {
		if (quality[at] == '.') {
			at++;
			continue;
		}
		size_t start = at;
		bool first = firstModifier;
		firstModifier = false;
		// ^ removes the tone after it, as no does (e.g. 9^7 is a 9th without its 7th)
		if (quality[at] == '^') {
			at++;
			int value = numberAt(at);
			if (value != 3 && value != 5 && value != 7 && value != 9 && value != 11 && value != 13) {
				return quality.substr(start, at - start) + " is not a quality, ^ takes the tone it leaves out, 3, 5, 7, 9, 11, or 13";
			}
			if (omitted.count(value)) return "the " + std::to_string(value) + (value == 3 ? "rd" : "th") + " is left out twice";
			omitted.insert(value);
		}
		else if (quality.compare(at, 3, "maj") == 0) {
			at += 3;
			if (at >= quality.size() || !isdigit((unsigned char)quality[at])) {
				if (majorTriad || extension > 0 || minor) return "maj, a major triad, can't be written with m, min, or an extension";
				majorTriad = true;
				continue;
			}
			int value = numberAt(at);
			if (value != 7 && value != 9 && value != 11 && value != 13) return quality.substr(start, at - start) + " is not a quality, maj takes a 7th or an extension, e.g. maj7, or nothing, for a major triad";
			if (extension > 0) return quality.substr(start, at - start) + " is a second extension of the chord";
			majorSeventh = true;
			extension = value;
		}
		else if (quality[at] == 'm') {
			// m or min (but m and inv in minv1)
			bool longForm = (quality.compare(at, 3, "min") == 0 && !(at + 3 < quality.size() && quality[at+3] == 'v'));
			std::string written = (longForm ? "min" : "m");
			if (minor) return "a minor 3rd (m or min) is written twice";
			if (!first) return written + " comes first in the quality, e.g. " + written + "7";
			minor = true;
			at += written.size();
		}
		else if (quality.compare(at, 3, "sus") == 0) {
			at += 3;
			int value = numberAt(at);
			if (value != 2 && value != 4) return quality.substr(start, at - start) + " is not a quality, sus takes 2 or 4";
			if (suspended > 0) return quality.substr(start, at - start) + " is a second suspension of the chord";
			suspended = value;
		}
		else if (quality.compare(at, 3, "add") == 0) {
			at += 3;
			int value = numberAt(at);
			if (value != 9 && value != 11 && value != 13) return quality.substr(start, at - start) + " is not a quality, add takes 9, 11, or 13";
			added.insert(value);
		}
		else if (quality.compare(at, 3, "dim") == 0 || quality.compare(at, 3, "aug") == 0) {
			bool diminished = (quality[at] == 'd');
			at += 3;
			int value = (at < quality.size() && isdigit((unsigned char)quality[at]) ? numberAt(at) : 5);
			bool valid = (value == 5 || value == 9 || value == 11 || value == 13 || (diminished && value == 7));
			if (!valid) return quality.substr(start, at - start) + " is not a quality, " + (diminished ? "dim takes 5 (the default), 7, 9, 11, or 13" : "aug takes 5 (the default), 9, 11, or 13");
			if (diminished && value == 7) {
				if (diminishedSeventh) return "dim7 is written twice";
				diminishedSeventh = true;
			}
			else {
				if (altered.count(value)) return quality.substr(start, at - start) + " alters a tone that is altered already";
				altered[value] = (diminished ? -1 : 1);
			}
		}
		else if (quality.compare(at, 2, "no") == 0) {
			at += 2;
			int value = numberAt(at);
			if (value != 3 && value != 5 && value != 7 && value != 9 && value != 11 && value != 13) {
				return quality.substr(start, at - start) + " is not a quality, no takes the tone it leaves out, 3, 5, 7, 9, 11, or 13";
			}
			if (omitted.count(value)) return "the " + std::to_string(value) + (value == 3 ? "rd" : "th") + " is left out twice";
			omitted.insert(value);
		}
		else if (quality.compare(at, 3, "inv") == 0) {
			at += 3;
			int value = numberAt(at);
			if (value < 1) return quality.substr(start, at - start) + " is not an inversion, inv takes its number, from 1, e.g. inv1";
			if (inversion > 0) return quality.substr(start, at - start) + " is a second inversion of the chord";
			inversion = value;
		}
		else if (isdigit((unsigned char)quality[at])) {
			int value = numberAt(at);
			// a tone lowered or raised by a semitone, with - or + after it (e.g. 5- for a diminished 5th, 5+ for an augmented one, 9- for a
			// flat 9th), as dim and aug do
			if (at < quality.size() && (quality[at] == '-' || quality[at] == '+')) {
				bool lowered = (quality[at] == '-');
				at++;
				if (value != 5 && value != 9 && value != 11 && value != 13) {
					return quality.substr(start, at - start) + " is not a quality, - and + lower and raise the 5, 9, 11, or 13 (and dim7 is a diminished 7th)";
				}
				if (altered.count(value)) return quality.substr(start, at - start) + " alters a tone that is altered already";
				altered[value] = (lowered ? -1 : 1);
				continue;
			}
			// 5, the root and its perfect 5th alone (e.g. <b5> is b fis')
			if (value == 5) {
				if (power) return "5 is written twice";
				power = true;
				continue;
			}
			if (value != 6 && value != 7 && value != 9 && value != 11 && value != 13) return quality.substr(start, at - start) + " is not an extension, which is 6, 7, 9, 11, or 13 (or 5, a root and its 5th)";
			if (extension > 0) return quality.substr(start, at - start) + " is a second extension of the chord";
			extension = value;
		}
		else {
			size_t wordEnd = quality.find_first_of("0123456789", at);
			return quality.substr(at, wordEnd == std::string::npos ? std::string::npos : wordEnd - at) +
				" is not a quality (the qualities are m or min, maj, 5, an extension (6, 7, 9, 11, 13, or maj7), a tone lowered or raised (5-, 5+, 9-, 9+, 11+, "
				"13-), sus2, sus4, add9, add11, add13, dim, aug, no or ^ with a tone, inv, and a bass note after /, separated by dots, see \\help \\arpeggio)";
		}
	}
	if (power && (minor || majorTriad || majorSeventh || extension > 0 || suspended > 0 || !added.empty() || !altered.empty() || diminishedSeventh || !omitted.empty())) {
		return "5, a root and its 5th, takes no other quality but inv";
	}
	if (majorTriad && (minor || extension > 0)) return "maj, a major triad, can't be written with m, min, or an extension";
	if (minor && suspended > 0) return "sus" + std::to_string(suspended) + " can't be in a minor chord, whose 3rd it would take the place of";
	if (diminishedSeventh && (majorSeventh || (extension >= 7))) return "dim7 can't be in a chord that has a 7th of its own";
	// the tones of the chord: their numbers (3 for the 3rd, also of sus2 and sus4, which take its place), their steps of the scale from
	// the root (2 for a 3rd), and their semitones
	struct Tone {
		int number;
		int step;
		int semitones;
	};
	std::vector<Tone> tones = {{1, 0, 0}};
	if (power) tones.push_back({5, 4, 7});
	else tones.push_back(suspended == 2 ? Tone{3, 1, 2} : (suspended == 4 ? Tone{3, 3, 5} : Tone{3, 2, minor ? 3 : 4}));
	if (!power) tones.push_back({5, 4, 7 + (altered.count(5) ? altered[5] : 0)});
	if (extension == 6) tones.push_back({6, 5, 9});
	if (extension >= 7 || diminishedSeventh) tones.push_back({7, 6, diminishedSeventh ? 9 : (majorSeventh ? 11 : 10)});
	const int upper[3] = {9, 11, 13};
	const int upperSteps[3] = {8, 10, 12};
	const int upperSemitones[3] = {14, 17, 21};
	for (int k = 0; k < 3; k++) {
		if (extension >= upper[k] || added.count(upper[k]) || altered.count(upper[k])) {
			tones.push_back({upper[k], upperSteps[k], upperSemitones[k] + (altered.count(upper[k]) ? altered[upper[k]] : 0)});
		}
	}
	// the tones left out (e.g. <c'9no7> is a 9th without its 7th), which must be in the chord, and not altered
	for (int number : omitted) {
		auto toneIt = std::find_if(tones.begin(), tones.end(), [number](const Tone& tone) { return tone.number == number; });
		auto ordinal = [](int value) { return std::to_string(value) + (value == 3 ? "rd" : "th"); };
		const std::string left = "the " + ordinal(number) + " that is left out";
		if (toneIt == tones.end()) return left + " is not in the chord";
		if (altered.count(number) || (number == 7 && diminishedSeventh)) return left + " is altered by the quality";
		if (number == 3 && suspended > 0) return left + " is the " + (suspended == 2 ? "2nd" : "4th") + " that sus" + std::to_string(suspended) + " puts in its place";
		tones.erase(toneIt);
	}
	// spelled from the root, with the letter of the step and the accidentals the semitones need (e.g. a minor 3rd of c is ees)
	static const std::string letters = "cdefgab";
	static const int naturalSemitones[7] = {0, 2, 4, 5, 7, 9, 11};
	int rootLetter = (int)letters.find(root.name[0]);
	for (const Tone& tone : tones) {
		// the letter of the step, in the octave of the marks of the root, counted by letters (so the octave of bis is that of b)
		int letter = rootLetter + tone.step;
		int marks = root.marks + letter / 7;
		int quarterTones = root.quarterTones + tone.semitones * 2;
		int natural = naturalSemitones[letter % 7] * 2 + marks * 24;
		int difference = quarterTones - natural;
		static const std::map<int, std::string> accidentals = {{-4, "eses"}, {-3, "eseh"}, {-2, "es"}, {-1, "eh"}, {0, ""}, {1, "ih"}, {2, "is"}, {3, "isih"}, {4, "isis"}};
		auto accidental = accidentals.find(difference);
		if (accidental == accidentals.end()) return "it has a note that can't be spelled";
		notes.push_back(ChordTone{std::string(1, letters[letter % 7]) + accidental->second, quarterTones, marks});
	}
	// the bass note after /: a tone of the chord is put in the bass, as an inversion (e.g. <c'm/ees> is <c'm.inv1>), and another note is
	// added below the chord
	if (!bassName.empty()) {
		size_t bassPos = 0;
		ChordTone bass;
		if (!readChordPitch(bassName, bassPos, bass) || bassPos != bassName.size()) return bassName + " is not a note, / takes the bass note, e.g. <c'm7/ees>";
		if (inversion > 0) return "/" + bassName + " and inv" + std::to_string(inversion) + " both put a note in the bass, which only one of them can";
		int pitchClass = ((bass.quarterTones % 24) + 24) % 24;
		int tone = -1;
		for (size_t k = 0; k < notes.size(); k++) {
			if ((((notes[k].quarterTones % 24) + 24) % 24) == pitchClass) {
				tone = (int)k;
				break;
			}
		}
		if (tone > 0) inversion = tone;
		else if (tone < 0) {
			int lowest = notes[0].quarterTones;
			for (const ChordTone& note : notes) lowest = std::min(lowest, note.quarterTones);
			// in the octave just below the lowest note of the chord
			int shift = (int)std::floor((double)(lowest - 1 - bass.quarterTones) / 24.0);
			bass.quarterTones += shift * 24;
			bass.marks += shift;
			notes.insert(notes.begin(), bass);
		}
	}
	if (inversion > 0) {
		if (inversion >= (int)notes.size()) {
			return "inv" + std::to_string(inversion) + " is more than the chord of " + std::to_string(notes.size()) + " notes has, up to inv" + std::to_string(notes.size() - 1);
		}
		// the lowest notes go above the others, each up by as many octaves as it takes to be above the top note (more than one for a
		// chord wider than an octave, e.g. the root of a 9th chord, whose 9th is above its octave), so the next tone is in the bass
		int top = notes.back().quarterTones;
		for (int k = inversion; k < (int)notes.size(); k++) top = std::max(top, notes[k].quarterTones);
		for (int k = 0; k < inversion; k++) {
			while (notes[k].quarterTones <= top) {
				notes[k].quarterTones += 24;
				notes[k].marks++;
			}
			top = notes[k].quarterTones;
		}
		std::rotate(notes.begin(), notes.begin() + inversion, notes.end());
	}
	// over more octaves, the notes spread evenly between the bass and the octaves above it: in their order from the bass, each in the
	// octave nearest to equal steps from the bass to the top (the bass and as many octaves as the chord spans), and above the note before
	// (e.g. <cmin 2> is c ees' g', and <cmin 3> c ees' g'')
	if (octaves > 1 && notes.size() > 1) {
		int count = (int)notes.size();
		int bass = notes[0].quarterTones;
		int previous = bass;
		for (int k = 1; k < count; k++) {
			double target = bass + (double)k * octaves * 24.0 / (count - 1);
			int pitchClass = ((notes[k].quarterTones % 24) + 24) % 24;
			int moved = (previous + 1) + ((((pitchClass - (previous + 1)) % 24) + 24) % 24);
			while (std::abs(moved + 24 - target) < std::abs(moved - target)) moved += 24;
			notes[k].marks += (moved - notes[k].quarterTones) / 24;
			notes[k].quarterTones = moved;
			previous = moved;
		}
	}
	return "";
}

//--------------------------------------------------------------
// a note of a chord written as LiveLily writes it (e.g. ees'')
static std::string chordToneText(const ChordTone& tone)
{
	return tone.name + (tone.marks > 0 ? std::string(tone.marks, '\'') : std::string(-tone.marks, ','));
}

//--------------------------------------------------------------
// the end of the angle brackets of a chord that starts a token (e.g. <c' e'>16-> or <c'm7>16), the last > that is not a hairpin (\>)
// or an accent (->), or npos
static size_t chordClose(const std::string& token)
{
	// the first > from the start that is not a hairpin, or an accent of a note in the chord (e.g. <c'-> e'>), while a - after a digit
	// lowers a tone of a chord by its name (e.g. <c'm.5->4->)
	for (size_t i = 1; i < token.size(); i++) {
		if (token[i] != '>') continue;
		if (token[i-1] == '\\') continue;
		if (token[i-1] == '-' && !(i >= 2 && isdigit((unsigned char)token[i-2]))) continue;
		return i;
	}
	return std::string::npos;
}

//--------------------------------------------------------------
void Session::stickyArpeggioDurations(std::vector<std::string>& tokens)
{
	// the duration an arpeggio carries on its last note (see cmdArpeggio()) goes to the next note, rest, or chord of the line that has
	// no duration of its own (e.g. r, c'-., or <c e>~), after the pitch and its octave marks, or after the closing angle bracket
	std::string pending;
	for (std::string& token : tokens) {
		size_t mark = token.find(arpeggioDurationMark);
		if (mark != std::string::npos) {
			pending = token.substr(mark + 1);
			token.erase(mark);
			continue;
		}
		if (pending.empty() || token.empty()) continue;
		size_t end = 0;
		if (token[0] == '<') {
			end = token.find('>');
			if (end == std::string::npos) continue;
			end++;
		}
		else if (std::string("abcdefgrs").find(token[0]) != std::string::npos) {
			end = 1;
			while (end + 1 < token.size() && (token[end] == 'i' || token[end] == 'e') && (token[end+1] == 's' || token[end+1] == 'h')) end += 2;
			while (end < token.size() && (token[end] == '\'' || token[end] == ',')) end++;
		}
		// a command, a curly bracket, or anything else that is not a note waits for the note after it
		else continue;
		if (end >= token.size() || !isdigit((unsigned char)token[end])) token.insert(end, pending);
		pending.clear();
	}
}

//--------------------------------------------------------------
std::string Session::expandNamedChords(std::vector<std::string>& tokens)
{
	// the chords written by their names in a melodic line (e.g. <c'm7>4) become the chords of their notes (<c' ees' g' bes'>4)
	for (std::string& token : tokens) {
		if (!startsWith(token, "<") || startsWith(token, "<\\")) continue;
		size_t close = chordClose(token);
		if (close == std::string::npos) continue;
		std::vector<ChordTone> notes;
		bool named = false;
		std::string error = namedChordTones(token.substr(1, close - 1), notes, named);
		if (!named) continue;
		if (!error.empty()) {
			errorCause = token;
			return token.substr(0, close + 1) + ": " + error;
		}
		std::string chord = "<";
		for (size_t i = 0; i < notes.size(); i++) chord += (i ? " " : "") + chordToneText(notes[i]);
		token = chord + token.substr(close);
	}
	return "";
}

//--------------------------------------------------------------
// the order of a round of count notes, from the lowest up, by their indexes, for a direction of \arpeggio (see arpeggioDirections()),
// which \expand uses too, for the notes of a chord with arp
static std::vector<size_t> arpeggioOrder(size_t count, const std::string& direction)
{
	std::vector<size_t> span(count);
	for (size_t k = 0; k < count; k++) span[k] = k;
	// the order of a round of the notes, which repeats (the modes of arp of Tidal Cycles): up and down, updown and downup, which
	// don't repeat their turning notes, up&down and down&up, which do, converge (from the outer notes in), diverge (from the inner
	// notes out), disconverge (in and out again, without its turning notes twice), pinkyup (every note followed by the top note) and
	// thumbup (the bottom note before every other note), and pinkyupdown and thumbupdown, which go back down without their turning
	// notes twice
	auto reversed = [](std::vector<size_t> v) { std::reverse(v.begin(), v.end()); return v; };
	// a round and then back, without the first and the last note of the way back, which are the turning notes
	auto andBack = [&reversed](const std::vector<size_t>& v) {
		std::vector<size_t> out = v;
		std::vector<size_t> back = reversed(v);
		if (back.size() > 2) out.insert(out.end(), back.begin() + 1, back.end() - 1);
		return out;
	};
	// a round that goes back without its last note on the way up and on the way back, as Tidal's pinkyupdown and thumbupdown
	auto initAndBack = [&reversed](const std::vector<size_t>& v) {
		if (v.size() < 2) return v;
		std::vector<size_t> out(v.begin(), v.end() - 1);
		std::vector<size_t> back = reversed(v);
		out.insert(out.end(), back.begin(), back.end() - 1);
		return out;
	};
	std::vector<size_t> converge;
	for (size_t lo = 0, hi = span.size(); lo < hi;) {
		converge.push_back(lo++);
		if (lo < hi) converge.push_back(--hi);
	}
	std::vector<size_t> pinky, thumb;
	for (size_t k = 0; k + 1 < span.size(); k++) {
		pinky.push_back(k);
		pinky.push_back(span.size() - 1);
	}
	for (size_t k = 1; k < span.size(); k++) {
		thumb.push_back(0);
		thumb.push_back(k);
	}
	if (span.size() < 2) pinky = thumb = span;
	std::vector<size_t> round = span;
	if (direction == "down") round = reversed(span);
	else if (direction == "updown") round = andBack(span);
	else if (direction == "downup") round = andBack(reversed(span));
	else if (direction == "up&down") {
		round = span;
		std::vector<size_t> back = reversed(span);
		round.insert(round.end(), back.begin(), back.end());
	}
	else if (direction == "down&up") {
		round = reversed(span);
		round.insert(round.end(), span.begin(), span.end());
	}
	else if (direction == "converge") round = converge;
	else if (direction == "diverge") round = reversed(converge);
	else if (direction == "disconverge") round = andBack(converge);
	else if (direction == "pinkyup") round = pinky;
	else if (direction == "pinkyupdown") round = initAndBack(pinky);
	else if (direction == "thumbup") round = thumb;
	else if (direction == "thumbupdown") round = initAndBack(thumb);
	return round;
}

//--------------------------------------------------------------
const std::vector<std::string>& Session::expandWords()
{
	// the words of \expand in its curly brackets, for its completion: arp and arpeggio, and the directions after them
	static const std::vector<std::string> words = [] {
		std::vector<std::string> w = {"arp", "arpeggio"};
		const std::vector<std::string>& directions = arpeggioDirections();
		w.insert(w.end(), directions.begin(), directions.end());
		return w;
	}();
	return words;
}

//--------------------------------------------------------------
const std::vector<std::string>& Session::arpeggioDirections()
{
	// the directions of \arpeggio, the modes of arp of Tidal Cycles (see cmdArpeggio()), for its errors, colors, and completion
	static const std::vector<std::string> directions = {"up", "down", "updown", "downup", "up&down", "down&up", "converge", "diverge",
		"disconverge", "pinkyup", "pinkyupdown", "thumbup", "thumbupdown"};
	return directions;
}

//--------------------------------------------------------------
CmdOutput Session::cmdArpeggio(CmdInput& cmdInput, int lineNum, int numLines)
{
	// \arpeggio (or \arp) {chord duration [direction] [octaves]}: the notes of a chord, one after the other, as notes of LiveLily
	// the chord is written in angle brackets with the duration of its notes after it, as its notes (e.g. <c' e' g'>16), or as its name,
	// a root and a quality (e.g. <c'm7inv1>16, see namedChordTones()); the duration is that of the arpeggio (e.g. 4 for a quarter),
	// which the notes must fill exactly; the direction is up (the default), or another mode of arp of Tidal Cycles (see the round
	// below, and arpeggioDirections()), and the octaves (from 1, the default) repeat the chord an octave higher every time; dynamics, hairpins,
	// and texts are sticky, so they go to the first note, and articulations go to every note they are written with (to all, after
	// the chord), as \euclide and \apply, it writes notes of a melodic line, so it is written only in bars
	const std::string& command = cmdInput.inputVec[0];
	if (!parsingBar) return genError("stray " + command + " command, which writes notes in the melodic lines of bars");
	const std::string usage = command + " takes in curly brackets a chord with the duration of its notes, the duration of the arpeggio, "
		"its direction (up by default, or another mode, see \\help \\arpeggio), and the octaves it spans (optional), e.g. " + command + " {<c' e' g'>16 4}, or " +
		command + " {<c'm7>16 2 updown 2}";
	std::vector<std::string> args;
	for (size_t i = 1; i < cmdInput.inputVec.size(); i++) args.push_back(plainText(cmdInput.inputVec[i]));
	if (args.size() < 2 || args.size() > 4) return genError(usage);
	const std::string& chordToken = cmdInput.inputVec[1];
	// a duration (e.g. 16, or 4. with dots) in units of MINDUR for a whole note, or 0 if it is none
	auto durationUnits = [](const std::string& str) -> int {
		size_t digits = str.find_first_not_of("0123456789");
		if (digits == 0 || str.empty()) return 0;
		std::string number = str.substr(0, digits);
		if (number.size() > 3) return 0;
		int value = std::stoi(number);
		if (value < 1 || value > MINDUR || (value & (value - 1)) != 0) return 0;
		int units = MINDUR / value, add = units;
		for (size_t i = (digits == std::string::npos ? str.size() : digits); i < str.size(); i++) {
			if (str[i] != '.' || add % 2 != 0) return 0;
			add /= 2;
			units += add;
		}
		return units;
	};
	// the marks written after a note (or after a chord): articulations (e.g. -. or ->), which go to every note they are written with,
	// and sticky marks, which go to the first note: dynamics and hairpins (e.g. \f or \<) and texts (e.g. ^"dolce"), or an error
	auto readMarks = [](const std::string& str, size_t pos, size_t end, std::string& articulations, std::string& sticky) -> std::string {
		while (pos < end) {
			char c = str[pos];
			if (c == '-' && pos + 1 < end) {
				articulations += str.substr(pos, 2);
				pos += 2;
			}
			else if (c == '\\') {
				size_t markEnd = pos + 1;
				while (markEnd < end && isalpha((unsigned char)str[markEnd])) markEnd++;
				if (markEnd == pos + 1 && markEnd < end && std::string("<>!").find(str[markEnd]) != std::string::npos) markEnd++;
				if (markEnd == pos + 1) return str.substr(pos);
				sticky += str.substr(pos, markEnd - pos);
				pos = markEnd;
			}
			else if ((c == '^' || c == '_') && pos + 1 < end && str[pos+1] == '"') {
				size_t closing = str.find('"', pos + 2);
				if (closing == std::string::npos || closing >= end) return str.substr(pos);
				sticky += str.substr(pos, closing - pos + 1);
				pos = closing + 1;
			}
			else return str.substr(pos, end - pos);
		}
		return "";
	};
	// the notes of the chord, each with its articulations
	struct ArpNote {
		ChordTone tone;
		std::string articulations;
	};
	std::vector<ArpNote> notes;
	std::string durationStr, chordArticulations, sticky;
	const std::string& chord = args[0];
	if (!startsWith(chord, "<")) {
		return genErrorAt(chordToken, command + ": " + chord + " is not a chord: it is written in angle brackets, as its notes (e.g. <c' e' g'>16), or as its name (e.g. <c'm7>16)");
	}
	size_t close = chordClose(chord);
	if (close == std::string::npos) return genErrorAt(chordToken, command + ": the chord " + chord + " has no closing >");
	std::string inner = chord.substr(1, close - 1);
	std::vector<ChordTone> namedNotes;
	bool named = false;
	std::string namedError = namedChordTones(inner, namedNotes, named);
	if (!namedError.empty()) return genErrorAt(chordToken, command + ": " + chord.substr(0, close + 1) + ": " + namedError);
	if (named) {
		for (const ChordTone& tone : namedNotes) notes.push_back(ArpNote{tone, ""});
	}
	else {
		std::istringstream items(inner);
		std::string item;
		while (items >> item) {
			size_t pos = 0;
			ArpNote note;
			if (!readChordPitch(item, pos, note.tone)) {
				return genErrorAt(chordToken, command + ": " + item + " is not a note of the chord " + chord);
			}
			std::string noteSticky;
			std::string wrong = readMarks(item, pos, item.size(), note.articulations, noteSticky);
			if (!wrong.empty()) return genErrorAt(chordToken, command + ": " + wrong + " can't be written after a note of an arpeggio, which takes articulations, dynamics, and texts");
			sticky += noteSticky;
			notes.push_back(note);
		}
	}
	if (notes.empty()) return genErrorAt(chordToken, command + ": the chord " + chord + " has no notes");
	size_t afterDuration = chord.find_first_not_of("0123456789.", close + 1);
	durationStr = chord.substr(close + 1, (afterDuration == std::string::npos ? chord.size() : afterDuration) - close - 1);
	int noteUnits = durationUnits(durationStr);
	if (noteUnits == 0) {
		return genErrorAt(chordToken, command + ": the chord takes the duration of its notes after it, e.g. " + chord.substr(0, close + 1) + "16, not " +
				(durationStr.empty() ? std::string("none") : durationStr));
	}
	std::string wrong = readMarks(chord, afterDuration == std::string::npos ? chord.size() : afterDuration, chord.size(), chordArticulations, sticky);
	if (!wrong.empty()) return genErrorAt(chordToken, command + ": " + wrong + " can't be written after the chord of an arpeggio, which takes articulations, dynamics, and texts");
	// the duration of the arpeggio, which the notes fill
	int totalUnits = durationUnits(args[1]);
	if (totalUnits == 0) return genErrorAt(cmdInput.inputVec[2], command + ": the arpeggio lasts a duration, e.g. 4, or 2., not " + args[1]);
	if (totalUnits % noteUnits != 0) {
		return genErrorAt(cmdInput.inputVec[2], command + ": notes of " + durationStr + " don't fill a duration of " + args[1] + " exactly");
	}
	// the direction, up if it is left out, and the octaves, which can follow the duration without a direction (e.g. {<c'm>16 2 2})
	std::string direction = "up";
	size_t next = 2;
	if (args.size() > next && !isNumber(args[next])) {
		direction = args[next];
		const std::vector<std::string>& directions = arpeggioDirections();
		if (std::find(directions.begin(), directions.end(), direction) == directions.end()) {
			std::string names;
			for (size_t i = 0; i < directions.size(); i++) names += (i == 0 ? "" : (i + 1 == directions.size() ? ", or " : ", ")) + directions[i];
			return genErrorAt(cmdInput.inputVec[next+1], command + ": the direction of an arpeggio is " + names + ", not " + direction);
		}
		next++;
	}
	int octaves = 1;
	if (args.size() > next) {
		if (!isNumber(args[next]) || std::stoi(args[next]) < 1) {
			return genErrorAt(cmdInput.inputVec[next+1], command + ": the octaves of an arpeggio are a number, from 1, not " + args[next]);
		}
		octaves = std::stoi(args[next]);
		next++;
	}
	if (args.size() > next) return genErrorAt(cmdInput.inputVec[next+1], command + ": " + args[next] + " is left after the octaves of the arpeggio");
	// the notes from the lowest up (a chord can be written in any order), an octave higher for every octave after the first
	std::stable_sort(notes.begin(), notes.end(), [](const ArpNote& a, const ArpNote& b) { return a.tone.quarterTones < b.tone.quarterTones; });
	std::vector<ArpNote> span;
	for (int k = 0; k < octaves; k++) {
		for (const ArpNote& note : notes) {
			ArpNote higher = note;
			higher.tone.quarterTones += k * 24;
			higher.tone.marks += k;
			// MIDI notes from 0 to 127, of which c (no octave marks) is 48
			int midi = higher.tone.quarterTones / 2 + 48;
			if (midi < 0 || midi > 127) return genErrorAt(chordToken, command + ": the arpeggio goes beyond the range of MIDI notes (0 to 127)");
			span.push_back(higher);
		}
	}
	// the order of a round of the notes, which repeats (see arpeggioOrder())
	std::vector<ArpNote> round;
	for (size_t k : arpeggioOrder(span.size(), direction)) round.push_back(span[k]);
	std::vector<std::string> output;
	int count = totalUnits / noteUnits;
	for (int k = 0; k < count; k++) {
		const ArpNote& note = round[k % round.size()];
		std::string token = chordToneText(note.tone);
		if (k == 0) token += durationStr + sticky;
		token += note.articulations + chordArticulations;
		output.push_back(token);
	}
	// the duration of the arpeggio is sticky, as that of a chord, so a note without a duration after it takes it (e.g. r of
	// \arp {<cm7>16 2} r is r2), which the last note carries to the melodic line (see stickyArpeggioDurations())
	output.back() += std::string(1, arpeggioDurationMark) + args[1];
	return genOutput(output);
}

//--------------------------------------------------------------
CmdOutput Session::cmdCluster(CmdInput& cmdInput, int lineNum, int numLines)
{
	CmdOutput cmdOutput = CmdOutput();
	// \cluster.microtones on fills the clusters of the bars defined after it with quarter tones, and off (the default) with semitones
	// and \cluster.microtones alone gives the setting
	const std::string& command = cmdInput.inputVec[0];
	if (command.find('.') != std::string::npos) {
		std::string method = command.substr(command.find('.') + 1);
		if (method != "microtones") return genErrorAt(method, method + ": unknown method of \\cluster, its method is microtones");
		if (cmdInput.inputVec.size() == 1) return genOutput(clusterMicrotones ? "on" : "off");
		const std::string& arg = cmdInput.inputVec[1];
		if (cmdInput.inputVec.size() > 2) return genErrorAt(cmdInput.inputVec[2], "microtones takes one argument, on or off");
		if (arg == "on" || arg == "1") clusterMicrotones = true;
		else if (arg == "off" || arg == "0") clusterMicrotones = false;
		else return genErrorAt(arg, "microtones takes on or off, not " + arg);
		return cmdOutput;
	}
	if (cmdInput.isMainCmd) {
		return genError("stray cluster");
	}
	if (cmdInput.inputVec.size() < 2 || !cmdInput.hasBrackets) {
		return genError("badly formatted \\cluster");
	}
	if (!areBracketsBalanced(cmdInput.inputVec)) {
		return genError("unbalanced brackets");
	}
	for (size_t i = 1; i < cmdInput.inputVec.size(); i++) {
		std::string clusterStr = "";
		for (size_t j = 0; j < cmdInput.inputVec[i].size(); j++) {
			clusterStr += cmdInput.inputVec[i][j];
			if (cmdInput.inputVec[i][j] == '<' && j == 0) {
				clusterStr += "\\c";
			}
		}
		cmdOutput.outputVec.push_back(clusterStr);
	}
	// the output replaces the cluster and its arguments, with its curly brackets (see genOutput())
	return cmdOutput;
}

//--------------------------------------------------------------
CmdOutput Session::cmdTranspose(CmdInput& cmdInput, int lineNum, int numLines)
{
	CmdOutput cmdOutput = CmdOutput();
	if (cmdInput.inputVec.size() < 3) {
		return genError("\\transpose takes two arguments, melodic line to transpose and number of semitones");
	}
	// the number of semitones can be a float with .5 for quarter tones (e.g. 1.5 or -0.5)
	const std::string& semitonesStr = cmdInput.inputVec.back();
	std::string semitonesError = "last argument to \\transpose must be the number of semitones to transpose, an integer, or a float with .5 for quarter tones";
	if (!isFloat(semitonesStr)) return genError(semitonesError);
	double semitonesVal = std::stod(semitonesStr);
	if (std::fmod(std::abs(semitonesVal) * 2.0, 1.0) != 0) return genError(semitonesError);
	// the transposition in quarter tones
	int quarterTonesArg = (int)std::lround(semitonesVal * 2.0);
	std::vector<std::string> line;
	if (cmdInput.inputVec[1] == "\\bar") {
		CmdOutput cmdOutputLocal = stripLineFromBar({cmdInput.inputVec.begin()+1, cmdInput.inputVec.end()-1}, lineNum, numLines);
		// the output of stripLineFromBar() contains the instrument name in the beginning, so we strip that out
		line = {cmdOutputLocal.outputVec.begin()+1, cmdOutputLocal.outputVec.end()};
	}
	else {
		line = {cmdInput.inputVec.begin()+1, cmdInput.inputVec.end()};
	}
	CmdOutput cmdOutputLocal = evaluateTokens(line, lineNum, numLines);
	if (cmdOutputLocal.errorCode == 3) {
		return cmdOutputLocal;
	}
	line.clear();
	line = cmdOutputLocal.outputVec;
	// since the list might still hold the instrument name, we have to check this and remove it
	if (sharedData.instrumentIndexes.find(line[0]) != sharedData.instrumentIndexes.end()) {
		line = {line.begin()+1, line.end()};
	}
	// every note of the line, also the notes of chords and clusters (see transposeNotesOfToken())
	std::vector<std::string> output;
	for (size_t i = 0; i < line.size(); i++) {
		if (isFloat(line[i])) output.push_back(line[i]);
		else output.push_back(transposeNotesOfToken(line[i], quarterTonesArg));
	}
	if (isFloat(output.back())) output.pop_back();
	cmdOutput.outputVec = output;
	// the output replaces \transpose and its arguments, with its curly brackets (see genOutput())
	return cmdOutput;
}

//--------------------------------------------------------------
CmdOutput Session::cmdClef(CmdInput& cmdInput, int lineNum, int numLines)
{
	if (!parsingBar) {
		return genError("stray \\clef command");
	}
	if (cmdInput.inputVec.size() != 2) {
		return genError("\\clef command takes one argument, a clef name");
	}
	int clefNdx;
	if (cmdInput.inputVec[1].compare("treble") == 0) {
		sharedData.instruments[lastInstrumentIndex].setClef(getLastBarIndex(), 0);
		clefNdx = 0;
	}
	else if (cmdInput.inputVec[1].compare("bass") == 0) {
		sharedData.instruments[lastInstrumentIndex].setClef(getLastBarIndex(), 1);
		clefNdx = 1;
	}
	else if (cmdInput.inputVec[1].compare("alto") == 0) {
		sharedData.instruments[lastInstrumentIndex].setClef(getLastBarIndex(), 2);
		clefNdx = 2;
	}
	else if (cmdInput.inputVec[1].compare("perc") == 0 || cmdInput.inputVec[1].compare("percussion") == 0) {
		sharedData.instruments[lastInstrumentIndex].setClef(getLastBarIndex(), 3);
		clefNdx = 3;
	}
	else {
		return genErrorAt(cmdInput.inputVec[1], cmdInput.inputVec[1] + ": unknown clef, which is treble, bass, alto, or perc");
	}
	if (sharedData.instruments[lastInstrumentIndex].sendToPart) {
		OscMessage m;
		m.setAddress("/clef");
		m.addStringArg("\\"+sharedData.instruments[lastInstrumentIndex].getName());
		m.addIntArg(clefNdx);
		sharedData.instruments[lastInstrumentIndex].scorePartSender->send(m);
		m.clear();
	}
	return CmdOutput();
}

//--------------------------------------------------------------
// \euclide {taps onsets [duration [offset]] [notes...]} spreads the onsets over the taps of the bar as evenly as possible (a Euclidean rhythm)
// e.g. \euclide {16 5 4 c' cis' dis'} spreads five onsets over sixteen taps (16ths in 4/4), each a quarter note if it fits before the next onset
// otherwise the longest duration that fits, dotted or not, with rests filling the rest of the space until the next onset
// the duration can be dotted (e.g. 4.), and without it an onset lasts one tap
// the offset is a number of onset durations of rest at the start of the bar, after which the onsets are spread
// e.g. \euclide {16 5 4 1 c' cis' <c' ees'>} starts with a quarter rest, and spreads the five onsets over the rest of the bar
// if the onsets don't fit after the offset, the offset is made smaller, with a warning
// the notes are applied to the onsets in turn (c', cis', <c' ees'>, c', cis'), and without notes the onsets are durations only, for rhythm staffs
// dynamics among the notes (e.g. \euclide {16 5 4 c' cis' \f \p}) are applied to the onsets in turn too, written only when they change
CmdOutput Session::cmdEuclide(CmdInput& cmdInput, int lineNum, int numLines)
{
	CmdOutput cmdOutput = CmdOutput();
	if (!parsingBar) {
		return genError("stray \\euclide command");
	}
	if (cmdInput.inputVec.size() < 3) {
		return genError("\\euclide takes at least two arguments, the taps and the onsets");
	}
	if (!isNumber(cmdInput.inputVec[1]) || !isNumber(cmdInput.inputVec[2])) {
		return genError("\"taps\" and \"onsets\" must be integers");
	}
	int taps = std::stoi(cmdInput.inputVec[1]);
	int onsets = std::stoi(cmdInput.inputVec[2]);
	if (taps <= 0) {
		return genError("\"taps\" must be greater than 0");
	}
	if (onsets <= 0) {
		return genError("\"onsets\" must be greater than 0");
	}
	if (onsets > taps) {
		return genError("\"onsets\" can't be greater than \"taps\"");
	}
	const std::vector<int> dursArr{1, 2, 4, 8, 16, 32, 64};
	// a duration is a number, maybe with dots (e.g. 4.)
	auto isDuration = [](const std::string& str) {
		size_t digitsEnd = str.find_first_not_of("0123456789");
		if (digitsEnd == 0) return false;
		return digitsEnd == std::string::npos || str.find_first_not_of(".", digitsEnd) == std::string::npos;
	};
	// the optional duration of the onsets and the offset, and the notes after them
	size_t notesStart = 3;
	int onsetLength = 0; // in 64ths
	int offset = 0;
	std::string durStr;
	if (cmdInput.inputVec.size() > 3 && isDuration(cmdInput.inputVec[3])) {
		durStr = cmdInput.inputVec[3];
		int dur = std::stoi(durStr);
		if (std::find(dursArr.begin(), dursArr.end(), dur) == dursArr.end()) {
			return genErrorAt(durStr, durStr + ": invalid duration");
		}
		// every dot adds half of the previous value
		int numDots = (int)(durStr.size() - std::to_string(dur).size());
		int value = 64 / dur;
		onsetLength = value;
		for (int i = 0; i < numDots; i++) {
			if (value % 2 != 0) return genErrorAt(durStr, durStr + ": too many dots for this duration");
			value /= 2;
			onsetLength += value;
		}
		notesStart = 4;
		if (cmdInput.inputVec.size() > 4 && isNumber(cmdInput.inputVec[4])) {
			offset = std::stoi(cmdInput.inputVec[4]);
			if (offset < 0) return genErrorAt(cmdInput.inputVec[4], "the offset must be 0 or more, not " + cmdInput.inputVec[4]);
			notesStart = 5;
		}
	}
	// the notes, and the dynamics (e.g. \f), which are applied to the onsets in turn, separately from the notes
	std::vector<std::string> notes;
	std::vector<std::string> dynamics;
	for (size_t i = notesStart; i < cmdInput.inputVec.size(); i++) {
		if (isDuration(cmdInput.inputVec[i])) {
			return genError("\\euclide takes up to four numbers (taps, onsets, duration, and offset), followed by notes and dynamics");
		}
		if (isDynamicToken(cmdInput.inputVec[i])) {
			dynamics.push_back(cmdInput.inputVec[i]);
		}
		else if (startsWith(cmdInput.inputVec[i], "\\")) {
			return genErrorAt(cmdInput.inputVec[i], cmdInput.inputVec[i] + ": \\euclide takes notes and dynamics after its numbers");
		}
		else {
			notes.push_back(cmdInput.inputVec[i]);
		}
	}
	int bar = getLastBarIndex();
	// the length of the bar and of a tap in 64ths, the shortest duration
	int barLength = (64 / sharedData.denominator[bar]) * sharedData.numerator[bar];
	if (taps > barLength) {
		return genError("\"taps\" are more than the 64ths of the bar");
	}
	if (barLength % taps != 0) {
		return genError("the bar can't be divided into " + std::to_string(taps) + " equal taps");
	}
	int tapLength = barLength / taps;
	if (onsetLength == 0) onsetLength = tapLength;
	// the durations with their lengths in 64ths, plain and dotted, from the longest to the shortest
	std::vector<std::pair<int, std::string>> durations;
	for (int d : dursArr) {
		durations.push_back(std::make_pair(64 / d, std::to_string(d)));
		if ((64 / d) % 2 == 0) durations.push_back(std::make_pair((64 / d) * 3 / 2, std::to_string(d) + "."));
	}
	std::sort(durations.begin(), durations.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
	// the durations that make up a length, longest first, for rests
	auto durationsOf = [&](int length) {
		std::vector<std::string> result;
		for (const auto& d : durations) {
			while (length >= d.first) {
				result.push_back(d.second);
				length -= d.first;
			}
		}
		return result;
	};
	// the beats of the bar (see \beatat), in 64ths, so that the durations follow them, as with \apply (see applyToLine()): a note or rest
	// that starts between two beats is written up to the next beat, and then from there, e.g. a dotted eighth on the last 16th
	// of a beat is written 16~ 8 (one that starts on a beat is written with the longest durations it can, also over more beats)
	int beatUnit = 64 / std::max(1, sharedData.denominator[bar]);
	std::vector<int> beatValues = sharedData.beatAtValues[bar];
	if (beatValues.empty()) beatValues = {1};
	std::vector<int> beatStarts;
	for (int pos = 0, b = 0; pos < barLength; b++) {
		beatStarts.push_back(pos);
		pos += std::max(1, beatValues[b % beatValues.size()]) * beatUnit;
	}
	auto beatParts = [&](int start, int length) {
		std::vector<std::string> result;
		while (length > 0) {
			int chunk = length;
			bool onBeat = (std::find(beatStarts.begin(), beatStarts.end(), start) != beatStarts.end());
			if (!onBeat) {
				auto nextBeat = std::upper_bound(beatStarts.begin(), beatStarts.end(), start);
				if (nextBeat != beatStarts.end()) chunk = std::min(length, *nextBeat - start);
			}
			for (const std::string& dur : durationsOf(chunk)) result.push_back(dur);
			start += chunk;
			length -= chunk;
		}
		return result;
	};
	// the offset takes as many whole taps as its length needs, and the onsets must fit in the taps after it
	auto offsetTaps = [&](int numOnsets) { return (numOnsets * onsetLength + tapLength - 1) / tapLength; };
	int requestedOffset = offset;
	while (offset > 0 && taps - offsetTaps(offset) < onsets) offset--;
	int restTaps = offsetTaps(offset);
	int remainingTaps = taps - restTaps;
	std::vector<std::string> output;
	// the rests of the offset
	for (const std::string& restDur : durationsOf(restTaps * tapLength)) output.push_back("r" + restDur);
	// Euclidean distribution over the taps after the offset: the taps where an onset starts
	std::vector<int> onsetTaps;
	for (int i = 0; i < remainingTaps; ++i) {
		if (((onsets * i) % remainingTaps) < onsets) onsetTaps.push_back(restTaps + i);
	}
	std::string lastDynamic;
	for (size_t k = 0; k < onsetTaps.size(); k++) {
		// the space until the next onset, or until the end of the bar
		int nextTap = (k + 1 < onsetTaps.size() ? onsetTaps[k+1] : taps);
		int space = (nextTap - onsetTaps[k]) * tapLength;
		// the duration of the onset, or the longest duration that fits in its space, dotted or not
		std::pair<int, std::string> noteDur = durations.back();
		for (const auto& d : durations) {
			if (d.first <= std::min(onsetLength, space)) {
				noteDur = d;
				break;
			}
		}
		std::string note = (notes.empty() ? "" : notes[k % notes.size()]);
		// a dynamic is written only when it changes, as dynamics hold until the next one, also over rests
		std::string dynamic;
		if (!dynamics.empty()) {
			const std::string& thisDynamic = dynamics[k % dynamics.size()];
			if (thisDynamic != lastDynamic) dynamic = thisDynamic;
			lastDynamic = thisDynamic;
		}
		// a note that goes over a beat is written in parts tied to each other, where the parts after the first are durations only
		// as a duration after a tie is the note it is tied from (e.g. c'16~ 8)
		int noteStart = onsetTaps[k] * tapLength;
		std::vector<std::string> parts = beatParts(noteStart, noteDur.first);
		for (size_t p = 0; p < parts.size(); p++) {
			std::string token = (p == 0 ? note : "") + parts[p] + (p == 0 ? dynamic : "");
			if (p + 1 < parts.size()) token += "~";
			output.push_back(token);
		}
		// rests fill the rest of the space, along the beats too
		for (const std::string& restDur : beatParts(noteStart + noteDur.first, space - noteDur.first)) output.push_back("r" + restDur);
	}
	// a duration and a dynamic only where they change, as they are written by hand (see compactNotes())
	compactNotes(output);
	cmdOutput.outputVec = output;
	if (offset != requestedOffset) {
		cmdOutput.errorCode = 2;
		cmdOutput.errorStr = "\\euclide: " + std::to_string(onsets) + " onsets don't fit after an offset of " + std::to_string(requestedOffset) +
			", the offset is " + std::to_string(offset);
	}
	// the output replaces \euclide and its arguments, with its curly brackets (see genOutput())
	return cmdOutput;
}

//--------------------------------------------------------------
// \apply {\bar[.\inst] notes...} applies notes to the onsets of the line of a bar, spread over them as evenly as possible in time
// e.g. \apply {\1.\inst2 c' <c' ees'>}, and \apply {\bar[.\inst] durations...} applies the notes of the line, in turn, to durations
// e.g. \apply {\1.\inst2 8 8 4 2. 8} (see applyToLine())
CmdOutput Session::cmdApply(CmdInput& cmdInput, int lineNum, int numLines)
{
	CmdOutput cmdOutput = CmdOutput();
	if (!parsingBar) {
		return genError("\\apply must be used in a melodic line inside a bar definition");
	}
	if (cmdInput.inputVec.size() < 3) {
		return genError("\\apply takes a bar (e.g. \\1 or \\1.\\inst) followed by notes or durations, in curly brackets");
	}
	// \apply has raw arguments (see CommandSpec): it reads the name of its bar as it is written, and evaluates the rest of its arguments
	std::vector<std::string> args = {cmdInput.inputVec.begin()+1, cmdInput.inputVec.end()};
	size_t firstValue = (sharedData.loopsIndexes.count(args[0].substr(0, args[0].find('.'))) ? 1 : 0);
	CmdOutput evaluated = evalArgs({args.begin()+firstValue, args.end()}, lineNum, numLines);
	if (evaluated.errorCode == 3) return evaluated;
	args.resize(firstValue);
	args.insert(args.end(), evaluated.outputVec.begin(), evaluated.outputVec.end());
	if (args.size() < 2) {
		return genError("\\apply takes a bar (e.g. \\1 or \\1.\\inst) followed by notes or durations, in curly brackets");
	}
	std::pair<std::string, std::vector<std::string>> applied = applyToLine(args);
	if (!applied.first.empty()) return genError("\\apply: " + applied.first);
	cmdOutput.outputVec = applied.second;
	// the curly brackets are not included in the arguments, so we pop the size of the input vector plus one (see \euclide)
	return cmdOutput;
}

//--------------------------------------------------------------
CmdOutput Session::cmdPpqn(CmdInput& cmdInput, int lineNum, int numLines)
{
	if (cmdInput.inputVec.size() < 2) {
		return genError("\\ppqn command needs the PPQN number as an argument");
	}
	if (cmdInput.inputVec.size() > 2) {
		return genError("\\ppqn command takes one argument only");
	}
	if (!isNumber(cmdInput.inputVec[1])) {
		return genErrorAt(cmdInput.inputVec[1], "the argument to \\ppqn must be a number, not " + cmdInput.inputVec[1]);
	}
	int PPQNLocal = stoi(cmdInput.inputVec[1]);
	if (PPQNLocal != 24 && PPQNLocal != 48 && PPQNLocal != 96) {
		return genError("PPQN value can be 24, 48, or 96");
	}
	sharedData.PPQN = PPQNLocal;
	return CmdOutput();
}

//--------------------------------------------------------------
CmdOutput Session::cmdMidiclock(CmdInput& cmdInput, int lineNum, int numLines)
{
	if (cmdInput.inputVec.size() < 2) {
		return genError("\\midiclock takes one argument");
	}
	if (cmdInput.inputVec[1].compare("on") == 0) {
		// the MIDI clock goes to the ports opened with \openmidiport, not to the ports of instruments
		if (!sequencer.hasGenericMidiPorts()) {
			return genError("no MIDI port is open for the MIDI clock, open one with \\openmidiport first");
		}
		sequencer.setSendMidiClock(true);
		sharedData.PPQNTimeStamp = Clock::micros();
	}
	else if (cmdInput.inputVec[1].compare("off") == 0) {
		sequencer.setSendMidiClock(false);
	}
	else {
		return genErrorAt(cmdInput.inputVec[1], cmdInput.inputVec[1] + ": unknown argument, \\midiclock takes on or off");
	}
	return CmdOutput();
}

//--------------------------------------------------------------
CmdOutput Session::cmdInstorder(CmdInput& cmdInput, int lineNum, int numLines)
{
	if (cmdInput.inputVec.size() != sharedData.instruments.size()+1) {
		return genError("instrument list must be equal to number of instruments");
	}
	for (unsigned i = 1; i < cmdInput.inputVec.size(); i++) {
		sharedData.instrumentIndexesOrdered[i-1] = sharedData.instrumentIndexes[cmdInput.inputVec[i]];
	}
	return CmdOutput();
}

//--------------------------------------------------------------
CmdOutput Session::cmdPrint(CmdInput& cmdInput, int lineNum, int numLines)
{
	if (!cmdInput.isMainCmd) {
		return genError("\\print can only be a top command");
	}
	// strings are printed without their quotes (see plainText()), joined as genStrFromVec() joins tokens (without a space at the
	// line breaks of a text of many lines, e.g. of a bar)
	std::vector<std::string> v;
	v.reserve(cmdInput.inputVec.size());
	for (size_t i = 1; i < cmdInput.inputVec.size(); i++) v.push_back(plainText(cmdInput.inputVec[i]));
	return genNote(genStrFromVec(v));
}

//--------------------------------------------------------------
CmdOutput Session::cmdIf(CmdInput& cmdInput, int lineNum, int numLines)
{
	// \if condition \then { lines }, and after it \elseif condition \then { lines } and \else { lines }, with \then in the line
	// of its condition or in the line after it, and the lines in one line or in many (see collectingIf)
	// the condition is one value, evaluated as any argument is (e.g. \equal {a b}, see cmdCompare(), or a variable), which holds
	// unless it is 0 or empty, and the lines of the first branch of the chain whose condition holds (or of \else, if none holds) run
	// (an \elseif after a branch that has run doesn't evaluate its condition)
	// \if is raw (see commandTable()), so it gets the whole line, and splits it at \then itself, as the parser doesn't evaluate it
	const std::string& command = cmdInput.inputVec[0];
	int kind = (command == "\\if" ? 0 : (command == "\\elseif" ? 1 : (command == "\\else" ? 2 : 3)));
	const std::string usage = (kind == 2 ? "\\else takes the lines to run in curly brackets, e.g. \\else { \\print no }" :
		(kind == 3 ? "\\then takes the lines to run in curly brackets, e.g. \\then { \\print yes }" :
		command + " takes a condition, and \\then with the lines to run in curly brackets, in its line or in the next, e.g. " +
		command + " \\equal {$1 on} \\then { \\print yes }"));
	if (!cmdInput.isMainCmd) return genError(command + " must be at the start of a line");
	if ((kind == 1 || kind == 2) && !ifChainActive) return genError(command + " must come after the lines of \\if or \\elseif");
	if (kind == 3 && !ifAwaitingThen) return genError("\\then must come after \\if or \\elseif, in their line or in the next");
	std::vector<std::string> tokens(cmdInput.inputVec.begin() + 1, cmdInput.inputVec.end());
	// the end of the curly brackets that start at a token (they can have curly brackets of their own), or 0 if they don't close
	auto closingOf = [&](size_t start) -> size_t {
		int depth = 0;
		for (size_t i = start; i < tokens.size(); i++) {
			if (tokens[i] == "{") depth++;
			else if (tokens[i] == "}" && --depth == 0) return i;
		}
		return 0;
	};
	bool holds = true;
	if (kind < 2) {
		// the condition, up to \then (outside curly brackets), or to the end of the line, if \then is in the next line
		size_t thenPos = tokens.size();
		int depth = 0;
		for (size_t i = 0; i < tokens.size(); i++) {
			if (tokens[i] == "{") depth++;
			else if (tokens[i] == "}") depth--;
			else if (depth == 0 && tokens[i] == "\\then") {
				thenPos = i;
				break;
			}
		}
		// (a condition is one value, not curly brackets, as in \if {a == b} { lines }, which was the syntax before \then)
		if (thenPos == 0 || tokens[0] == "{") return genError(usage);
		// whether a branch of the chain has run, before this one
		bool taken = (kind == 1 && ifChainTaken);
		holds = !taken;
		if (!taken) {
			std::vector<std::string> condition(tokens.begin(), tokens.begin() + thenPos);
			CmdOutput evaluated = evalArgs(condition, lineNum, numLines);
			if (evaluated.errorCode == 3) return evaluated;
			if (evaluated.outputVec.size() != 1) {
				return genErrorAt(genStrFromVec(evaluated.outputVec), "the condition of " + command + " is one value, e.g. \\equal {$1 on}, not " + genStrFromVec(evaluated.outputVec));
			}
			std::string value = evaluated.outputVec[0];
			if (isQuoted(value)) value = value.substr(1, value.size() - 2);
			holds = valueHolds(value);
		}
		ifChainActive = false;
		ifAwaitingThen = true;
		ifThenHolds = holds;
		ifThenKind = kind;
		ifConditionLine = lineNum;
		// \then is in the next line
		if (thenPos == tokens.size()) return CmdOutput();
		tokens.erase(tokens.begin(), tokens.begin() + thenPos + 1);
		kind = 3;
	}
	if (kind == 3) {
		// the lines of the \if or \elseif before it
		ifAwaitingThen = false;
		holds = ifThenHolds;
		kind = ifThenKind;
	}
	else {
		// \else runs if no branch before it has run
		holds = !ifChainTaken;
	}
	// the lines
	if (tokens.empty() || tokens[0] != "{") return genError(usage);
	size_t bodyEnd = closingOf(0);
	ifLines.clear();
	ifHolds = holds;
	ifKind = kind;
	if (bodyEnd == 0) {
		// the closing curly bracket is in a line below, so the lines are collected until then (see parseString())
		std::string bodyStr = genStrFromVec({tokens.begin() + 1, tokens.end()});
		while (!bodyStr.empty() && isspace(bodyStr.front())) bodyStr.erase(0, 1);
		while (!bodyStr.empty() && isspace(bodyStr.back())) bodyStr.pop_back();
		if (!bodyStr.empty()) ifLines.push_back(std::make_pair(lineNum, bodyStr));
		ifDepth = 1 + curlyBracketBalance(bodyStr);
		collectingIf = true;
		return CmdOutput();
	}
	// all in this line, which can go on with the next branch of the chain
	std::string bodyStr = genStrFromVec({tokens.begin() + 1, tokens.begin() + bodyEnd});
	if (!bodyStr.empty()) ifLines.push_back(std::make_pair(lineNum, bodyStr));
	CmdOutput output = finishIfBranch(numLines);
	if (output.errorCode == 3) return output;
	std::vector<std::string> rest(tokens.begin() + bodyEnd + 1, tokens.end());
	if (!rest.empty()) {
		if (rest[0] != "\\elseif" && rest[0] != "\\else") return genError("after the lines of " + command + " can come only \\elseif or \\else");
		CmdInput next = {rest, std::vector<std::string>(), false, true};
		return parseCommand(next, lineNum, numLines);
	}
	return output;
}

//--------------------------------------------------------------
CmdOutput Session::cmdCompare(CmdInput& cmdInput, int lineNum, int numLines)
{
	// \equal {a b} gives 1 if a and b are equal, and 0 otherwise, as numbers if both are numbers (so 2 equals 2.0), and otherwise
	// as they are written, without quotes; \greater {a b} gives 1 if a is greater than b, and \less {a b} if it is less, and they
	// compare numbers only; \startswith {a b} and \endswith {a b} give 1 if a starts, or ends, with b, as they are written, without
	// quotes (e.g. \endswith {$ ".sf2"}); the result is a value, e.g. the condition of \if (see cmdIf())
	const std::string& command = cmdInput.inputVec[0];
	// at the start of a line, the curly brackets are in the arguments
	std::vector<std::string> args(cmdInput.inputVec.begin() + 1, cmdInput.inputVec.end());
	if (args.size() >= 2 && args.front() == "{" && args.back() == "}") args = std::vector<std::string>(args.begin() + 1, args.end() - 1);
	// (a command inside them takes the value after it as its argument, so it goes last, e.g. \equal {insert \editor.mode})
	if (args.size() != 2) {
		bool affix = (command == "\\startswith" || command == "\\endswith");
		return genError(command + " takes two values in curly brackets, e.g. " + command + (affix ? " {$ \".sf2\"}" : " {\\x 3}") +
				", and a command that takes an argument goes last, e.g. \\equal {insert \\editor.mode}");
	}
	auto unquoted = [&](const std::string& s) { return isQuoted(s) ? s.substr(1, s.size() - 2) : s; };
	std::string a = unquoted(args[0]), b = unquoted(args[1]);
	bool numbers = (isNumber(a) || isFloat(a)) && (isNumber(b) || isFloat(b));
	bool result = false;
	if (command == "\\equal") {
		result = (numbers ? std::stod(a) == std::stod(b) : a == b);
	}
	else if (command == "\\startswith") {
		result = (a.compare(0, b.size(), b) == 0 && a.size() >= b.size());
	}
	else if (command == "\\endswith") {
		result = (a.size() >= b.size() && a.compare(a.size() - b.size(), b.size(), b) == 0);
	}
	else {
		if (!numbers) return genErrorAt((isNumber(a) || isFloat(a)) ? args[1] : args[0], command + " compares numbers, not " + a + " and " + b);
		result = (command == "\\greater" ? std::stod(a) > std::stod(b) : std::stod(a) < std::stod(b));
	}
	return genOutput(result ? "1" : "0");
}

//--------------------------------------------------------------
CmdOutput Session::finishIfBranch(int numLines)
{
	// the branch has its lines (ifLines), whether they run (ifHolds), and its kind (ifKind), and the lines it runs can have
	// conditions of their own, so what the chain needs is kept before they run
	int kind = ifKind;
	bool holds = ifHolds;
	bool takenBefore = (kind > 0 && ifChainTaken);
	CmdOutput output = runIfLines(numLines);
	// after \if and \elseif, an \elseif or \else can come, which runs only if no branch has run, and \else ends the chain
	ifChainTaken = takenBefore || holds;
	ifChainActive = (kind < 2);
	return output;
}

//--------------------------------------------------------------
CmdOutput Session::runIfLines(int numLines)
{
	// the lines are taken, as running them may start another \if, which collects lines of its own
	std::vector<std::pair<int, std::string>> lines;
	lines.swap(ifLines);
	if (!ifHolds || lines.empty()) return CmdOutput();
	return runLines(lines, numLines, "\\if");
}

//--------------------------------------------------------------
CmdOutput Session::runLines(const std::vector<std::pair<int, std::string>>& lines, int numLines, const std::string& command,
		std::vector<BracketChunk>* chunks)
{
	// split into chunks as the editor does (definitions like bars, and single lines), and parse each chunk, as the body of a function
	// up to an error, or to a \break or \continue, which stop the lines of their loop (see cmdBreak())
	// the chunks can be given, found once for lines that run again with the same curly brackets (the rounds of \repeat, see runRepeat())
	std::vector<BracketChunk> found;
	if (chunks == nullptr || chunks->empty()) {
		std::vector<std::string> texts;
		texts.reserve(lines.size());
		for (const auto& line : lines) texts.push_back(line.second);
		found = CodeText::findBracketChunksInLines(texts);
		if (chunks != nullptr) *chunks = found;
	}
	std::pair<int, std::string> p = std::make_pair(0, "");
	for (const BracketChunk& chunk : (chunks != nullptr ? *chunks : found)) {
		if (chunk.errorLine > -1) return genError(chunk.errorStr + " in the lines of " + command);
		std::vector<std::pair<int, std::string>> chunkLines(lines.begin() + chunk.top, lines.begin() + chunk.bottom + 1);
		p = parseLines(chunkLines, numLines, true);
		if (p.first == 3) return genError(p.second);
		if (loopInterrupted()) break;
	}
	// the notes of its lines stay at their lines (see lineNotes), so only a warning of the last line is given again
	if (p.first < 2) return CmdOutput();
	return genOutputFuncs(p);
}

//--------------------------------------------------------------
void Session::enterLoop()
{
	loopState.depth++;
}

//--------------------------------------------------------------
void Session::leaveLoop()
{
	loopState.depth--;
}

//--------------------------------------------------------------
CmdOutput Session::traverseArgs(const std::vector<std::string>& tokens, int lineNum, int numLines)
{
	// $.traverse { lines }, inside a function: the lines run for every argument of the function, with $ replaced by the argument
	// as \list.traverse runs them for every item of a list (see traverseList()), in this line or in the lines below it
	bool inFunction = false;
	std::vector<std::string> args = loopItemsOfArgs(inFunction);
	if (!inFunction) return genError("$.traverse goes through the arguments of a function, so it must be inside a function");
	std::string body = genStrFromVec({tokens.begin() + 1, tokens.end()});
	size_t firstNonSpace = body.find_first_not_of(" \t");
	if (firstNonSpace == std::string::npos || body[firstNonSpace] != '{') {
		return genError("$.traverse takes the lines to run for every argument in curly brackets, e.g. $.traverse { \\print $ }");
	}
	body = body.substr(firstNonSpace + 1);
	traverseOverArgs = true;
	traverseArgItems = args;
	traverseLines.clear();
	traverseDepth = 1 + curlyBracketBalance(body);
	if (traverseDepth > 0) {
		// the closing curly bracket is in a line below, so the lines are collected until then (see parseString())
		while (!body.empty() && isspace(body.front())) body.erase(0, 1);
		while (!body.empty() && isspace(body.back())) body.pop_back();
		if (!body.empty()) traverseLines.push_back(std::make_pair(lineNum, body));
		traversingList = true;
		return CmdOutput();
	}
	size_t closing = body.rfind('}');
	body = body.substr(0, closing);
	while (!body.empty() && isspace(body.back())) body.pop_back();
	if (!body.empty()) traverseLines.push_back(std::make_pair(lineNum, body));
	return traverseList(numLines);
}

//--------------------------------------------------------------
bool Session::loopInterrupted()
{
	// \return ends the lines of the loop too, and the loop (see functionReturned())
	return loopState.breakLevels > 0 || loopState.continueLoop || functionReturned();
}

//--------------------------------------------------------------
bool Session::functionReturned()
{
	// the innermost function that runs has given its value with \return, which ends it, also inside a \repeat or a traverse
	return !functionReturns.empty() && functionReturns.back().returned;
}

//--------------------------------------------------------------
bool Session::takeContinue()
{
	if (!loopState.continueLoop) return false;
	loopState.continueLoop = false;
	return true;
}

//--------------------------------------------------------------
bool Session::takeBreak()
{
	// a \break of more levels ends this loop, and leaves the rest for the loops around it
	if (loopState.breakLevels == 0) return false;
	loopState.breakLevels--;
	return true;
}

//--------------------------------------------------------------
std::vector<std::string> Session::loopItemsOfArgs(bool& inFunction)
{
	inFunction = !functionArgs.empty();
	return (inFunction ? functionArgs.back() : std::vector<std::string>());
}

//--------------------------------------------------------------
CmdOutput Session::cmdBreak(CmdInput& cmdInput, int lineNum, int numLines)
{
	// \break ends the loop it is in (\repeat or traverse), also from inside an \if in it, and \break 2 ends the loop around it too
	// (the lines after it, in the loop and in the \if, don't run, see loopInterrupted())
	if (loopState.depth == 0) return genError("\\break must be inside \\repeat or traverse");
	int levels = 1;
	if (cmdInput.inputVec.size() > 2) return genError("\\break takes no arguments, or the number of loops it ends");
	if (cmdInput.inputVec.size() == 2) {
		if (!isNumber(cmdInput.inputVec[1]) || stoi(cmdInput.inputVec[1]) < 1) {
			return genErrorAt(cmdInput.inputVec[1], "\\break takes the number of loops it ends, from 1, not " + cmdInput.inputVec[1]);
		}
		levels = stoi(cmdInput.inputVec[1]);
		if (levels > loopState.depth) {
			return genErrorAt(cmdInput.inputVec[1], "\\break " + cmdInput.inputVec[1] + ": there " + (loopState.depth == 1 ? "is 1 loop" : "are " + std::to_string(loopState.depth) + " loops") + " around it");
		}
	}
	loopState.breakLevels = levels;
	return CmdOutput();
}

//--------------------------------------------------------------
CmdOutput Session::cmdContinue(CmdInput& cmdInput, int lineNum, int numLines)
{
	// \continue goes on with the next round of the loop it is in, without the lines after it
	if (loopState.depth == 0) return genError("\\continue must be inside \\repeat or traverse");
	if (cmdInput.inputVec.size() > 1) return genError("\\continue takes no arguments");
	loopState.continueLoop = true;
	return CmdOutput();
}

//--------------------------------------------------------------
// an expression in curly brackets inside a string starts at i (e.g. "{\\x}", see interpolateArgIndexes()), {\\n} and {\\t} aren't one
static bool isStringExpressionAt(const std::string& str, size_t i)
{
	if (str.compare(i, 2, "{\\") != 0) return false;
	return str.compare(i, 4, "{\\n}") != 0 && str.compare(i, 4, "{\\t}") != 0;
}

//--------------------------------------------------------------
// a value inside a string, without its own quotes (e.g. an argument "foo bar" in "{$1} baz" gives "foo bar baz")
static std::string unquoted(const std::string& value)
{
	if (value.size() >= 2 && value.front() == '"' && value.back() == '"') return value.substr(1, value.size() - 2);
	return value;
}

// the lines of \repeat for a round, with $n replaced by the number of the round, except inside the lines of a \repeat in them,
// whose $n is its own; inside a string, {$n} is replaced, as in an f-string of Python, and so is $n inside {$[...]}
// (the argument at an index, see argAtIndex()); arithmetic written after $n (e.g. $n*7) is an error, as it is done with commands
static std::vector<std::pair<int, std::string>> linesOfRound(const std::vector<std::pair<int, std::string>>& lines, const std::string& roundStr,
		std::string& error)
{
	std::vector<std::pair<int, std::string>> result;
	// the depth of the curly brackets of a \repeat in the lines, and whether one has been seen whose curly bracket hasn't come yet
	int protectDepth = 0;
	bool repeatPending = false;
	auto isNAt = [](const std::string& str, size_t i) {
		return str[i] == '$' && i + 1 < str.size() && str[i+1] == 'n' && (i + 2 == str.size() || !isalnum((unsigned char)str[i+2]));
	};
	// $n with arithmetic written after it, e.g. $n*7-1, and the error that names it
	auto arithmeticError = [](const std::string& str, size_t i) {
		size_t end = i + 2;
		while (end < str.size() && std::string("+-*/%0123456789").find(str[end]) != std::string::npos) end++;
		return str.substr(i, end - i) + ": arithmetic is done with commands, e.g. $[\\mult $n 7] in place of $n*7, see \\help \\repeat";
	};
	auto arithmeticAt = [](const std::string& str, size_t i) {
		return i + 3 < str.size() && std::string("+-*/%").find(str[i+2]) != std::string::npos && isdigit((unsigned char)str[i+3]);
	};
	for (const auto& line : lines) {
		const std::string& str = line.second;
		std::string out;
		out.reserve(str.size() + 8);
		bool inString = false;
		int quoteDepth = 0;
		// the depth of the square brackets of {$[...]} in a string, and of the curly brackets of {\\expression} in a string
		int argDepth = 0, exprDepth = 0;
		size_t i = 0;
		while (i < str.size()) {
			char c = str[i];
			if (c == '"') {
				// (a pair of quotes nested in the string, after ^ or _, doesn't start or end it, see stepQuotes())
				int before = quoteDepth;
				inString = stepQuotes(str, i, quoteDepth);
				if (before == 0 || quoteDepth == 0) argDepth = exprDepth = 0;
			}
			if (inString && protectDepth == 0) {
				if (c == '{' && str.compare(i, 3, "{$[") == 0) {
					argDepth++;
					out += "{$[";
					i += 3;
					continue;
				}
				if (c == '{' && argDepth == 0 && exprDepth == 0 && isStringExpressionAt(str, i)) {
					exprDepth = 1;
					out += "{\\";
					i += 2;
					continue;
				}
				if (argDepth > 0 && c == '[') argDepth++;
				else if (argDepth > 0 && c == ']') argDepth--;
				if (exprDepth > 0 && c == '{') exprDepth++;
				else if (exprDepth > 0 && c == '}') exprDepth--;
				// {$n} in a string, or $n inside {$[...]} or inside {\\expression}
				bool braced = (c == '{' && i + 1 < str.size() && isNAt(str, i + 1));
				if (braced || ((argDepth > 0 || exprDepth > 0) && isNAt(str, i))) {
					size_t n = (braced ? i + 1 : i);
					if (arithmeticAt(str, n)) {
						error = arithmeticError(str, n);
						return result;
					}
					if (braced && n + 2 < str.size() && str[n+2] == '}') {
						out += roundStr;
						i = n + 3;
						continue;
					}
					if (!braced) {
						out += roundStr;
						i = n + 2;
						continue;
					}
				}
				out += c;
				i++;
				continue;
			}
			if (inString) {
				out += c;
				i++;
				continue;
			}
			if (c == '\\' && str.compare(i, 7, "\\repeat") == 0 && (i + 7 == str.size() || isspace((unsigned char)str[i+7]) || str[i+7] == '{')) {
				if (protectDepth == 0) repeatPending = true;
				out += str.substr(i, 7);
				i += 7;
				continue;
			}
			if (c == '{') {
				if (protectDepth > 0) protectDepth++;
				else if (repeatPending) {
					protectDepth = 1;
					repeatPending = false;
				}
			}
			else if (c == '}' && protectDepth > 0) protectDepth--;
			if (!isNAt(str, i) || protectDepth > 0) {
				out += c;
				i++;
				continue;
			}
			if (arithmeticAt(str, i)) {
				error = arithmeticError(str, i);
				return result;
			}
			out += roundStr;
			i += 2;
		}
		result.emplace_back(line.first, std::move(out));
	}
	return result;
}

//--------------------------------------------------------------
// the curly bracket that opens the lines of \repeat or \after: the last one outside other curly brackets, as what comes before
// it can have curly brackets of its own (e.g. \after \mult {$n 500} { ... }), or the size of the tokens if there is none
static size_t linesBracket(const std::vector<std::string>& tokens)
{
	size_t open = tokens.size();
	int depth = 0;
	for (size_t i = 0; i < tokens.size(); i++) {
		if (tokens[i] == "{") {
			if (depth == 0) open = i;
			depth++;
		}
		else if (tokens[i] == "}") depth--;
	}
	return open;
}

//--------------------------------------------------------------
CmdOutput Session::cmdRepeat(CmdInput& cmdInput, int lineNum, int numLines)
{
	// \repeat 3 { lines } runs the lines that many times, in one line or in many (see collectingRepeat), and the number is evaluated
	// as any argument (e.g. $#, the number of the arguments of the function it is in), and $n in the lines is the number of the round
	// (from 1, see linesOfRound()); \repeat 3 as i { lines } also gives the number of the round to the variable i (see runRepeat())
	const std::string usage = "\\repeat takes how many times it runs its lines, and the lines in curly brackets, e.g. \\repeat 3 { \\print $n }";
	if (!cmdInput.isMainCmd) return genError("\\repeat must be at the start of a line");
	std::vector<std::string> tokens(cmdInput.inputVec.begin() + 1, cmdInput.inputVec.end());
	size_t open = linesBracket(tokens);
	if (open == 0 || open >= tokens.size()) return genError(usage);
	// as and the name of a variable, before the curly brackets, which the number of the round is given to
	std::string roundVariable;
	size_t countEnd = open;
	if (open >= 2 && tokens[open-2] == "as") {
		roundVariable = tokens[open-1];
		countEnd = open - 2;
		if (countEnd == 0) return genError(usage);
		if (startsWith(roundVariable, "\\")) {
			return genErrorAt(roundVariable, "the variable of the round is written without a backslash, e.g. \\repeat 3 as i { \\print \\i }");
		}
	}
	else if (std::find(tokens.begin(), tokens.begin() + open, "as") != tokens.begin() + open) {
		return genError("as takes the name of a variable, right before the curly brackets, e.g. \\repeat 3 as i { \\print \\i }");
	}
	CmdOutput evaluated = evalArgs({tokens.begin(), tokens.begin() + countEnd}, lineNum, numLines);
	if (evaluated.errorCode == 3) return evaluated;
	if (evaluated.outputVec.size() != 1 || !isNumber(evaluated.outputVec[0]) || stoi(evaluated.outputVec[0]) < 0) {
		return genErrorAt(genStrFromVec(evaluated.outputVec), "\\repeat runs its lines a whole number of times, from 0, not " + genStrFromVec(evaluated.outputVec));
	}
	int count = stoi(evaluated.outputVec[0]);
	// the lines, up to their closing curly bracket, in this line or in the lines below it
	int depth = 0;
	size_t close = 0;
	for (size_t i = open; i < tokens.size(); i++) {
		if (tokens[i] == "{") depth++;
		else if (tokens[i] == "}" && --depth == 0) {
			close = i;
			break;
		}
	}
	repeatLines.clear();
	repeatCount = count;
	repeatVariable = roundVariable;
	if (close == 0) {
		std::string bodyStr = genStrFromVec({tokens.begin() + open + 1, tokens.end()});
		while (!bodyStr.empty() && isspace(bodyStr.front())) bodyStr.erase(0, 1);
		while (!bodyStr.empty() && isspace(bodyStr.back())) bodyStr.pop_back();
		if (!bodyStr.empty()) repeatLines.push_back(std::make_pair(lineNum, bodyStr));
		repeatDepth = 1 + curlyBracketBalance(bodyStr);
		collectingRepeat = true;
		return CmdOutput();
	}
	if (close + 1 < tokens.size()) return genError("nothing can come after the lines of \\repeat");
	std::string bodyStr = genStrFromVec({tokens.begin() + open + 1, tokens.begin() + close});
	if (!bodyStr.empty()) repeatLines.push_back(std::make_pair(lineNum, bodyStr));
	return runRepeat(numLines);
}

//--------------------------------------------------------------
CmdOutput Session::runRepeat(int numLines)
{
	// the lines are taken, as running them may start another \repeat, which collects lines of its own
	std::vector<std::pair<int, std::string>> lines;
	lines.swap(repeatLines);
	int count = repeatCount;
	std::string roundVariable;
	roundVariable.swap(repeatVariable);
	// the lines of \after, which run later (see cmdAfter())
	if (repeatAfterMs >= 0) {
		double ms = repeatAfterMs;
		repeatAfterMs = -1;
		if (lines.empty()) return CmdOutput();
		std::lock_guard<std::mutex> lock(scheduledLinesMutex);
		auto due = std::chrono::steady_clock::now() + std::chrono::microseconds((long long)(ms * 1000.0));
		scheduledLines.push_back(ScheduledLines{due, std::move(lines), afterPane, afterLine});
		return CmdOutput();
	}
	if (lines.empty()) return CmdOutput();
	LoopFrame loop;
	CmdOutput output = CmdOutput();
	// the chunks of the lines, found in the first round, as $n becomes a number in every round, which doesn't change its curly brackets
	std::vector<BracketChunk> chunks;
	std::vector<std::pair<int, std::string>> roundTemplate;
	static const std::string roundMark(1, '\x01');
	for (int round = 1; round <= count; round++) {
		// the variable of as gets the number of the round, as \var does (so inside a function, it is local to it)
		if (!roundVariable.empty()) {
			std::unordered_map<std::string, variable>& scope = variableScopeFor("\\" + roundVariable);
			auto existing = scope.find("\\" + roundVariable);
			if (existing != scope.end()) {
				existing->second = variable();
				existing->second.varStr = std::to_string(round);
			}
			else {
				CmdInput varInput = {{"\\var", roundVariable, std::to_string(round)}, std::vector<std::string>(), false, true};
				CmdOutput varOutput = cmdVariable(varInput, lines.front().first, numLines);
				if (varOutput.errorCode == 3) return varOutput;
			}
		}
		// the lines with a mark where the number of the round goes, made in the first round, as the places of $n are the same in
		// every round, and the lines of each round with the number in place of the mark (a character that is not written in code)
		if (round == 1) {
			std::string roundError;
			roundTemplate = linesOfRound(lines, roundMark, roundError);
			// the error names $n with what is written after it (e.g. $n*2: arithmetic is done with commands, see linesOfRound())
			if (!roundError.empty()) return genErrorAt(roundError.substr(0, roundError.find(':')), roundError);
		}
		const std::string roundStr = std::to_string(round);
		std::vector<std::pair<int, std::string>> roundLines = roundTemplate;
		for (auto& line : roundLines) {
			for (size_t at = line.second.find(roundMark); at != std::string::npos; at = line.second.find(roundMark, at + roundStr.size())) {
				line.second.replace(at, roundMark.size(), roundStr);
			}
		}
		output = runLines(roundLines, numLines, "\\repeat", &chunks);
		if (output.errorCode == 3) {
			loopState.breakLevels = 0;
			loopState.continueLoop = false;
			return output;
		}
		if (takeContinue()) continue;
		if (takeBreak()) break;
		if (functionReturned()) break;
	}
	return output;
}

//--------------------------------------------------------------
CmdOutput Session::cmdOsc(CmdInput& cmdInput, int lineNum, int numLines)
{
	if (cmdInput.inputVec.size() < 2) {
		std::string cmd;
		if (cmdInput.inputVec[0].compare("\\osc") == 0) cmd = "\\osc";
		else cmd = "\\oscclient";
		return genError(cmd + " command takes one argument, the name of the OSC client");
	}
	std::string oscClientName = "\\" + cmdInput.inputVec[1];
	// the clients are stored with the backslash of their name
	if (oscClients.find(oscClientName) != oscClients.end()) {
		// a file that \reload runs again keeps the client it made, which its methods in the file set up again
		if (reloadDepth > 0) return CmdOutput();
		return genError("OSC client already exists");
	}
	if (isReservedName(oscClientName)) {
		return genErrorAt(cmdInput.inputVec[1], cmdInput.inputVec[1] + " can't be the name of an OSC client, " + oscClientName + " is a command");
	}
	std::string taken = nameTakenError(oscClientName, NameKind::oscClient);
	if (!taken.empty()) return genError(taken);
	oscClients[oscClientName] = makeOscSender();
	commandsMap[livelily][oscClientName.substr(1)[0]][oscClientName] = Colors::lightSeaGreen;
	return CmdOutput();
}

//--------------------------------------------------------------
CmdOutput Session::cmdOscserver(CmdInput& cmdInput, int lineNum, int numLines)
{
	if (cmdInput.inputVec.size() < 2) {
		return genError("\\oscserver command takes one argument, the name of the OSC server");
	}
	std::string oscServerName = "\\" + cmdInput.inputVec[1];
	if (isReservedName(oscServerName)) {
		return genErrorAt(cmdInput.inputVec[1], cmdInput.inputVec[1] + " can't be the name of an OSC server, " + oscServerName + " is a command");
	}
	std::string taken = nameTakenError(oscServerName, NameKind::oscServer);
	if (!taken.empty()) return genError(taken);
	// the servers are stored with the backslash of their name
	if (oscServers.find(oscServerName) != oscServers.end()) {
		// a file that \reload runs again keeps the server it made, which its methods in the file set up again
		if (reloadDepth > 0) return CmdOutput();
		return genError("OSC server already exists");
	}
	oscServers[oscServerName] = makeOscReceiver();
	commandsMap[livelily][oscServerName.substr(1)[0]][oscServerName] = Colors::lightSeaGreen;
	return CmdOutput();
}

//--------------------------------------------------------------
CmdOutput Session::cmdUgen(CmdInput& cmdInput, int lineNum, int numLines)
{
	// \ugen name {sineloop lowpass}: a stack of classes of Pyo, as \instname.stack makes, which no instrument plays
	// it is made stopped, \name.play starts it and \name.stop releases it, and \name.sineloop feedback 0.5 sets its stages
	// made again with the same name, it is replaced, and plays if the one it replaces played
	const std::string example = "e.g. \\ugen foo {sineloop lowpass}";
	if (cmdInput.inputVec.size() < 2) {
		return genError("\\ugen takes a name and the classes of Pyo of its stack, " + example);
	}
	// its name is the name of a Python object too (see _LiveLilyUgen), and its classes arrive without their curly brackets (see ArgsShape)
	const std::string& plainName = cmdInput.inputVec[1];
	CmdOutput named = checkNewName(plainName, NameKind::ugen);
	if (named.errorCode == 3) return named;
	std::string ugenName = "\\" + plainName;
	std::vector<std::string> classes = {cmdInput.inputVec.begin() + 2, cmdInput.inputVec.end()};
	if (classes.empty()) {
		return genError("\\ugen takes the classes of Pyo of its stack after its name, " + example);
	}
	// the one it replaces is silenced and removed, and its amplitude, where it plays, and whether it plays go to the new one
	Ugen ugen;
	auto existing = ugens.find(ugenName);
	bool wasPlaying = false;
	if (existing != ugens.end()) {
		wasPlaying = existing->second.playing;
		ugen.amp = existing->second.amp;
		ugen.out = existing->second.out;
		ugen.pan = existing->second.pan;
		ugen.panUgen = existing->second.panUgen;
	}
	// the classes are checked, and the ugens among them copied (e.g. \ugen bar {\foo freeverb}), before the one it replaces is removed
	// so that it can be made from itself (e.g. \ugen foo {\foo freeverb})
	ResolvedStages resolved;
	CmdOutput checked = checkUgenClasses(classes, resolved);
	if (checked.errorCode == 3) return checked;
#ifndef USEPYO
	(void)wasPlaying;
	return genError("\\ugen needs Python and pyo, which this LiveLily is built without");
#else
	initPyo();
	if (!pyoSet) return genError("pyo couldn't start");
	if (existing != ugens.end()) {
		sharedData.pyo.eval("_livelily_ugen_remove_('" + plainName + "')");
		ugens.erase(existing);
	}
	CmdOutput built = addResolvedStages(plainName, ugen.stages, resolved, 1, true);
	if (built.errorCode == 3) {
		sharedData.pyo.eval("_livelily_ugen_remove_('" + plainName + "')");
		return built;
	}
	if (ugen.amp != 1.0) sharedData.pyo.eval("_livelily_ugen_amp_('" + plainName + "', " + std::to_string(ugen.amp) + ")");
	if (ugen.out != 0) sharedData.pyo.eval("_livelily_stack_out_('" + plainName + "', " + std::to_string(ugen.out) + ")");
	if (!ugen.panUgen.empty()) sharedData.pyo.eval("_livelily_stack_panugen_('" + plainName + "', '" + ugen.panUgen.substr(1) + "')");
	else if (ugen.pan != 0) sharedData.pyo.eval("_livelily_stack_pan_('" + plainName + "', " + std::to_string(ugen.pan) + ")");
	if (wasPlaying) {
		std::string answer = sharedData.pyo.eval("_livelily_ugen_play_('" + plainName + "', True)");
		if (startsWith(answer, "error: ")) return genError("play: " + answer.substr(7));
		ugen.playing = true;
	}
	ugens[ugenName] = ugen;
	commandsMap[livelily][plainName[0]][ugenName] = Colors::lightSeaGreen;
	if (std::find(keywords.begin(), keywords.end(), ugenName) == keywords.end()) keywords.push_back(ugenName);
	return built;
#endif
}

//--------------------------------------------------------------
CmdOutput Session::checkUgenClasses(const std::vector<std::string>& classes, ResolvedStages& resolved)
{
	// a ugen plays no notes, so it takes no number of notes, as a stack does
	if (!classes.empty() && (isNumber(classes.back()) || isFloat(classes.back()))) {
		return genErrorAt(classes.back(), classes.back() + ": a ugen plays no notes, so it takes no number of notes, e.g. \\ugen foo {sineloop lowpass}");
	}
	CmdOutput checked = resolveStackClasses(classes, resolved);
	if (checked.errorCode == 3) return checked;
	if (resolved.classes.empty()) return genError("a ugen takes the names of classes of Pyo, or of ugens, e.g. sineloop lowpass");
	return CmdOutput();
}

//--------------------------------------------------------------
CmdOutput Session::cmdEnv(CmdInput& cmdInput, int lineNum, int numLines)
{
	// \env name adsr, or \env name {adsr 15 30 65 90}: an envelope, a Pyo object of its name (see _LiveLilyEnv in pyo_classes.cpp)
	// with its breakpoints (see checkEnvelopeShape()), or the default ones of its kind
	// made again with the same name, it is replaced and keeps its duration, and the Pyo objects that took the one it replaces keep it
	const std::string example = "e.g. \\env foo {adsr 15 30 65 90}, or \\env foo adsr 15 30 65 90";
	if (cmdInput.inputVec.size() < 3) {
		return genError("\\env takes a name, the kind of the envelope, and its breakpoints (or the default ones of its kind), " + example);
	}
	// its name is the name of a Python object too, and the rest arrives without its curly brackets (see ArgsShape)
	const std::string& plainName = cmdInput.inputVec[1];
	CmdOutput named = checkNewName(plainName, NameKind::envelope);
	if (named.errorCode == 3) return named;
	std::string envName = "\\" + plainName;
	std::vector<std::string> args = {cmdInput.inputVec.begin() + 2, cmdInput.inputVec.end()};
	if (args.empty()) return genError("\\env takes the kind of the envelope after its name, " + example);
	Envelope envelope;
	envelope.kind = args[0];
	envelope.points = {args.begin() + 1, args.end()};
	CmdOutput checked = checkEnvelopeShape(envelope.kind, envelope.points);
	if (checked.errorCode == 3) return checked;
	auto existing = envelopes.find(envName);
	if (existing != envelopes.end()) {
		envelope.dur = existing->second.dur;
		envelope.low = existing->second.low;
		envelope.high = existing->second.high;
	}
#ifndef USEPYO
	return genError("\\env needs Python and pyo, which this LiveLily is built without");
#else
	if (!readyPyoHelpers()) return genError("pyo couldn't start");
	std::string list;
	for (const std::string& p : envelope.points) list += (list.empty() ? "" : ", ") + p;
	std::string answer = sharedData.pyo.eval("_livelily_env_('" + plainName + "', '" + envelope.kind + "', [" + list + "], " + std::to_string(envelope.dur / 1000.0) + ")");
	if (startsWith(answer, "error: ")) return genError("\\env: " + answer.substr(7));
	// the range of the one it replaces
	if (envelope.low != "0" || envelope.high != "1") {
		sharedData.pyo.eval("_livelily_env_call_('" + plainName + "', 'setRange', " + envelope.low + ", " + envelope.high + ")");
	}
	envelopes[envName] = envelope;
	commandsMap[livelily][plainName[0]][envName] = Colors::lightSeaGreen;
	if (std::find(keywords.begin(), keywords.end(), envName) == keywords.end()) keywords.push_back(envName);
	return CmdOutput();
#endif
}

//--------------------------------------------------------------
CmdOutput Session::cmdTable(CmdInput& cmdInput, int lineNum, int numLines)
{
	// \table name {cos 0 0 50 1 100 0}, \table name curve 0 0 50 1 100 0, \table name hann, or \table name new 2000 (milliseconds)
	// a Pyo table of its name (see _livelily_table_() in pyo_classes.cpp), made again with the same name, it is replaced
	const std::string example = "e.g. \\table foo {cos 0 0 50 1 100 0}, or \\table foo new 2000";
	if (cmdInput.inputVec.size() < 3) {
		return genError("\\table takes a name, the kind of the table, and what it is made of, " + example);
	}
	// its name is the name of a Python object too, and the rest arrives without its curly brackets (see ArgsShape)
	const std::string& plainName = cmdInput.inputVec[1];
	CmdOutput named = checkNewName(plainName, NameKind::table);
	if (named.errorCode == 3) return named;
	std::string tableName = "\\" + plainName;
	std::vector<std::string> args = {cmdInput.inputVec.begin() + 2, cmdInput.inputVec.end()};
	if (args.empty()) return genError("\\table takes the kind of the table after its name, " + example);
	Table table;
	table.kind = args[0];
	std::vector<std::string> rest = {args.begin() + 1, args.end()};
	if (table.kind == "hann") {
		if (!rest.empty()) return genErrorAt(rest[0], "hann takes no arguments, it is a Hann window");
	}
	else if (table.kind == "new") {
		// its length in milliseconds, one second by default
		if (rest.size() > 1) return genErrorAt(rest[1], "new takes one argument, the length of the table in milliseconds, e.g. \\table " + plainName + " new 2000");
		if (!rest.empty()) {
			if ((!isNumber(rest[0]) && !isFloat(rest[0])) || std::stod(rest[0]) <= 0) {
				return genErrorAt(rest[0], "the length of a table is a number of milliseconds greater than 0, not " + rest[0]);
			}
			table.dur = std::stod(rest[0]);
		}
	}
	else {
		table.points = rest;
		CmdOutput checked = checkEnvelopeShape(table.kind, table.points, true);
		if (checked.errorCode == 3) return checked;
	}
#ifndef USEPYO
	return genError("\\table needs Python and pyo, which this LiveLily is built without");
#else
	if (!readyPyoHelpers()) return genError("pyo couldn't start");
	std::string list;
	for (const std::string& p : table.points) list += (list.empty() ? "" : ", ") + p;
	std::string answer = sharedData.pyo.eval("_livelily_table_('" + plainName + "', '" + table.kind + "', [" + list + "], " + std::to_string(table.dur / 1000.0) + ")");
	if (startsWith(answer, "error: ")) return genError("\\table: " + answer.substr(7));
	tables[tableName] = table;
	commandsMap[livelily][plainName[0]][tableName] = Colors::lightSeaGreen;
	if (std::find(keywords.begin(), keywords.end(), tableName) == keywords.end()) keywords.push_back(tableName);
	return CmdOutput();
#endif
}

//--------------------------------------------------------------
std::pair<bool, CmdOutput> Session::isTable(std::vector<std::string>& commands)
{
	// \foo.get 1, \foo.shape {0 0 50 1 100 0}, \foo.tension 0.5, \foo.bias 0.5, \foo.dur 2000, and \foo.rec \myugen, of a table (see cmdTable())
	size_t dot = commands[0].find('.');
	std::string tableName = commands[0].substr(0, dot);
	auto it = tables.find(tableName);
	if (it == tables.end()) return std::make_pair(false, CmdOutput());
	Table& table = it->second;
	std::string plainName = tableName.substr(1);
	// the methods of its kind
	// the methods of its kind, of the methods of tables (see nameKinds())
	static const std::map<std::string, std::set<std::string>> kindMethods = {
		{"cos", {"get", "len", "shape"}}, {"curve", {"bias", "get", "len", "shape", "tension"}}, {"hann", {"get", "len"}}, {"new", {"bars", "cycles", "dur", "get", "len", "rec"}}
	};
	std::string methods;
	for (const std::string& m : nameKindEntry(NameKind::table)->methods) {
		if (kindMethods.at(table.kind).count(m)) methods += (methods.empty() ? "" : ", ") + m;
	}
	if (dot == std::string::npos) {
		return std::make_pair(true, genError(tableName + " takes a method, " + methods + ", e.g. " + tableName + ".get 1"));
	}
	std::string method = commands[0].substr(dot + 1);
	// the arguments of shape and bars arrive without their curly brackets (see ArgsShape), and one value can be in curly brackets
	std::vector<std::string> args = {commands.begin() + 1, commands.end()};
	if (args.size() >= 2 && args.front() == "{" && args.back() == "}") args = {args.begin() + 1, args.end() - 1};
	auto has = [&](const std::string& m) { return (", " + methods + ",").find(", " + m + ",") != std::string::npos; };
	if (!has(method)) {
		return std::make_pair(true, genErrorAt(method, method + ": unknown method of " + tableName + ", a table of kind " + table.kind + ", its methods are " + methods));
	}
	auto isValue = [&](const std::string& token) { return isNumber(token) || isFloat(token); };
	std::string call;
	if (method == "len" && !args.empty()) {
		// the length of a table of kind new in samples, at the sample rate of pyo, as dur sets it in milliseconds
		if (table.kind != "new") {
			return std::make_pair(true, genErrorAt(args[0], "len sets the length of a table of kind new only, " + tableName + " is a table of kind " + table.kind +
						", and its len gives its length, e.g. \\print " + tableName + ".len"));
		}
		if (args.size() != 1) return std::make_pair(true, genError("len takes the length of the table in samples, e.g. " + tableName + ".len 48000, or nothing, to give it"));
		if (!isNumber(args[0]) || std::stol(args[0]) < 1) {
			return std::make_pair(true, genErrorAt(args[0], "the length of a table in samples is a whole number greater than 0, not " + args[0]));
		}
#ifdef USEPYO
		std::string answer = sharedData.pyo.eval("_livelily_table_samples_('" + plainName + "', " + args[0] + ")");
		if (startsWith(answer, "error: ")) return std::make_pair(true, genError("len: " + answer.substr(7)));
		table.dur = std::stod(answer);
		return std::make_pair(true, CmdOutput());
#else
		return std::make_pair(true, genError("len needs Python and pyo, which this LiveLily is built without"));
#endif
	}
	if (method == "len") {
		// without an argument (or with empty curly brackets, inside a line, e.g. \add {\wave.len {} 1}), the number of values of the table
		// (e.g. 8192 of cos, or the samples of the length of new at the sample rate of pyo)
#ifdef USEPYO
		std::string answer = sharedData.pyo.eval("_livelily_table_len_('" + plainName + "')");
		if (startsWith(answer, "error: ")) return std::make_pair(true, genError("len: " + answer.substr(7)));
		return std::make_pair(true, genOutput(answer));
#else
		return std::make_pair(true, genError("len needs Python and pyo, which this LiveLily is built without"));
#endif
	}
	if (method == "get") {
		// the value at an index of the table, from 1 up to its length (see len), which pyo checks
		if (args.size() != 1) return std::make_pair(true, genError("get takes one argument, an index of the table from 1 up to its length (see len), e.g. " + tableName + ".get 1"));
		if (!isNumber(args[0]) || std::stoi(args[0]) < 1) {
			return std::make_pair(true, genErrorAt(args[0], "get takes an index of the table, a whole number from 1 up to its length (see len), not " + args[0]));
		}
#ifdef USEPYO
		std::string answer = sharedData.pyo.eval("_livelily_table_get_('" + plainName + "', " + args[0] + ")");
		if (startsWith(answer, "error: ")) return std::make_pair(true, genError("get: " + answer.substr(7)));
		return std::make_pair(true, genOutput(formatNumber(std::stod(answer), true)));
#else
		return std::make_pair(true, genError("get needs Python and pyo, which this LiveLily is built without"));
#endif
	}
	else if (method == "shape") {
		if (!args.empty() && args[0] == table.kind) args.erase(args.begin());
		if (args.empty()) return std::make_pair(true, genError("shape takes the pairs of " + table.kind + ", e.g. " + tableName + ".shape {0 0 50 1 100 0}"));
		std::vector<std::string> points = args;
		CmdOutput checked = checkEnvelopeShape(table.kind, points, true);
		if (checked.errorCode == 3) return std::make_pair(true, checked);
		std::string list;
		for (const std::string& p : points) list += (list.empty() ? "" : ", ") + p;
		call = "_livelily_table_shape_('" + plainName + "', [" + list + "])";
		table.points = points;
	}
	else if (method == "tension" || method == "bias") {
		// of the curves between the points of curve (see CurveTable of pyo)
		if (args.size() != 1 || !isValue(args[0])) {
			return std::make_pair(true, genError(method + " takes one argument, a number, e.g. " + tableName + "." + method + " 0.5"));
		}
		call = "_livelily_table_call_('" + plainName + "', '" + (method == "tension" ? "setTension" : "setBias") + "', " + args[0] + ")";
	}
	else if (method == "dur") {
		// without an argument (or with empty curly brackets, inside a line, e.g. \add {\wave.dur {} 50}), the length of the table in milliseconds
		// as dur, bars, or cycles set it (e.g. to \wait while it records)
		if (args.empty()) return std::make_pair(true, genOutput(formatNumber(table.dur, true)));
		if (args.size() != 1) return std::make_pair(true, genError("dur takes the length of the table in milliseconds, e.g. " + tableName + ".dur 2000, or nothing, to give it"));
		if (!isValue(args[0]) || std::stod(args[0]) <= 0) {
			return std::make_pair(true, genErrorAt(args[0], "the length of a table is a number of milliseconds greater than 0, not " + args[0]));
		}
		table.dur = std::stod(args[0]);
		call = "_livelily_table_length_('" + plainName + "', " + std::to_string(table.dur / 1000.0) + ")";
	}
	else if (method == "bars") {
		// the length of a number of bars, of the bar that plays (or the first bar of the loop that would play, when the sequencer is
		// stopped), or of the bars and loops given by their names, added together (e.g. \wave.bars 2, or \wave.bars {\1 \2})
		if (args.empty()) return std::make_pair(true, genError("bars takes a number of bars, or the names of bars or loops, e.g. " + tableName + ".bars 2"));
		auto barMs = [&](int bar) {
			return (sharedData.numBeats.count(bar) && sharedData.tempo.count(bar) ? (double)sharedData.numBeats[bar] * sharedData.tempo[bar] : 0.0);
		};
		double ms = 0;
		if (args.size() == 1 && isValue(args[0])) {
			double count = std::stod(args[0]);
			if (count <= 0) return std::make_pair(true, genErrorAt(args[0], "the number of bars must be greater than 0, not " + args[0]));
			int loop = (sequencer.isThreadRunning() ? sharedData.loopIndex : sharedData.tempLoopIndex);
			auto bars = sharedData.loopData.find(loop);
			if (bars == sharedData.loopData.end() || bars->second.empty()) {
				return std::make_pair(true, genError("there are no bars to take the length of, see \\bar"));
			}
			int bar = bars->second[0];
			if (sequencer.isThreadRunning() && sharedData.thisBarIndex < bars->second.size()) bar = bars->second[sharedData.thisBarIndex];
			ms = count * barMs(bar);
		}
		else {
			for (const std::string& arg : args) {
				auto loop = sharedData.loopsIndexes.find(arg);
				if (loop == sharedData.loopsIndexes.end()) {
					return std::make_pair(true, genErrorAt(arg, arg + " is not a bar or a loop, bars takes a number of bars, or the names of bars or loops"));
				}
				for (int bar : sharedData.loopData[loop->second]) ms += barMs(bar);
			}
		}
		if (ms <= 0) return std::make_pair(true, genError("the bars have no length"));
		table.dur = ms;
		call = "_livelily_table_length_('" + plainName + "', " + std::to_string(table.dur / 1000.0) + ")";
	}
	else if (method == "cycles") {
		// the length of a number of cycles of a ugen, at the frequency of its first tone generator (e.g. \wave.cycles 4 \oscil)
		std::string count, ugenName;
		for (const std::string& arg : args) {
			if (isValue(arg) && count.empty()) count = arg;
			else if (ugens.count(arg) && ugenName.empty()) ugenName = arg;
			else if (ugens.count("\\" + arg)) {
				return std::make_pair(true, genErrorAt(arg, arg + ": cycles takes a ugen with its backslash, e.g. " + tableName + ".cycles 4 \\" + arg));
			}
			else return std::make_pair(true, genErrorAt(arg, "cycles takes a number of cycles and a ugen, e.g. " + tableName + ".cycles 4 \\myugen, not " + arg));
		}
		if (count.empty() || ugenName.empty()) return std::make_pair(true, genError("cycles takes a number of cycles and a ugen, e.g. " + tableName + ".cycles 4 \\myugen"));
		if (std::stod(count) <= 0) return std::make_pair(true, genErrorAt(count, "the number of cycles must be greater than 0, not " + count));
#ifdef USEPYO
		std::string freq = sharedData.pyo.eval("_livelily_ugen_freq_('" + ugenName.substr(1) + "')");
		if (startsWith(freq, "error: ")) return std::make_pair(true, genErrorAt(ugenName, "cycles: " + ugenName + ": " + freq.substr(7)));
		table.dur = std::stod(count) * 1000.0 / std::stod(freq);
		call = "_livelily_table_length_('" + plainName + "', " + std::to_string(table.dur / 1000.0) + ")";
#else
		return std::make_pair(true, genError("cycles needs Python and pyo, which this LiveLily is built without"));
#endif
	}
	else if (method == "rec") {
		// the waveform of a ugen, from now until the table is full, the same as \myugen.rec (see isUgen()): a copy of the ugen, never heard,
		// from phase 0 and without envelopes (see _livelily_ugen_record_() in pyo_classes.cpp)
		if (args.size() != 1) return std::make_pair(true, genError("rec takes one argument, the ugen to record, e.g. " + tableName + ".rec \\myugen"));
		auto ugen = ugens.find(args[0]);
		if (ugen == ugens.end() && ugens.count("\\" + args[0])) {
			return std::make_pair(true, genErrorAt(args[0], args[0] + ": rec takes a ugen with its backslash, e.g. " + tableName + ".rec \\" + args[0]));
		}
		if (ugen == ugens.end()) return std::make_pair(true, genErrorAt(args[0], args[0] + " is not a ugen, rec records the output of a ugen (see \\ugen)"));
#ifdef USEPYO
		std::string answer = sharedData.pyo.eval("_livelily_ugen_rec_('" + args[0].substr(1) + "', '" + plainName + "')");
		if (startsWith(answer, "error: ")) return std::make_pair(true, genError("rec: " + answer.substr(7)));
#endif
		return std::make_pair(true, CmdOutput());
	}
#ifdef USEPYO
	std::string answer = sharedData.pyo.eval(call);
	if (startsWith(answer, "error: ")) return std::make_pair(true, genError(method + ": " + answer.substr(7)));
#endif
	return std::make_pair(true, CmdOutput());
}

//--------------------------------------------------------------
std::pair<bool, CmdOutput> Session::isEnvelope(std::vector<std::string>& commands)
{
	// \foo.shape {15 30 65 90}, \foo.dur 2, \foo.play, and \foo.stop, of an envelope (see cmdEnv())
	size_t dot = commands[0].find('.');
	std::string envName = commands[0].substr(0, dot);
	auto it = envelopes.find(envName);
	if (it == envelopes.end()) return std::make_pair(false, CmdOutput());
	Envelope& envelope = it->second;
	std::string plainName = envName.substr(1);
	const std::string methods = methodsOf(NameKind::envelope);
	if (dot == std::string::npos) {
		return std::make_pair(true, genError(envName + " takes a method, " + methods + ", e.g. " + envName + ".play"));
	}
	std::string method = commands[0].substr(dot + 1);
	// the arguments of shape arrive without their curly brackets (see ArgsShape), and one value can be in curly brackets
	std::vector<std::string> args = {commands.begin() + 1, commands.end()};
	if (args.size() >= 2 && args.front() == "{" && args.back() == "}") args = {args.begin() + 1, args.end() - 1};
	std::string call;
	if (method == "play" || method == "stop") {
		if (!args.empty()) return std::make_pair(true, genErrorAt(args[0], method + " takes no arguments"));
		call = "_livelily_env_call_('" + plainName + "', '" + method + "')";
	}
	else if (method == "dur") {
		// its duration in milliseconds, which its breakpoints are percentages of (the copies that instruments play last as their notes)
		if (args.size() != 1) return std::make_pair(true, genError("dur takes one argument, the duration of the envelope in milliseconds, e.g. " + envName + ".dur 2000"));
		if ((!isNumber(args[0]) && !isFloat(args[0])) || std::stod(args[0]) <= 0) {
			return std::make_pair(true, genErrorAt(args[0], "the duration of an envelope is a number of milliseconds greater than 0, not " + args[0]));
		}
		envelope.dur = std::stod(args[0]);
		call = "_livelily_env_call_('" + plainName + "', 'setDur', " + std::to_string(envelope.dur / 1000.0) + ")";
	}
	else if (method == "range") {
		// the values its shape goes between, a value from 0 to 1 going from the first to the second (e.g. 200 to 2000 Hz)
		if (args.size() != 2) return std::make_pair(true, genError("range takes two arguments, the values the envelope goes from and to, e.g. " + envName + ".range 200 2000"));
		for (const std::string& arg : args) {
			if (!isNumber(arg) && !isFloat(arg)) return std::make_pair(true, genErrorAt(arg, "the range of an envelope is two numbers, not " + arg));
		}
		call = "_livelily_env_call_('" + plainName + "', 'setRange', " + args[0] + ", " + args[1] + ")";
		envelope.low = args[0];
		envelope.high = args[1];
	}
	else if (method == "shape") {
		// the breakpoints of its kind, which can be written first (e.g. \foo.shape {adsr 15 30 65 90}), but can't change
		if (!args.empty() && !isNumber(args[0]) && !isFloat(args[0])) {
			if (args[0] != envelope.kind) {
				return std::make_pair(true, genErrorAt(args[0], envName + " is " + envelope.kind + ", and another kind is made with \\env, e.g. \\env " + plainName + " " + args[0]));
			}
			args.erase(args.begin());
		}
		if (args.empty()) return std::make_pair(true, genError("shape takes the breakpoints of " + envelope.kind + ", e.g. " + envName + ".shape {15 30 65 90}"));
		std::vector<std::string> points = args;
		CmdOutput checked = checkEnvelopeShape(envelope.kind, points);
		if (checked.errorCode == 3) return std::make_pair(true, checked);
		std::string list;
		for (const std::string& p : points) list += (list.empty() ? "" : ", ") + p;
		call = "_livelily_env_call_('" + plainName + "', 'setShape', [" + list + "])";
		envelope.points = points;
	}
	else {
		return std::make_pair(true, genErrorAt(method, method + ": unknown method of " + envName + ", its methods are " + methods));
	}
#ifdef USEPYO
	std::string answer = sharedData.pyo.eval(call);
	if (startsWith(answer, "error: ")) return std::make_pair(true, genError(method + ": " + answer.substr(7)));
#endif
	return std::make_pair(true, CmdOutput());
}

//--------------------------------------------------------------
std::pair<bool, CmdOutput> Session::isUgen(std::vector<std::string>& commands)
{
	// \foo.play, \foo.stop, \foo.amp, \foo.freq, \foo.pan, \foo.stack, \foo.rec, and \foo.stagename attribute value, of a ugen (see cmdUgen())
	size_t dot = commands[0].find('.');
	std::string ugenName = commands[0].substr(0, dot);
	auto it = ugens.find(ugenName);
	if (it == ugens.end()) return std::make_pair(false, CmdOutput());
	Ugen& ugen = it->second;
	std::string plainName = ugenName.substr(1);
	// its methods, and the stages of its stack
	std::vector<std::string> stageNames;
	for (const Instrument::PyoStage& stage : ugen.stages) stageNames.push_back(stage.name);
	const std::string ugenMethods = methodsOf(NameKind::ugen, stageNames);
	if (dot == std::string::npos) {
		return std::make_pair(true, genError(ugenName + " takes a method, " + ugenMethods + ", e.g. " + ugenName + ".play"));
	}
	std::string method = commands[0].substr(dot + 1);
	std::vector<std::string> args = {commands.begin() + 1, commands.end()};
	if (method == "play" || method == "stop") {
		if (!args.empty()) return std::make_pair(true, genErrorAt(args[0], method + " takes no arguments"));
#ifdef USEPYO
		std::string answer = sharedData.pyo.eval("_livelily_ugen_play_('" + plainName + "', " + (method == "play" ? "True" : "False") + ")");
		if (startsWith(answer, "error: ")) return std::make_pair(true, genError(method + ": " + answer.substr(7)));
#endif
		ugen.playing = (method == "play");
		return std::make_pair(true, CmdOutput());
	}
	// the arguments can be in curly brackets, as any arguments
	if (args.size() >= 2 && args.front() == "{" && args.back() == "}") args = {args.begin() + 1, args.end() - 1};
	if (method == "freq") {
		// the frequency of its first tone generator, as \tablename.cycles takes it (e.g. to know how many cycles fit in a table)
		if (!args.empty()) {
			return std::make_pair(true, genErrorAt(args[0], "freq takes no arguments, it gives the frequency of the first tone generator of " + ugenName +
						", which is set with its stage, e.g. " + ugenName + "." + (ugen.stages.empty() ? std::string("sine") : ugen.stages[0].name) + " freq 440"));
		}
#ifdef USEPYO
		std::string answer = sharedData.pyo.eval("_livelily_ugen_freq_('" + plainName + "')");
		if (startsWith(answer, "error: ")) return std::make_pair(true, genError("freq: " + answer.substr(7)));
		return std::make_pair(true, genOutput(formatNumber(std::stod(answer), true)));
#else
		return std::make_pair(true, genError("freq needs Python and pyo, which this LiveLily is built without"));
#endif
	}
	if (method == "amp") {
		// the amplitude of its tone generators, from 0 to 1 (1 by default)
		if (args.size() != 1) return std::make_pair(true, genError("amp takes one argument, the amplitude of the tone generators from 0 to 1, e.g. " + ugenName + ".amp 0.3"));
		if (!isNumber(args[0]) && !isFloat(args[0])) return std::make_pair(true, genErrorAt(args[0], "the amplitude must be a number from 0 to 1, not " + args[0]));
		double amp = std::stod(args[0]);
		if (amp < 0 || amp > 1) return std::make_pair(true, genErrorAt(args[0], "the amplitude must be from 0 to 1, not " + args[0]));
#ifdef USEPYO
		std::string answer = sharedData.pyo.eval("_livelily_ugen_amp_('" + plainName + "', " + args[0] + ")");
		if (startsWith(answer, "error: ")) return std::make_pair(true, genError("amp: " + answer.substr(7)));
#endif
		ugen.amp = amp;
		return std::make_pair(true, CmdOutput());
	}
	if (method == "pan") {
		// its position between the two channels it plays from, as \instname.pan (see panPosition()), or another ugen that moves it
		// (-1 is left, 0 the center, and 1 right)
		if (args.size() != 1) return std::make_pair(true, genError("pan takes one argument, left, center, right, a position from -1 (left) to 1 (right), or a ugen"));
		bool byUgen = (ugens.count(args[0]) > 0);
		if (byUgen && args[0] == ugenName) return std::make_pair(true, genErrorAt(args[0], "pan: a ugen can't move where it plays itself, it takes another ugen"));
		double position = 0;
		if (!byUgen) {
			std::string error = panPosition(args[0], ugenName, position);
			if (!error.empty()) return std::make_pair(true, genErrorAt(args[0], "pan: " + error));
		}
#ifdef USEPYO
		std::string answer = (byUgen ? sharedData.pyo.eval("_livelily_stack_panugen_('" + plainName + "', '" + args[0].substr(1) + "')") :
				sharedData.pyo.eval("_livelily_stack_pan_('" + plainName + "', " + std::to_string(position) + ")"));
		if (startsWith(answer, "error: ")) return std::make_pair(true, genError("pan: " + answer.substr(7)));
#endif
		ugen.pan = position;
		ugen.panUgen = (byUgen ? args[0] : std::string());
		return std::make_pair(true, CmdOutput());
	}
	if (method == "remove" || method == "clear") {
		// a stage of its stack, with a warning if filters and effects are left without a tone generator, or the whole stack
		// (as \instname.remove and \instname.clear), which stack makes again
		if (method == "clear") {
			if (!args.empty()) return std::make_pair(true, genErrorAt(args[0], "clear takes no arguments, it clears the stack of " + ugenName));
#ifdef USEPYO
			sharedData.pyo.eval("_livelily_ugen_remove_('" + plainName + "')");
#endif
			ugen.stages.clear();
			ugen.playing = false;
			return std::make_pair(true, CmdOutput());
		}
		if (args.size() != 1) return std::make_pair(true, genError("remove takes the name of a stage of the stack, e.g. " + ugenName + ".remove lowpass"));
		auto stage = std::find_if(ugen.stages.begin(), ugen.stages.end(), [&](const Instrument::PyoStage& s) { return s.name == args[0]; });
		if (stage == ugen.stages.end()) {
			std::string names;
			for (const Instrument::PyoStage& s : ugen.stages) names += (names.empty() ? "" : ", ") + s.name;
			return std::make_pair(true, genErrorAt(args[0], args[0] + ": " + ugenName + " has no such stage in its stack, its stages are " + names));
		}
#ifdef USEPYO
		std::string answer = sharedData.pyo.eval("_livelily_stack_remove_stage_('" + plainName + "', '" + args[0] + "')");
		if (startsWith(answer, "error: ")) return std::make_pair(true, genError("remove: " + answer.substr(7)));
		ugen.stages.erase(stage);
		if (answer == "nosource") return std::make_pair(true, genWarning(noSourceWarning(ugen.stages, ugenName, false)));
#else
		ugen.stages.erase(stage);
#endif
		return std::make_pair(true, CmdOutput());
	}
	if (method == "out") {
		// the channels it plays from, as \instname.out (see outputChannels())
		int destination = 0;
		std::string error = outputChannels(args, ugenName, destination);
		if (!error.empty()) return std::make_pair(true, genError("out: " + error));
#ifdef USEPYO
		std::string answer = sharedData.pyo.eval("_livelily_stack_out_('" + plainName + "', " + std::to_string(destination) + ")");
		if (startsWith(answer, "error: ")) return std::make_pair(true, genError("out: " + answer.substr(7)));
#endif
		ugen.out = destination;
		return std::make_pair(true, CmdOutput());
	}
	if (method == "rec") {
		// its waveform recorded into a new table (see \table): a copy of the ugen, made at once, so that its tone generators start at phase 0,
		// without their envelopes, which plays only into the table, never to the speakers, and is removed when the table is full
		// (see _livelily_ugen_record_() in pyo_classes.cpp), whether the ugen plays or not
		if (args.size() != 1) return std::make_pair(true, genError("rec takes one argument, a new table, e.g. " + ugenName + ".rec \\mytable"));
		// the table with its backslash, as any name (e.g. \oscil.rec \wave)
		if (!startsWith(args[0], "\\")) {
			return std::make_pair(true, genErrorAt(args[0], args[0] + ": rec takes a new table with its backslash, e.g. " + ugenName + ".rec \\" + args[0]));
		}
		const std::string& tableName = args[0];
		auto table = tables.find(tableName);
		if (table == tables.end()) return std::make_pair(true, genErrorAt(args[0], args[0] + " is not a table, rec records into a new table (see \\table)"));
		if (table->second.kind != "new") {
			return std::make_pair(true, genErrorAt(args[0], tableName + " is a table of kind " + table->second.kind + ", rec records into a table of kind new"));
		}
#ifdef USEPYO
		std::string answer = sharedData.pyo.eval("_livelily_ugen_rec_('" + plainName + "', '" + tableName.substr(1) + "')");
		if (startsWith(answer, "error: ")) return std::make_pair(true, genError("rec: " + answer.substr(7)));
#endif
		return std::make_pair(true, CmdOutput());
	}
	if (method == "stack") {
		// more classes, after the ones it has, which play at once if it plays
		if (args.empty()) return std::make_pair(true, genError("stack takes the classes of Pyo to add to " + ugenName + ", e.g. " + ugenName + ".stack freeverb"));
		ResolvedStages resolved;
		CmdOutput checked = checkUgenClasses(args, resolved);
		if (checked.errorCode == 3) return std::make_pair(true, checked);
#ifndef USEPYO
		return std::make_pair(true, genError("\\ugen needs Python and pyo, which this LiveLily is built without"));
#else
		return std::make_pair(true, addResolvedStages(plainName, ugen.stages, resolved, 1, true));
#endif
	}
	for (const Instrument::PyoStage& stage : ugen.stages) {
		if (stage.name == method) return std::make_pair(true, setStackStage(plainName, ugen.stages, method, args, false));
	}
	return std::make_pair(true, genErrorAt(method, method + ": unknown method of " + ugenName + ", its methods are " + ugenMethods));
}

//--------------------------------------------------------------
// \return ends the function whose body it is in, and gives the value of the function, its arguments (evaluated), or nothing
// e.g. \function double { \return $1 $1 } makes \print \double 7 print 7 7
CmdOutput Session::cmdReturn(CmdInput& cmdInput, int lineNum, int numLines)
{
	CmdOutput cmdOutput = CmdOutput();
	if (functionReturns.empty()) {
		return genError("\\return can only be used in the body of a function");
	}
	std::vector<std::string> value = {cmdInput.inputVec.begin()+1, cmdInput.inputVec.end()};
	// the arguments can be in curly brackets, which are not part of the value
	if (value.size() > 1 && value.front() == "{" && value.back() == "}") value = {value.begin()+1, value.end()-1};
	functionReturns.back().returned = true;
	functionReturns.back().value = value;
	return cmdOutput;
}

//--------------------------------------------------------------
CmdOutput Session::cmdNuminsts(CmdInput& cmdInput, int lineNum, int numLines)
{
	if (cmdInput.inputVec.size() > 1) return genError("\\numinsts takes no arguments");
	return genOutput(std::to_string(sharedData.instruments.size()));
}

//--------------------------------------------------------------
CmdOutput Session::cmdMonitor(CmdInput& cmdInput, int lineNum, int numLines)
{
	// the settings of monitoring (see \monitor \barname, below): \monitor.out with the channels of the monitor (e.g. headphones, 1 and 2 by
	// default), \monitor.follow with the channels of the PA, which the monitor hears while nothing is monitored, or off, and
	// \monitor.midiport with the MIDI port the monitored MIDI instruments play to, on their own channels
	const std::string& command = cmdInput.inputVec[0];
	// \monitor alone takes a bar or loop, as it is written (its arguments are raw, see commandTable()), and the instruments and the times
	// after it, which are evaluated (e.g. \monitor {\myloop \violin \n}), or stop (see monitorBarLoop()); its methods evaluate theirs
	// (see commandMethodSpecs)
	if (command == "\\monitor") {
		std::vector<std::string> args(cmdInput.inputVec.begin() + 1, cmdInput.inputVec.end());
		if (args.size() >= 2 && args.front() == "{" && args.back() == "}") args = {args.begin() + 1, args.end() - 1};
		const std::string usage = "\\monitor takes a bar or loop to monitor, with the instruments that play it and how many times it plays, "
			"e.g. \\monitor {\\myloop \\violin 2}, or stop, or its methods, out, follow, midiport, and setup";
		if (args.empty()) return genError(usage);
		if (args.size() == 1 && args[0] == "stop") return monitorBarLoop("", -1, {"stop"});
		// the bar or loop, as it is written, or what an expression gives (e.g. a variable that holds the name of one)
		std::string name = args[0];
		if (!sharedData.loopsIndexes.count(name)) {
			CmdOutput evaluated = evalArgs({name}, lineNum, numLines);
			if (evaluated.errorCode != 3 && evaluated.outputVec.size() == 1) {
				std::string value = plainText(evaluated.outputVec[0]);
				if (!startsWith(value, "\\")) value = "\\" + value;
				if (sharedData.loopsIndexes.count(value)) name = value;
			}
		}
		auto loop = sharedData.loopsIndexes.find(name);
		if (loop == sharedData.loopsIndexes.end()) return genErrorAt(args[0], args[0] + " is not a bar or loop: " + usage);
		std::vector<std::string> rest(args.begin() + 1, args.end());
		if (!rest.empty()) {
			CmdOutput evaluated = evalArgs(rest, lineNum, numLines);
			if (evaluated.errorCode == 3) return evaluated;
			rest = evaluated.outputVec;
		}
		return monitorBarLoop(name, loop->second, rest);
	}
	std::string method = command.substr(command.find('.') + 1);
	std::vector<std::string> args(cmdInput.inputVec.begin() + 1, cmdInput.inputVec.end());
	if (method == "out") {
		int destination = 0;
		std::string error = outputChannels(args, "\\monitor", destination);
		if (!error.empty()) return genError("\\monitor." + error);
		monitorOut = destination;
		// the twins made already play to the new channels
		for (auto& twin : monitorSoundFontTwins) {
			if (!monitorStackSlots.count(twin.first)) sharedData.soundFonts.setDestination(twin.second, destination);
		}
		for (auto& setup : monitorSetupSoundFonts) {
			if (!monitorSetupSlots.count(setup.first)) sharedData.soundFonts.setDestination(setup.second, destination);
		}
#ifdef USEPYO
		for (const std::string& twin : monitorPyoTwins) sharedData.pyo.eval("_livelily_stack_out_('" + twin + "', " + std::to_string(destination) + ")");
#endif
		return CmdOutput();
	}
	if (method == "follow") {
		if (args.size() == 1 && args[0] == "off") {
			monitorFollowOn = false;
			return CmdOutput();
		}
		int destination = 0;
		std::string error = outputChannels(args, "\\monitor", destination);
		if (!error.empty() && error.compare(0, 9, "out takes") != 0) return genError("\\monitor.follow: " + error);
		if (!error.empty()) return genError("\\monitor.follow takes the channels of the PA, which the monitor hears while nothing is monitored, e.g. \\monitor.follow {3 4}, or off");
		monitorFollow = destination;
		monitorFollowOn = true;
		return CmdOutput();
	}
	if (method == "setup") return monitorSetup(args);
	if (method == "midiport") {
		if (args.size() != 1) return genError("\\monitor.midiport takes the MIDI port the monitored MIDI instruments play to, from 1, e.g. \\monitor.midiport 2");
		if (!isNumber(args[0]) || std::stoi(args[0]) < 1) return genErrorAt(args[0], "the MIDI port is a number, from 1, not " + args[0]);
		// the port counts from 1, as \listmidiports shows it
		int port = std::stoi(args[0]) - 1;
		if (port >= (int)sequencer.midiOutPorts.size()) return genErrorAt(args[0], "MIDI port " + args[0] + " doesn't exist (see \\listmidiports)");
		bool opened = false;
		if (!midi->isOpen(port)) {
			midi->open(port);
			opened = true;
		}
		monitorMidiPort = port;
		if (opened) return genNote("opened MIDI port " + args[0]);
		return CmdOutput();
	}
	return genErrorAt(method, method + ": unknown method of \\monitor, which are out, follow, midiport, and setup");
}

//--------------------------------------------------------------
CmdOutput Session::cmdNumpanes(CmdInput& cmdInput, int lineNum, int numLines)
{
	// the number of panes of the window (0 for a front end without panes, e.g. LiveLily-part), which \editor.pane counts from 1
	if (cmdInput.inputVec.size() > 1) return genError("\\numpanes takes no arguments");
	return genOutput(std::to_string(std::max(0, frontend->paneCount())));
}

//--------------------------------------------------------------
CmdOutput Session::cmdBarnum(CmdInput& cmdInput, int lineNum, int numLines)
{
	if (cmdInput.inputVec.size() > 1) {
		return genError("\\barnum takes no arguments");
	}
	// the bars have indexes from 0, and their numbers from 1, as the beats (see cmdBeatcount()), and -1 before any bar is defined
	int barIndex = getPlayingBarIndex();
	return genOutput(std::to_string(barIndex < 0 ? -1 : barIndex + 1));
}

//--------------------------------------------------------------
CmdOutput Session::cmdBeatcount(CmdInput& cmdInput, int lineNum, int numLines)
{
	if (cmdInput.inputVec.size() > 1) {
		return genError("\\beatcount takes no arguments");
	}
	// livelily is 1-based, but C++ is 0-based, so we add one to the beat counter, as \barnum does to the index of the bar
	return genOutput(std::to_string(sharedData.beatCounter + 1));
}

//--------------------------------------------------------------
CmdOutput Session::cmdInsts(CmdInput& cmdInput, int lineNum, int numLines)
{
	if (cmdInput.inputVec[0].compare("\\insts") == 0 && cmdInput.inputVec.size() < 2) {
		return genError("the \\insts command does nothing by itself, you must call one of its methods");
	}
	//else if (cmdInput.inputVec[0].compare("\\insts") == 0 && cmdInput.inputVec.size() >= 2) {
	//	return genError("the \\insts command takes only methods, not arguments");
	//}
	bool hasDot = true;
	std::vector<std::string> commands = tokenizeString(cmdInput.inputVec[0], ".");
	if (commands.size() < 2) {
		hasDot = false;
		//return genError("the \\insts command does nothing by itself, you must call one of its methods");
	}
	commands.insert(commands.end(), cmdInput.inputVec.begin()+1, cmdInput.inputVec.end());
	// the names can be in curly brackets, as any arguments can (e.g. \insts.init {inst1 inst2})
	if (commands.size() > 3 && commands[2] == "{" && commands.back() == "}") {
		commands.pop_back();
		commands.erase(commands.begin() + 2);
	}
	if (commands[1] == "init" && sharedData.numInstruments > 0) {
		// a file that \reload runs again keeps the instruments it made, if they are all there still
		if (reloadDepth > 0) {
			bool allExist = commands.size() > 2;
			for (size_t i = 2; i < commands.size(); i++) {
				if (commands[i] == "{" || commands[i] == "}") continue;
				std::string inst = (startsWith(commands[i], "\\") ? commands[i].substr(1) : commands[i]);
				if (!sharedData.instrumentIndexes.count(inst) && !sharedData.instrumentIndexes.count("\\" + inst)) allExist = false;
			}
			if (allExist) return CmdOutput();
		}
		return genError("instruments have already been initialized, can only add or clear now");
	}
	// \insts.add adds to instruments that exist, so it needs \insts.init first, also after \insts.clear
	// (\insts.init also creates the default empty bar the bars and loops start from)
	if (commands.size() > 1 && commands[1] == "add" && sharedData.numInstruments == 0) {
		return genError("there are no instruments to add to, create them with \\insts.init");
	}
	//if (commands[1].compare("init") != 0 && commands[1].compare("add") != 0 && commands[1].compare("clear") != 0) {
	//	return genError("\\insts command takes only \"init\", \"add\" or \"clear\" methods");
	//}
	if (commands[1].compare("clear") == 0) {
		if (!hasDot) {
			return genError("\"clear\" method must be concatenated to \"\\inst\" with a dot");
		}
		// clearing the instruments while the sequencer goes through them (from a bound function) is not safe, as with \insts.remove
		if (sequencer.isCurrentThread()) {
			return genError("instruments can't be cleared from a function that the sequencer calls");
		}
		// the sequencer stops, and its thread ends, before the bars, the loops and the instruments it plays go (as Ctrl+n does)
		sequencer.stopNow();
		sequencer.waitForThread();
		std::lock_guard<std::recursive_mutex> instrumentsLock(sharedData.instrumentsMutex);
		for (std::map<int, Instrument>::iterator it = sharedData.instruments.begin(); it != sharedData.instruments.end(); ++it) {
			commandsMap[livelily][it->second.getName()[0]].erase("\\" + it->second.getName());
		}
		clearBars();
		clearLoops();
		clearInstruments();
	}
	// \insts.remove name ... removes instruments, from the sequencer and the score
	else if (commands[1].compare("remove") == 0) {
		if (!hasDot) {
			return genError("\"remove\" method must be concatenated to \"\\insts\" with a dot");
		}
		if (commands.size() < 3) {
			return genError("\\insts.remove takes the names of the instruments to remove");
		}
		if (commands.size() - 2 >= sharedData.instruments.size()) {
			return genError("\\insts.remove can't remove all the instruments, \\insts.clear removes all of them");
		}
		// removing an instrument while the sequencer goes through the instruments (e.g. from a bound function) is not safe
		if (sequencer.isCurrentThread()) {
			return genError("instruments can't be removed from a function that the sequencer calls");
		}
		std::vector<int> toRemove;
		for (unsigned i = 2; i < commands.size(); i++) {
			std::string name = (startsWith(commands[i], "\\") ? commands[i] : "\\" + commands[i]);
			auto instIt = sharedData.instrumentIndexes.find(name);
			if (instIt == sharedData.instrumentIndexes.end()) {
				return genErrorAt(commands[i], commands[i] + ": unknown instrument");
			}
			if (std::find(toRemove.begin(), toRemove.end(), instIt->second) == toRemove.end()) toRemove.push_back(instIt->second);
		}
		// from the last one, so that the indexes of the ones left to remove don't change
		std::sort(toRemove.rbegin(), toRemove.rend());
		std::lock_guard<std::recursive_mutex> instrumentsLock(sharedData.instrumentsMutex);
		for (int instNdx : toRemove) removeInstrument(instNdx);
		updateMergedVoices();
	}
	else if (commands[1].compare("init") == 0 || commands[1].compare("add") == 0) {
		// instruments are not added while the sequencer goes through them (see removeInstrument())
		std::lock_guard<std::recursive_mutex> instrumentsLock(sharedData.instrumentsMutex);
		int numInstsBefore = (int)sharedData.instruments.size();
		if (!hasDot) {
			if (commands[1].compare("init") == 0) {
				return genError("\"init\" method must be concatenated to \"\\inst\" with a dot");
			}
			else {
				return genError("\"add\" method must be concatenated to \"\\inst\" with a dot");
			}
		}
		// check the arguments to make sure they don't start with a backslash, and that they are not commands
		for (auto it = commands.begin()+2; it != commands.end(); ++it) {
			if (startsWith(*it, "\\")) {
				return genError("instrument names can't start with a backslash");
			}
			if (isReservedName("\\" + *it)) {
				return genErrorAt(*it, *it + " can't be an instrument name, \\" + *it + " is a command");
			}
			std::string taken = nameTakenError("\\" + *it, NameKind::instrument);
			if (!taken.empty()) return genError(taken);
		}
		// create the instruments of the arguments
		for (unsigned i = 2; i < commands.size(); i++) {
			bool instrumentExists = false;
			for (auto it = sharedData.instrumentIndexes.begin(); it != sharedData.instrumentIndexes.end(); ++it) {
				// the instruments are stored with the backslash of their name
				if (("\\" + commands[i]).compare(it->first) == 0) {
					instrumentExists = true;
					lastInstrumentIndex = it->second;
					break;
				}
			}
			if (!instrumentExists) {
				initializeInstrument("\\" + commands[i]);
				commandsMap[livelily][commands[i][0]]["\\" + commands[i]] = Colors::greenYellow;
			}
			lastInstrument = commands[i];
		}
		// the score shows the staves of the instruments before any bar is defined (see Views::drawEmptyStaves())
		if (commands[1].compare("add") == 0) {
			// the new instruments get empty bars (a whole rest) for all the bars defined before them (see addedInstruments())
			addedInstruments(numInstsBefore);
		}
		// space the staves of the new instruments right away, and not only when the first bar is written
		frontend->calculateStaffPositions(getLastBarIndex(), false);
	}
	else {
		// we can call \insts with any instrument command and it will result in calling
		// this command for all defined instruments
		// we can do this either with a dot or without one
		if (sharedData.numInstruments == 0) {
			return genError("instruments have not been initialized yet");
		}
		for (auto it = sharedData.instruments.begin(); it != sharedData.instruments.end(); ++it) {
			int firstCommandNdx = 1;
			std::string s = "\\" + it->second.getName();
			if (hasDot) {
				s += ("." + commands[1]);
				firstCommandNdx = 2;
			}
			std::vector<std::string> v = {s};
			v.insert(v.end(), commands.begin()+firstCommandNdx, commands.end());
			std::pair<bool, CmdOutput> p = isInstrument(v, lineNum, numLines);
			if (p.second.errorCode == 3) {
				return p.second;
			}
		}
	}
	return CmdOutput();
}

//--------------------------------------------------------------
// \merge \inst1 \inst2 ... draws the instruments on the staff of the first one, as voices (see applyMergeLayout())
// the first has its stems up, the second down, the third up again, etc., as LilyPond does with voices
// \unmerge \inst ... draws the instruments on their own staves again, and \unmerge alone all of them
CmdOutput Session::cmdMerge(CmdInput& cmdInput, int lineNum, int numLines)
{
	bool merging = (cmdInput.inputVec[0].compare("\\merge") == 0);
	if (merging && cmdInput.inputVec.size() < 3) {
		return genError("\\merge takes at least two instruments");
	}
	std::vector<int> insts;
	for (size_t i = 1; i < cmdInput.inputVec.size(); i++) {
		auto instIt = sharedData.instrumentIndexes.find(cmdInput.inputVec[i]);
		if (instIt == sharedData.instrumentIndexes.end()) {
			return genErrorAt(cmdInput.inputVec[i], cmdInput.inputVec[i] + ": unknown instrument");
		}
		if (std::find(insts.begin(), insts.end(), instIt->second) != insts.end()) {
			return genErrorAt(cmdInput.inputVec[i], cmdInput.inputVec[i] + " is given more than once");
		}
		insts.push_back(instIt->second);
	}
	if (!merging && insts.empty()) {
		mergeGroups.clear();
	}
	else {
		// the instruments leave the staves they have been merged to before
		for (auto& group : mergeGroups) {
			group.erase(std::remove_if(group.begin(), group.end(), [&](int inst) {
				return std::find(insts.begin(), insts.end(), inst) != insts.end();
			}), group.end());
		}
		mergeGroups.erase(std::remove_if(mergeGroups.begin(), mergeGroups.end(), [](const std::vector<int>& group) {
			return group.size() < 2;
		}), mergeGroups.end());
		if (merging) mergeGroups.push_back(insts);
	}
	updateMergedVoices();
	return CmdOutput();
}

//--------------------------------------------------------------
CmdOutput Session::cmdGroup(CmdInput& cmdInput, int lineNum, int numLines)
{
	if (cmdInput.inputVec.size() < 3) {
		return genError("\\group command takes at least two arguments");
	}
	if (cmdInput.inputVec.size() > sharedData.instruments.size() + 2) {
		return genError("too many arguments to \\group");
	}
	std::string groupName;
	for (unsigned i = 1; i < cmdInput.inputVec.size(); i++) {
		if (sharedData.instrumentIndexes.find(cmdInput.inputVec[i]) == sharedData.instrumentIndexes.end()) {
			// if we provide two arguments (3 with the command name) then we can't provide a name for the group
			// otherwise, if we're not at the last argument, again we raise an error as only the last argument
			// can be the name of the group, the previous arguments must be instrument names
			if (cmdInput.inputVec.size() == 3 || i < cmdInput.inputVec.size() - 1) {
				return genErrorAt(cmdInput.inputVec[i], cmdInput.inputVec[i] + ": unknown instrument");
			}
			else if (i == cmdInput.inputVec.size()-1) {
				groupName = "\\" + cmdInput.inputVec[i];
				if (isReservedName(groupName)) {
					return genErrorAt(cmdInput.inputVec[i], cmdInput.inputVec[i] + " can't be a group name, " + groupName + " is a command");
				}
				std::string taken = nameTakenError(groupName, NameKind::group);
				if (!taken.empty()) return genError(taken);
			}
		}
	}
	for (unsigned i = 1; i < cmdInput.inputVec.size(); i++) {
		if (i > 1 && sharedData.instrumentIndexes.find(cmdInput.inputVec[i]) != sharedData.instrumentIndexes.end()) {
			if (sharedData.instruments[sharedData.instrumentIndexes[cmdInput.inputVec[i]]].getID() - sharedData.instruments[sharedData.instrumentIndexes[cmdInput.inputVec[i-1]]].getID() != 1) {
				return genError("can't group instruments that are not adjacent");
			}
		}
	}
	unsigned loopIter = (groupName.empty() ? cmdInput.inputVec.size() : cmdInput.inputVec.size()-1);
	for (unsigned i = 2; i < loopIter; i++) {
		sharedData.instruments[sharedData.instrumentIndexes[cmdInput.inputVec[i]]].setGroup(sharedData.instruments[sharedData.instrumentIndexes[cmdInput.inputVec[i-1]]].getID());
	}
	OscMessage m;
	m.setAddress("/group");
	for (unsigned i = 1; i < loopIter; i++) {
		m.addStringArg(cmdInput.inputVec[i]);
	}
	sendToParts(m, false);
	if (!groupName.empty()) {
		instGroups[groupName] = {cmdInput.inputVec.begin()+1, cmdInput.inputVec.end()-1};
		commandsMap[livelily][groupName.substr(1)[0]][groupName] = Colors::lightSteelBlue;
	}
	return CmdOutput();
}

//--------------------------------------------------------------
CmdOutput Session::cmdScore(CmdInput& cmdInput, int lineNum, int numLines)
{
	if (cmdInput.inputVec[0].compare("\\score") == 0 && cmdInput.inputVec.size() < 2) {
		return genError("the \\score command does nothing by itself, you must call one of its methods");
	}
	else if (cmdInput.inputVec[0].compare("\\score") == 0 && cmdInput.inputVec.size() >= 2) {
		return genError("the \\score command takes only methods, not arguments");
	}
	return scoreCommands(cmdInput.inputVec, lineNum, numLines);
}

//--------------------------------------------------------------
CmdOutput Session::cmdEditor(CmdInput& cmdInput, int lineNum, int numLines)
{
	if (cmdInput.inputVec[0].compare("\\editor") == 0 && cmdInput.inputVec.size() < 2) {
		return genError("the \\editor command does nothing by itself, you must call one of its methods");
	}
	else if (cmdInput.inputVec[0].compare("\\editor") == 0 && cmdInput.inputVec.size() >= 2) {
		return genError("the \\editor command takes only methods, not arguments");
	}
	// the initial command is \editor. followed by a method
	// to separate the method we create a new vector that will copy the originalCommands vector
	// except from the first item where we trim the \editor. part
	std::vector<std::string> editorCommands;
	for (unsigned i = 0; i < cmdInput.inputVec.size(); i++) {
		if (!i) {
			// remove the "\editor." part of the command so we isolate the method
			std::string thisCommand = cmdInput.inputVec[i].substr(cmdInput.inputVec[i].find(".")+1);
			editorCommands.push_back(thisCommand);
		}
		else {
			editorCommands.push_back(cmdInput.inputVec[i]);
		}
	}
	// the pane the methods act on: the pane the command runs in, or the pane \editor.pane has given the keys to in this run, which gets
	// them after the lines have run (see editorPaneTarget), so that e.g. \editor.type types in it
	const int pane = (editorPaneTarget >= 0 && editorPaneTarget < frontend->paneCount() ? editorPaneTarget : whichPane);
	// aligning the melodic lines of bar definitions (see alignment.cpp): on or off
	// and the width of a unit of the grid: the longest note token of a bar (long, the default) or the shortest (short)
	// which applies at once if alignment is on, and the next time it is turned on otherwise
	if (editorCommands[0].compare("alignment") == 0) {
		const std::vector<std::string> arguments = {"on", "off", "short", "long"};
		const std::string usage = "\\editor.alignment takes one argument, \"on\", \"off\", \"short\", or \"long\", or \"on\" with \"short\" or \"long\"";
		// on with short or long turns alignment on with that width (which is set first, so that the first alignment has it)
		if (editorCommands.size() == 3) {
			if (editorCommands[1] != "on" || (editorCommands[2] != "short" && editorCommands[2] != "long")) return genError(usage);
			frontend->setEditorOption(pane, "alignment", editorCommands[2]);
			frontend->setEditorOption(pane, "alignment", "on");
			return CmdOutput();
		}
		if (editorCommands.size() != 2 || std::find(arguments.begin(), arguments.end(), editorCommands[1]) == arguments.end()) {
			return genError(usage);
		}
		frontend->setEditorOption(pane, "alignment", editorCommands[1]);
	}
	// highlighting the tokens of the notes that play is set for the pane the command is executed in
	//closing brackets and quotes automatically
	// and the pop-up of autocompletion (with the hint of arguments in Python), for the pane: on or off
	else if (editorCommands[0].compare("animation") == 0 || editorCommands[0].compare("autobrackets") == 0 || editorCommands[0].compare("autocomplete") == 0) {
		if (editorCommands.size() != 2 || (editorCommands[1] != "on" && editorCommands[1] != "off")) {
			return genError("\\editor." + editorCommands[0] + " takes one argument, \"on\" or \"off\"");
		}
		frontend->setEditorOption(pane, editorCommands[0], editorCommands[1]);
	}
	// the mode of the pane the command is executed in, as one word (see Editor::modeName()), e.g. \print \editor.mode
	// and with a mode after it, sets the pane to it, as the keys that set it do (see Workspace::setModeOfPane()), e.g. \editor.mode insert
	// the pane that has the keys, counted from 1, and with a number, the pane that gets them, after the line has run
	else if (editorCommands[0].compare("pane") == 0) {
		int numPanes = frontend->paneCount();
		if (numPanes < 1) return genError("there are no panes");
		if (editorCommands.size() == 1) return genOutput(std::to_string((editorPaneTarget >= 0 && editorPaneTarget < numPanes ? editorPaneTarget : frontend->focusedPane()) + 1));
		const std::string usage = "\\editor.pane takes no arguments, or the number of the pane that gets the keys, from 1 to " + std::to_string(numPanes);
		if (editorCommands.size() > 2) return genErrorAt(editorCommands[2], usage);
		if (!isNumber(editorCommands[1]) || std::stoi(editorCommands[1]) < 1 || std::stoi(editorCommands[1]) > numPanes) {
			return genErrorAt(editorCommands[1], usage + ", not " + editorCommands[1]);
		}
		editorPaneTarget = std::stoi(editorCommands[1]) - 1;
		frontend->focusPane(editorPaneTarget);
	}
	else if (editorCommands[0].compare("mode") == 0) {
		if (editorCommands.size() == 1) return genOutput(frontend->editorMode(pane));
		// (a mode can be a string, e.g. of a variable that has kept the mode of the pane, see plainText())
		if (editorCommands.size() == 2) editorCommands[1] = plainText(editorCommands[1]);
		static const std::vector<std::string> modes = {"normal", "insert", "visual", "visualline", "visualblock"};
		if (editorCommands.size() > 2 || std::find(modes.begin(), modes.end(), editorCommands[1]) == modes.end()) {
			if (editorCommands.size() > 2) return genErrorAt(editorCommands[2], "\\editor.mode takes no arguments, or one of the modes it sets the pane to: normal, insert, visual, visualline, or visualblock");
			return genErrorAt(editorCommands[1], "\\editor.mode takes no arguments, or one of the modes it sets the pane to: normal, insert, visual, visualline, or visualblock, not " + editorCommands[1]);
		}
		if (frontend->editorMode(pane) == "terminal") return genError("the mode of a terminal pane that takes the keys can't be set");
		frontend->setEditorMode(pane, editorCommands[1]);
	}
	// the code at the cursor of the pane the command is executed in runs, as Ctrl+Return runs it, or as Shift+Return with move
	// (which also moves the cursor after it), after the text of \editor.type before it (e.g. a bar typed and then run)
	else if (editorCommands[0].compare("run") == 0) {
		if (editorCommands.size() > 2 || (editorCommands.size() == 2 && editorCommands[1] != "move")) {
			return genError("\\editor.run takes no arguments, or move, to move the cursor after the code it runs, as Shift+Return does");
		}
		std::string error = frontend->runInEditor(pane, editorCommands.size() == 2);
		if (!error.empty()) return genError(error);
	}
	// text typed in the pane the command is executed in, at the cursor, at once (e.g. \editor.type "hello world!", without the quotes)
	// once no modifier key is held in the pane, as the line is executed with Ctrl+Return or Shift+Return (see Workspace::typeInPane())
	else if (editorCommands[0].compare("type") == 0) {
		if (editorCommands.size() < 2) {
			return genError("\\editor.type takes the text to type, e.g. \\editor.type \"hello world!\"");
		}
		// as and a name at the end type the text with that name in place of the first argument of its command, as a text of
		// the form \command arg1 { ... } has it (e.g. \editor.type \1 as 2 types bar 1 as \bar 2 { ... })
		std::vector<std::string> args(editorCommands.begin() + 1, editorCommands.end());
		std::string asName;
		const std::string asUsage = "\"as\" needs a name to write in place of the name of the text, e.g. \\editor.type \\1 as 2";
		if (args.size() >= 1 && args.back() == "as") return genError(asUsage);
		if (args.size() >= 2 && args[args.size() - 2] == "as") {
			asName = args.back();
			if (asName == "{" || asName == "}") return genError(asUsage);
			args.resize(args.size() - 2);
			if (args.empty()) return genError("\\editor.type has no text to type");
		}
		else if (args.size() >= 3 && std::find(args.end() - 3, args.end(), "as") != args.end()) {
			return genError("\"as\" takes one name, to write in place of the name of the text");
		}
		// the arguments are joined without a space at the line breaks of a text of many lines (e.g. of a bar), and strings are typed
		// without their quotes (see plainText())
		for (std::string& arg : args) arg = plainText(arg);
		std::string text = genStrFromVec(args);
		// \n is a new line and \t a horizontal tab (e.g. in a string received with OSC), unless they start a word that is a command
		// or a name of the session (e.g. \time, \then, \notedur, or an instrument called trumpet), which is typed as it is
		// and any other backslash stays (e.g. \bar, typed as LiveLily code)
		text = expandEscapes(text);
		if (text.empty()) return genError("\\editor.type has no text to type");
		if (!asName.empty()) {
			// the command, its first argument, and the opening curly bracket, from the start of the text (after white space)
			size_t command = text.find_first_not_of(" \t\n");
			size_t commandEnd = (command == std::string::npos ? std::string::npos : text.find_first_of(" \t\n{", command));
			size_t arg = (commandEnd == std::string::npos ? std::string::npos : text.find_first_not_of(" \t", commandEnd));
			size_t argEnd = (arg == std::string::npos ? std::string::npos : text.find_first_of(" \t\n{", arg));
			size_t bracket = (argEnd == std::string::npos ? std::string::npos : text.find_first_not_of(" \t", argEnd));
			if (command == std::string::npos || text[command] != '\\' || arg == std::string::npos || argEnd == arg ||
					bracket == std::string::npos || text[bracket] != '{') {
				return genError("\"as\" needs a text of the form \\command name { ... } (e.g. a bar), whose name it changes");
			}
			text.replace(arg, argEnd - arg, asName);
		}
		frontend->typeInEditor(pane, text);
	}
	else {
		return genErrorAt(editorCommands[0], editorCommands[0] + ": unknown method of \\editor");
	}
	return CmdOutput();
}

//--------------------------------------------------------------
CmdOutput Session::cmdCursor(CmdInput& cmdInput, int lineNum, int numLines)
{
	if ((cmdInput.inputVec.size() == 1) || (cmdInput.inputVec.size() > 2)) {
		return genError("\\cursor takes one argument");
	}
	if (cmdInput.inputVec[1].compare("hide") == 0) {
		frontend->showMouseCursor(false);
	}
	else if (cmdInput.inputVec[1].compare("show") == 0) {
		frontend->showMouseCursor(true);
	}
	else {
		return genErrorAt(cmdInput.inputVec[1], cmdInput.inputVec[1] + ": unknown argument to \\cursor, which takes hide or show");
	}
	return CmdOutput();
}

//--------------------------------------------------------------
CmdOutput Session::cmdBar(CmdInput& cmdInput, int lineNum, int numLines)
{
	if (cmdInput.inputVec.size() < 2) {
		barError = true;
		return genError("\\bar command takes a name as an argument");
	}
	if (cmdInput.inputVec.size() >= 2 && cmdInput.inputVec[1].compare("{") == 0) {
		barError = true;
		return genError("\\bar command takes a name as an argument");
	}
	std::pair<int, std::string> p = checkNameAvailability("bar", cmdInput.inputVec[1]);
	if (p.first == 3) {
		// the lines of the bar are not parsed, as with the other errors of \bar
		barError = true;
		return genError(p.second);
	}
	std::string barName = p.second;
	auto barExists = sharedData.barsIndexes.find(barName);
	// a bar in the loop the sequencer plays is defined as its next version, a hidden bar, which the sequencer copies to it between
	// two bars, so that the bar plays it from the next time it starts (see SharedData::BarSwap), and a next version that is waiting
	// to be copied is defined again (the swaps that are done are finished first, so that the bar has none that is done)
	if (barExists != sharedData.barsIndexes.end() && !parsingBars && !restoringBar && inPlayingLoop(barExists->second)) {
		finishBarSwaps();
		int target = barExists->second;
		{
			std::lock_guard<std::mutex> lock(sharedData.barSwapsMutex);
			for (SharedData::BarSwap& swap : sharedData.barSwaps) if (swap.to == target) swap.ready = false;
		}
		deferredTarget = target;
		deferredSavedTempLoop = sharedData.tempLoopIndex;
		barName = nextVersionName(barName);
		barExists = sharedData.barsIndexes.find(barName);
	}
	if (barExists != sharedData.barsIndexes.end()) {
		// a bar can be defined again, unless it is one of the bars of \bars (which are defined together, one after the other)
		// and it keeps its index, so the loops that include it get its new notes (the bars of a \bars that is defined again are, see cmdBars())
		if (parsingBars && redefiningBarsCount == 0) {
			barError = true;
			return genErrorAt(barName.substr(1), (std::string)"bar " + barName.substr(1) + (std::string)" already exists");
		}
		if (parsingBars && inPlayingLoop(barExists->second)) {
			barError = true;
			return genError("the bars of \\bars can't be defined again while they play");
		}
		redefiningIndex = barExists->second;
		// what the bar was, unless it is being restored to it (see parseLines()), or it is a bar of \bars, which is restored as a whole
		if (!restoringBar && !parsingBars) {
			redefiningOldText = sharedData.barLines[barName];
			int b = barExists->second;
			redefiningOldTiming = {sharedData.numerator[b], sharedData.denominator[b], sharedData.numBeats[b], sharedData.tempoMs[b],
				sharedData.BPMTempi[b], sharedData.BPMMultiplier[b], sharedData.beatAtDifferentThanDivisor[b], sharedData.beatAtValues[b],
				sharedData.tempoBaseForScore[b], sharedData.BPMDisplayHasDot[b], sharedData.tempo[b], sharedData.PPQNPerUs[b]};
		}
	}
	// a bar has a melodic line for every instrument, so the instruments must exist before any bar
	if (sharedData.instruments.empty()) {
		barError = true;
		return genError("instruments have not been created yet, create them with \\insts.init before defining bars");
	}
	parsingBar = true;
	openBarScope();
	numInstsParsed = 0;
	int barIndex = storeNewBar(barName);
	// first set all instruments to not passed and not copied
	for (auto it = sharedData.instruments.begin(); it != sharedData.instruments.end(); ++it) {
		it->second.setPassed(false);
		it->second.setCopied(barIndex, false);
		// if this is not the first bar, set a default clef similar to the last one
		if (barIndex > 0) it->second.setClef(barIndex, it->second.getClef(getPrevBarIndex()));
	}
	// (the next version of a bar that plays is hidden, so it is not colored)
	if (deferredTarget < 0) commandsMap[livelily][barName.substr(1)[0]][barName] = Colors::orchid;
	// since bars include simple melodic lines in their definition
	// we need to know this when we parse these lines
	if (cmdInput.inputVec.size() > 2) {
		std::vector<std::string> v = {cmdInput.inputVec.begin()+2, cmdInput.inputVec.end()};
		// a bar defined in one line, e.g. \bar 1 { \inst c'1 }, ends with its own closing bracket
		// which is not part of the melodic line, so we remove it
		// (the bar is closed at the end of parseStrings(), as with bars defined in many lines)
		if (v.size() > 1 && v.front() == "{" && v.back() == "}") {
			int openBrackets = 0;
			for (const std::string& s : v) {
				if (s == "{") openBrackets++;
				else if (s == "}") openBrackets--;
			}
			// only if the bar's brackets are balanced, otherwise the closing bracket is not the bar's
			if (openBrackets == 0) v.pop_back();
		}
		std::pair<int, std::string> p = parseString(genStrFromVec(v), lineNum, numLines);
		return genOutputFuncs(p);
	}
	return CmdOutput();
}

//--------------------------------------------------------------
CmdOutput Session::cmdLoop(CmdInput& cmdInput, int lineNum, int numLines)
{
	if (cmdInput.inputVec.size() < 2) {
		return genError("\\loop command takes a name as an argument");
	}
	if (cmdInput.inputVec.size() > 1 && startsWith(cmdInput.inputVec[1], "{")) {
		return genError("\\loop command must take a name as an argument");
	}
	std::pair<int, std::string> p = checkNameAvailability("loop", cmdInput.inputVec[1]);
	if (p.first == 3) {
		return genError(p.second);
	}
	std::string loopName = p.second;
	auto loopExists = sharedData.loopsIndexes.find(loopName);
	if (loopExists != sharedData.loopsIndexes.end()) {
		// a loop can be defined again, unless the sequencer plays it, and it keeps its index
		// (a bar is a loop too, of itself, which \loop doesn't define again)
		if (sharedData.barsIndexes.find(loopName) != sharedData.barsIndexes.end()) {
			return genErrorAt(withoutBackslash(loopName), (std::string)"loop " + loopName + (std::string)" already exists");
		}
		if (inPlayingLoop(loopExists->second)) {
			return genError("can't update loop while it's playing");
		}
		redefiningIndex = loopExists->second;
	}
	parsingLoop = true;
	storeNewLoop(loopName);
	commandsMap[livelily][loopName.substr(1)[0]][loopName] = Colors::lightSeaGreen;
	// loops are most likely defined in one-liners, so we parse the rest of the line here
	if (cmdInput.inputVec.size() > 2) {
		std::string restOfCommand = genStrFromVec({cmdInput.inputVec.begin()+2, cmdInput.inputVec.end()});
		std::pair<int, std::string> error = parseString(restOfCommand, lineNum, numLines);
		if (error.first > 0) {
			parsingLoop = false;
			return genOutputFuncs(error);
		}
		lastLoopCommand = genStrFromVec(cmdInput.inputVec);
	}
	return CmdOutput();
}

//--------------------------------------------------------------
CmdOutput Session::cmdBars(CmdInput& cmdInput, int lineNum, int numLines)
{
	CmdOutput cmdOutput = CmdOutput();
	if (cmdInput.inputVec.size() < 2) {
		// \bars alone gives the names of all the bars, in the order they are defined (not the next versions of bars that play
		// which wait to be copied to them, see SharedData::BarSwap), and at the start of a line prints them, as \paths does
		std::vector<std::string> v;
		for (auto it = sharedData.barsOrdered.begin(); it != sharedData.barsOrdered.end(); ++it) {
			if (endsWith(it->second, "~next")) continue;
			// nor a bar that is being defined (e.g. \bars in the lines of \bar 3 doesn't give \3), nor the bars of \bars being defined
			if (parsingBar && it->first == (deferredTarget >= 0 ? deferredTarget : getLastLoopIndex())) continue;
			if (parsingBars && !multiBarsName.empty() && startsWith(it->second, "\\" + multiBarsName + "-")) continue;
			v.push_back(it->second);
		}
		if (cmdInput.isMainCmd) return genNote(genStrFromVec(v));
		return genOutput(v);
	}
	// the bars have a melodic line for every instrument, so the instruments must exist before any bars
	if (sharedData.instruments.empty()) {
		barError = true;
		return genError("instruments have not been created yet, create them with \\insts.init before defining bars");
	}
	if (barsIterCounter == 0) {
		for (auto it = sharedData.instruments.begin(); it != sharedData.instruments.end(); ++it) {
			it->second.setMultiBarsDone(false);
			it->second.setMultiBarsStrBegin(0);
		}
		parsingBars = true;
		openBarScope();
	}
	std::pair<int, std::string> p = checkNameAvailability("loop", cmdInput.inputVec[1]);
	if (p.first == 3) {
		// the lines of the bars are not parsed, as with the other errors of \bars
		barError = true;
		return genError(p.second);
	}
	// in case of \bars we need to discard the backslash in the loop name
	// because we use this name to store the bars of the loop and we should not
	// have the backslash in the beginning when we call the \bar command
	multiBarsName = p.second.substr(1);
	auto barsExist = sharedData.loopsIndexes.find("\\" + multiBarsName);
	if (barsIterCounter == 0) {
		redefiningBarsCount = 0;
		if (barsExist != sharedData.loopsIndexes.end()) {
			// \bars can be defined again, as \bar, unless any of it plays, with as many bars as it has, which keep their indexes
			// so that the loops that include them get their new notes (the lines of the bars are not parsed after an error)
			int count = barsSetCount(multiBarsName);
			if (count == 0) {
				barError = true;
				parsingBars = false;
				return genErrorAt(withoutBackslash(multiBarsName), "loop " + multiBarsName + " already exists, and is not a set of \\bars");
			}
			bool playing = inPlayingLoop(barsExist->second);
			for (int i = 1; i <= count && !playing; i++) playing = inPlayingLoop(sharedData.barsIndexes["\\" + multiBarsName + "-" + std::to_string(i)]);
			if (playing) {
				barError = true;
				parsingBars = false;
				return genError("can't update bars while they're playing");
			}
			redefiningBarsCount = count;
			// what they were, unless they are being restored to it (see parseLines())
			if (!restoringBar) redefiningBarsOldText = barsTexts[multiBarsName];
		}
	}
	else if (redefiningBarsCount > 0 && barsIterCounter >= redefiningBarsCount) {
		// a bar more than it had, which would get an index after the bars defined since, away from the others
		barError = true;
		return genError("\\bars " + multiBarsName + " has " + std::to_string(redefiningBarsCount) + " bars, and can be defined again only with " +
				std::to_string(redefiningBarsCount));
	}
	barsIterCounter++;
	numBarsToParse = 0;
	numBarsToParseSet = false;
	barsCmdNumBars = 0;
	// store each bar separately with the "-x" suffix, where x is the counter of the iterations
	// until all instruments have had all their separate bars parsed
	cmdOutput.outputVec.insert(cmdOutput.outputVec.end(), {"\\bar", multiBarsName+"-"+std::to_string(barsIterCounter)});
	CmdInput cmdInputLocal = {cmdOutput.outputVec, std::vector<std::string>(), false, true};
	// an error in creating the bar is an error of the \bars command
	CmdOutput barOutput = parseCommand(cmdInputLocal, lineNum, numLines);
	if (barOutput.errorCode == 3) return barOutput;
	return cmdOutput;
}

//--------------------------------------------------------------
CmdOutput Session::exportScore(const std::vector<ExportBar>& bars, const std::string& name, const std::vector<std::string>& args)
{
	// \barname.export, \loopname.export, and \score.export take xml, mxl, or midi, and the path of the file, if it is not
	// the name (of the bar, the loop, or "performance") with the extension of the format: .musicxml (uncompressed), .mxl, or .mid
	// a path is relative to the folder of the file of the pane, or to the home folder, if it has no file (see ScoreExporter)
	const std::string usage = "\"export\" takes a format, xml, mxl, or midi, and optionally the path of the file";
	if (args.empty() || args.size() > 2) return genError(usage);
	const std::string& format = args[0];
	std::string extension = (format == "xml" ? ".musicxml" : (format == "mxl" ? ".mxl" : (format == "midi" ? ".mid" : "")));
	if (extension.empty()) return genErrorAt(format, format + ": " + usage);
	std::string path = (args.size() == 2 ? args[1] : name + extension);
	if (path.size() > 1 && path.front() == '"' && path.back() == '"') path = path.substr(1, path.size() - 2);
	if (path.empty()) return genError(usage);
	if (startsWith(path, "~")) path = homeDirectory() + path.substr(1);
	std::filesystem::path filePath(path);
	if (!filePath.has_extension()) filePath += extension;
	if (!filePath.is_absolute()) {
		std::string paneFile = frontend->paneFilePath(whichPane);
		std::filesystem::path folder = (paneFile.empty() ? std::filesystem::path(homeDirectory()) : std::filesystem::path(paneFile).parent_path());
		filePath = folder / filePath;
	}
	std::vector<int> instOrder;
	for (const auto& ordered : sharedData.instrumentIndexesOrdered) {
		if (sharedData.instruments.find(ordered.second) != sharedData.instruments.end()) instOrder.push_back(ordered.second);
	}
	if (instOrder.empty()) return genError("there are no instruments");
	ScoreExporter exporter(sharedData, instOrder);
	std::string error = (format == "midi" ? exporter.writeMIDI(bars, filePath.string()) :
			exporter.writeMusicXML(bars, name, filePath.string(), format == "mxl"));
	if (!error.empty()) return genError(error);
	return genNote("exported to " + filePath.string());
}

//--------------------------------------------------------------
CmdOutput Session::cmdTrill(CmdInput& cmdInput, int lineNum, int numLines)
{
	// \\trill.speed sets how many notes a trill plays in a second (12 by default), and \\trill.to the note it goes to: natural
	// (the next note name up, without accidental, the default), semitone, wholetone, or a note (e.g. gis''), which all trills go to
	// without an argument, they give what they are set to (see Sequencer::startTrill())
	const std::string& command = cmdInput.inputVec[0];
	if (command == "\\trill") return genError("\\trill takes a method, speed or to, e.g. \\trill.speed 16");
	std::string method = command.substr(command.find('.') + 1);
	if (method == "speed") {
		if (cmdInput.inputVec.size() == 1) {
			std::ostringstream speed;
			speed << sharedData.trillSpeed;
			return genOutput(speed.str());
		}
		if (cmdInput.inputVec.size() != 2 || (!isNumber(cmdInput.inputVec[1]) && !isFloat(cmdInput.inputVec[1]))) {
			return genError("\\trill.speed takes one argument, the number of notes a trill plays in a second");
		}
		double speed = std::stod(cmdInput.inputVec[1]);
		if (speed < 1 || speed > 50) return genErrorAt(cmdInput.inputVec[1], "the speed of trills must be from 1 to 50 notes in a second, not " + cmdInput.inputVec[1]);
		sharedData.trillSpeed = (float)speed;
		return CmdOutput();
	}
	if (method != "to") return genErrorAt(method, method + ": unknown method of \\trill");
	static const std::vector<std::string> modes = {"natural", "semitone", "wholetone"};
	if (cmdInput.inputVec.size() == 1) {
		if (sharedData.trillTo < 3) return genOutput(modes[sharedData.trillTo]);
		return genOutput(trillToName);
	}
	if (cmdInput.inputVec.size() != 2) return genError("\\trill.to takes one argument, natural, semitone, wholetone, or a note");
	const std::string& to = cmdInput.inputVec[1];
	auto mode = std::find(modes.begin(), modes.end(), to);
	if (mode != modes.end()) {
		sharedData.trillTo = (int)(mode - modes.begin());
		return CmdOutput();
	}
	// a note, its name with its accidentals (is, es, ih, eh) and its octave marks, where c is MIDI note 48
	static const std::string letters = "cdefgab";
	static const int semitones[] = {0, 2, 4, 5, 7, 9, 11};
	size_t letter = (to.empty() ? std::string::npos : letters.find(to[0]));
	if (letter == std::string::npos) return genErrorAt(to, to + ": \\trill.to takes natural, semitone, wholetone, or a note");
	double pitch = 48 + semitones[letter];
	size_t pos = 1;
	while (pos + 1 < to.size() && (to[pos] == 'i' || to[pos] == 'e') && (to[pos+1] == 's' || to[pos+1] == 'h')) {
		double step = (to[pos+1] == 's' ? 1.0 : 0.5);
		pitch += (to[pos] == 'i' ? step : -step);
		pos += 2;
	}
	while (pos < to.size() && (to[pos] == '\'' || to[pos] == ',')) {
		pitch += (to[pos] == '\'' ? 12 : -12);
		pos++;
	}
	if (pos != to.size()) return genErrorAt(to, to + ": \\trill.to takes natural, semitone, wholetone, or a note");
	sharedData.trillTo = 3;
	sharedData.trillToNote = (float)pitch;
	trillToName = to;
	return CmdOutput();
}

//--------------------------------------------------------------
CmdOutput Session::cmdSndfont(CmdInput& cmdInput, int lineNum, int numLines)
{
	// \sndfont.gain 1 sets the gain of the synthesizer of the SoundFonts, for all of them, from 0 to 10 (0.2 by default, which is
	// FluidSynth's, low so that many notes don't distort), and \sndfont.gain alone gives it (see SoundFontPlayer::setGain())
	const std::string& command = cmdInput.inputVec[0];
	if (command == "\\sndfont") return genError("\\sndfont takes a method, e.g. \\sndfont.gain 1");
	std::string method = command.substr(command.find('.') + 1);
	if (method != "gain") return genErrorAt(method, method + ": unknown method of \\sndfont");
	if (cmdInput.inputVec.size() == 1) {
		std::ostringstream gain;
		gain << sharedData.soundFonts.getGain();
		return genOutput(gain.str());
	}
	if (cmdInput.inputVec.size() != 2 || (!isNumber(cmdInput.inputVec[1]) && !isFloat(cmdInput.inputVec[1]))) {
		return genError("\\sndfont.gain takes one argument, the gain of the SoundFonts from 0 to 10 (0.2 by default)");
	}
	double gain = std::stod(cmdInput.inputVec[1]);
	if (gain < 0 || gain > 10) return genErrorAt(cmdInput.inputVec[1], "the gain of the SoundFonts must be from 0 to 10, not " + cmdInput.inputVec[1]);
	sharedData.soundFonts.setGain(gain);
	return CmdOutput();
}

//--------------------------------------------------------------
CmdOutput Session::cmdScope(CmdInput& cmdInput, int lineNum, int numLines)
{
	// \scope.range 0.5 sets the amplitude range of the oscilloscope (\score.show scope), which the height of the oscilloscope shows
	// 1 by default, so 0.5 makes the waveforms twice as tall, and 2 half as tall, and \scope.range alone (or with {}) gives it
	const std::string& command = cmdInput.inputVec[0];
	if (command == "\\scope") return genError("\\scope takes a method, e.g. \\scope.range 0.5");
	std::string method = command.substr(command.find('.') + 1);
	if (method != "range") return genErrorAt(method, method + ": unknown method of \\scope, its method is range");
	std::vector<std::string> args = {cmdInput.inputVec.begin() + 1, cmdInput.inputVec.end()};
	if (args.size() >= 2 && args.front() == "{" && args.back() == "}") args = {args.begin() + 1, args.end() - 1};
	if (args.empty()) return genOutput(formatNumber(frontend->scopeRange(), true));
	if (args.size() != 1 || (!isNumber(args[0]) && !isFloat(args[0]))) {
		return genError("\\scope.range takes one argument, the amplitude range of the oscilloscope, greater than 0 (1 by default), e.g. \\scope.range 0.5");
	}
	double range = std::stod(args[0]);
	if (range <= 0) return genErrorAt(args[0], "the range of the oscilloscope must be greater than 0, not " + args[0]);
	frontend->setScopeRange((float)range);
	return CmdOutput();
}

//--------------------------------------------------------------
CmdOutput Session::cmdMtol(CmdInput& cmdInput, int lineNum, int numLines)
{
	// \mtol 60 converts a MIDI note number to a note of LiveLily (c'), with sharps, but b flat for a sharp a (bes)
	// a quarter tone above a note adds ih to it (e.g. 60.5 is cih', and 70.5 is besih)
	if (cmdInput.inputVec.size() != 2) {
		return genError(cmdInput.inputVec[0] + " takes one argument, a MIDI note number");
	}
	const std::string& arg = cmdInput.inputVec[1];
	double midi = 0;
	size_t parsed = 0;
	// a plain decimal number, with a minus sign or not (not e.g. 1e2, nan, or inf)
	size_t digitsStart = (!arg.empty() && arg[0] == '-' ? 1 : 0);
	bool plainNumber = (arg.size() > digitsStart && arg.find_first_not_of("0123456789.", digitsStart) == std::string::npos &&
			std::count(arg.begin(), arg.end(), '.') <= 1 && arg.find_first_of("0123456789") != std::string::npos);
	if (plainNumber) try {
		midi = std::stod(arg, &parsed);
	}
	catch (...) {
		parsed = 0;
	}
	if (!plainNumber || parsed == 0 || parsed != arg.size()) {
		return genErrorAt(arg, cmdInput.inputVec[0] + " takes a MIDI note number, not " + arg);
	}
	if (midi < 0 || midi > 127) {
		return genErrorAt(arg, cmdInput.inputVec[0] + ": " + arg + " is not a MIDI note number, from 0 to 127");
	}
	// in quarter tones, which must be whole (e.g. 60.5, but not 60.3)
	double quarterTones = midi * 2;
	if (quarterTones != std::floor(quarterTones)) {
		return genErrorAt(arg, cmdInput.inputVec[0] + ": " + arg + " is not a semitone or a quarter tone (e.g. 60 or 60.5)");
	}
	static const char* names[12] = {"c", "cis", "d", "dis", "e", "f", "fis", "g", "gis", "a", "bes", "b"};
	int semitones = (int)quarterTones / 2;
	bool quarterTone = ((int)quarterTones % 2 == 1);
	std::string note = names[semitones % 12];
	if (quarterTone) note += "ih";
	// c without octave marks is 48, c' is 60, and c, is 36
	int octave = semitones / 12 - 4;
	if (octave > 0) note += std::string(octave, '\'');
	else if (octave < 0) note += std::string(-octave, ',');
	return genOutput(note);
}

//--------------------------------------------------------------
CmdOutput Session::cmdLtom(CmdInput& cmdInput, int lineNum, int numLines)
{
	// \ltom c' converts a note of LiveLily to a MIDI note number (60), the inverse of \mtol
	// a note is its letter, its accidentals (is, es, ih, eh, which can be combined, e.g. isih), and its octave marks (' or ,)
	// a quarter tone gives half a MIDI note (e.g. cih' is 60.5)
	if (cmdInput.inputVec.size() != 2) {
		return genError(cmdInput.inputVec[0] + " takes one argument, a note, e.g. c'");
	}
	// a note in double quotes too, as a variable holds it (e.g. \var n "c'")
	std::string arg = cmdInput.inputVec[1];
	if (arg.size() > 1 && arg.front() == '"' && arg.back() == '"') arg = arg.substr(1, arg.size()-2);
	static const std::map<char, int> noteSemitones = {{'c', 0}, {'d', 2}, {'e', 4}, {'f', 5}, {'g', 7}, {'a', 9}, {'b', 11}};
	if (arg.empty() || noteSemitones.find(arg[0]) == noteSemitones.end()) {
		return genErrorAt(cmdInput.inputVec[1], cmdInput.inputVec[0] + " takes a note, e.g. c', not " + cmdInput.inputVec[1]);
	}
	// in quarter tones, from c without octave marks (MIDI note 48)
	int quarterTones = noteSemitones.at(arg[0]) * 2;
	size_t ndx = 1;
	while (ndx + 1 < arg.size() && (arg[ndx] == 'i' || arg[ndx] == 'e') && (arg[ndx+1] == 's' || arg[ndx+1] == 'h')) {
		int step = (arg[ndx+1] == 's' ? 2 : 1);
		quarterTones += (arg[ndx] == 'i' ? step : -step);
		ndx += 2;
	}
	// the octave marks are all ' or all ,
	if (ndx < arg.size() && (arg[ndx] == '\'' || arg[ndx] == ',')) {
		char mark = arg[ndx];
		while (ndx < arg.size() && arg[ndx] == mark) {
			quarterTones += (mark == '\'' ? 24 : -24);
			ndx++;
		}
	}
	if (ndx != arg.size()) {
		return genErrorAt(cmdInput.inputVec[1], cmdInput.inputVec[0] + " takes a note, its accidentals (is, es, ih, eh), and its octave marks, e.g. cis', not " + cmdInput.inputVec[1]);
	}
	double midi = 48 + quarterTones / 2.0;
	if (midi < 0 || midi > 127) {
		return genErrorAt(cmdInput.inputVec[1], cmdInput.inputVec[0] + ": " + cmdInput.inputVec[1] + " is not in the range of MIDI notes, from 0 to 127");
	}
	return genOutput(formatNumber(midi, quarterTones % 2 != 0));
}

//--------------------------------------------------------------
double Session::noteWholeMs()
{
	// the bar that plays, while the sequencer plays (with its tempo, see \tempo), divided by the speed of the score (see \score.speed)
	if (sequencer.isThreadRunning()) {
		auto loop = sharedData.loopData.find(sharedData.loopIndex);
		if (loop != sharedData.loopData.end() && sharedData.thisBarIndex >= 0 && sharedData.thisBarIndex < (int)loop->second.size()) {
			auto tempo = sharedData.tempo.find(loop->second[sharedData.thisBarIndex]);
			if (tempo != sharedData.tempo.end() && tempo->second > 0) {
				double rate = sequencer.scoreClock.getRate();
				return tempo->second * (double)MINDUR / (rate > 0 ? rate : 1.0);
			}
		}
	}
	return 2000.0;
}

//--------------------------------------------------------------
CmdOutput Session::cmdNote(CmdInput& cmdInput, int lineNum, int numLines)
{
	// \note 4 is the milliseconds of a quarter, \note 8 of an eighth, and dots add half of what is before them, as in a duration
	// (\note 4. is a dotted quarter); used in a line that sets an attribute of a stack, the attribute follows the tempo (see trackNoteFollower())
	const std::string usage = "\\note takes a duration, e.g. \\note 4 for a quarter, \\note 8 for an eighth, or \\note 4. for a dotted quarter";
	if (cmdInput.inputVec.size() != 2) return genError(usage);
	std::string arg = cmdInput.inputVec[1];
	size_t digits = arg.find_first_not_of("0123456789");
	std::string base = arg.substr(0, digits);
	std::string dots = (digits == std::string::npos ? "" : arg.substr(digits));
	if (base.empty() || base.size() > 6 || dots.find_first_not_of('.') != std::string::npos || std::stoi(base) < 1) {
		return genErrorAt(arg, usage + ", not " + arg);
	}
	double ms = noteWholeMs() / std::stoi(base);
	double added = ms;
	for (size_t i = 0; i < dots.size(); i++) {
		added /= 2;
		ms += added;
	}
	noteInLine = true;
	return genOutput(formatNumber(ms, true));
}

//--------------------------------------------------------------
CmdOutput Session::cmdMsHz(CmdInput& cmdInput, int lineNum, int numLines)
{
	// \mstohz 500 is 2 (Hz, of a period of 500 milliseconds), and \hztoms 2 is 500, the same division, the other way
	const std::string& command = cmdInput.inputVec[0];
	bool toHz = (command == "\\mstohz");
	const std::string example = (toHz ? "e.g. \\mstohz 500, or \\mstohz {\\note 4}" : "e.g. \\hztoms 2");
	if (cmdInput.inputVec.size() != 2) return genError(command + " takes one argument, " + (toHz ? "milliseconds" : "a frequency in Hz") + ", " + example);
	const std::string& arg = cmdInput.inputVec[1];
	if ((!isNumber(arg) && !isFloat(arg)) || std::stod(arg) <= 0) {
		return genErrorAt(arg, command + " takes a number greater than 0, not " + arg + ", " + example);
	}
	return genOutput(formatNumber(1000.0 / std::stod(arg), true));
}

//--------------------------------------------------------------
void Session::trackNoteFollower(const std::string& owner, const std::string& stage, const std::string& attribute)
{
	// the line, if it has evaluated \note, runs again when the tempo changes (see updateNoteFollowers()), and a line without it ends that
	std::lock_guard<std::mutex> lock(noteFollowersMutex);
	std::string key = owner + " " + stage + " " + attribute;
	if (noteInLine && !currentLine.empty()) noteFollowers[key] = {currentLine, whichPane};
	else noteFollowers.erase(key);
}

//--------------------------------------------------------------
void Session::updateNoteFollowers()
{
	// what the durations depend on: whether the sequencer plays, the bar that plays and its tempo, and the speed of the score
	std::map<std::string, NoteFollower> followers;
	{
		std::lock_guard<std::mutex> lock(noteFollowersMutex);
		if (noteFollowers.empty()) return;
		std::string state = std::to_string(noteWholeMs());
		if (state == noteFollowersState) return;
		noteFollowersState = state;
		followers = noteFollowers;
	}
	for (const auto& follower : followers) {
		// the lines are not lines of the pane, as those of an imported file (see importFile()), so their messages are kept from it
		// and a line that gives an error doesn't run again
		int pane = whichPane;
		whichPane = follower.second.pane;
		ImportState captured{bodyFrames.size()};
		CmdOutput output;
		{
			struct ImportGuard {
				std::vector<ImportState>& states;
				ImportGuard(std::vector<ImportState>& s, size_t level) : states(s) { states.push_back(ImportState{level}); }
				~ImportGuard() { states.pop_back(); }
			} importGuard(importStates, bodyFrames.size());
			struct OutsideGuard {
				int& depth;
				OutsideGuard(int& d) : depth(d) { depth++; }
				~OutsideGuard() { depth--; }
			} outsideGuard(codeOutsideEditor);
			output = runLines({{0, follower.second.line}}, 1, "\\note");
			captured = importStates.back();
		}
		whichPane = pane;
		if (output.errorCode == 3 || captured.firstError.first == 3) {
			std::lock_guard<std::mutex> lock(noteFollowersMutex);
			auto it = noteFollowers.find(follower.first);
			if (it != noteFollowers.end() && it->second.line == follower.second.line) noteFollowers.erase(it);
		}
	}
}

//--------------------------------------------------------------
CmdOutput Session::cmdRound(CmdInput& cmdInput, int lineNum, int numLines)
{
	// \round 2.6 gives the nearest whole number (3), and a half away from 0 (2.5 gives 3, and -2.5 gives -3)
	if (cmdInput.inputVec.size() != 2) {
		return genError(cmdInput.inputVec[0] + " takes one argument, a number");
	}
	const std::string& arg = cmdInput.inputVec[1];
	if (!isNumber(arg) && !isFloat(arg)) {
		return genErrorAt(arg, cmdInput.inputVec[0] + " takes a number, not " + arg);
	}
	return genOutput(std::to_string(std::llround(std::stod(arg))));
}

//--------------------------------------------------------------
CmdOutput Session::cmdMap(CmdInput& cmdInput, int lineNum, int numLines)
{
	// \map x {-1 1 0 200} makes \x, which maps a value from the first range to the second, linearly, as a function does with its argument
	// ((value - from low) * (to high - to low) / (from high - from low)) + to low, e.g. \x -1 gives 0, \x 0 gives 100, and \x 1 gives 200
	// made again with the same name, a map is replaced
	const std::string example = "e.g. \\map x {-1 1 0 200}";
	if (cmdInput.inputVec.size() < 3) {
		return genError(cmdInput.inputVec[0] + " takes a name, and the low and high ends of the range a value is in and of the range it goes to, " + example);
	}
	// the ends of the ranges arrive without their curly brackets (see ArgsShape)
	const std::string& plainName = cmdInput.inputVec[1];
	CmdOutput named = checkNewName(plainName, NameKind::mapping);
	if (named.errorCode == 3) return named;
	std::string mapName = "\\" + plainName;
	std::vector<std::string> args = {cmdInput.inputVec.begin() + 2, cmdInput.inputVec.end()};
	if (args.size() != 4) {
		return genError(cmdInput.inputVec[0] + " takes the low and high ends of the range a value is in and of the range it goes to, " + example);
	}
	// the ends are numbers, and a note is given as its MIDI note number with \ltom (e.g. \map x {-1 1 \ltom a,, \ltom c'''})
	for (const std::string& arg : args) {
		if (!isNumber(arg) && !isFloat(arg)) {
			return genErrorAt(arg, "the ends of the ranges of a map are numbers, not " + arg + ", " + example + ", and a note is a number with \\ltom");
		}
	}
	Mapping mapping{std::stod(args[0]), std::stod(args[1]), std::stod(args[2]), std::stod(args[3])};
	if (mapping.fromHigh == mapping.fromLow) {
		return genErrorAt(args[1], "the ends of the range a value is in must differ, not " + args[0] + " and " + args[1]);
	}
	mappings[mapName] = mapping;
	commandsMap[livelily][plainName[0]][mapName] = Colors::lightSeaGreen;
	if (std::find(keywords.begin(), keywords.end(), mapName) == keywords.end()) keywords.push_back(mapName);
	return CmdOutput();
}

//--------------------------------------------------------------
std::pair<bool, CmdOutput> Session::isMapping(std::vector<std::string>& commands)
{
	// \x 0.5 maps 0.5 with the map \x (see cmdMap()), and gives the value
	auto it = mappings.find(commands[0].substr(0, commands[0].find('.')));
	if (it == mappings.end()) return std::make_pair(false, CmdOutput());
	const std::string& mapName = it->first;
	if (commands[0].find('.') != std::string::npos) {
		std::string method = commands[0].substr(commands[0].find('.') + 1);
		return std::make_pair(true, genErrorAt(method, method + ": a map has no methods, it takes the value it maps, e.g. " + mapName + " 0.5"));
	}
	std::vector<std::string> args;
	for (size_t i = 1; i < commands.size(); i++) {
		if (commands[i] != "{" && commands[i] != "}") args.push_back(commands[i]);
	}
	if (args.size() != 1) return std::make_pair(true, genError(mapName + " takes one value, which it maps, e.g. " + mapName + " 0.5"));
	if (!isNumber(args[0]) && !isFloat(args[0])) {
		return std::make_pair(true, genErrorAt(args[0], mapName + " maps a number, not " + args[0]));
	}
	const Mapping& m = it->second;
	double mapped = ((std::stod(args[0]) - m.fromLow) * ((m.toHigh - m.toLow) / (m.fromHigh - m.fromLow))) + m.toLow;
	// a whole number is written without a decimal point (e.g. 60, not 60.0)
	return std::make_pair(true, genOutput(formatNumber(mapped, mapped != std::floor(mapped))));
}

//--------------------------------------------------------------
CmdOutput Session::cmdRandom(CmdInput& cmdInput, int lineNum, int numLines)
{
	int start = 1, end = 0, diff = 0, randVal;
	bool symbols = false;
	if (cmdInput.inputVec.size() < 2) {
		return genError(cmdInput.inputVec[0] + " takes at least one argument");
	}
	if (cmdInput.inputVec.size() == 2) {
		if (isNumber(cmdInput.inputVec[1])) {
			end = stoi(cmdInput.inputVec[1]);
		}
		// one name (e.g. of \random {\bars} with one bar) is the only one to choose
		else if (!isFloat(cmdInput.inputVec[1])) {
			return genOutput(cmdInput.inputVec[1]);
		}
		else {
			return genErrorAt(cmdInput.inputVec[1], "if only one argument is provided to " + cmdInput.inputVec[0] + ", it must be a number");
		}
	}
	else {
		if (cmdInput.inputVec.size() == 3) {
			if ((isNumber(cmdInput.inputVec[1]) && !isNumber(cmdInput.inputVec[2])) || (!isNumber(cmdInput.inputVec[1]) && isNumber(cmdInput.inputVec[2]))) {
				return genErrorAt(cmdInput.inputVec[2], "if " + cmdInput.inputVec[0] + " receives two arguments, they should both be of the same type, int or std::string");
			}
			if (isNumber(cmdInput.inputVec[1])) {
				start = stoi(cmdInput.inputVec[1]);
				end = stoi(cmdInput.inputVec[2]);
			}
			else {
				end = (int)cmdInput.inputVec.size() - 1;
				symbols = true;
			}
		}
		else {
			end = (int)cmdInput.inputVec.size() - 1;
			symbols = true;
		}
	}
	// the random value goes from start up to end, both included (counting from 1, as everything in LiveLily counts),
	// so \random 6 is a die, and \random {3 5} is 3, 4, or 5
	diff = end - start + 1;
	if (diff <= 0) {
		if (cmdInput.inputVec.size() == 2) return genErrorAt(cmdInput.inputVec[1], "the argument of " + cmdInput.inputVec[0] + " must be 1 or more");
		return genErrorAt(cmdInput.inputVec[2], "the second argument of " + cmdInput.inputVec[0] + " must not be less than the first");
	}
	randVal = rand() % diff + start;
	// a symbol or a number, which replaces \rand and its arguments
	// (the output of the command at the start of a line is not used, see parseString())
	if (symbols) return genOutput(cmdInput.inputVec[randVal]);
	return genOutput(std::to_string(randVal));
}

//--------------------------------------------------------------
CmdOutput Session::cmdList(CmdInput& cmdInput, int lineNum, int numLines)
{
	if (cmdInput.inputVec.size() < 2) {
		return genError("\\list takes a name as an argument");
	}
	// a list without items is made empty, to append items to it later (e.g. \list found, and \found.append in a traverse)
	if (cmdInput.inputVec.size() < 3) {
		cmdInput.inputVec.push_back("{");
		cmdInput.inputVec.push_back("}");
	}
	// inside a function, a list is local to its call, as a variable is, and is removed when the function ends (see FunctionListsFrame)
	// unless the function declares its name global (\global l), when the list is the global one, which \list makes again
	VariableFrame* frame = (!variableFrames.empty() && variableFrames.back().isFunction ? &variableFrames.back() : nullptr);
	std::string written = "\\" + cmdInput.inputVec[1];
	bool isGlobal = (frame != nullptr && frame->globals.count(written));
	if (isGlobal && frame->globalsDefined.count(written)) {
		// the variable that \global defined for the name, before the function made it a list
		variables.erase(written);
		forgetName(written);
		frame->globalsDefined.erase(written);
	}
	bool isLocal = (frame != nullptr && !isGlobal);
	// a local list over a global list of the same name stands for it in the call, as in Python, but not over another local one
	bool shadows = (isLocal && listIndexes.count(written) && !frame->lists.count(written));
	// \global before the list in a function, or a file that \reload runs again (outside a function), makes the list again
	if ((isGlobal || (reloadDepth > 0 && frame == nullptr)) && listIndexes.count(written)) {
		listMap.erase(listIndexes[written]);
		listIndexes.erase(written);
	}
	int shadowedIndex = -1;
	if (shadows) {
		shadowedIndex = listIndexes[written];
		listIndexes.erase(written);
	}
	std::pair<int, std::string> p = checkNameAvailability("list", cmdInput.inputVec[1]);
	if (p.first == 3) {
		if (shadows) listIndexes[written] = shadowedIndex;
		return genError(p.second);
	}
	std::string listName = p.second;
	if (listIndexes.find(listName) != listIndexes.end()) {
		return genError("list already exists");
	}
	// without curly brackets, the items are the values of what is written (e.g. \list l \bars, the names of the bars, or \list l \other,
	// the items of another list, see listValues()), and in curly brackets they are as they are written
	std::vector<std::string> values;
	bool fromValues = (cmdInput.inputVec[2] != "{");
	if (fromValues) {
		CmdOutput evaluated = listValues({cmdInput.inputVec.begin() + 2, cmdInput.inputVec.end()}, true, values, lineNum, numLines);
		if (evaluated.errorCode == 3) {
			if (shadows) listIndexes[written] = shadowedIndex;
			return evaluated;
		}
	}
	// the next index after the highest one of all the lists, also those hidden while a function runs (see FunctionListsFrame)
	lastListIndex = (listMap.empty() ? 0 : listMap.rbegin()->first + 1);
	for (const auto& list : listIndexes) lastListIndex = std::max(lastListIndex, list.second + 1);
	listIndexes[listName] = lastListIndex;
	listMap[lastListIndex];
	if (isLocal) {
		frame->lists[listName] = lastListIndex;
		frame->shadowed[listName] = shadowedIndex;
	}
	commandsMap[livelily][listName.substr(1)[0]][listName] = Colors::lightSeaGreen;
	if (fromValues) {
		listMap[lastListIndex] = std::list<std::string>(values.begin(), values.end());
		keywords.push_back(listName);
		return CmdOutput();
	}
	storingList = true;
	std::string restOfCommand = genStrFromVec({cmdInput.inputVec.begin()+2, cmdInput.inputVec.end()});
	std::pair<int, std::string> error = parseString(restOfCommand, lineNum, numLines);
	if (error.first == 3) {
		storingList = false;
		return genError(error.second);
	}
	keywords.push_back(listName);
	return CmdOutput();
}

//--------------------------------------------------------------
CmdOutput Session::cmdExpand(CmdInput& cmdInput, int lineNum, int numLines)
{
	CmdOutput cmdOutput = CmdOutput();
	if (cmdInput.inputVec.size() == 1) {
		return genError("\\expand takes at least one argument, a bar name to expand, or a chord by its name");
	}
	// a chord by its name, with or without angle brackets, and the octaves it spans after it (e.g. \expand {c'm7dim5 2}), gives the chord
	// of its notes, as it is in a melodic line (see namedChordTones()), e.g. <c' ees' ges' bes'>, which takes the duration before it,
	// or the duration and the marks after the angle brackets (e.g. \expand <c'm7>4-.)
	{
		std::vector<std::string> args(cmdInput.inputVec.begin() + 1, cmdInput.inputVec.end());
		if (args.size() >= 2 && args.front() == "{" && args.back() == "}") args = {args.begin() + 1, args.end() - 1};
		// arp (or arpeggio) after it gives the notes of the chord, one after the other, without the angle brackets (e.g. for \apply), in
		// the order of a direction of \arpeggio after it, up by default (e.g. \expand {c'm7 arp down}, see arpeggioOrder())
		const std::vector<std::string>& directions = arpeggioDirections();
		auto isDirection = [&directions](const std::string& word) { return std::find(directions.begin(), directions.end(), word) != directions.end(); };
		bool asNotes = false;
		std::string direction = "up";
		for (size_t k = 1; k < args.size(); k++) {
			if (args[k] != "arp" && args[k] != "arpeggio") continue;
			asNotes = true;
			if (k + 1 < args.size()) {
				if (!isDirection(args[k+1])) {
					std::string names;
					for (size_t i = 0; i < directions.size(); i++) names += (i == 0 ? "" : (i + 1 == directions.size() ? ", or " : ", ")) + directions[i];
					return genErrorAt(args[k+1], "\\expand: the direction after " + args[k] + " is " + names + ", not " + args[k+1]);
				}
				direction = args[k+1];
				if (k + 2 < args.size()) return genErrorAt(args[k+2], "\\expand: " + args[k+2] + " is left after the direction of " + args[k]);
			}
			args.resize(k);
			break;
		}
		// a direction without arp before it
		for (size_t k = 1; k < args.size(); k++) {
			if (isDirection(args[k])) return genErrorAt(args[k], "\\expand: a direction goes after arp (or arpeggio), e.g. \\expand {c'm7 arp " + args[k] + "}");
		}
		// a chord with words after it that are not the octaves (e.g. notes in \expand {c'm7 notes}, or {c'm7 2 notes})
		if (args.size() >= 2 && !(args.size() == 2 && isNumber(args[1]))) {
			std::string first = plainText(args[0]);
			if (startsWith(first, "<")) {
				size_t close = chordClose(first);
				if (close != std::string::npos) first = first.substr(1, close - 1);
			}
			std::vector<ChordTone> alone;
			bool chordAlone = false;
			namedChordTones(first, alone, chordAlone);
			if (chordAlone) {
				const std::string& wrong = (args.size() == 2 ? args[1] : args[2]);
				return genErrorAt(wrong, "\\expand takes the octaves the chord spans after it, and arp (or arpeggio) for its notes one after "
						"the other, not " + wrong + ", e.g. \\expand {c'm7 2 arp}");
			}
		}
		if (!args.empty() && args.size() <= 2) {
			// in angle brackets, what follows them (a duration and marks, e.g. <c'm7>4-.) stays after the chord
			std::string name = plainText(args[0]);
			std::string after;
			if (startsWith(name, "<")) {
				size_t close = chordClose(name);
				if (close != std::string::npos) {
					after = name.substr(close + 1);
					name = name.substr(1, close - 1);
				}
			}
			std::vector<ChordTone> notes;
			bool named = false;
			std::string error = namedChordTones(name + (args.size() == 2 ? " " + args[1] : ""), notes, named);
			if (named) {
				if (!error.empty()) return genErrorAt(args[0], "\\expand: <" + name + ">: " + error);
				// the notes, with what followed the angle brackets (a duration and marks) on the first one
				if (asNotes) {
					std::vector<std::string> output;
					std::stable_sort(notes.begin(), notes.end(), [](const ChordTone& a, const ChordTone& b) { return a.quarterTones < b.quarterTones; });
					for (size_t k : arpeggioOrder(notes.size(), direction)) output.push_back(chordToneText(notes[k]));
					output.front() += after;
					return genOutput(output);
				}
				std::string chord = "<";
				for (size_t i = 0; i < notes.size(); i++) chord += (i ? " " : "") + chordToneText(notes[i]);
				return genOutput(chord + ">" + after);
			}
			// a number after a name that is not a chord (e.g. a note without a quality)
			if ((asNotes || (args.size() == 2 && isNumber(args[1]))) && !startsWith(args[0], "\\")) {
				return genErrorAt(args[0], "\\expand: " + args[0] + " is not a chord by its name, a root and a quality, e.g. \\expand {c'm7 2}");
			}
		}
	}
	for (size_t i = 1; i < cmdInput.inputVec.size(); i++) {
		if (cmdInput.inputVec[i] == "|") {
			cmdOutput.outputVec.push_back("|");
		}
		else {
			CmdInput cmdInputLocal = {{cmdInput.inputVec[i]}, std::vector<std::string>(), false, false};
			CmdOutput cmdOutputLocal = parseCommand(cmdInputLocal, lineNum, numLines);
			for (std::string s : cmdOutputLocal.outputVec) {
				cmdOutput.outputVec.push_back(s);
			}
		}
	}
	return cmdOutput;
}

//--------------------------------------------------------------
CmdOutput Session::cmdFromosc(CmdInput& cmdInput, int lineNum, int numLines)
{
	if (cmdInput.inputVec.size() > 2) {
		return genError("\\fromosc commands takes maximum one argument");
	}
	if (cmdInput.inputVec.size() > 1) {
		if (!startsWith(cmdInput.inputVec[1], "/")) {
			return genError("OSC address must start with /");
		}
		frontend->setPaneFromOsc(whichPane, cmdInput.inputVec[1]);
	}
	else {
		frontend->setPaneFromOsc(whichPane, "/livelily" + std::to_string(whichPane+1));
	}
	if (!oscReceiverIsSet) {
		oscReceiver->setup(OSCPORT);
		oscReceiverIsSet = true;
	}
	return CmdOutput();
}

//--------------------------------------------------------------
CmdOutput Session::cmdRemaining(CmdInput& cmdInput, int lineNum, int numLines)
{
	if (!parsingBar) {
		return genError("\\remaining can only be called inside a bar definition");
	}
	int numFoundInsts = 0;
	if (cmdInput.inputVec.size() == 2) {
		if (sharedData.loopsIndexes.find(cmdInput.inputVec[1]) == sharedData.loopsIndexes.end()) {
			return genErrorAt(cmdInput.inputVec[1], "bar " + cmdInput.inputVec[1] + " doesn't exist");
		}
	}
	else {
		return genError("\\remaining takes one argument");
	}
	for (std::map<int, Instrument>::iterator it = sharedData.instruments.begin(); it != sharedData.instruments.end(); ++it) {
		if (!it->second.hasPassed()) {
			numFoundInsts++;
			break;
		}
	}
	if (numFoundInsts == 0) {
		return genWarning("all instruments have been defined, nothing left for \\remaining");
	}
	for (std::map<int, Instrument>::iterator it = sharedData.instruments.begin(); it != sharedData.instruments.end(); ++it) {
		if (!it->second.hasPassed()) {
			std::vector<std::string> v = {"\\" + it->second.getName()};
			v.insert(v.end(), cmdInput.inputVec.begin()+1, cmdInput.inputVec.end());
			// isInstrument returns a pair of bool and CmdOutput
			// this is because in parseCommand() the bool is used to determine whether the first command is indeed an instrument
			// if it is, parseCommand() will end at calling isInstrument()
			// otherwise it goes on
			// here we know that the first item in the v std::vector is an instrument
			// but we need to comply with what isInstrument() returns
			std::pair<bool, CmdOutput> p = isInstrument(v, lineNum, numLines);
			if (p.second.errorCode > 0) {
				return genOutputFuncs(std::make_pair(p.second.errorCode, p.second.errorStr));
			}
		}
	}
	return CmdOutput();
}

//--------------------------------------------------------------
CmdOutput Session::cmdSolo(CmdInput& cmdInput, int lineNum, int numLines)
{
	if (cmdInput.inputVec.size() < 2) {
		return genError("\\solo commands takes at least one argument");
	}
	if (cmdInput.inputVec.size() - 1 > sharedData.instrumentIndexes.size()) {
		return genError("too many arguments for \\solo command");
	}
	if (cmdInput.inputVec.size() == 2 && cmdInput.inputVec[1].compare("\\all") == 0) {
		for (std::map<std::string, int>::iterator it = sharedData.instrumentIndexes.begin(); it != sharedData.instrumentIndexes.end(); ++it) {
			sharedData.instruments.at(it->second).setToUnmute(true);
		}
	}
	else {
		std::vector<std::string> soloInsts;
		for (unsigned i = 1; i < cmdInput.inputVec.size(); i++) {
			if (sharedData.instrumentIndexes.find(cmdInput.inputVec[i]) == sharedData.instrumentIndexes.end()) {
				return genErrorAt(cmdInput.inputVec[i], cmdInput.inputVec[i] + ": unknown instrument");
			}
			else {
				soloInsts.push_back(cmdInput.inputVec[i]);
			}
		}
		// mute all instruments but the solo ones, which are unmuted, if they have been muted before
		for (std::map<std::string, int>::iterator it = sharedData.instrumentIndexes.begin(); it != sharedData.instrumentIndexes.end(); ++it) {
			if (find(soloInsts.begin(), soloInsts.end(), it->first) == soloInsts.end()) {
				sharedData.instruments.at(it->second).setToMute(true);
			}
			else {
				sharedData.instruments.at(it->second).setToUnmute(true);
			}
		}
	}
	applyMutesNow();
	return CmdOutput();
}

//--------------------------------------------------------------
CmdOutput Session::cmdSolonow(CmdInput& cmdInput, int lineNum, int numLines)
{
	if (cmdInput.inputVec.size() < 2) {
		return genError("\\solonow commands takes at least one argument");
	}
	// below we test if the number of tokens is greater than the number of instruments
	// and not greater than or equal to, because the first token in the \solonow command
	if (cmdInput.inputVec.size() - 1 > sharedData.instrumentIndexes.size()) {
		return genError("too many arguments for \\solonow command");
	}
	// \solonow \all plays all instruments, as \solo \all does
	if (cmdInput.inputVec.size() == 2 && cmdInput.inputVec[1].compare("\\all") == 0) {
		for (std::map<std::string, int>::iterator it = sharedData.instrumentIndexes.begin(); it != sharedData.instrumentIndexes.end(); ++it) {
			sharedData.instruments.at(it->second).setMute(false);
		}
	}
	else {
		std::vector<std::string> soloInsts;
		for (unsigned i = 1; i < cmdInput.inputVec.size(); i++) {
			if (sharedData.instrumentIndexes.find(cmdInput.inputVec[i]) == sharedData.instrumentIndexes.end()) {
				return genErrorAt(cmdInput.inputVec[i], cmdInput.inputVec[i] + ": unknown instrument");
			}
			else {
				soloInsts.push_back(cmdInput.inputVec[i]);
			}
		}
		// mute all instruments but the solo ones, which are unmuted, if they have been muted before
		for (std::map<std::string, int>::iterator it = sharedData.instrumentIndexes.begin(); it != sharedData.instrumentIndexes.end(); ++it) {
			sharedData.instruments.at(it->second).setMute(find(soloInsts.begin(), soloInsts.end(), it->first) == soloInsts.end());
		}
	}
	return CmdOutput();
}

//--------------------------------------------------------------
CmdOutput Session::cmdAll(CmdInput&, int, int)
{
	// all the instruments, which the commands that take it check for by its name (e.g. \mute \all), so it stands for itself
	return genOutput("\\all");
}

//--------------------------------------------------------------
CmdOutput Session::cmdMute(CmdInput& cmdInput, int lineNum, int numLines)
{
	if (cmdInput.inputVec.size() < 2) {
		return genError("\\mute command takes at least one argument");
	}
	// again test if greater than and not if greater than or equal to
	if (cmdInput.inputVec.size() - 1 > sharedData.instruments.size()) {
		return genError("too many arguments for \\mute command");
	}
	if (cmdInput.inputVec[1].compare("\\all") == 0) {
		for (std::map<std::string, int>::iterator it = sharedData.instrumentIndexes.begin(); it != sharedData.instrumentIndexes.end(); ++it) {
			sharedData.instruments.at(it->second).setToMute(true);
		}
	}
	else {
		std::vector<std::string> muteInsts;
		for (unsigned i = 1; i < cmdInput.inputVec.size(); i++) {
			if (sharedData.instrumentIndexes.find(cmdInput.inputVec[i]) == sharedData.instrumentIndexes.end()) {
				return genErrorAt(cmdInput.inputVec[i], cmdInput.inputVec[i] + ": unknown instrument");
			}
			else {
				muteInsts.push_back(cmdInput.inputVec[i]);
			}
		}
		for (std::map<std::string, int>::iterator it = sharedData.instrumentIndexes.begin(); it != sharedData.instrumentIndexes.end(); ++it) {
			if (find(muteInsts.begin(), muteInsts.end(), it->first) != muteInsts.end()) {
				sharedData.instruments.at(it->second).setToMute(true);
			}
		}
	}
	applyMutesNow();
	return CmdOutput();
}

//--------------------------------------------------------------
CmdOutput Session::cmdUnmute(CmdInput& cmdInput, int lineNum, int numLines)
{
	if (cmdInput.inputVec.size() < 2) {
		return genError("\\unmute command takes at least one argument");
	}
	// again test if greater than and not if greater than or equal to
	// -1 is there because the input std::vector contains the command too
	if (cmdInput.inputVec.size()-1 > sharedData.instruments.size()) {
		return genError("too many arguments for \\unmute command");
	}
	if (cmdInput.inputVec[1].compare("\\all") == 0) {
		for (std::map<std::string, int>::iterator it = sharedData.instrumentIndexes.begin(); it != sharedData.instrumentIndexes.end(); ++it) {
			sharedData.instruments[it->second].setToUnmute(true);
		}
	}
	else {
		std::vector<std::string> unmuteInsts;
		for (unsigned i = 1; i < cmdInput.inputVec.size(); i++) {
			if (sharedData.instrumentIndexes.find(cmdInput.inputVec[i]) == sharedData.instrumentIndexes.end()) {
				return genErrorAt(cmdInput.inputVec[i], cmdInput.inputVec[i] + ": unknown instrument");
			}
			else {
				unmuteInsts.push_back(cmdInput.inputVec[i]);
			}
		}
		for (std::map<std::string, int>::iterator it = sharedData.instrumentIndexes.begin(); it != sharedData.instrumentIndexes.end(); ++it) {
			if (find(unmuteInsts.begin(), unmuteInsts.end(), it->first) != unmuteInsts.end()) {
				sharedData.instruments.at(it->second).setToUnmute(true);
			}
		}
	}
	applyMutesNow();
	return CmdOutput();
}

//--------------------------------------------------------------
CmdOutput Session::cmdMutenow(CmdInput& cmdInput, int lineNum, int numLines)
{
	if (cmdInput.inputVec.size() < 2) {
		return genError("\\mutenow command takes at least one argument");
	}
	// the arguments don't include the command name, so all instruments can be named
	if (cmdInput.inputVec.size() - 1 > sharedData.instruments.size()) {
		return genError("too many arguments for \\mutenow command");
	}
	if (cmdInput.inputVec[1].compare("\\all") == 0) {
		for (std::map<std::string, int>::iterator it = sharedData.instrumentIndexes.begin(); it != sharedData.instrumentIndexes.end(); ++it) {
			sharedData.instruments[it->second].setMute(true);
		}
	}
	else {
		std::vector<std::string> muteInsts;
		for (unsigned i = 1; i < cmdInput.inputVec.size(); i++) {
			if (sharedData.instrumentIndexes.find(cmdInput.inputVec[i]) == sharedData.instrumentIndexes.end()) {
				return genErrorAt(cmdInput.inputVec[i], cmdInput.inputVec[i] + ": unknown instrument");
			}
			else {
				muteInsts.push_back(cmdInput.inputVec[i]);
			}
		}
		for (std::map<std::string, int>::iterator it = sharedData.instrumentIndexes.begin(); it != sharedData.instrumentIndexes.end(); ++it) {
			if (find(muteInsts.begin(), muteInsts.end(), it->first) != muteInsts.end()) {
				sharedData.instruments.at(it->second).setMute(true);
			}
		}
	}
	return CmdOutput();
}

//--------------------------------------------------------------
CmdOutput Session::cmdUnmutenow(CmdInput& cmdInput, int lineNum, int numLines)
{
	if (cmdInput.inputVec.size() < 2) {
		return genError("\\unmutenow command takes at least one argument");
	}
	// the arguments don't include the command name, so all instruments can be named
	if (cmdInput.inputVec.size() - 1 > sharedData.instruments.size()) {
		return genError("too many arguments for \\unmutenow command");
	}
	if (cmdInput.inputVec[1].compare("\\all") == 0) {
		for (std::map<std::string, int>::iterator it = sharedData.instrumentIndexes.begin(); it != sharedData.instrumentIndexes.end(); ++it) {
			sharedData.instruments[it->second].setMute(false);
		}
	}
	else {
		std::vector<std::string> unmuteInsts;
		for (unsigned i = 1; i < cmdInput.inputVec.size(); i++) {
			if (sharedData.instrumentIndexes.find(cmdInput.inputVec[i]) == sharedData.instrumentIndexes.end()) {
				return genErrorAt(cmdInput.inputVec[i], cmdInput.inputVec[i] + ": unknown instrument");
			}
			else {
				unmuteInsts.push_back(cmdInput.inputVec[i]);
			}
		}
		for (std::map<std::string, int>::iterator it = sharedData.instrumentIndexes.begin(); it != sharedData.instrumentIndexes.end(); ++it) {
			if (find(unmuteInsts.begin(), unmuteInsts.end(), it->first) != unmuteInsts.end()) {
				sharedData.instruments.at(it->second).setMute(false);
			}
		}
	}
	return CmdOutput();
}

//--------------------------------------------------------------
CmdOutput Session::cmdFunction(CmdInput& cmdInput, int lineNum, int numLines)
{
	CmdOutput cmdOutput = CmdOutput();
	if (cmdInput.inputVec.size() < 2) {
		return genError("\\function needs to be given a name");
	}
	if (startsWith(cmdInput.inputVec[1], "{")) {
		return genError("\\function needs to be given a name");
	}
	if (cmdInput.inputVec.size() > 2) {
		if (!startsWith(cmdInput.inputVec[2], "{")) {
			return genError("after the function name, the function body must be enclosed in curly brackets");
		}
	}
	{
		// the sequencer thread might be iterating over the functions map or reading a function body
		std::lock_guard<std::mutex> lock(sharedData.functionsMutex);
		if (functionIndexes.find("\\"+cmdInput.inputVec[1]) != functionIndexes.end()) {
			storingFunctionIndex = functionIndexes["\\"+cmdInput.inputVec[1]];
			sharedData.functions[storingFunctionIndex].clear();
			storingFunction = true;
		}
		else {
			int functionNdx = 0;
			std::pair<int, std::string> p = checkNameAvailability("function", cmdInput.inputVec[1]);
			if (p.first == 3) {
				return genError(p.second);
			}
			std::string functionName = p.second;
			// the next index after the highest one (functionIndexes is ordered by the names, so its last item is not the one with the highest index)
			for (const auto& func : functionIndexes) functionNdx = std::max(functionNdx, func.second + 1);
			functionIndexes[functionName] = functionNdx;
			Function function;
			sharedData.functions[functionNdx] = function;
			sharedData.functions[functionNdx].setName(functionName);
			if (sharedData.functions[functionNdx].getNameError()) {
				sharedData.functions.erase(functionNdx);
				functionIndexes.erase(functionName);
				return genError("function name too long");
			}
			commandsMap[livelily][functionName.substr(1)[0]][functionName] = Colors::turquoise;
			// the lines of a function name are not expanded, as they store their data (e.g. \funcname.bind, \funcname.onrelease etc.)
			// see nameKinds()
			storingFunction = true;
			storingFunctionIndex = functionNdx;
			keywords.push_back(functionName);
		}
		// store where the function is defined (also when redefining it), to show the errors of its lines there
		// a function defined in the body of another function is found in the pane by its \function line (see Workspace::findFunctionDefinitionLine())
		// (a function of an imported file is not in a pane, so the errors of its lines are given only at its call)
		if (!importStates.empty()) sharedData.functions[storingFunctionIndex].setDefinitionLocation(-1, -1);
		else sharedData.functions[storingFunctionIndex].setDefinitionLocation(whichPane, bodyFrames.empty() ? editorLine(lineNum) : -1);
		// the lines of its body are counted from this line, in the line numbers this line has (those of a body, if it is defined in one)
		storingFunctionLine = lineNum;
	}
	// parse any characters in the rest of this line, starting with the opening bracket
	// which storeFunctionLine() uses to start tracking the brackets of the body
	// this is called without holding the lock, as storing the line locks it again
	functionBodyDepth = 0;
	std::string restOfCommand = genStrFromVec({cmdInput.inputVec.begin()+2, cmdInput.inputVec.end()});
	std::pair<int, std::string> error = parseString(restOfCommand, lineNum, numLines);
	if (error.first > 0) {
		cmdOutput.errorCode = error.first;
		cmdOutput.errorStr = error.second;
		storingFunction = false;
	}
	return cmdOutput;
}

//--------------------------------------------------------------
CmdOutput Session::cmdTune(CmdInput& cmdInput, int lineNum, int numLines)
{
	if (cmdInput.inputVec.size() != 2) {
		return genError("\\tune takes one argument, the tuning frequency");
	}
	if (!isNumber(cmdInput.inputVec[1]) && !isFloat(cmdInput.inputVec[1])) {
		return genErrorAt(cmdInput.inputVec[1], "the argument to \\tune must be a number, not " + cmdInput.inputVec[1]);
	}
	float midiTune = std::stof(cmdInput.inputVec[1]);
	if (midiTune <= 0) {
		return genErrorAt(cmdInput.inputVec[1], "tuning frequency must be positive, not " + cmdInput.inputVec[1]);
	}
	sequencer.setMidiTune(midiTune);
	return CmdOutput();
}

//--------------------------------------------------------------
CmdOutput Session::cmdListmidiports(CmdInput& cmdInput, int lineNum, int numLines)
{
	if (cmdInput.inputVec.size() > 1) {
		return genError("\\listmidiports command takes no arguments");
	}
	// the out ports, and then the in ports, each list numbered from 1, as \\openoutmidiport and \\openinmidiport take them
	sequencer.midiOutPorts = midi->portNames();
	midiInPorts = midiIn->portNames();
	std::vector<std::string> lines;
	if (sequencer.midiOutPorts.empty()) lines.push_back("no MIDI out ports available");
	for (unsigned i = 0; i < sequencer.midiOutPorts.size(); i++) {
		lines.push_back("MIDI out port " + std::to_string(i + 1) + ": " + sequencer.midiOutPorts[i]);
	}
	if (midiInPorts.empty()) lines.push_back("no MIDI in ports available");
	for (unsigned i = 0; i < midiInPorts.size(); i++) {
		lines.push_back("MIDI in port " + std::to_string(i + 1) + ": " + midiInPorts[i]);
	}
	std::string noteStr;
	for (size_t i = 0; i < lines.size(); i++) noteStr += (i > 0 ? "\n" : "") + lines[i];
	return genNote(noteStr);
}

//--------------------------------------------------------------
// the number of a MIDI port, as the argument of a command that opens one (counted from 1, see \\listmidiports), or an error
static std::string midiPortArgError(const CmdInput& cmdInput, const std::string& command, size_t numPorts, Session& session)
{
	if (cmdInput.inputVec.size() != 2) return command + " takes one argument, the MIDI port to open";
	if (!session.isNumber(cmdInput.inputVec[1])) return "MIDI port must be a number";
	int port = stoi(cmdInput.inputVec[1]);
	if (port < 1) return "MIDI port must be 1 or more";
	if (port > (int)numPorts) return "MIDI port doesn't exist (see \\listmidiports)";
	return "";
}

//--------------------------------------------------------------
// opens an out port (its index, from 0) for the messages that don't belong to an instrument (the MIDI clock, \\ctlchange and \\pgmchange), or an error
std::string Session::openOutMidiPort(int midiPort)
{
	// a port that an instrument has opened (with \\instname.midiport) can also be opened with this command
	// so that it gets the messages that don't belong to an instrument (the MIDI clock)
	if (sequencer.isGenericMidiPort(midiPort)) return "MIDI out port " + std::to_string(midiPort + 1) + " is already open";
	if (!midi->isOpen(midiPort)) midi->open(midiPort);
	sequencer.addGenericMidiPort(midiPort);
	return "";
}

//--------------------------------------------------------------
// opens an in port (its index, from 0, e.g. for \\score.follow), or an error
std::string Session::openInMidiPort(int midiPort)
{
	if (midiIn->isOpen(midiPort)) return "MIDI in port " + std::to_string(midiPort + 1) + " is already open";
	if (!midiIn->open(midiPort)) return "MIDI in port " + std::to_string(midiPort + 1) + " could not be opened";
	return "";
}

//--------------------------------------------------------------
// \shellbind keys code: binds keys of normal mode in the pane of the line to a line of code, as :bind keys -> code does in the shell
// e.g. \shellbind n \myfunc, or \shellbind q 2 \score.hide: the keys are the words before the first word that starts with a backslash
// (a command, or a function), and the code is that word and the words after it, which run when the keys are pressed (see Workspace::bindKeys())
CmdOutput Session::cmdShellbind(CmdInput& cmdInput, int lineNum, int numLines)
{
	std::vector<std::string> keys;
	std::vector<std::string> action;
	for (size_t i = 1; i < cmdInput.inputVec.size(); i++) {
		const std::string& word = cmdInput.inputVec[i];
		if (action.empty() && !startsWith(word, "\\")) keys.push_back(word);
		else action.push_back(word);
	}
	if (keys.empty() || action.empty()) {
		return genError("\\shellbind takes the keys, and the code they run, which starts with a command or a function, e.g. \\shellbind n \\myfunc");
	}
	std::string error = frontend->bindKeys(whichPane, keys, action);
	if (!error.empty()) return genError(error);
	return CmdOutput();
}

//--------------------------------------------------------------
// \shellunbind keys: removes the binding of keys (all its keys, e.g. q 2) in the pane of the line, as :unbind does in the shell
CmdOutput Session::cmdShellunbind(CmdInput& cmdInput, int lineNum, int numLines)
{
	if (cmdInput.inputVec.size() < 2) {
		return genError("\\shellunbind takes the keys to unbind, e.g. \\shellunbind n, or \\shellunbind q 2");
	}
	std::string error = frontend->unbindKey(whichPane, {cmdInput.inputVec.begin() + 1, cmdInput.inputVec.end()});
	if (!error.empty()) return genError(error);
	return CmdOutput();
}

//--------------------------------------------------------------
CmdOutput Session::cmdOpenmidiport(CmdInput& cmdInput, int lineNum, int numLines)
{
	// the out port with this number, and the in port of the same device, which has the same name
	// (the in ports are numbered in a list of their own, see \\listmidiports, so its number can be another)
	std::string error = midiPortArgError(cmdInput, "\\openmidiport", sequencer.midiOutPorts.size(), *this);
	if (!error.empty()) return genError(error);
	int midiPort = stoi(cmdInput.inputVec[1]) - 1;
	int inPort = -1;
	for (size_t i = 0; i < midiInPorts.size(); i++) {
		if (midiInPorts[i] == sequencer.midiOutPorts[midiPort]) inPort = (int)i;
	}
	// an out port that is already open, with an in port that isn't, opens its in port, and the other way round
	bool outOpen = sequencer.isGenericMidiPort(midiPort);
	bool inOpen = (inPort >= 0 && midiIn->isOpen(inPort));
	if (outOpen && (inPort < 0 || inOpen)) return genErrorAt(cmdInput.inputVec[1], "MIDI port " + cmdInput.inputVec[1] + " is already open");
	if (!outOpen) openOutMidiPort(midiPort);
	if (inPort < 0) return genNote("opened MIDI out port " + cmdInput.inputVec[1] + " (its device has no MIDI in port)");
	if (!inOpen) {
		error = openInMidiPort(inPort);
		if (!error.empty()) return genWarning("opened MIDI out port " + cmdInput.inputVec[1] + ", but " + error);
	}
	return genNote("opened MIDI out port " + cmdInput.inputVec[1] + " and MIDI in port " + std::to_string(inPort + 1));
}

//--------------------------------------------------------------
CmdOutput Session::cmdOpenoutmidiport(CmdInput& cmdInput, int lineNum, int numLines)
{
	std::string error = midiPortArgError(cmdInput, "\\openoutmidiport", sequencer.midiOutPorts.size(), *this);
	if (!error.empty()) return genError(error);
	error = openOutMidiPort(stoi(cmdInput.inputVec[1]) - 1);
	if (!error.empty()) return genError(error);
	return genNote("opened MIDI out port " + cmdInput.inputVec[1]);
}

//--------------------------------------------------------------
CmdOutput Session::cmdOpeninmidiport(CmdInput& cmdInput, int lineNum, int numLines)
{
	std::string error = midiPortArgError(cmdInput, "\\openinmidiport", midiInPorts.size(), *this);
	if (!error.empty()) return genError(error);
	error = openInMidiPort(stoi(cmdInput.inputVec[1]) - 1);
	if (!error.empty()) return genError(error);
	return genNote("opened MIDI in port " + cmdInput.inputVec[1]);
}

//--------------------------------------------------------------
CmdOutput Session::cmdCtlchange(CmdInput& cmdInput, int lineNum, int numLines)
{
	if (cmdInput.inputVec.size() != 5) {
		return genError("\\ctlchange takes four arguments, port, channel, controller nr, and value");
	}
	if (!isNumber(cmdInput.inputVec[1]) || !isNumber(cmdInput.inputVec[2]) || !isNumber(cmdInput.inputVec[3]) || !isNumber(cmdInput.inputVec[4])) {
		return genError("all arguments to \\ctlchange must be integers");
	}
	// the port counts from 1, as \\listmidiports shows it
	int port = stoi(cmdInput.inputVec[1]) - 1;
	if (port < 0 || !midi->isOpen(port)) {
		return genErrorAt(cmdInput.inputVec[1], "MIDI port " + cmdInput.inputVec[1] + " is not open");
	}
	int channel = stoi(cmdInput.inputVec[2]);
	int control = stoi(cmdInput.inputVec[3]);
	int val = stoi(cmdInput.inputVec[4]);
	if (channel < 1 || channel > 16) {
		return genErrorAt(cmdInput.inputVec[2], "MIDI channel must be between 1 and 16, not " + cmdInput.inputVec[2]);
	}
	if (control < 0) {
		return genErrorAt(cmdInput.inputVec[3], "the control number must be 0 or more, not " + cmdInput.inputVec[3]);
	}
	if (val < 0 || val > 127) {
		return genErrorAt(cmdInput.inputVec[4], "MIDI value must be between 0 and 127, not " + cmdInput.inputVec[4]);
	}
	midi->controlChange(port, channel, control, val);
	return CmdOutput();
}

//--------------------------------------------------------------
CmdOutput Session::cmdPgmchange(CmdInput& cmdInput, int lineNum, int numLines)
{
	if (cmdInput.inputVec.size() != 4) {
		return genError("\\pgmchange takes three arguments, port, channel, and value");
	}
	if (!isNumber(cmdInput.inputVec[1]) || !isNumber(cmdInput.inputVec[2]) || !isNumber(cmdInput.inputVec[3])) {
		return genError("all arguments to \\pgmchange must be integers");
	}
	// the port counts from 1, as \\listmidiports shows it
	int port = stoi(cmdInput.inputVec[1]) - 1;
	if (port < 0 || !midi->isOpen(port)) {
		return genErrorAt(cmdInput.inputVec[1], "MIDI port " + cmdInput.inputVec[1] + " is not open");
	}
	int channel = stoi(cmdInput.inputVec[2]);
	int val = stoi(cmdInput.inputVec[3]);
	if (channel < 1 || channel > 16) {
		return genErrorAt(cmdInput.inputVec[2], "MIDI channel must be between 1 and 16, not " + cmdInput.inputVec[2]);
	}
	if (val < 0 || val > 127) {
		return genErrorAt(cmdInput.inputVec[3], "MIDI value must be between 0 and 127, not " + cmdInput.inputVec[3]);
	}
	midi->programChange(port, channel, val);
	return CmdOutput();
}

//--------------------------------------------------------------
// the test below includes all functions that set duration percetanges for notes
// currently default Note On duration, staccato, staccatissimo, and tenuto
CmdOutput Session::cmdNotedur(CmdInput& cmdInput, int lineNum, int numLines)
{
	if (cmdInput.inputVec[0].compare("\\notedur") == 0 && cmdInput.inputVec.size() < 2) {
		return genError("the \\notedur command does nothing by itself, you must call one of its methods");
	}
	else if (cmdInput.inputVec[0].compare("\\notedur") == 0 && cmdInput.inputVec.size() >= 2) {
		return genError("the \\notedur command takes only methods, not arguments");
	}
	std::string subcommand = cmdInput.inputVec[0].substr(cmdInput.inputVec[0].find(".")+1);
	if (cmdInput.inputVec.size() == 1) {
		return genError("no percentage value provided");
	}
	if (cmdInput.inputVec.size() > 2) {
		return genError("\\notedur." + subcommand + " command takes one argument only");
	}
	if (!isNumber(cmdInput.inputVec[1])) {
		return genErrorAt(cmdInput.inputVec[1], "percentage to \\notedur." + subcommand + " must be an integer");
	}
	int percentage = stoi(cmdInput.inputVec[1]);
	if (percentage < 0) {
		return genErrorAt(cmdInput.inputVec[1], "percentage to \\notedur." + subcommand + " can't be below 0");
	}
	if (percentage == 0) {
		return genErrorAt(cmdInput.inputVec[1], "percentage to \\notedur." + subcommand + " can't be 0");
	}
	if (percentage > 100) {
		return genErrorAt(cmdInput.inputVec[1], "percentage to \\notedur." + subcommand + " can't be over 100%");
	}
	if (subcommand != "normal" && subcommand != "staccato" && subcommand != "staccatissimo" && subcommand != "tenuto" && subcommand != "portato") {
		return genErrorAt(subcommand, subcommand + ": unknown method of \\notedur");
	}
	// stored, so that instruments created afterwards get it too (see initializeInstrument())
	noteDurSettings[subcommand] = (float)percentage/100.0;
	for (unsigned i = 0; i < sharedData.instruments.size(); i++) {
		int error = sharedData.instruments[i].setDuration(subcommand, (float)percentage/100.0);
		if (error) return genError("unknown duration method");
	}
	return CmdOutput();
}

//--------------------------------------------------------------
CmdOutput Session::cmdListserialports(CmdInput& cmdInput, int lineNum, int numLines)
{
	if (cmdInput.inputVec.size() > 1) {
		return genError("\\listserialports command takes no arguments");
	}
	serialDeviceList = serial->devices();
	if (serialDeviceList.empty()) {
		return genNote("no serial ports available");
	}
	std::string outPortsOneStr = "";
	for (unsigned i = 0; i < serialDeviceList.size()-1; i++) {
		outPortsOneStr += "Serial port " + std::to_string(serialDeviceList[i].id + 1) + \
						  ": " + serialDeviceList[i].path + "\n";
	}
	// append last port separately to not include the newline
	outPortsOneStr += "Serial port " + std::to_string(serialDeviceList.back().id + 1) + \
					  ": " + serialDeviceList.back().path;
	return genNote(outPortsOneStr);
}

//--------------------------------------------------------------
CmdOutput Session::cmdOpenserialport(CmdInput& cmdInput, int lineNum, int numLines)
{
	if (cmdInput.inputVec.size() < 3 || cmdInput.inputVec.size() > 3) {
		return genError("\\openserialport takes two arguments, port path and baud rate");
	}
	int serialPort;
	bool serialPortNumSet = false;
	if (isNumber(cmdInput.inputVec[1])) {
		serialPort = stoi(cmdInput.inputVec[1]);
		if (serialPort < 0) {
			return genErrorAt(cmdInput.inputVec[1], "the number of the serial port in the list must be 0 or more, not " + cmdInput.inputVec[1]);
		}
		if (serialPort >= (int)serialDeviceList.size()) {
			return genError("serial port list number out of range");
		}
		serialPortNumSet = true;
	}
	if (!isNumber(cmdInput.inputVec[2])) {
		return genErrorAt(cmdInput.inputVec[2], "the second argument must be the baud rate, a number, not " + cmdInput.inputVec[2]);
	}
	std::string path;
	if (serialPortNumSet) {
		path = serialDeviceList[serialPort].path;
	}
	else {
		bool serialPortPathFound = false;
		for (unsigned i = 0; i < serialDeviceList.size(); i++) {
			if (serialDeviceList[i].path.compare(cmdInput.inputVec[1]) == 0) {
				serialPortPathFound = true;
				break;
			}
		}
		if (!serialPortPathFound) {
			return genErrorAt(cmdInput.inputVec[1], "serial port path \"" + cmdInput.inputVec[1] + "\" doesn't exist");
		}
		path = cmdInput.inputVec[1];
	}
	// the device can exist but not open (e.g. without permission, or used by another program)
	if (!serial->open(path, stoi(cmdInput.inputVec[2]))) {
		return genErrorAt(cmdInput.inputVec[1], "could not open serial port " + path);
	}
	serialPortOpen = true;
	return genNote("opened " + cmdInput.inputVec[1] + " at baud " + cmdInput.inputVec[2]);
}

//--------------------------------------------------------------
CmdOutput Session::cmdSerialwrite(CmdInput& cmdInput, int lineNum, int numLines)
{
	if (cmdInput.inputVec.size() == 1) {
		return genError("\\serialwrite takes at least one argument, a byte to send over serial");
	}
	if (!serial->isOpen()) {
		return genError("serial port is not open");
	}
	for (unsigned i = 1; i < cmdInput.inputVec.size(); i++) {
		if (!isNumber(cmdInput.inputVec[i])) {
			return genError("\\serialwrite takes numbers from 0 to 255 only");
		}
		int value = stoi(cmdInput.inputVec[i]);
		if (value < 0 || value > 255) {
			return genError("\\serialwrite takes numbers from 0 to 255");
		}
		serial->writeByte((unsigned char)value);
	}
	return CmdOutput();
}

//--------------------------------------------------------------
CmdOutput Session::cmdSerialprint(CmdInput& cmdInput, int lineNum, int numLines)
{
	if (cmdInput.inputVec.size() == 1) {
		return genError("\\serialprint takes at least one argument, a character to send over serial");
	}
	if (!serial->isOpen()) {
		return genError("serial port is not open");
	}
	// the arguments, separated by single spaces, strings without their quotes (see plainText())
	serial->writeBytes(plainTexts(cmdInput.inputVec, 1));
	return CmdOutput();
}

//--------------------------------------------------------------
CmdOutput Session::cmdMousex(CmdInput& cmdInput, int lineNum, int numLines)
{
	if (cmdInput.inputVec.size() > 1) {
		return genError("\\mousex takes no arguments");
	}
	return genOutput(std::to_string(frontend->mousePosition().first));
}

//--------------------------------------------------------------
CmdOutput Session::cmdMousey(CmdInput& cmdInput, int lineNum, int numLines)
{
	if (cmdInput.inputVec.size() > 1) {
		return genError("\\mousey takes no arguments");
	}
	return genOutput(std::to_string(frontend->mousePosition().second));
}

//--------------------------------------------------------------
CmdOutput Session::cmdMouse(CmdInput& cmdInput, int lineNum, int numLines)
{
	if (cmdInput.inputVec.size() > 1) {
		return genError("\\mouse takes no arguments");
	}
	return genOutput({std::to_string(frontend->mousePosition().first), std::to_string(frontend->mousePosition().second)});
}

//--------------------------------------------------------------
CmdOutput Session::cmdCloseserialport(CmdInput& cmdInput, int lineNum, int numLines)
{
	if (serial->isOpen()) {
		serial->close();
	}
	return CmdOutput();
}

//--------------------------------------------------------------
CmdOutput Session::cmdSystem(CmdInput& cmdInput, int lineNum, int numLines)
{
	// the command is one string (e.g. \system "ls -l", or \system "echo {\x}", whose expressions have been replaced by their values,
	// or a variable that holds one), run without its quotes (see plainText())
	if (cmdInput.inputVec.size() != 2 || !isQuoted(cmdInput.inputVec[1])) {
		return genError("\\system takes a shell command in a string, e.g. \\system \"echo foo\"");
	}
	// its output is a string for every line (e.g. the files of \system "ls", which \list takes as its items), without the new line
	// at its end, and nothing for no output
	std::string text = systemCommandOutput(plainText(cmdInput.inputVec[1]));
	CmdOutput cmdOutput = CmdOutput();
	std::istringstream lines(text);
	std::string line;
	while (std::getline(lines, line)) {
		if (!line.empty() && line.back() == '\r') line.pop_back();
		cmdOutput.outputVec.push_back("\"" + line + "\"");
	}
	return cmdOutput;
}

//--------------------------------------------------------------
// a click track on the beats of \beatat, \clicktrack on or off, and \clicktrack.tune with the frequency of its clicks
CmdOutput Session::cmdClicktrack(CmdInput& cmdInput, int lineNum, int numLines)
{
	CmdOutput cmdOutput = CmdOutput();
	if (cmdInput.inputVec[0].compare("\\clicktrack") == 0) {
		if (cmdInput.inputVec.size() != 2) {
			return genError("\\clicktrack takes one argument only, \"on\" or \"off\"");
		}
		if (cmdInput.inputVec[1].compare("on") != 0 && cmdInput.inputVec[1].compare("off") != 0) {
			return genError("argument to \\clicktrack must be \"on\" or \"off\"");
		}
		if (cmdInput.inputVec[1].compare("on") == 0) {
			startSoundStream();
			if (!soundStreamSet) {
				return genError("could not start the sound stream for the click track");
			}
			sharedData.clickTrack.setOn(true);
		}
		else {
			sharedData.clickTrack.setOn(false);
		}
	}
	else {
		std::string method = cmdInput.inputVec[0].substr(cmdInput.inputVec[0].find('.') + 1);
		if (method.compare("volume") == 0) {
			if (cmdInput.inputVec.size() != 2) {
				return genError("\\clicktrack.volume takes one argument, the volume of the clicks from 0 to 1");
			}
			if (!isNumber(cmdInput.inputVec[1]) && !isFloat(cmdInput.inputVec[1])) {
				return genErrorAt(cmdInput.inputVec[1], cmdInput.inputVec[1] + " is not a number");
			}
			float vol = std::stof(cmdInput.inputVec[1]);
			if (vol < 0 || vol > 1) {
				return genErrorAt(cmdInput.inputVec[1], "the volume of the click track must be between 0 and 1, not " + cmdInput.inputVec[1]);
			}
			sharedData.clickTrack.setVolume(vol);
			return cmdOutput;
		}
		if (method.compare("pan") == 0) {
			// the position of the clicks between the two channels they play from, as \instname.pan (see Session::panPosition())
			if (cmdInput.inputVec.size() != 2) {
				return genError("\\clicktrack.pan takes one argument, left, center, right, or a position from -1 (left) to 1 (right)");
			}
			double position = 0;
			std::string error = panPosition(cmdInput.inputVec[1], "\\clicktrack", position);
			if (!error.empty()) return genErrorAt(cmdInput.inputVec[1], "\\clicktrack.pan: " + error);
			sharedData.clickTrack.setPosition((float)position);
			return cmdOutput;
		}
		if (method.compare("out") == 0) {
			// the channels the clicks play from, as \instname.out (see Session::outputChannels())
			int destination = 0;
			std::string error = outputChannels({cmdInput.inputVec.begin() + 1, cmdInput.inputVec.end()}, "\\clicktrack", destination);
			if (!error.empty()) return genError("\\clicktrack.out: " + error);
			sharedData.clickTrack.setDestination(destination);
			return cmdOutput;
		}
		if (method.compare("tune") != 0) {
			return genErrorAt(method, method + ": unknown method of \\clicktrack");
		}
		if (cmdInput.inputVec.size() != 2) {
			return genError("\\clicktrack.tune takes one argument, the frequency of the clicks in Hz");
		}
		if (!isNumber(cmdInput.inputVec[1]) && !isFloat(cmdInput.inputVec[1])) {
			return genErrorAt(cmdInput.inputVec[1], cmdInput.inputVec[1] + " is not a number");
		}
		float freq = std::stof(cmdInput.inputVec[1]);
		if (freq <= 0) {
			return genErrorAt(cmdInput.inputVec[1], "the frequency of the click track must be greater than 0, not " + cmdInput.inputVec[1]);
		}
		// the first beat of a bar is an octave higher, so it must stay below half the sample rate
		if (freq * 2 >= sampleRate / 2) {
			return genError("the frequency of the click track must be below " + std::to_string(sampleRate / 4) + "Hz, as the first beat is an octave higher");
		}
		sharedData.clickTrack.setTune(freq);
	}
	return cmdOutput;
}

//--------------------------------------------------------------
CmdOutput Session::cmdPystr(CmdInput& cmdInput, int lineNum, int numLines)
{
	if (cmdInput.inputVec.size() != 2) {
		return genError("\\pystr command takes one argument, the typing mode");
	}
	if (cmdInput.inputVec[1].compare("char") == 0) {
		frontend->setPythonTyping(true);
	}
	else if (cmdInput.inputVec[1].compare("line") == 0) {
		frontend->setPythonTyping(false);
	}
	else {
		return genErrorAt(cmdInput.inputVec[1], cmdInput.inputVec[1] + ": unknown argument to \\pystr");
	}
	return CmdOutput();
}

//--------------------------------------------------------------
CmdOutput Session::cmdActive(CmdInput& cmdInput, int lineNum, int numLines)
{
	if (cmdInput.inputVec.size() > 1) {
		return genError("\\active takes no arguments");
	}
	frontend->setPaneActive(whichPane, true);
	return CmdOutput();
}

//--------------------------------------------------------------
CmdOutput Session::cmdInactive(CmdInput& cmdInput, int lineNum, int numLines)
{
	if (cmdInput.inputVec.size() > 1) {
		return genError("\\inactive takes no arguments");
	}
	frontend->setPaneActive(whichPane, false);
	return CmdOutput();
}

//--------------------------------------------------------------
CmdOutput Session::cmdSendkeys(CmdInput& cmdInput, int lineNum, int numLines)
{
	if (cmdInput.inputVec.size() != 3) {
		return genError("\\sendkeys takes two arguments, host IP and pane index");
	}
	std::string hostIP = cmdInput.inputVec[1];
	int paneNdx;
	if (!isNumber(cmdInput.inputVec[2])) {
		return genErrorAt(cmdInput.inputVec[2], "the pane index of the host must be a number, not " + cmdInput.inputVec[2]);
	}
	paneNdx = stoi(cmdInput.inputVec[2]);
	frontend->sendKeysTo(whichPane, hostIP, paneNdx);
	return CmdOutput();
}

//--------------------------------------------------------------
CmdOutput Session::cmdSendlines(CmdInput& cmdInput, int lineNum, int numLines)
{
	if (cmdInput.inputVec.size() != 3) {
		return genError("\\sendlines takes two arguments, host IP and pane index");
	}
	std::string hostIP = cmdInput.inputVec[1];
	int paneNdx;
	if (!isNumber(cmdInput.inputVec[2])) {
		return genErrorAt(cmdInput.inputVec[2], "the pane index of the host must be a number, not " + cmdInput.inputVec[2]);
	}
	paneNdx = stoi(cmdInput.inputVec[2]);
	frontend->sendLinesTo(whichPane, hostIP, paneNdx);
	return CmdOutput();
}

//--------------------------------------------------------------
CmdOutput Session::cmdMaestro(CmdInput& cmdInput, int lineNum, int numLines)
{
	if (cmdInput.inputVec[0].compare("\\maestro") == 0 && cmdInput.inputVec.size() < 2) {
		return genError("the \\maestro command does nothing by itself, you must call one of its methods");
	}
	else if (cmdInput.inputVec[0].compare("\\maestro") == 0 && cmdInput.inputVec.size() >= 2) {
		return genError("the \\maestro command takes only methods, not arguments");
	}
	return maestroCommands(cmdInput.inputVec, lineNum, numLines);
}

//--------------------------------------------------------------
CmdOutput Session::cmdFramerate(CmdInput& cmdInput, int lineNum, int numLines)
{
	if (cmdInput.inputVec.size() == 1) {
		// the frame rate as a number with its default formatting (e.g. 60 or 59.9401)
		std::ostringstream frameRate;
		frameRate << frontend->frameRate();
		return genOutput(frameRate.str());
	}
	if (cmdInput.inputVec.size() != 2) {
		return genError("\\framerate takes one argument, the framerate");
	}
	if (!isNumber(cmdInput.inputVec[1])) {
		return genErrorAt(cmdInput.inputVec[1], "argument to \\framerate must be an integer, not " + cmdInput.inputVec[1]);
	}
	int framerate = stoi(cmdInput.inputVec[1]);
	if (framerate <= 0) {
		return genErrorAt(cmdInput.inputVec[1], "the framerate must be greater than 0, not " + cmdInput.inputVec[1]);
	}
	frontend->setFrameRate(framerate);
	return CmdOutput();
}

//--------------------------------------------------------------
CmdOutput Session::cmdListaudiodev(CmdInput& cmdInput, int lineNum, int numLines)
{
	if (cmdInput.inputVec.size() > 1) {
		return genError("\\listaudiodev takes no arguments");
	}
	std::vector<AudioDevice> v = audioStream->devices();
	std::string audioDevs = "";
	for (size_t i = 0; i < v.size(); i++) {
		if (i > 0) audioDevs += "\n";
		audioDevs += std::to_string(i + 1) + ": " + v.at(i).name;
	}
	return genNote(audioDevs);
}

//--------------------------------------------------------------
CmdOutput Session::cmdSetaudiodev(CmdInput& cmdInput, int lineNum, int numLines)
{
	if (cmdInput.inputVec.size() != 2) {
		return genError("\\setaudiodev takes one argument, the audio device ID");
	}
	if (!isNumber(cmdInput.inputVec[1])) {
		return genErrorAt(cmdInput.inputVec[1], "argument to \\setaudiodev must be an integer, not " + cmdInput.inputVec[1]);
	}
	// the ID counts from 1, as \\listaudiodev shows it
	int devID = stoi(cmdInput.inputVec[1]) - 1;
	std::vector<AudioDevice> v = audioStream->devices();
	if (devID < 0) {
		return genErrorAt(cmdInput.inputVec[1], "the audio device ID must be 1 or more, not " + cmdInput.inputVec[1]);
	}
	if (devID >= (int)v.size()) {
		return genError("wrong audio device ID");
	}
	inSoundDevice = v[devID];
	outSoundDevice = v[devID];
	inSoundDeviceSet = true;
	outSoundDeviceSet = true;
	return CmdOutput();
}

//--------------------------------------------------------------
CmdOutput Session::cmdSetinaudiodev(CmdInput& cmdInput, int lineNum, int numLines)
{
	if (cmdInput.inputVec.size() != 2) {
		return genError("\\setinaudiodev takes one argument, the audio device ID");
	}
	if (!isNumber(cmdInput.inputVec[1])) {
		return genErrorAt(cmdInput.inputVec[1], "argument to \\setinaudiodev must be an integer, not " + cmdInput.inputVec[1]);
	}
	// the ID counts from 1, as \\listaudiodev shows it
	int devID = stoi(cmdInput.inputVec[1]) - 1;
	std::vector<AudioDevice> v = audioStream->devices();
	if (devID < 0) {
		return genErrorAt(cmdInput.inputVec[1], "the audio device ID must be 1 or more, not " + cmdInput.inputVec[1]);
	}
	if (devID >= (int)v.size()) {
		return genError("wrong audio device ID");
	}
	inSoundDevice = v[devID];
	inSoundDeviceSet = true;
	return CmdOutput();
}

//--------------------------------------------------------------
CmdOutput Session::cmdSetoutaudiodev(CmdInput& cmdInput, int lineNum, int numLines)
{
	if (cmdInput.inputVec.size() != 2) {
		return genError("\\setoutaudiodev takes one argument, the audio device ID");
	}
	if (!isNumber(cmdInput.inputVec[1])) {
		return genErrorAt(cmdInput.inputVec[1], "argument to \\setoutaudiodev must be an integer, not " + cmdInput.inputVec[1]);
	}
	// the ID counts from 1, as \\listaudiodev shows it
	int devID = stoi(cmdInput.inputVec[1]) - 1;
	std::vector<AudioDevice> v = audioStream->devices();
	if (devID < 0) {
		return genErrorAt(cmdInput.inputVec[1], "the audio device ID must be 1 or more, not " + cmdInput.inputVec[1]);
	}
	if (devID >= (int)v.size()) {
		return genError("wrong audio device ID");
	}
	outSoundDevice = v[devID];
	outSoundDeviceSet = true;
	return CmdOutput();
}

//--------------------------------------------------------------
CmdOutput Session::cmdSamplerate(CmdInput& cmdInput, int lineNum, int numLines)
{
	if (cmdInput.inputVec.size() != 2) {
		return genError("\\samplerate takes one argument, the audio sample rate");
	}
	if (!isNumber(cmdInput.inputVec[1])) {
		return genErrorAt(cmdInput.inputVec[1], "argument to \\samplerate must be an integer, not " + cmdInput.inputVec[1]);
	}
	sampleRate = stoi(cmdInput.inputVec[1]);
	return CmdOutput();
}

//--------------------------------------------------------------
CmdOutput Session::cmdBuffersize(CmdInput& cmdInput, int lineNum, int numLines)
{
	if (cmdInput.inputVec.size() != 2) {
		return genError("\\buffersize takes one argument, the audio buffer size");
	}
	if (!isNumber(cmdInput.inputVec[1])) {
		return genErrorAt(cmdInput.inputVec[1], "argument to \\buffersize must be an integer, not " + cmdInput.inputVec[1]);
	}
	bufferSize = stoi(cmdInput.inputVec[1]);
	return CmdOutput();
}

//--------------------------------------------------------------
CmdOutput Session::cmdNchannels(CmdInput& cmdInput, int lineNum, int numLines)
{
	if (cmdInput.inputVec.size() != 2) {
		return genError("\\nchannels takes one argument, the number of audio I/O channels");
	}
	if (!isNumber(cmdInput.inputVec[1])) {
		return genErrorAt(cmdInput.inputVec[1], "argument to \\nchannels must be an integer, not " + cmdInput.inputVec[1]);
	}
	inChannels = outChannels = stoi(cmdInput.inputVec[1]);
	return CmdOutput();
}

//--------------------------------------------------------------
CmdOutput Session::cmdInchannels(CmdInput& cmdInput, int lineNum, int numLines)
{
	if (cmdInput.inputVec.size() != 2) {
		return genError("\\inchannels takes one argument, the number of audio input channels");
	}
	if (!isNumber(cmdInput.inputVec[1])) {
		return genErrorAt(cmdInput.inputVec[1], "argument to \\inchannels must be an integer, not " + cmdInput.inputVec[1]);
	}
	inChannels = stoi(cmdInput.inputVec[1]);
	return CmdOutput();
}

//--------------------------------------------------------------
CmdOutput Session::cmdOutchannels(CmdInput& cmdInput, int lineNum, int numLines)
{
	if (cmdInput.inputVec.size() != 2) {
		return genError("\\outchannels takes one argument, the number of audio output channels");
	}
	if (!isNumber(cmdInput.inputVec[1])) {
		return genErrorAt(cmdInput.inputVec[1], "argument to \\outchannels must be an integer, not " + cmdInput.inputVec[1]);
	}
	outChannels = stoi(cmdInput.inputVec[1]);
	return CmdOutput();
}

//--------------------------------------------------------------
CmdOutput Session::cmdLivelily(CmdInput& cmdInput, int lineNum, int numLines)
{
	if (cmdInput.inputVec.size() > 1) {
		return genError("language command takes no arguments");
	}
	frontend->setPaneLanguage(whichPane, livelily);
	return CmdOutput();
}

//--------------------------------------------------------------
CmdOutput Session::cmdPython(CmdInput& cmdInput, int lineNum, int numLines)
{
	if (cmdInput.inputVec[0].find(".") != std::string::npos) {
		std::vector<std::string> v = tokenizeString(cmdInput.inputVec[0], ".");
		if (v.size() > 1) {
			if (v[1].compare("send") == 0) {
				if (!pyoSet) {
					return genError("python has not been initialized");
				}
#ifdef USEPYO
				if (cmdInput.inputVec.size() > 1) {
					// the code, strings without their quotes (see plainText()), e.g. \python.send "print(1)"
					std::vector<std::string> code;
					for (size_t i = 1; i < cmdInput.inputVec.size(); i++) code.push_back(plainText(cmdInput.inputVec[i]));
					std::string pyoStr = genStrFromVec(code);
					sharedData.pyo.exec(pyoStr.c_str());
				}
#endif
			}
			else {
				return genError("\\python takes only \"send\" as a method");
			}
		}
	}
	else {
		if (cmdInput.inputVec.size() > 1) {
			return genError("language command takes no arguments, only \"send\" method");
		}
		// if we switch to Python, we initialize the audio settings
		initPyo();
		frontend->setPaneLanguage(whichPane, python);
	}
	return CmdOutput();
}

//--------------------------------------------------------------
CmdOutput Session::cmdAccoffset(CmdInput& cmdInput, int lineNum, int numLines)
{
	if (cmdInput.inputVec.size() != 2) {
		return genError("\\accoffset command takes one argument, the offset for accidentals that are close together");
	}
	if (!isFloat(cmdInput.inputVec[1])) {
		return genErrorAt(cmdInput.inputVec[1], "the argument to \\accoffset must be a number, not " + cmdInput.inputVec[1]);
	}
	float coef = std::stof(cmdInput.inputVec[1]);
	// stored, so that instruments created afterwards get it too (see initializeInstrument())
	accOffsetSet = true;
	accOffsetCoef = coef;
	for (auto it = sharedData.instruments.begin(); it != sharedData.instruments.end(); ++it) {
		it->second.setAccidentalsOffsetCoef(coef);
	}
	return CmdOutput();
}

//--------------------------------------------------------------
// \commands opens the list of the commands of LiveLily (resources/help/commands-help.lyv), in this pane, or in a new pane with
// vert or horz, as \help does
CmdOutput Session::cmdCommands(CmdInput& cmdInput, int lineNum, int numLines)
{
	int newPane = 0;
	if (cmdInput.inputVec.size() > 2) {
		return genError("\\commands takes at most one argument, vert or horz");
	}
	if (cmdInput.inputVec.size() == 2) {
		std::string where = cmdInput.inputVec[1];
		if (startsWith(where, "\\")) where = where.substr(1);
		if (where == "vert") newPane = 1;
		else if (where == "horz") newPane = 2;
		else return genError("\\commands takes vert or horz, not " + cmdInput.inputVec[1]);
	}
	std::filesystem::path helpFile = Paths::find(allSearchPaths(), std::filesystem::path("help") / "commands-help.lyv");
	if (helpFile.empty() || !frontend->openHelp(whichPane, helpFile.string(), newPane)) {
		return genError("couldn't find the list of commands (commands-help.lyv)");
	}
	return CmdOutput();
}

CmdOutput Session::cmdHelp(CmdInput& cmdInput, int lineNum, int numLines)
{
	// \help alone opens the help of LiveLily (resources/help/help.lyv), which the welcome text of LiveLily points to
	// (the help of \help itself is \help \help, help-help.lyv, and tutorial-help.lyv is kept for a tutorial to come)
	if (cmdInput.inputVec.size() == 1) {
		std::filesystem::path helpFile = Paths::find(allSearchPaths(), std::filesystem::path("help") / "help.lyv");
		if (helpFile.empty() || !frontend->openHelp(whichPane, helpFile.string(), 0)) {
			return genError("couldn't find the help of LiveLily (help.lyv)");
		}
		return CmdOutput();
	}
	int newPane = 0;
	if (cmdInput.inputVec.size() > 2 && (cmdInput.inputVec[2].compare("vert") == 0 || cmdInput.inputVec[2].compare("horz") == 0)) {
		if (cmdInput.inputVec[2].compare("vert") == 0) {
			newPane = 1;
		}
		else {
			newPane = 2;
		}
	}
	// the command can be given with or without its backslash
	std::string helpName = cmdInput.inputVec[1];
	if (startsWith(helpName, "\\")) helpName = helpName.substr(1);
	// commands that share a help file: the alias of \variable and \global, \from with \import, and the arithmetic
	static const std::map<std::string, std::string> sharedHelp = {
		{"var", "variable"}, {"global", "variable"}, {"arp", "arpeggio"}, {"from", "import"}, {"add", "arithmetic"}, {"subtract", "arithmetic"}, {"sub", "arithmetic"}, {"multiply", "arithmetic"}, {"mult", "arithmetic"},
		{"divide", "arithmetic"}, {"div", "arithmetic"}, {"modulo", "arithmetic"}, {"mod", "arithmetic"}, {"and", "logic"}, {"or", "logic"}, {"xor", "logic"}, {"not", "logic"},
		{"bitand", "bitwise"}, {"bitor", "bitwise"}, {"bitxor", "bitwise"}, {"bitleft", "bitwise"}, {"bitright", "bitwise"}, {"bitnot", "bitwise"}, {"arg", "repeat"}
	};
	// a method (e.g. \help \score.play), whose help is prefix.method-help.lyv: the prefix of a command is its name (e.g. score.play, or
	// list.append for the methods of lists), and of a name defined in a session the kind of the name (e.g. \help \violin.ugen is
	// instname.ugen, of the methods of instruments, and \help \mylist.append is list.append); a bar or a loop has the methods of both
	std::vector<std::string> candidates;
	size_t dot = helpName.find('.');
	if (dot != std::string::npos) {
		std::string prefix = helpName.substr(0, dot), method = helpName.substr(dot + 1);
		auto sharedPrefix = sharedHelp.find(prefix);
		if (commandTable().count("\\" + prefix) || prefix == "instname") {
			if (sharedPrefix != sharedHelp.end()) prefix = sharedPrefix->second;
			if (prefix == "osc") prefix = "oscclient";
			candidates.push_back(prefix + "." + method);
			if (prefix == "bar") candidates.push_back("loop." + method);
			if (prefix == "loop") candidates.push_back("bar." + method);
		}
		else {
			static const std::map<NameKind, std::string> kindPrefixes = {
				{NameKind::instrument, "instname"}, {NameKind::group, "instname"}, {NameKind::list, "list"}, {NameKind::function, "function"},
				{NameKind::variable, "variable"}, {NameKind::oscClient, "oscclient"}, {NameKind::oscServer, "oscserver"}, {NameKind::ugen, "ugen"},
				{NameKind::envelope, "env"}, {NameKind::table, "table"}, {NameKind::mapping, "map"}
			};
			NameKind kind = nameKind("\\" + prefix);
			if (kind == NameKind::loop) {
				bool isBar = sharedData.barsIndexes.count("\\" + prefix) > 0;
				candidates.push_back((isBar ? "bar." : "loop.") + method);
				candidates.push_back((isBar ? "loop." : "bar.") + method);
			}
			else if (kindPrefixes.count(kind)) {
				candidates.push_back(kindPrefixes.at(kind) + "." + method);
			}
		}
	}
	else {
		auto shared = sharedHelp.find(helpName);
		if (shared != sharedHelp.end()) helpName = shared->second;
		candidates.push_back(helpName);
	}
	// the help file is in the help folder of a search path: the user's, the one for all users, or the resources of LiveLily (see paths.h)
	std::filesystem::path helpFile;
	for (const std::string& candidate : candidates) {
		helpFile = Paths::find(allSearchPaths(), std::filesystem::path("help") / (candidate + "-help.lyv"));
		if (!helpFile.empty()) break;
	}
	if (helpFile.empty() || !frontend->openHelp(whichPane, helpFile.string(), newPane)) {
		return genErrorAt(cmdInput.inputVec[1], "couldn't find help file for " + cmdInput.inputVec[1]);
	}
	return CmdOutput();
}



//--------------------------------------------------------------
// a variable definition or assignment (e.g. x = 5, \x = 5, or \x.val = 5), a line whose second item is =
CmdOutput Session::cmdVariable(CmdInput& cmdInput, int lineNum, int numLines)
{
	// \variable name [value], or \var name [value]: the name is written without a backslash, and the value is a number
	// a string in double quotes (stored without them, see variable), the name of something defined (e.g. a bar), or what a command
	// gives (e.g. \var x \random {1 4}), 0 without a value (see variableValue()); a variable is defined once, and it is given a new
	// value with its set method, \x.set 0 (see isVariable())
	if (cmdInput.inputVec.size() < 2) {
		return genError(cmdInput.inputVec[0] + " takes the name of the variable, and its value, e.g. \\var x 5, or \\var s \"foo\"");
	}
	std::string plainVarName = cmdInput.inputVec[1];
	if (startsWith(plainVarName, "\\")) {
		return genErrorAt(plainVarName, "the name of a variable is written without a backslash, e.g. \\var " + plainVarName.substr(1) + " 5");
	}
	if (plainVarName.empty() || plainVarName.find('.') != std::string::npos || plainVarName.find('\\') != std::string::npos ||
			plainVarName.find('"') != std::string::npos || isFloat(plainVarName)) {
		return genErrorAt(plainVarName, "wrong variable name: " + plainVarName);
	}
	std::string varName = "\\" + plainVarName;
	if (isReservedName(varName)) {
		return genErrorAt(plainVarName, plainVarName + " can't be a variable name, " + varName + " is a command");
	}
	std::string taken = nameTakenError(varName, NameKind::variable);
	if (!taken.empty()) return genError(taken);
	// inside a function, a variable is local to its call, unless the function declares it global (see \global)
	// and a variable that exists there already is given a new value with set, not defined again
	std::unordered_map<std::string, variable>& scope = variableScopeFor(varName);
	// a file that \reload runs again gives its variables the values it gives them, as they are defined again
	if (scope.find(varName) != scope.end() && reloadDepth > 0 && variableFrames.empty()) scope.erase(varName);
	if (scope.find(varName) != scope.end()) {
		return genErrorAt(plainVarName, plainVarName + " exists already, it is given a new value with " + varName + ".set, e.g. " + varName + ".set 0");
	}
	variable var;
	CmdOutput value = variableValue({cmdInput.inputVec.begin() + 2, cmdInput.inputVec.end()}, cmdInput.inputVec[0], var, lineNum, numLines);
	if (value.errorCode == 3) return value;
	// a local variable is colored too, so it shows in the body of its function, unless its name has a color already
	scope[varName] = var;
	auto& namesColors = commandsMap[livelily][plainVarName[0]];
	if (&scope == &variables || namesColors.find(varName) == namesColors.end()) namesColors[varName] = Colors::darkTurquoise;
	return CmdOutput();
}

//--------------------------------------------------------------
variable* Session::findVariable(const std::string& name)
{
	// inside a function, its local variable, unless it declares the name global, and otherwise the global variable
	if (!variableFrames.empty() && !variableFrames.back().globals.count(name)) {
		auto local = variableFrames.back().locals.find(name);
		if (local != variableFrames.back().locals.end()) return &local->second;
	}
	auto global = variables.find(name);
	return (global != variables.end() ? &global->second : nullptr);
}

//--------------------------------------------------------------
std::unordered_map<std::string, variable>& Session::variableScopeFor(const std::string& name)
{
	// a variable defined (or given a value) inside a function is local to it, as in Python, unless the function declares it global
	if (variableFrames.empty() || variableFrames.back().globals.count(name)) return variables;
	return variableFrames.back().locals;
}

//--------------------------------------------------------------
CmdOutput Session::cmdGlobal(CmdInput& cmdInput, int lineNum, int numLines)
{
	// \global name [value], inside a function: the variable of that name, in this call, is the global one, so its set method
	// changes it, and it is defined if it isn't (0, or the value given), so the variable needs no \var outside the function
	// and if it exists, it keeps its value; outside a function, it defines a variable that doesn't exist, as \var does
	if (cmdInput.inputVec.size() < 2) {
		return genError("\\global takes the name of a variable, and a value, e.g. \\global x, or \\global x 5");
	}
	std::string plainVarName = cmdInput.inputVec[1];
	if (startsWith(plainVarName, "\\")) {
		return genErrorAt(plainVarName, "the name of a variable is written without a backslash, e.g. \\global " + plainVarName.substr(1));
	}
	std::string varName = "\\" + plainVarName;
	if (!variableFrames.empty()) {
		if (variableFrames.back().locals.count(varName)) {
			return genErrorAt(plainVarName, plainVarName + " is a local variable of this function already, \\global " + plainVarName + " must come before \\var " + plainVarName);
		}
		variableFrames.back().globals.insert(varName);
	}
	// the value is the value of a variable that doesn't exist yet, and a global variable that exists keeps its value
	// (so \global counter 0 can start every call of a function, and the variable counts up across them)
	// and a list of that name (\global l before \list l) is the global list, and \list in the function makes it (see cmdList())
	if (variables.find(varName) != variables.end() || listIndexes.count(varName)) return CmdOutput();
	CmdInput define = cmdInput;
	define.inputVec[0] = "\\var";
	CmdOutput defined = cmdVariable(define, lineNum, numLines);
	if (defined.errorCode < 3 && !variableFrames.empty()) variableFrames.back().globalsDefined.insert(varName);
	return defined;
}

//--------------------------------------------------------------
CmdOutput Session::cmdMinMax(CmdInput& cmdInput, int lineNum, int numLines)
{
	// \min a b gives the smaller of two (or more) numbers, and \max a b the larger, as it is written (e.g. \max 2 2.5 gives 2.5)
	const std::string& command = cmdInput.inputVec[0];
	std::vector<std::string> values = {cmdInput.inputVec.begin() + 1, cmdInput.inputVec.end()};
	if (values.size() >= 2 && values.front() == "{" && values.back() == "}") values = {values.begin() + 1, values.end() - 1};
	if (values.size() < 2) return genError(command + " takes two or more numbers, e.g. " + command + " 3 7");
	size_t chosen = 0;
	for (size_t i = 0; i < values.size(); i++) {
		if (!isNumber(values[i]) && !isFloat(values[i])) return genErrorAt(values[i], command + " takes numbers, not " + values[i]);
		double value = std::stod(values[i]), best = std::stod(values[chosen]);
		if ((command == "\\min" && value < best) || (command == "\\max" && value > best)) chosen = i;
	}
	return genOutput(values[chosen]);
}

//--------------------------------------------------------------
CmdOutput Session::cmdWait(CmdInput& cmdInput, int lineNum, int numLines)
{
	// \wait 500 stalls LiveLily for 500 milliseconds before the next line runs, e.g. until a table has recorded (see \tablename.rec)
	// what runs on its own (the sequencer, the audio of pyo, the OSC and MIDI input) goes on, but the editor is frozen until it ends
	if (cmdInput.inputVec.size() != 2) return genError("\\wait takes one argument, the milliseconds to wait, e.g. \\wait 500");
	const std::string& arg = cmdInput.inputVec[1];
	if ((!isNumber(arg) && !isFloat(arg)) || std::stod(arg) < 0) {
		return genErrorAt(arg, "\\wait takes the milliseconds to wait, a number from 0, not " + arg);
	}
	// a function bound to an instrument runs in the thread of the sequencer, which would stop playing for the time of the wait
	if (!currentBoundFunction.empty()) {
		return genError("\\wait can't run in a function bound to an instrument (" + currentBoundFunction + "), as it would stall the sequencer");
	}
	std::this_thread::sleep_for(std::chrono::microseconds((long long)(std::stod(arg) * 1000.0)));
	return CmdOutput();
}

//--------------------------------------------------------------
CmdOutput Session::cmdAbs(CmdInput& cmdInput, int lineNum, int numLines)
{
	// \abs a gives the absolute value of a
	if (cmdInput.inputVec.size() > 2) return genError("\\abs takes one numbers, e.g. \\abs -3");
	if (!isNumber(cmdInput.inputVec[1]) && !isFloat(cmdInput.inputVec[1])) return genErrorAt(cmdInput.inputVec[1], "\\abs takes numbers, not " + cmdInput.inputVec[1]);
	std::vector<std::string> value;
	if (isNumber(cmdInput.inputVec[1])) value.push_back(std::to_string(std::abs(std::stoi(cmdInput.inputVec[1]))));
	else value.push_back(std::to_string(std::abs(std::stof(cmdInput.inputVec[1]))));
	return genOutput(value);
}

//--------------------------------------------------------------
CmdOutput Session::cmdArithmetic(CmdInput& cmdInput, int lineNum, int numLines)
{
	// \add a b, \subtract a b, \multiply a b (\mult), \divide a b (\div), each of two or more values, from left to right
	// and \modulo a b, of two: the remainder of a divided by b
	// a value is a number, or a string in double quotes, which only \add takes, joining it with what is added to it (e.g. \add "a" 1 is a1)
	const std::string& command = cmdInput.inputVec[0];
	static const std::map<std::string, int> operations = {
		{"\\multiply", 0}, {"\\mult", 0}, {"\\divide", 1}, {"\\div", 1}, {"\\add", 2}, {"\\subtract", 3}, {"\\sub", 3}, {"\\modulo", 4}, {"\\mod", 4}
	};
	int operation = operations.at(command);
	size_t numValues = cmdInput.inputVec.size() - 1;
	if (numValues < 2 || (operation == 4 && numValues != 2)) {
		return genError(command + (operation == 4 ? " takes two values, e.g. " + command + " 7 3" : " takes two or more values, e.g. " + command + " 2 3"));
	}
	// arithmetic of envelopes (see \env) gives an expression, e.g. \mult \myenv 8 gives (\myenv*8), which an attribute of a stage of a
	// stack can follow (see setStackStage()), as the envelopes are Pyo objects, not numbers; its values are envelopes, such expressions,
	// and numbers, in brackets, so that \add 200 {\mult \myenv 1800} gives (200+(\myenv*1800))
	// and so does arithmetic of the note (the frequency of the note of an instrument, e.g. \mult note 2 gives (note*2)), which an attribute
	// of a stage of the stack of an instrument follows (an envelope and the note can't be in the same arithmetic)
	bool envelopeArithmetic = false, noteArithmetic = false;
	for (size_t i = 1; i < cmdInput.inputVec.size(); i++) {
		if (isEnvelopeExpression(cmdInput.inputVec[i])) envelopeArithmetic = true;
		if (isNoteExpression(cmdInput.inputVec[i])) noteArithmetic = true;
	}
	if (envelopeArithmetic && noteArithmetic) {
		return genError(command + ": the note and envelopes can't be in the same arithmetic");
	}
	if (envelopeArithmetic || noteArithmetic) {
		const std::string what = (noteArithmetic ? "the note" : "envelopes");
		if (operation == 4) return genError(command + " takes numbers, and arithmetic of " + what + " is \\mult, \\div, \\add, and \\sub");
		static const char symbols[] = {'*', '/', '+', '-'};
		std::string expression = "(";
		for (size_t i = 1; i < cmdInput.inputVec.size(); i++) {
			const std::string& value = cmdInput.inputVec[i];
			bool operand = (noteArithmetic ? isNoteExpression(value) : isEnvelopeExpression(value));
			if (!operand && !isNumber(value) && !isFloat(value)) {
				return genErrorAt(value, command + ": " + value + " is not a number, nor " + (noteArithmetic ? "the note" : "an envelope") + ", in arithmetic of " + what);
			}
			if (i > 1) expression += symbols[operation];
			expression += value;
		}
		return genOutput(expression + ")");
	}
	std::string result;
	bool resultIsString = false;
	for (size_t i = 1; i < cmdInput.inputVec.size(); i++) {
		std::string value = cmdInput.inputVec[i];
		bool isString = isQuoted(value);
		if (isString) value = value.substr(1, value.size() - 2);
		else if (!isFloat(value)) return genErrorAt(cmdInput.inputVec[i], command + ": " + value + " is not a number, nor a string in double quotes");
		if (i == 1) {
			result = value;
			resultIsString = isString;
			continue;
		}
		if (operation == 4) {
			if (resultIsString || isString) return genError(command + " takes numbers, not strings");
			double divisor = std::stod(value);
			if (divisor == 0) return genErrorAt(cmdInput.inputVec[i], command + ": division by zero");
			// the remainder of whole numbers is a whole number (e.g. 7 3 gives 1), and of other numbers a number (e.g. 7.5 2 gives 1.5)
			if (isNumber(result) && isNumber(value)) result = std::to_string(std::stoll(result) % std::stoll(value));
			else result = formatNumber(std::fmod(std::stod(result), divisor), true);
			continue;
		}
		std::string error = operate(result, resultIsString, value, isString, operation, result, resultIsString);
		if (!error.empty()) {
			// the divisor that is 0, or the first string, which can only be added to
			std::string cause = cmdInput.inputVec[i];
			if (error.find("division by zero") == std::string::npos) {
				for (size_t j = 1; j <= i; j++) {
					if (isQuoted(cmdInput.inputVec[j])) {
						cause = cmdInput.inputVec[j];
						break;
					}
				}
			}
			return genErrorAt(cause, command + ": " + error);
		}
	}
	return genOutput(resultIsString ? "\"" + result + "\"" : result);
}

//--------------------------------------------------------------
std::pair<int, std::string> Session::checkNameAvailability(std::string structType, std::string s)
{
	// the name is written without its backslash, or given by an expression, e.g. a variable, which has been evaluated already
	// (see CommandSpec::evaluatesName), so a name with a backslash here is a value that can't be a name (e.g. an instrument)
	if (startsWith(s, "\\")) {
		return std::make_pair(3, "can't use command " + s + " as " + structType + " name");
	}
	std::string name = "\\" + s;
	// a name is called with a backslash, so it can't be the name of a command of LiveLily (e.g. \loop merge would be called with \merge)
	if (isReservedName(name)) {
		if (errorCause.empty()) errorCause = name.substr(1);
		return std::make_pair(3, name.substr(1) + " can't be a " + structType + " name, " + name + " is a command");
	}
	// nor the name of another kind (e.g. a list named like a bar)
	NameKind kind = (structType == "list" ? NameKind::list : (structType == "function" ? NameKind::function : NameKind::loop));
	std::string taken = nameTakenError(name, kind);
	if (!taken.empty()) return std::make_pair(3, taken);
	// bars and loops are the same kind of name (bars are stored as loops), but a bar can't have the name of a loop, nor a loop the name of a bar
	bool isBar = (sharedData.barsIndexes.find(name) != sharedData.barsIndexes.end());
	bool isLoop = (sharedData.loopsIndexes.find(name) != sharedData.loopsIndexes.end());
	if (structType == "bar" && isLoop && !isBar) {
		return std::make_pair(3, name.substr(1) + " can't be the name of a bar, " + name + " is a loop");
	}
	if (structType == "loop" && isBar) {
		return std::make_pair(3, name.substr(1) + " can't be the name of a loop, " + name + " is a bar");
	}
	return std::make_pair(0, name);
}

//--------------------------------------------------------------
CmdOutput Session::selectBarOfBarsCommand(CmdInput& cmdInput)
{
	// inside \bars, the lines are parsed once for every bar, and the values of each bar are separated by |
	// like with the notes of the instruments, e.g. "\time 4/4 | 3/4", "\tempo 4 = 60 | 4 = 90" or "\beatat 4 | 2"
	// this keeps the values of the bar being parsed (barsIterCounter), and the command name, in cmdInput
	// with one value (no |), the same value is used for all the bars
	// with more values, there must be as many as the bars defined by the instruments
	// | can be written with or without spaces around it, e.g. "\tempo 60|90"
	std::vector<std::vector<std::string>> barArgs(1);
	for (size_t i = 1; i < cmdInput.inputVec.size(); i++) {
		const std::string& token = cmdInput.inputVec[i];
		size_t start = 0;
		while (true) {
			size_t slash = token.find('|', start);
			std::string part = token.substr(start, (slash == std::string::npos ? std::string::npos : slash - start));
			if (!part.empty()) barArgs.back().push_back(part);
			if (slash == std::string::npos) break;
			barArgs.push_back(std::vector<std::string>());
			start = slash + 1;
		}
	}
	// the values may end with |, like the notes of the instruments
	if (barArgs.size() > 1 && barArgs.back().empty()) barArgs.pop_back();
	int numBars = (int)barArgs.size();
	for (int i = 0; i < numBars; i++) {
		if (barArgs[i].empty()) {
			barError = true;
			if (numBars == 1) return genError(cmdInput.inputVec[0] + " has no values");
			return genError(cmdInput.inputVec[0] + " has no values for bar " + std::to_string(i+1));
		}
	}
	if (numBars > 1) {
		// all commands with more than one value must define the same number of bars
		if (barsCmdNumBars > 0 && barsCmdNumBars != numBars) {
			barError = true;
			return genError(cmdInput.inputVec[0] + " defines " + std::to_string(numBars) + " bars, while " + barsCmdName + " defines " + std::to_string(barsCmdNumBars));
		}
		// and as many as the bars of the instruments, if an instrument has already been parsed in this iteration
		if (numBarsToParseSet && numBarsToParse != numBars) {
			barError = true;
			return genError(cmdInput.inputVec[0] + " defines " + std::to_string(numBars) + " bars, while first instrument parsed " + std::to_string(numBarsToParse));
		}
		barsCmdNumBars = numBars;
		barsCmdName = cmdInput.inputVec[0];
	}
	int barNdx = (numBars == 1 ? 0 : barsIterCounter - 1);
	if (barNdx < 0 || barNdx >= numBars) {
		barError = true;
		return genError(cmdInput.inputVec[0] + " defines " + std::to_string(numBars) + " bars, but bar " + std::to_string(barsIterCounter) + " is being parsed");
	}
	std::vector<std::string> args = {cmdInput.inputVec[0]};
	args.insert(args.end(), barArgs[barNdx].begin(), barArgs[barNdx].end());
	cmdInput.inputVec = args;
	return CmdOutput{0, "", 0, std::vector<std::string>()};
}

//--------------------------------------------------------------
std::pair<int, int> Session::tupletRatio(const std::string& str)
{
	// the ratio of a tuplet, e.g. 3/2, or {0, 0} if it is not two numbers greater than zero
	size_t slash = str.find('/');
	if (slash == std::string::npos) return std::make_pair(0, 0);
	std::string numerator = str.substr(0, slash);
	std::string denominator = str.substr(slash+1);
	if (!isNumber(numerator) || !isNumber(denominator) || numerator.size() > 4 || denominator.size() > 4) return std::make_pair(0, 0);
	int num = stoi(numerator);
	int den = stoi(denominator);
	if (num <= 0 || den <= 0) return std::make_pair(0, 0);
	return std::make_pair(num, den);
}

//--------------------------------------------------------------
std::pair<bool, int> Session::ottavaValue(const std::string& str)
{
	// the value of an ottava, from -2 to 2, and whether it is valid
	if (str.empty() || str.size() > 2) return std::make_pair(false, 0);
	if (str.size() == 2 && (str[0] != '-' || !isdigit(str[1]))) return std::make_pair(false, 0);
	if (str.size() == 1 && !isdigit(str[0])) return std::make_pair(false, 0);
	int value = stoi(str);
	if (value < -2 || value > 2) return std::make_pair(false, 0);
	return std::make_pair(true, value);
}

// expands the repetitions of tokens (e.g. c4*3) and groups (e.g. [c d e]*2) as detectRepetitions() does
// and returns the indexes of the tokens in the order they are played
void expandRepetitions(const std::vector<PositionedToken>& tokens, size_t& ndx, bool stopAtClosingBracket, std::vector<int>& out)
{
	while (ndx < tokens.size()) {
		const std::string& t = tokens[ndx].text;
		if (t == "]") {
			if (stopAtClosingBracket) return;
			ndx++;
			continue;
		}
		if (t == "[") {
			ndx++;
			std::vector<int> contents;
			expandRepetitions(tokens, ndx, true, contents);
			if (ndx < tokens.size() && tokens[ndx].text == "]") ndx++;
			// the multiplier after the closing bracket, e.g. ]*2, or ] * 2
			int repetitions = 1;
			if (ndx < tokens.size() && !tokens[ndx].text.empty() && tokens[ndx].text[0] == '*') {
				std::string digits = tokens[ndx].text.substr(1);
				ndx++;
				if (digits.empty() && ndx < tokens.size()) digits = tokens[ndx++].text;
				if (!digits.empty() && digits.find_first_not_of("0123456789") == std::string::npos) repetitions = std::stoi(digits);
			}
			for (int r = 0; r < repetitions; r++) out.insert(out.end(), contents.begin(), contents.end());
			continue;
		}
		int repetitions = 1;
		size_t star = t.find_last_of('*');
		if (star != std::string::npos && star + 1 < t.size() && t.substr(star + 1).find_first_not_of("0123456789") == std::string::npos) {
			repetitions = std::stoi(t.substr(star + 1));
		}
		for (int r = 0; r < repetitions; r++) out.push_back((int)ndx);
		ndx++;
	}
}


//--------------------------------------------------------------
std::pair<int, std::string> Session::parseMelodicLine(std::vector<std::string> tokens, int lineNum, int numLines)
{
	// the token of the line that is parsed when an error comes, which the editor highlights if the message doesn't name it
	// (see errorHint), e.g. h4 for "first character must be a note", or the last note for durations that don't fill the bar
	melodicToken.clear();
	std::pair<int, std::string> result = parseMelodicLineTokens(tokens, lineNum, numLines);
	if (result.first == 3 && startsWith(result.second, "durations sum")) {
		if (errorCause.empty()) errorCause = "\x02";
	}
	// an error of the melodic line itself, not of a command in it (e.g. \tuplet), which has named the command already (see errorHint)
	bool ownError = (result.first == 3 && errorHint.empty());
	if (ownError && !startsWith(result.second, "durations sum") && !melodicToken.empty()) errorHint = melodicToken;
	// the characters to highlight, from the places of the tokens of the line (see setErrorTarget()): the cause the parser names
	// (e.g. the note a beam can't have), or the token it was parsing
	if (ownError) setErrorTarget(!errorCause.empty() ? errorCause : melodicToken);
	return result;
}

//--------------------------------------------------------------
std::pair<int, std::string> Session::parseMelodicLineTokens(std::vector<std::string> tokens, int lineNum, int numLines)
{
	// a warning of a command in the melodic line (e.g. \euclide), which is returned if the line has no errors (see isInstrument())
	melodicLineWarning.clear();
	if (barError) {
		// if a barError occurs, it concerns the line where the bar name is defined
		// in this case, we don't proceed to parse the melodic lines defined in the bar
		// but we also don't raise an error here, as this has been raised in parseCommand()
		return std::make_pair(0, "");
	}
	if (!parsingBar) {
		return std::make_pair(3, "stray melodic line");
	}
	if (!areBracketsBalanced(tokens)) {
		return std::make_pair(3, "brackets are not balanced");
	}
	tokens = detectRepetitions(tokens);
	if (tokens.empty()) {
		return std::make_pair(3, "no notes in the melodic line");
	}
	if (parsingBars) {
		// first check if the last token is an upright slash, and remove it
		if (tokens.back() == "|") tokens.pop_back();
		if (startsWith(tokens[0], "\\")) {
			// first determine whether there is an instrument name as a method
			size_t dotNdx = tokens[0].find_last_of(".");
			bool foundDot = (dotNdx != std::string::npos ? true : false);
			std::string barName;
			if (foundDot) barName = tokens[0].substr(0, dotNdx);
			else barName = tokens[0];
			// determine if this is a single bar or a loop
			// if it is a loop, replace the tokens vector with the output of evaluateTokens()
			if (sharedData.loopsIndexes.find(barName) != sharedData.loopsIndexes.end() && sharedData.barsIndexes.find(barName) == sharedData.barsIndexes.end()) {
				CmdInput cmdInput = {tokens, std::vector<std::string>(), false, false};
				CmdOutput cmdOutput = parseCommand(cmdInput, lineNum, numLines);
				if (cmdOutput.errorCode == 3) return std::make_pair(3, cmdOutput.errorStr);
				tokens.clear();
				tokens = cmdOutput.outputVec;
			}
		}
		if (lastInstrumentIndex == firstInstForBarsIndex && !numBarsToParseSet) {
			// if this is the first instrument, determine the number of bars to compare to other instruments
			numBarsToParse = 0;
			for (std::string s : tokens) if (s == "|") numBarsToParse++;
			numBarsToParse++;
			// check in case the user ends bars definition with |
			if (tokens.back() == "|") numBarsToParse--;
			numBarsToParseSet = true;
			// a \time, \tempo or \beatat with more than one value, written before this line, must define as many bars
			if (barsCmdNumBars > 0 && barsCmdNumBars != numBarsToParse) {
				return std::make_pair(3, barsCmdName + " defines " + std::to_string(barsCmdNumBars) + " bars, while first instrument parsed " + std::to_string(numBarsToParse));
			}
		}
		int numBarsToParseLocal = 0;
		for (std::string s : tokens) if (s == "|") numBarsToParseLocal++;
		numBarsToParseLocal++; // have to double check in case the user ends bars definition with |
		if (lastInstrumentIndex != firstInstForBarsIndex && numBarsToParseLocal != numBarsToParse) {
			return std::make_pair(3, (std::string)"parsed " + std::to_string(numBarsToParseLocal) + (std::string)" bars, while first instrument parsed " + std::to_string(numBarsToParse));
		}
		// the int below is compared to barsIterCounter which increments to 1 as soon as we start parsing many bars
		int verticalBarsCounter = 1;
		std::vector<std::string> newTokens;
		for (std::string s : tokens) {
			if (s == "|") verticalBarsCounter++;
			if (verticalBarsCounter == barsIterCounter && s != "|") {
				newTokens.push_back(s);
			}
			if (verticalBarsCounter > barsIterCounter) {
				// reset verticalBarsCounter so that the test agaist numBarsToParse below works
				// otherwise it will be true after the first iteration
				verticalBarsCounter = barsIterCounter;
				break;
			}
		}
		if (verticalBarsCounter == numBarsToParse) sharedData.instruments[lastInstrumentIndex].setMultiBarsDone(true);
		tokens.clear();
		tokens = newTokens;
	}
	// if we are parsing many bars and in one of those we define an earlier bar from the same bars definition
	// we need to isolate the bar number from the loop name, which is loopname-barnumber (e.g. \1-4-1 for the first bar from loop \1-4)
	// so we can use it further down in the else if (tokens[0] == "\\bars") test
	int verticalBarsNdx = 1;
	// as we might ask for a previous bar of the same bars definition but from another instrument
	// we need to detect if this is the case and store the name of the desired instrument
	// the default instrument name though is the one we're parsing the current line for
	std::string instFromBars = "\\" + sharedData.instruments[lastInstrumentIndex].getName();
	if (parsingBars && startsWith(tokens[0], "\\")) {
		size_t lastHyphenNdx = tokens[0].find_last_of("-");
		size_t dotNdx = tokens[0].find_last_of(".");
		bool foundDot = (dotNdx != std::string::npos ? true : false);
		size_t endOfSubstr = (foundDot ? dotNdx : tokens[0].size());
		std::string barName;
		if (foundDot) barName = tokens[0].substr(0, dotNdx);
		else barName = tokens[0];
		if (sharedData.barsIndexes.find(barName) != sharedData.barsIndexes.end()) {
			if (lastHyphenNdx != std::string::npos && isNumber(tokens[0].substr(lastHyphenNdx+1, endOfSubstr-lastHyphenNdx-1))) {
				verticalBarsNdx = stoi(tokens[0].substr(lastHyphenNdx+1, endOfSubstr-lastHyphenNdx-1));
			}
			if (foundDot) {
				if (sharedData.instrumentIndexes.find(tokens[0].substr(dotNdx+1)) != sharedData.instrumentIndexes.end()) {
					instFromBars = tokens[0].substr(dotNdx+1);
				}
			}
		}
	}
	// before we parse the input vector to detect commands, we store it as a string
	// which will be the string of the currect bar
	std::string barLine = genStrFromVec(tokens);
	// the boolean below is used to determine if we need to update the barLine string
	bool barLineChanged = false;
	// parse the string to detect any containing commands like \ottava, \tuplet, \cluster, or a bar or loop name
	// first insert the instrument name as this has been striped
	std::vector<std::string> v = {"\\" + sharedData.instruments[lastInstrumentIndex].getName()};
	// then append the rest of the input vector
	v.insert(v.end(), tokens.begin(), tokens.end());
	CmdOutput cmdOutput = evaluateTokens(v, lineNum, numLines);
	if (cmdOutput.errorCode == 2 && melodicLineWarning.empty()) melodicLineWarning = cmdOutput.errorStr;
	// check if the input vector is different than the output of evaluateTokens()
	// and if it is, set barLineChanged to true
	// this might happen if instead of notes we pass a previous bar for this instrument or another one
	if (tokens != cmdOutput.outputVec) barLineChanged = true;
	if (cmdOutput.errorCode == 3) return std::make_pair(3, cmdOutput.errorStr);
	tokens.clear();
	if (cmdOutput.outputVec.size() > 1) tokens = {cmdOutput.outputVec.begin()+1, cmdOutput.outputVec.end()};
	// a string in a melodic line (e.g. the value of a variable, \var motif "c'4 d' e'") is the notes in it, as if they were written
	// there, so the text of the bar has the notes, not the variable (which can be a local one of the bar, see openBarScope())
	{
		std::vector<std::string> spliced;
		for (const std::string& token : tokens) {
			if (isQuoted(token)) {
				for (const std::string& note : tokenizeString(token.substr(1, token.size() - 2), " ")) {
					if (!note.empty()) spliced.push_back(note);
				}
			}
			else spliced.push_back(token);
		}
		if (spliced != tokens) barLineChanged = true;
		tokens = spliced;
	}
	// the chords written by their names (e.g. <c'm7>4) are the chords of their notes, as the text of the bar has them
	{
		stickyArpeggioDurations(tokens);
		std::string chordError = expandNamedChords(tokens);
		if (!chordError.empty()) return std::make_pair(3, chordError);
	}
	// a line with an instrument and maybe a clef, but no notes (e.g. "\\inst \\clef bass")
	if (tokens.empty()) {
		return std::make_pair(3, "no notes in the melodic line");
	}
	if (tokens[0] == "\\bars") {
		// the algorithm of this if test is similar to the if (parsingBars) above
		// but here we need a boolean too because we get the entire bars definition strings e.g.
		// \bars 1-4 {
		//     \inst1 c''2 d'' | e''2 f'' | \1-4-1 | g''1
		//     \inst2 c'2 d' | e'2 f' | g'1 | \1-4-2
		// }
		// so we need to determine where to start pushing back to the newTokens vector
		int verticalBarsCounter = 1;
		bool startInserting = false;
		std::vector<std::string> newTokens;
		for (std::string s : tokens) {
			if (s == "|" && startInserting) {
				verticalBarsCounter++;
			}
			if (verticalBarsCounter == verticalBarsNdx && s != "|" && startInserting) {
				newTokens.push_back(s);
			}
			if (instFromBars == s) {
				newTokens.push_back(s);
				startInserting = true;
			}
			if (verticalBarsCounter > verticalBarsNdx) {
				break;
			}
		}
		CmdOutput cmdOutput = evaluateTokens(newTokens, lineNum, numLines);
		if (cmdOutput.errorCode == 3) return std::make_pair(3, cmdOutput.errorStr);
		if (cmdOutput.errorCode == 2 && melodicLineWarning.empty()) melodicLineWarning = cmdOutput.errorStr;
		barLine = genStrFromVec(newTokens);
		tokens.clear();
		if (cmdOutput.outputVec.size() < 2) {
			return std::make_pair(3, "no notes in this bar of the bars for \\" + sharedData.instruments[lastInstrumentIndex].getName());
		}
		// check for possible newline characters that might be inserted when inputing a loop name in a bars definition
		for (auto it = cmdOutput.outputVec.begin()+1; it != cmdOutput.outputVec.end(); ++it) {
			size_t newlineNdx = (*it).find('\n');
			if (newlineNdx != std::string::npos) tokens.push_back((*it).substr(0, newlineNdx));
			else tokens.push_back(*it);
		}
		//barLineChanged = true;
	}
	// if we provide a bar name, the tokens vector will contain the bar lines
	// so below we check if the output starts with \bar
	if (tokens[0] == "\\bar") {
		CmdOutput cmdOutput = stripLineFromBar(tokens, lineNum, numLines);
		if (cmdOutput.errorCode == 3) return std::make_pair(3, cmdOutput.errorStr);
		// the copied bar has no line for this instrument, which is always the case for the bar that is being defined
		// as its lines are stored only once it has been parsed
		if (cmdOutput.outputVec.size() < 2) {
			std::string copiedBar = (tokens.size() > 1 ? "\\" + tokens[1] : std::string("the bar"));
			std::string instName = "\\" + sharedData.instruments[lastInstrumentIndex].getName();
			if (copiedBar == sharedData.barsOrdered[getLastLoopIndex()]) {
				if (errorCause.empty()) errorCause = copiedBar;
				return std::make_pair(3, "a bar can't copy itself, " + copiedBar + " is the bar that is being defined");
			}
			// an instrument that is not in a bar (e.g. added with \insts.add after the bar was defined) has a rest for the whole bar
			// (see fillInMissingInsts() and addedInstruments()), so copying that bar gives a whole bar rest
			if (sharedData.barsIndexes.find(copiedBar) != sharedData.barsIndexes.end()) {
				cmdOutput.outputVec = {instName, "r1"};
			}
			else {
				return std::make_pair(3, copiedBar + " has no line for " + instName);
			}
		}
		tokens.clear();
		// the first item of the CmdOutput structure returned by evaluateTokens()
		// is the name of the instrument the line of which we're extracting here
		// so we discard it and keep the rest of the information
		tokens = {cmdOutput.outputVec.begin()+1, cmdOutput.outputVec.end()};
		barLineChanged = true;
	}
	// now we'll store the parsed tokens as a string to the sharedData.barLines map
	// the line is supposed to start with a horizontal tab, so we store that first
	// the bar index has already been stored with the \bar command
	// so we can retrieve it with geLastLoopIndex()
	int barIndex = getLastLoopIndex();
	std::string barName = sharedData.barsOrdered[barIndex];
	sharedData.barLines[barName] += '\t';
	sharedData.barLines[barName] += '\\' + sharedData.instruments[lastInstrumentIndex].getName() + ' ';
	if (barLineChanged) {
		sharedData.barLines[barName] += genStrFromVec(tokens);
	}
	else {
		sharedData.barLines[barName] += barLine;
	}
	sharedData.barLines[barName] += '\n';

	// now that the tokens have been expanded, we can save it, in case this instrument sends to an OSC server
	if (instrumentOSCHostPorts.find(lastInstrumentIndex) != instrumentOSCHostPorts.end()) {
		std::string forOSCPart = "\\" + sharedData.instruments[lastInstrumentIndex].getName() + " " + genStrFromVec(tokens);
		sharedData.instruments[lastInstrumentIndex].barLines[barIndex] = forOSCPart;
	}

	// the x - notation of rhythm staffs (e.g. x - x x-x-), where every x is a hit, every - a rest, and every = holds the step before it
	// each one step of \score.seqres long, is translated to durations, with what follows every x (e.g. x-> is 16->)
	// a hit with the steps that hold it is one note (e.g. x = = = is 4 with 16ths), and the rests are joined in every beat of the bar
	// (e.g. x - - - is 16 r8.), see translateSteps()
	// the bar keeps the notation as it is written (see barLines above), so that a copy of the bar in another rhythm staff is translated there
	{
		bool hasSteps = false;
		for (const std::string& token : tokens) {
			if (stepTokens(token).empty()) continue;
			if (!sharedData.instruments.at(lastInstrumentIndex).isRhythm()) {
				if (errorCause.empty()) errorCause = token;
				return std::make_pair(3, token + ": the x - notation is only for rhythm staffs (e.g. \\" + sharedData.instruments.at(lastInstrumentIndex).getName() + " rhythm)");
			}
			hasSteps = true;
		}
		if (hasSteps) {
			// the beats of the bar, from its meter (4/4 until its \time is parsed) and its \beatat
			auto numerator = sharedData.numerator.find(barIndex);
			auto denominator = sharedData.denominator.find(barIndex);
			auto beatAt = sharedData.beatAtValues.find(barIndex);
			std::vector<int> beats = barBeats((numerator != sharedData.numerator.end() ? numerator->second : 4),
					(denominator != sharedData.denominator.end() ? denominator->second : 4),
					(beatAt != sharedData.beatAtValues.end() ? beatAt->second : std::vector<int>{1}));
			// the x - notation has no beams of its own
			tokens.erase(std::remove_if(tokens.begin(), tokens.end(), [](const std::string& t) { return t == "[" || t == "]"; }), tokens.end());
			std::pair<std::vector<StepNote>, std::string> translation = translateSteps(tokens, seqResolution, beats);
			if (!translation.second.empty()) return std::make_pair(3, translation.second);
			std::vector<std::string> translated;
			for (const StepNote& note : translation.first) translated.push_back(note.text);
			tokens = translated;
		}
	}
	// \ottava and \tuplet stay in the melodic line as commands (e.g. \ottava 1 c'4 or \tuplet 3/2 { c8 d e })
	// here they are taken out of the tokens, and stored with the notes they apply to
	// so that the rest of this function parses notes only
	// an ottava applies to all the notes after it, until the next \ottava
	// tuplets can be nested to any depth, e.g. \tuplet 3/2 { c8 \tuplet 5/4 { d32 e f g a } b8 }
	std::vector<std::string> noteTokens;
	std::vector<int> noteOttavas;
	// the ratio, the first and the last note of every tuplet, in the order they start
	std::vector<std::pair<int, int>> tupletRatiosLocal;
	std::vector<std::pair<int, int>> tupletRanges;
	// the first and the last note of every beam written with square brackets (see detectRepetitions()), which the score draws
	// in place of the beams it would draw by the beats, and which can't be nested
	std::vector<std::pair<int, int>> beamRanges;
	{
		int openBeam = -1;
		std::vector<size_t> openTuplets;
		int currentOttava = 0;
		for (size_t t = 0; t < tokens.size(); t++) {
			const std::string& token = tokens[t];
			if (token == "\\ottava" || token == "\\ott") {
				if (t + 1 >= tokens.size()) return std::make_pair(3, "no argument to \\ottava");
				std::pair<bool, int> ottava = ottavaValue(tokens[t+1]);
				if (!ottava.first) return std::make_pair(3, "argument to \\ottava must be a number between -2 and 2");
				currentOttava = ottava.second;
				t++;
				continue;
			}
			if (token == "\\tuplet" || token == "\\tup") {
				if (t + 2 >= tokens.size() || tokens[t+2] != "{") return std::make_pair(3, "badly formatted tuplet, the notes of a tuplet must be inside curly brackets");
				std::pair<int, int> ratio = tupletRatio(tokens[t+1]);
				if (ratio.first == 0) {
					if (errorCause.empty()) errorCause = tokens[t+1];
					return std::make_pair(3, "badly formatted tuplet ratio " + tokens[t+1] + ", it must be two numbers greater than zero, e.g. 3/2");
				}
				openTuplets.push_back(tupletRatiosLocal.size());
				tupletRatiosLocal.push_back(ratio);
				tupletRanges.push_back(std::make_pair((int)noteTokens.size(), -1));
				t += 2;
				continue;
			}
			if (token == "[") {
				if (openBeam > -1) return std::make_pair(3, "a beam can't start inside another beam");
				openBeam = (int)noteTokens.size();
				continue;
			}
			if (token == "]") {
				if (openBeam < 0) return std::make_pair(3, "a beam ends without starting");
				if ((int)noteTokens.size() - openBeam < 2) return std::make_pair(3, "a beam connects two or more notes");
				beamRanges.push_back(std::make_pair(openBeam, (int)noteTokens.size() - 1));
				openBeam = -1;
				continue;
			}
			if (token == "{") return std::make_pair(3, "curly bracket without a tuplet");
			if (token == "}") {
				if (openTuplets.empty()) return std::make_pair(3, "closing curly bracket without a tuplet");
				size_t tuplet = openTuplets.back();
				openTuplets.pop_back();
				tupletRanges[tuplet].second = (int)noteTokens.size() - 1;
				if (tupletRanges[tuplet].second < tupletRanges[tuplet].first) return std::make_pair(3, "empty tuplet");
				continue;
			}
			noteTokens.push_back(token);
			noteOttavas.push_back(currentOttava);
		}
		if (!openTuplets.empty()) return std::make_pair(3, "tuplet without a closing curly bracket");
		if (openBeam > -1) return std::make_pair(3, "a beam without its closing square bracket");
		if (noteTokens.empty()) return std::make_pair(3, "no notes in the melodic line");
	}
	tokens = noteTokens;
	// an instrument with a transposition (\instname.transpose, e.g. for a clarinet) shows its notes transposed in the score
	// so its notes are transposed here, and its MIDI notes are transposed back when they are stored (see below), so they sound as written
	// the line is stored as written (see barLines above), so a bar copied from it is transposed by the instrument that copies it
	int transposition = (sharedData.instruments[lastInstrumentIndex].isRhythm() ? 0 : sharedData.instruments[lastInstrumentIndex].getTransposition());
	if (transposition != 0) {
		for (std::string& token : tokens) token = transposeNotesOfToken(token, transposition * 2);
	}

	// once the line has been parsed to expand commands and stored as a string we can move on and create the melodic line
	// the following array is used to std::map the dynamic values
	// to the corresponding MIDI velocity values
	int dynsArr[8] = {-9, -6, -3, -1, 1, 3, 6, 9};
	// an array to test against durations
	std::vector<int> dursArr{1, 2, 4, 8, 16, 32, 64};
	// the notes of the natural scale in MIDI values
	int midiNotes[7] = {0, 2, 4, 5, 7, 9, 11};
	bool dynamicsRampStarted = false;
	// booleans to determine whether we're writing a chord or not
	//bool chordStarted = false;
	bool firstChordNote = false;

	bool foundArticulation = false;
	// boolean for dynamics, whether it's a mezzo forte or mezzo piano
	bool mezzo = false;
	// index variables for loop so that they are initialized before std::vectors with unknown size
	unsigned i = 0, j = 0, k = 0; //  initialize to avoid compiler warnings
	// then detect any chords, as the size of most vectors equals the number of notes vertically
	// and not single notes within chords
	unsigned numNotesVertical = tokens.size();

	std::map<int, std::pair<int, int>> tupletRatios;
	std::map<int, std::pair<unsigned, unsigned>> tupletStartStop;

	// once we define the number of tokens and vertical notes, we can create the std::vectors with known size
	std::vector<int> durIndexes(tokens.size(), -1);
	std::vector<int> dynamicsIndexes(tokens.size(), -1);
	std::vector<int> midiVels(tokens.size(), 0);
	std::vector<int> midiPitchBendVals(tokens.size(), 0);
	std::vector<int> dursData(tokens.size(), 0);
	std::vector<int> dursDataWithoutSlurs(tokens.size(), 0);
	std::vector<int> midiDursDataWithoutSlurs(tokens.size(), 0);
	// pitch bend values are calculated by the sequencer
	// so here we store the microtones only
	std::vector<int> pitchBendVals(tokens.size(), 0);
	std::vector<int> dotIndexes(tokens.size(), 0);
	std::vector<unsigned> dotsCounter(tokens.size(), 0);
	std::vector<float> dynamicsData(tokens.size(), 0);
	std::vector<float> dynamicsRampData(tokens.size(), 0);
	std::vector<int> slurBeginningsIndexes(tokens.size(), -1);
	std::vector<int> slurEndingsIndexes(tokens.size(), -1);
	std::vector<int> tieIndexes(tokens.size(), -1);
	//std::vector<int> textIndexesLocal(tokens.size(), 0);
	std::vector<int> dursForScore(tokens.size(), 0);
	std::vector<int> dynamicsForScore(tokens.size(), -1);
	std::vector<int> dynamicsForScoreIndexes(tokens.size(), -1);
	std::vector<int> dynamicsRampStart(tokens.size(), 0);
	std::vector<int> dynamicsRampEnd(tokens.size(), 0);
	std::vector<std::pair<unsigned, unsigned>> dynamicsRampIndexes(tokens.size());
	std::vector<int> midiDynamicsRampDurs(tokens.size(), 0);
	std::vector<int> glissandiIndexes(tokens.size(), 0);
	std::vector<uint64_t> glissDursMs(tokens.size(), 0);
	std::vector<int> glissandiIndexesForScore(tokens.size(), 0);
	// the notes that are harmonics (\harmonic or \harm), drawn with diamond noteheads, for every note of every chord
	// in a chord, \harm after a note in the angle brackets is for that note only (e.g. f'' in <d'' f''\harm>4)
	// and after the brackets, as after a note, for all its notes (e.g. <d'' f''>4\harm)
	std::vector<std::vector<int>> harmonicIndexesForScore(tokens.size());
	for (size_t t = 0; t < tokens.size(); t++) {
		const std::string& token = tokens[t];
		auto hasHarmonic = [](const std::string& str) {
			for (size_t c = str.find('\\'); c != std::string::npos; c = str.find('\\', c + 1)) {
				if (isHarmonicWord(str, c + 1)) return true;
			}
			return false;
		};
		size_t numNotes = std::max((size_t)1, tokenizeChord(token).size());
		std::vector<int> flags(numNotes, hasHarmonic(token) ? 1 : 0);
		if (!token.empty() && token[0] == '<') {
			// the closing bracket, which isn't a diminuendo (\>) or an accent (->)
			size_t close = std::string::npos;
			for (size_t c = 1; c < token.size(); c++) {
				if (token[c] == '>' && chordClosesAt(token, c, true)) { close = c; break; }
			}
			if (close != std::string::npos) {
				std::vector<std::string> inside = tokenizeString(token.substr(1, close - 1), " ");
				bool wholeChord = hasHarmonic(token.substr(close + 1));
				if (inside.size() == numNotes) {
					for (size_t n = 0; n < numNotes; n++) flags[n] = (wholeChord || hasHarmonic(inside[n])) ? 1 : 0;
				}
			}
		}
		harmonicIndexesForScore[t] = flags;
	}
	std::vector<int> midiGlissDurs(tokens.size(), 0);
	std::vector<int> dynamicsRampStartForScore(tokens.size(), -1);
	std::vector<int> dynamicsRampEndForScore(tokens.size(), -1);
	std::vector<int> dynamicsRampDirForScore(tokens.size(), -1);
	std::vector<bool> isSlurred (tokens.size(), false);
	std::vector<int> notesCounter(tokens.size(), 0);
	std::vector<int> verticalNotesIndexes(tokens.size()+1, 0); // plus one to easily break out of loops in case of chords
	std::vector<int> beginningOfChords(tokens.size(), 0);
	std::vector<int> endingOfChords(tokens.size(), 0);
	std::vector<unsigned> accidentalIndexes(tokens.size());
	std::vector<unsigned> chordNotesIndexes(tokens.size(), 0);
	std::vector<int> ottavas(tokens.size(), 0);
	std::vector<bool> foundNotes(tokens.size());
	std::vector<bool> isCluster(tokens.size(), false);
	std::vector<int> tempDurs(tokens.size(), 0);
	std::vector<bool> tempDurStored(tokens.size(), false);
	// a duration without a note (e.g. 4 in c'4~ 4) repeats the previous note, with its octave and accidental (see below, after the octaves)
	std::vector<bool> repeatsPrevNote(tokens.size(), false);
	std::vector<bool> isRest(tokens.size(), false); // needed to store durations of rests for rhythm instruments
	// variable to determine which character we start looking at
	// useful in case we start a bar with a chord
	std::vector<unsigned> firstChar(tokens.size(), 0);
	std::vector<unsigned> firstCharOffset(tokens.size(), 1); // this is zeroed in case of a rhythm staff with durations only
	int lastMidiNote = -1, lastNaturalScaleNote = -1; // these are used for tied notes
	// boolean used to set the values to isSlurred std::vector
	bool slurStarted = false;
	bool isLastNoteTied = false;
	bool dynAtFirstNote = false;
	// a counter for the number of notes in each chord
	unsigned index2 = 0; // a variable to index various data
	// create an unpopullated vector of vector of pairs of the notes as MIDI and natural scale
	// after all vectors with known size and all single variables have been created
	std::vector<std::vector<std::pair<int, int>>> notePairs;
	// then iterate over all the tokens and parse them to store the notes
	for (i = 0; i < tokens.size(); i++) {
		melodicToken = tokens[i];
		firstChar.at(i) = 0;
		// first check if the token is a comment so we exit the loop
		if (startsWith(tokens.at(i), "%")) continue;
		// further tokenize the token to detect chords
		std::vector<std::string> subtokens = tokenizeChord(tokens.at(i));
		foundNotes.at(i) = false;
		// the first element of each token is the note
		// so we first check for it in a separate loop
		// and then we check for the rest of the stuff
		for (j = 0; j < subtokens.size(); j++) {
			int subtokenNdx = 0;
			if (j == 0 && subtokens.at(j).at(0) == '\\' && subtokens.at(j).size() > 1 && subtokens.at(j).at(1) == 'c') {
				// store the state of the chord being a cluster for now
				// when we calculate the accidentals and octaves for the current chord, we'll insert the intermediate notes too
				isCluster.at(i) = true;
				subtokenNdx = 2;
			}
			int midiNote = -1, naturalScaleNote = -1; // the second is for the score
			for (k = 0; k < 8; k++) {
				if (subtokens.at(j).at(subtokenNdx) == noteChars[k]) {
					midiNote = -1;
					if (k < 7) {
						midiNote = midiNotes[k];
						// we start one octave below the middle C
						midiNote += 48;
						naturalScaleNote = k;
						if (sharedData.instruments.at(lastInstrumentIndex).isRhythm()) {
							if (j > 0) return std::make_pair(3, "chords are not allowed in rhythm staffs");
							midiNote = 59;
							naturalScaleNote = 6;
						}
					}
					else {
						// the last element of the noteChars array is the rest
						if (j > 0) return std::make_pair(3, "rests can't be included in chords");
						midiNote = naturalScaleNote = -1;
						if (sharedData.instruments.at(lastInstrumentIndex).isRhythm()) {
							isRest.at(i) = true;
						}
					}
				storeNote:
					lastMidiNote = midiNote;
					lastNaturalScaleNote = naturalScaleNote;
					if (j == 0) {
						// create a new std::vector for each single note or a group of notes of a chord
						std::pair p = std::make_pair(midiNote, naturalScaleNote);
						std::vector<std::pair<int, int>> aVector(1, p);
						notePairs.push_back(std::move(aVector));
						chordNotesIndexes.at(i) = 0;
						notesCounter.at(i)++;
						dotIndexes.at(i) = 0;
						glissandiIndexes.at(i) = 0;
						glissandiIndexesForScore.at(i) = 0;
						midiGlissDurs.at(i) = 0;
						midiDynamicsRampDurs.at(i) = 0;
						pitchBendVals.at(i) = 0;
						//textIndexesLocal.at(index2) = 0;
						index2++;
						if (firstChordNote) firstChordNote = false;
					}
					else {
						// if we have a chord, push this note to the current vector
						notePairs.back().push_back(std::make_pair(midiNote, naturalScaleNote));
						// increment the counter of the chord notes
						// so we can set the index for each note in a chord properly
						chordNotesIndexes.at(i)++;
						notesCounter.at(i)++;
					}
					foundNotes.at(i) = true;
					break;
				}
			}
			// a note of a chord after its first one must be a note too (e.g. not x of <c x>4)
			// (a number is left to the error of digits in a chord, below)
			if (j > 0 && k >= 8 && !isdigit((unsigned char)subtokens.at(j).at(subtokenNdx))) {
				const std::string& written = subtokens.at(j);
				size_t end = written.find_first_of("0123456789>");
				return std::make_pair(3, written.substr(0, end) + " is not a note, and a chord has notes, e.g. <c' e' g'>4");
			}
			if (!foundNotes.at(i)) {
				// a duration without a note repeats the previous note, as in LilyPond (e.g. after a tie or a slur), but not after a rest
				if (sharedData.instruments.at(lastInstrumentIndex).isRhythm() || isLastNoteTied || lastMidiNote > -1) {
					// to be able to write a duration without a note, for rhythm staffs
					// we need to check if the first character is a number
					if (subtokens.at(j).size() > 1) {
						if (isdigit(subtokens.at(j).at(0)) && isdigit(subtokens.at(j).at(1))) {
							tempDurs.at(i) = int(((subtokens.at(j).at(0) - 48) * 10) + (subtokens.at(j).at(1)) - 48);
						}
						else if (isdigit(subtokens.at(j).at(0))) {
							tempDurs.at(i) = int(subtokens.at(j).at(0)) - 48;
						}
						else {
							return std::make_pair(3, (std::string)"first character must be a note or a chord opening symbol (<), not \"" + subtokens.at(j).at(0) + (std::string)"\"");
						}
					}
					else if (isdigit(subtokens.at(j).at(0))) {
						tempDurs.at(i) = int(subtokens.at(j).at(0)) - 48;
					}
					else {
						return std::make_pair(3, (std::string)"first character must be a note or a chord opening symbol (<), not \"" + subtokens.at(j).at(0) + (std::string)"\"");
					}
					if (std::find(std::begin(dursArr), std::end(dursArr), tempDurs.at(i)) != std::end(dursArr)) {
						if (!sharedData.instruments.at(lastInstrumentIndex).isRhythm() && lastMidiNote > -1) {
							midiNote = lastMidiNote;
							naturalScaleNote = lastNaturalScaleNote;
							repeatsPrevNote.at(i) = (i > 0);
						}
						else {
							midiNote = 59;
							naturalScaleNote = 6;
						}
						// we need to assign 0 to firstCharOffset which defaults to 1
						// because further down it is added to firstChar
						// but, in this case, we want to check the token from its beginning, index 0
						firstCharOffset.at(i) = 0;
						tempDurStored.at(i) = true;
						if (i == 0) dynAtFirstNote = true;
						goto storeNote;
					}
					else {
						return std::make_pair(3, std::to_string(tempDurs.at(i)) + ": wrong duration");
					}
				}
				else {
					// (a note of a chord after its first one has no < before it, so its first character is at 0, e.g. x of <c x>4)
					const std::string& wrongToken = subtokens.at(j);
					size_t wrongNdx = (subtokenNdx < wrongToken.size() ? subtokenNdx : 0);
					return std::make_pair(3, (std::string)"first character must be a note or a chord opening symbol (<), not \"" + wrongToken.substr(wrongNdx, 1) + (std::string)"\"");
				}
			}
			for (k = 0; k < subtokens.at(j).size(); k++) {
				// if we have a tilde, it means that this note is tide to the next one
				if (subtokens.at(j).at(k) == 126) {
					isLastNoteTied = true;
					break;
				}
			}
		}
	}

	// now run through the entire subtoken to check if we have a character that is forbidden inside a chord
	for (i = 0; i < tokens.size(); i++) {
		melodicToken = tokens[i];
		// here we need to include the angle brackets to make sure we check for invalid characters inside a chord and not outside of it
		std::vector<std::string> subtokens = tokenizeChord(tokens.at(i), true);
		if (subtokens.size() == 1) continue;
		std::vector<char> forbiddenCharsInChord{'(', ')', '-', '.', '\\', '^', '_', '{', '}'};
		bool outsideChord = true;
		for (j = 0; j < subtokens.size(); j++) {
			if (subtokens.at(j).size() == 0) break;
			if (j == 0 && subtokens.at(j).at(0) == '<') outsideChord = false;
			for (k = 0; k < subtokens.at(j).size(); k++) {
				if (j == subtokens.size()-1 && subtokens.at(j).at(k) == '>') {
					outsideChord = true;
					break;
				}
				if (j > 0 && find(forbiddenCharsInChord.begin(), forbiddenCharsInChord.end(), subtokens.at(j).at(k)) != forbiddenCharsInChord.end()) {
					// first check if we have a backslash, in which case we should check if it's actually a dynamic
					if (subtokens.at(j).at(k) == 92) {
						if (k < subtokens.at(j).size()) {
							// compare with "m", "p", "f", "<", ">", and "!"
							if (subtokens.at(j).at(k+1) == char(109) || subtokens.at(j).at(k+1) == char(112) || subtokens.at(j).at(k+1) == char(102) || \
									subtokens.at(j).at(k+1) == char(60) || subtokens.at(j).at(k+1) == char(62) || subtokens.at(j).at(k+1) == char(33)) {
								return std::make_pair(3, "dynamic can't be included within a chord, only outside of it");
							}
							// if we have a cluster, then after the backslash we'll have a 'c', which is permitted
							// and so is a harmonic of a note of the chord (e.g. <d'' f''\harm>4, see harmonicIndexesForScore)
							else if (subtokens.at(j).at(k+1) != 'c' && !isHarmonicWord(subtokens.at(j), k+1)) {
								std::string word = letterWord(subtokens.at(j), k+1);
								if (word.compare(0, 4, "harm") == 0) {
									return std::make_pair(3, "\\" + word + ": unknown command, did you mean \\harm or \\harmonic?");
								}
								return std::make_pair(3, "\\" + word + " can't be included within a chord, only outside of it");
							}
						}
						else {
							return std::make_pair(3, char(subtokens.at(j).at(k)) + (std::string)" can't be included within a chord, only outside of it");
						}
					}
					else {
						return std::make_pair(3, char(subtokens.at(j).at(k)) + (std::string)" can't be included within a chord, only outside of it");
					}
				}
				else if (std::isdigit(subtokens.at(j).at(k))) {
					return std::make_pair(3, "digits can't be included within a chord, only outside of it");
				}
			}
			// stop checking after exiting the chord
			if (outsideChord) break;
		}
	}

	// reset the index
	index2 = 0;

	// now we have enough information to allocate memory for the rest of the vectors
	// but we do it one by one, to allocate the required memory only
	// as each note might be a chord or not
	std::vector<std::vector<int>> midiNotesData;
	for (i = 0; i < notePairs.size(); i++) {
		int value = notePairs.at(i).at(0).first;
		std::vector<int> aVector(1, value);
		midiNotesData.push_back(std::move(aVector));
		for (j = 1; j < notePairs.at(i).size(); j++) {
			midiNotesData.back().push_back(notePairs.at(i).at(j).first);
		}
	}
	std::vector<std::vector<float>> notesData;
	for (i = 0; i < midiNotesData.size(); i++) {
		float value = midiNotesData.at(i).at(0);
		std::vector<float> aVector(1, value);
		notesData.push_back(std::move(aVector));
		for (j = 1; j < midiNotesData.at(i).size(); j++) {
			notesData.back().push_back((float)midiNotesData.at(i).at(j));
		}
	}
	// create a map with unique notes (octave agnostic) as keys and ints as values
	// to determine whether an accidental has already been assigned to a note or not
	std::map<int, int> singleOctaveNotesAccidentals;
	for (i = 0; i < midiNotesData.size(); i++) {
		for (j = 1; j < midiNotesData.at(i).size(); j++) {
			int key = midiNotesData.at(i).at(j) % 12;
			singleOctaveNotesAccidentals[key] = -1;
		}
	}
	std::vector<std::vector<int>> notesForScore;
	for (i = 0; i < notePairs.size(); i++) {
		int value = notePairs.at(i).at(0).second;
		std::vector<int> aVector(1, value);
		notesForScore.push_back(std::move(aVector));
		for (j = 1; j < notePairs.at(i).size(); j++) {
			notesForScore.back().push_back(notePairs.at(i).at(j).second);
		}
	}
	std::vector<std::vector<int>> accidentalsForScore;
	for (i = 0; i < midiNotesData.size(); i++) {
		std::vector<int> aVector(1, -1);
		accidentalsForScore.push_back(std::move(aVector));
		for (j = 1; j < midiNotesData.at(i).size(); j++) {
			accidentalsForScore.back().push_back(-1);
		}
	}
	// the 2D std::vector below is used here only for memory allocation
	// its contents are updated in drawNotes() of the Notes() class
	std::vector<std::vector<int>> naturalSignsNotWrittenForScore;
	for (i = 0; i < midiNotesData.size(); i++) {
		std::vector<int> aVector(1, 0);
		naturalSignsNotWrittenForScore.push_back(std::move(aVector));
		for (j = 1; j < midiNotesData.at(i).size(); j++) {
			naturalSignsNotWrittenForScore.back().push_back(0);
		}
	}
	// the octaves for the score start at 0, and are set further down
	std::vector<std::vector<int>> octavesForScore;
	for (i = 0; i < midiNotesData.size(); i++) {
		if (sharedData.instruments.at(lastInstrumentIndex).isRhythm()) {
			std::vector<int> aVector(1, 1);
			octavesForScore.push_back(std::move(aVector));
		}
		else {
			std::vector<int> aVector(1, 0);
			octavesForScore.push_back(std::move(aVector));
		}
		for (j = 1; j < midiNotesData.at(i).size(); j++) {
			octavesForScore.back().push_back(0);
		}
	}

	// before we move on to the rest of the data, we need to store the texts
	// because this is dynamically allocated memory too
	int textsCounter;
	std::vector<std::vector<int>> textIndexesLocal;
	for (i = 0; i < tokens.size(); i++) {
		melodicToken = tokens[i];
		// check if we have a comment, so we exit the loop
		if (startsWith(tokens.at(i), "%")) break;
		// create an empty entry for every note/chord
		if (textIndexesLocal.size() <= i) {
			textIndexesLocal.push_back({0});
		}
		textsCounter = 0;
		// then check for carrets or underscores
		for (j = 0; j < tokens.at(i).size(); j++) {
			if (j == 0 && isCluster.at(i)) {
				j++;
				continue;
			}
			if (tokens.at(i).at(j) == (94)) {
				if (j > 0) {
					// a carret is also used for articulations, so we must check if the previous character is not a hyphen
					if (tokens.at(i).at(j-1) != '-') {
						if (textsCounter == 0) {
							textIndexesLocal.back().back() = 1;
						}
						else {
							textIndexesLocal.back().push_back(1);
						}
						textsCounter++;
					}
				}
				else {
					if (textsCounter == 0) {
						textIndexesLocal.back().back() = 1;
					}
					else {
						textIndexesLocal.back().push_back(1);
					}
					textsCounter++;
				}
			}
			else if (tokens.at(i).at(j) == 95) {
				if (tokens.at(i).at(j-1) != '-') {
					if (textsCounter == 0) {
						textIndexesLocal.back().back() = -1;
					}
					else {
						textIndexesLocal.back().push_back(-1);
					}
					textsCounter++;
				}
			}
		}
	}
	// once we have sorted out the indexes of the texts, we can sort out the actual texts
	unsigned openQuote, closeQuote;
	std::vector<std::string> texts;
	for (i = 0; i < tokens.size(); i++) {
		melodicToken = tokens[i];
		// again, check if we have a comment, so we exit the loop
		if (startsWith(tokens.at(i), "%")) break;
		for (j = 0; j < tokens.at(i).size(); j++) {
			// ^ or _ for adding text above or below the note
			if ((tokens.at(i).at(j) == char(94)) || (tokens.at(i).at(j) == char(95))) {
				if (j > 0) {
					if (tokens.at(i).at(j-1) == '-') foundArticulation = true;
				}
				if (j >= (tokens.at(i).size()-1) && !foundArticulation) {
					if (tokens.at(i).at(j) == char(94)) {
						return std::make_pair(3, "a carret must be followed by text in quotes");
					}
					else {
						return std::make_pair(3, "an undescore must be followed by text in quotes");
					}
				}
				if (j < tokens.at(i).size()-1) {
					if (tokens.at(i).at(j+1) != char(34) && !foundArticulation) { // "
						if (tokens.at(i).at(j) == char(94)) {
							return std::make_pair(3, "a carret must be followed by a bouble quote sign");
						}
						else {
							return std::make_pair(3, "an underscore must be followed by a bouble quote sign");
						}
					}
				}
				if (!foundArticulation) {
					openQuote = j+2;
					index2 = j+2;
					closeQuote = j+2;
					while (index2 < tokens.at(i).size()) {
						if (tokens.at(i).at(index2) == char(34)) {
							closeQuote = index2;
							break;
						}
						index2++;
					}
					if (closeQuote <= openQuote) {
						return std::make_pair(3, "text must be between two double quote signs");
					}
					texts.push_back(tokens.at(i).substr(openQuote, closeQuote-openQuote));
					//if (tokens.at(i).at(j) == char(94)) {
					//	textIndexesLocal.at(i) = 1;
					//}
					//else if (tokens.at(i).at(j) == char(95)) {
					//	textIndexesLocal.at(i) = -1;
					//}
					j = closeQuote;
				}
			}
		}
		foundArticulation = false;
	}
	// then copy the texts to textsForScore
	std::vector<std::string> textsForScore;
	for (i = 0; i < texts.size(); i++) {
		textsForScore.push_back(texts.at(i));
	}
	// store articulation symbols, as these have to be allocated dynamically too
	int quotesCounter = 0; // so we can ignore anything that is passed as text
	std::vector<std::vector<int>> articulationIndexes;
	for (i = 0; i < tokens.size(); i++) {
		melodicToken = tokens[i];
		foundArticulation = false;
		unsigned firstArticulIndex = 0;
		if (articulationIndexes.size() <= i) {
			articulationIndexes.push_back({0});
		}
		std::vector<std::string> subtokens = tokenizeChord(tokens.at(i));
		for (j = 0; j < subtokens.back().size(); j++) {
			if (int(subtokens.back().at(j)) == 34) {
				quotesCounter++;
			}
			if (quotesCounter > 0) {
				if (quotesCounter >= 2) quotesCounter = 0;
				continue; // if we're inside text, ignore
			}
			if (subtokens.back().at(j) == char(45) && (j > 0 && subtokens.back().at(j-1) != 'o')) { // - for articulation symbols
				if (j >= (subtokens.back().size()-1)) {
					return std::make_pair(3, "a hyphen must be followed by an articulation symbol");
				}
				if (!foundArticulation) {
					firstArticulIndex = j;
				}
				// since the hyphen is used both for indicating the command for articulation
				// but also for the tenuto symbol, we have to iterate through these symbols
				// every two, otherwise, if we write a tenuto, the else if (tokens.at(i).at(j) == char(45)) test
				// will be successful not only for the articulation command, but also for the symbol
				else if ((j - firstArticulIndex) < 2) {
					continue;
				}
				foundArticulation = true;
				int articulChar = char(subtokens.back().at(j+1));
				int articulIndex = 0;
				switch (articulChar) {
					// articulation symbol indexes start from 1 because 0 is reserved for no articulation
					case 94: // ^ for marcato
						articulIndex = 1;
						break;
					case 43: // + for trill
						articulIndex = 2;
						break;
					case 45: // - for tenuto
						articulIndex = 3;
						break;
					case 33: // ! for staccatissimo
						articulIndex = 4;
						break;
					case 62: // > for accent
						articulIndex = 5;
						break;
					case 46: // . for staccato
						articulIndex = 6;
						break;
					case 95: // _ for portando
						articulIndex = 7;
						break;
					default:
						return std::make_pair(3, "unknown articulation symbol");
				}
				if (articulationIndexes.at(i).size() == 1 && articulationIndexes.at(i).at(0) == 0) {
					articulationIndexes.at(i).at(0) = articulIndex;
				}
				else {
					articulationIndexes.at(i).push_back(articulIndex);
				}
				j++;
				continue;
			}
		}
	}
	// copy the articulation indexes with an offset for MIDI
	std::vector<std::vector<int>> midiArticulationVals;
	for (i = 0; i < articulationIndexes.size(); i++) {
		std::vector<int> aVector(1, (articulationIndexes.at(i).at(0) > 0 ? articulationIndexes.at(i).at(0)+9 : 1));
		midiArticulationVals.push_back(std::move(aVector));
		for (j = 1; j < articulationIndexes.at(i).size(); j++) {
			midiArticulationVals.back().push_back(articulationIndexes.at(i).at(j)+9);
		}
	}

	// the tuplets, in the form the score expects them, by their index
	for (size_t t = 0; t < tupletRatiosLocal.size(); t++) {
		tupletRatios[(int)t] = tupletRatiosLocal[t];
		tupletStartStop[(int)t] = std::make_pair((unsigned)tupletRanges[t].first, (unsigned)tupletRanges[t].second);
	}

	// we are now done with dynamically allocating memory, so we can move on to the rest of the data
	// we can now create more variables without worrying about memory

	// the vector below is used later to check if we encounter some unknown character
	std::vector<int> foundAccidentals(tokens.size(), 0);
	float accidental = 0.0;
	// various counters
	unsigned numDurs = 0;
	unsigned numDynamics = 0;
	unsigned dynamicsRampCounter = 0;
	unsigned slursCounter = 0;
	for (i = 0; i < tokens.size(); i++) {
		melodicToken = tokens[i];
		// first check for accidentals, if any
		std::vector<std::string> subtokens = tokenizeChord(tokens.at(i));
		int loopStartNdx = 1;
		for (j = 0; j < subtokens.size(); j++) {
			if (j == 0 && isCluster.at(i)) {
				loopStartNdx = 3;
			}
			bool foundAccidental = false;
			// the first character of a note token is the actual note, so we start from 1 in the loop below
			// unless we have a cluster, in which case we start from 2
			for (k = loopStartNdx; k < subtokens.at(j).size(); k++) {
				if (subtokens.at(j).at(k) == char(101)) { // 101 is "e"
					if (k < subtokens.at(j).size()-1) {
						// if the character after "e" is "s" or "h" we have an accidental
						if (subtokens.at(j).at(k+1) == char(115)) { // 115 is "s"
							accidental -= 1.0; // in which case we subtract one semitone
							foundAccidental = true;
							foundAccidentals.at(i) = 1;
						}
						else if (subtokens.at(j).at(k+1) == char(104)) { // 104 is "h"
							accidental -= 0.5;
							foundAccidental = true;
							foundAccidentals.at(i) = 1;
						}
						else {
							return std::make_pair(3, subtokens.at(j).at(k+1) + (std::string)": unknown accidental character");
						}
					}
					else {
						return std::make_pair(3, "\"e\" must be followed by \"s\" or \"h\"");
					}
				}
				else if (subtokens.at(j).at(k) == char(105)) { // 105 is "i"
					if (k < subtokens.at(j).size()-1) {
						if (subtokens.at(j).at(k+1) == char(115)) { // 115 is "s"
							accidental += 1.0; // in which case we add one semitone
							foundAccidental = true;
							foundAccidentals.at(i) = 1;
						}
						else if (subtokens.at(j).at(k+1) == char(104)) { // 104 is "h"
							accidental += 0.5;
							foundAccidental = true;
							foundAccidentals.at(i) = 1;
						}
						else {
							return std::make_pair(3, subtokens.at(j).at(k+1) + (std::string)": unknown accidental character");
						}
					}
					else {
						return std::make_pair(3, "\"i\" must be followed by \"s\" or \"h\"");
					}
				}
				// we ignore "s" and "h" as we have checked them above
				else if (subtokens.at(j).at(k) == char(115) || subtokens.at(j).at(k) == char(104)) {
					accidentalIndexes.at(i)++;
					continue;
				}
				// when the accidentals characters are over we move on
				else {
					break;
				}
				accidentalIndexes.at(i)++;
			}
			int key = midiNotesData.at(i).at(j) % 12;
			if (foundAccidental) {
				notesData.at(i).at(j) += accidental;
				midiNotesData.at(i).at(j) += (int)accidental;
				// accidentals can go up to a whole tone, which is accidental=2.0
				// but in case it's one and a half tone, one tone is already added above
				// so we need the quarter tone only, which we get with accidental-(int)accidental (0.5 or -0.5)
				// MIDI and SoundFont instruments play it with a pitch bend over 12 semitones up and down (as glissandi, see Sequencer::runGlissando())
				// a pitch bend applies to all notes of a MIDI channel, so in a chord the quarter tone of the last note that has one is played
				float quarterTone = accidental - (int)accidental;
				if (quarterTone != 0) pitchBendVals.at(i) = (int)std::round(quarterTone * 8192.0 / 12.0);
				// store accidentals in the following order with the following indexes
				// 0 - double flat, 1 - one and half flat, 2 - flat, 3 - half flat,
				// 4 - natural, 5 - half sharp, 6 - sharp, 7 - one and half sharp, 8 - double sharp
				// to map the -2 to 2 range of the accidental float variable to a 0 to 8 range
				// we use the map function below
				// this is subtracting the fromLow value (-2) which results in adding 2
				// and mutliplying by the division between the difference between toHigh - toLow and fromHigh - fromLow
				// which again results to 2, since (8 - 0) / (2 - -2) = 8 / 4 = 2
				// a proper mapping function then adds the toLow value, but here it's 0 so we omit it
				int mapped = (accidental + 2) * 2;
				if (singleOctaveNotesAccidentals[key] != mapped) {
					accidentalsForScore.at(i).at(j) = mapped;
				}
				else {
					// display nothing in case this note already has the same accidental
					accidentalsForScore.at(i).at(j) = 9;
				}
				// go back one character because of the last accidentalIndexes.at(i)++ above this if chunk
				accidentalIndexes.at(i)--;
				singleOctaveNotesAccidentals[key] = mapped;
			}
			else {
				accidentalsForScore.at(i).at(j) = singleOctaveNotesAccidentals[key] = -1;
			}
			// a natural (4) is -1 here, so as to not display the natural sign
			// if the natural sign is needed to be displayed, this will be taken care of at the end of the last loop
			// that iterates through the tokens of the string we parse in this function
			if (accidentalsForScore.at(i).at(j) == 4) {
				accidentalsForScore.at(i).at(j) = -1;
			}
			accidental = 0;
		}
	}

	std::vector<int> foundDynamics(tokens.size(), 0);
	std::vector<int> foundOctaves(tokens.size(), 0);
	unsigned beginningOfChordIndex = 0;
	bool tokenInsideChord = false;
	int prevScoreDynamic = -1;
	quotesCounter = 0;
	for (i = 0; i < tokens.size(); i++) {
		melodicToken = tokens[i];
		foundArticulation = false;
		if (beginningOfChords.at(i)) {
			beginningOfChordIndex = i;
			tokenInsideChord = true;
		}
		std::vector<std::string> subtokens = tokenizeChord(tokens.at(i));
		// first check for octaves and ottavas
		for (j = 0; j < subtokens.size(); j++) {
			for (k = 0; k < subtokens.at(j).size(); k++) {
				if (int(subtokens.at(j).at(k)) == 34) {
					quotesCounter++;
				}
				if (quotesCounter > 0) {
					if (quotesCounter >= 2) quotesCounter = 0;
					continue; // if we're inside text, ignore
				}
				if (int(subtokens.at(j).at(k)) == 39) {
					if (!sharedData.instruments.at(lastInstrumentIndex).isRhythm()) {
						notesData.at(i).at(j) += 12;
						midiNotesData.at(i).at(j) += 12;
						octavesForScore.at(i).at(j)++;
					}
					foundOctaves.at(i) = 1;
				}
				else if (int(subtokens.at(j).at(k)) == 44) {
					if (!sharedData.instruments.at(lastInstrumentIndex).isRhythm()) {
						notesData.at(i).at(j) -= 12;
						midiNotesData.at(i).at(j) -= 12;
						octavesForScore.at(i).at(j)--;
					}
					foundOctaves.at(i) = 1;
				}
				else if (subtokens.at(j).at(k) == 'o' && k + 1 < subtokens.at(j).size() &&
						(isdigit(subtokens.at(j).at(k+1)) || (subtokens.at(j).at(k+1) == '-' && k + 2 < subtokens.at(j).size() && isdigit(subtokens.at(j).at(k+2))))) {
					// an ottava written straight after a note (e.g. c'o1) is not part of LiveLily any more
					return std::make_pair(3, "an ottava must be written with \\ottava before the notes it applies to, e.g. \\ottava 1 c'4");
				}
			}
		}
		ottavas.at(i) = noteOttavas.at(i);
		// a duration without a note gets the pitch of the previous note (the last note of a chord), with its octave, accidental, and quarter tone
		// its accidental is not shown again, and the octave of the score is taken before the ottava of the previous note is applied
		// as the ottava of this note is applied below
		if (repeatsPrevNote.at(i) && !midiNotesData.at(i-1).empty() && midiNotesData.at(i-1).back() > -1) {
			midiNotesData.at(i).at(0) = midiNotesData.at(i-1).back();
			notesData.at(i).at(0) = notesData.at(i-1).back();
			notesForScore.at(i).at(0) = notesForScore.at(i-1).back();
			octavesForScore.at(i).at(0) = octavesForScore.at(i-1).back() + ottavas.at(i-1);
			pitchBendVals.at(i) = pitchBendVals.at(i-1);
		}
		// then check for the rest of the characters
		// we don't check inside chords, as the characters we look for in this loop
		// are not permitted inside chords, so we check only at the last chord note
		int digitsCounter = 0; // needed to store two-digit durations
		for (j = 0; j < subtokens.back().size(); j++) {
			if (int(subtokens.back().at(j)) == 34) {
				quotesCounter++;
			}
			if (quotesCounter > 0) {
				if (quotesCounter >= 2) quotesCounter = 0;
				continue; // if we're inside text, ignore
			}
			if (subtokens.back().at(j) == '/') {
				// a tuplet written straight after a note (e.g. c8/3/2) is not part of LiveLily any more
				return std::make_pair(3, "a tuplet must be written with \\tuplet and its notes in curly brackets, e.g. \\tuplet 3/2 { c8 d e }");
			}
			if (isdigit(subtokens.back().at(j))) {
				// make sure this is not a digit after a hyphen (an articulation)
				// in rhythm staffs, notes can be written with a note and a duration (e.g. b16), or with a duration only (e.g. 16)
				// a duration only has already been stored (see tempDurStored above, where the first character is checked), so it is not read again here
				if (j > 0 && subtokens.back().at(j-1) != '-' && !tempDurStored.at(i)) {
					// assemble the value from its ASCII characters
					tempDurs.at(i) = tempDurs.at(i) * 10 + int(subtokens.back().at(j)) - 48;
					if (i == 0) {
						dynAtFirstNote = true;
					}
					if (i > 0 && !tokenInsideChord && !dynAtFirstNote) {
						// (the cause is the first note, which has no duration, not the note whose duration is read)
						if (errorCause.empty()) errorCause = tokens[0];
						return std::make_pair(3, "first note doesn't have a duration");
					}
					// make sure there are no digits after this one, in case this is the first digit encountered
					if (!(j < subtokens.back().size() - 1 && digitsCounter == 0 && isdigit(subtokens.back().at(j+1)))) {
						tempDurStored.at(i) = true;
					}
					// count the digits of the duration, otherwise the first digit of a two-digit duration is taken as the whole duration (16 becomes 1)
					digitsCounter++;
				}
			}
			else if (subtokens.back().at(j) == char(92)) { // back slash
				index2 = j;
				int dynamic = 0;
				bool foundDynamicLocal = false;
				bool foundGlissandoLocal = false;
				bool foundHarmonicLocal = false;
				if (index2 > (subtokens.back().size()-1)) {
					return std::make_pair(3, "a backslash must be followed by a command");
				}
				// loop till you find all dynamics or other commands
				while (index2 < subtokens.back().size()) {
					if (index2+1 == subtokens.back().size()) {
						goto foundDynamicTest;
					}
					if (subtokens.back().at(index2+1) == char(102)) { // f for forte
						if (mezzo) {
							dynamic++;
							mezzo = false;
						}
						else {
							dynamic += 3;
						}
						dynamicsIndexes.at(i) = i;
						dynamicsForScoreIndexes.at(i) = i;
						if (dynamicsRampStarted) {
							dynamicsRampStarted = false;
							dynamicsRampEnd.at(i) = i;
							dynamicsRampEndForScore.at(i) = i;
							dynamicsRampIndexes.at(dynamicsRampCounter-1).second = i;
							if (dynamicsRampStart.at(i) == dynamicsRampEnd.at(i)) {
								std::pair<int, std::string> p = std::make_pair(3, "can't start and end a crescendo/diminuendo on the same note");
								return p;
							}
						}
						foundDynamics.at(i) = 1;
						foundDynamicLocal = true;
					}
					else if (subtokens.back().at(index2+1) == char(112)) { // p for piano
						if (mezzo) {
							dynamic--;
							mezzo = false;
						}
						else {
							dynamic -= 3;
						}
						dynamicsIndexes.at(i) = i;
						dynamicsForScoreIndexes.at(i) = i;
						if (dynamicsRampStarted) {
							dynamicsRampStarted = false;
							dynamicsRampEnd.at(i) = i;
							dynamicsRampEndForScore.at(i) = i;
							dynamicsRampIndexes.at(dynamicsRampCounter-1).second = i;
							if (dynamicsRampStart.at(i) == dynamicsRampEnd.at(i)) {
								std::pair<int, std::string> p = std::make_pair(3, "can't start and end a crescendo/diminuendo on the same note");
								return p;
							}
						}
						foundDynamics.at(i) = 1;
						foundDynamicLocal = true;
					}
					else if (subtokens.back().at(index2+1) == char(109)) { // m for mezzo
						mezzo = true;
					}
					else if (subtokens.back().at(index2+1) == char(60)) { // <
						// a crescendo or diminuendo that starts while another one is open ends the open one
						// (e.g. c4\\> d4 e4\\< f4 g4\\!), as if a \\! was written before it
						if (dynamicsRampStarted) {
							if (dynamicsRampStart.at(i) == (int)i) {
								return std::make_pair(3, "can't start and end a crescendo/diminuendo on the same note");
							}
							dynamicsRampEnd.at(i) = i;
							dynamicsRampEndForScore.at(i) = i;
							dynamicsRampIndexes.at(dynamicsRampCounter-1).second = i;
							dynamicsRampStarted = false;
						}
						dynamicsRampStarted = true;
						dynamicsRampStart.at(i) = i;
						dynamicsRampStartForScore.at(i) = i;
						dynamicsRampDirForScore.at(i) = 1;
						dynamicsRampIndexes.at(dynamicsRampCounter).first = i;
						dynamicsRampCounter++;
					}
					else if (subtokens.back().at(index2+1) == char(62)) { // >
						// a crescendo or diminuendo that starts while another one is open ends the open one
						// (e.g. c4\\> d4 e4\\< f4 g4\\!), as if a \\! was written before it
						if (dynamicsRampStarted) {
							if (dynamicsRampStart.at(i) == (int)i) {
								return std::make_pair(3, "can't start and end a crescendo/diminuendo on the same note");
							}
							dynamicsRampEnd.at(i) = i;
							dynamicsRampEndForScore.at(i) = i;
							dynamicsRampIndexes.at(dynamicsRampCounter-1).second = i;
							dynamicsRampStarted = false;
						}
						dynamicsRampStarted = true;
						dynamicsRampStart.at(i) = i;
						dynamicsRampStartForScore.at(i) = i;
						dynamicsRampDirForScore.at(i) = 0;
						dynamicsRampIndexes.at(dynamicsRampCounter).first = i;
						dynamicsRampCounter++;
					}
					else if (subtokens.back().at(index2+1) == char(33)) { // exclamation mark
						if (dynamicsRampStarted) {
							dynamicsRampStarted = false;
							dynamicsRampEnd.at(i) = i;
							dynamicsRampEndForScore.at(i) = i;
							dynamicsRampIndexes.at(dynamicsRampCounter-1).second = i;
							if (dynamicsRampStart.at(i) == dynamicsRampEnd.at(i)) {
								std::pair<int, std::string> p = std::make_pair(3, "can't start and end a crescendo/diminuendo on the same note");
								return p;
							}
						}
						else {
							return std::make_pair(3, "no crescendo or diminuendo initiated");
						}
					}
					else if (subtokens.back().at(index2+1) == char(103)) { // g for gliss
						if ((subtokens.back().substr(index2+1,5).compare("gliss") == 0) ||
								(subtokens.back().substr(index2+1,9).compare("glissando") == 0)) {
							glissandiIndexes.at(i) = 1;
							glissandiIndexesForScore.at(i) = 1;
							foundGlissandoLocal = true;
						}
					}
					else if (subtokens.back().at(index2+1) == char(104)) { // h for harmonic (e.g. c''4\harm), drawn with a diamond notehead
						// which notes are harmonics is found above (see harmonicIndexesForScore), as in a chord it depends on where it is written
						// the whole word, so that a word that only starts with it (e.g. \harmful) is an error
						std::string word = letterWord(subtokens.back(), index2+1);
						if (!isHarmonicWord(subtokens.back(), index2+1)) {
							return std::make_pair(3, "\\" + word + ": unknown command, did you mean \\harm or \\harmonic?");
						}
						foundHarmonicLocal = true;
						// past its name, so that what follows it (e.g. a dynamic, c''4\harm\f) is read after it
						index2 += word.size() - 1;
					}
					else {
					foundDynamicTest:
						if (foundDynamicLocal) {
							// dynamics are stored like this:
							// ppp = -9, pp = -6, p = -3, mp = -1, mf = 1, f = 3, ff = 6, fff = 9
							// so to std::map this range to 82-100 (dB) we must first add 9 (subtract -9)
							// multiply by 1 (100 - 82) / (9 - (-9)) = 18 / 18
							// so we actually omit this multiplication
							// and add 82 (the lowest value)
							if (dynamic < -9) dynamic = -9;
							else if (dynamic > 9) dynamic = 9;
							// convert this value to an index for dynamics symbols for the score
							int dynamicForScore = std::distance(scoreDynamics.begin(), std::find(scoreDynamics.begin(), scoreDynamics.end(), dynamic));
							// and get the std::mapped values to MIDI velocities and divide by 127 to normalize to 1
							dynamicsData.at(i) = (float)mappedScoreDynamics[dynamic] / 127.0;
							if (dynamicForScore != prevScoreDynamic) {
								dynamicsForScore.at(i) = dynamicForScore;
								prevScoreDynamic = dynamicForScore;
							}
							else {
								// if it's the same dynamic, we must invalidate this index
								dynamicsForScoreIndexes.at(i) = -1;
							}
							numDynamics++;
							// to get the dynamics in MIDI velocity values, we map ppp to 16, and fff to 127
							// based on this website https://hedsounds.blogspot.com/p/midi-velocity-db-dynamics-db-and.html
							// first find the index of the dynamic value in the array {-9, -6, -3, -1, 1, 3, 6, 9}
							int midiVelIndex = std::distance(dynsArr, std::find(dynsArr, dynsArr+8, dynamic));
							midiVels.at(i) = (midiVelIndex+1)*MIDIVELSTEP;
							if (midiVels.at(i) > 127) midiVels.at(i) = 127;
						}
						// if we haven't found a dynamic and the ramp vectors are empty
						// it means that we have received some unknown character
						else if (dynamicsRampCounter == 0 && !foundGlissandoLocal && !foundHarmonicLocal) {
							return std::make_pair(3, tokens.at(i).at(index2+1) + (std::string)": unknown character");
						}
						break;
					}
					index2++;
				}
				j = index2;
			}

			// . for dotted note, which is also used for staccato, hence the second test against 45 (hyphen)
			else if (subtokens.back().at(j) == char(46) && subtokens.back().at(j-1) != char(45)) {
				dotIndexes.at(i) = 1;
				dotsCounter.at(i)++;
			}

			else if (subtokens.back().at(j) == char(40)) { // ( for beginning of slur
				slurStarted = true;
				slurBeginningsIndexes.at(i) = i;
				//slurIndexes.at(i).first = i;
				slursCounter++;
			}

			else if (subtokens.back().at(j) == char(41)) { // ) for end of slur
				slurStarted = false;
				slurEndingsIndexes.at(i) = i;
				//slurIndexes.at(i).second = i;
			}

			else if (subtokens.back().at(j) == char(126)) { // ~ for tie
				tieIndexes.at(i) = i;
			}

			// check for _ or ^ and make sure that the previous character is not -
			// of that the next is a quote
			else if ((int(subtokens.back().at(j)) == 94 || int(subtokens.back().at(j)) == 95) && int(subtokens.back().at(j-1)) != 45) {
				if (textIndexesLocal.at(i).at(0) == 0) {
					return std::make_pair(3, (std::string)"stray " + subtokens.back().at(j));
				}
				if (subtokens.back().size() < j+3) {
					return std::make_pair(3, "incorrect text notation");
				}
				if (int(subtokens.back().at(j+1)) != 34) {
					return std::make_pair(3, "a text symbol must be followed by quote signs");
				}
			}
		}
		// add the extracted octave with \ottava
		for (j = 0; j <= chordNotesIndexes.at(i); j++) {
			octavesForScore.at(i).at(j) -= ottavas.at(i);
		}
		// store durations at the end of each token only if tempDur is greater than 0
		if (tempDurs.at(i) > 0) {
			if (std::find(std::begin(dursArr), std::end(dursArr), tempDurs.at(i)) == std::end(dursArr)) {
				return std::make_pair(3, std::to_string(tempDurs.at(i)) + " is not a valid duration");
			}
			dursData.at(i) = tempDurs.at(i);
			durIndexes.at(i) = i;
			numDurs++;
			if (tokenInsideChord) {
				for (unsigned k = beginningOfChordIndex; k < i; k++) {
					dursData.at(k) = tempDurs.at(i);
				}
			}
		}
		if (endingOfChords.at(i)) {
			tokenInsideChord = false;
		}
		// once done parsing everything, check if we need to change an accidental by placing the natural sign
		// in case the same note has already been used in this bar with an accidental and now without
		int thisNote = notesForScore.at(i).at(chordNotesIndexes.at(i));
		int thisOctave = octavesForScore.at(i).at(chordNotesIndexes.at(i));
		// do a reverse loop to see if the last same note had its accidental corrected
		bool foundSameNote = false;
		// use ints instead of j (we are inside a loop using i) because j is unsigned
		// and a backwards loop won't work as it will wrap around instead of going below 0
		// a repeated note (a duration without a note) doesn't show an accidental, and is skipped when looking for the last same note
		// so that a natural sign after it refers to the note it repeats
		if (accidentalsForScore.at(i).at(chordNotesIndexes.at(i)) == -1 && !repeatsPrevNote.at(i)) {
			for (int k = (int)i-1; k >= 0; k--) {
				if (repeatsPrevNote.at(k)) continue;
				for (int l = (int)notesForScore.at(k).size()-1; l >= 0; l--) {
					if (notesForScore.at(k).at(l) == thisNote && ((correctOnSameOctaveOnly && octavesForScore.at(k).at(l) == thisOctave) || !correctOnSameOctaveOnly)) {
						if (accidentalsForScore.at(k).at(l) > -1 && accidentalsForScore.at(k).at(l) != 4) {
							accidentalsForScore.at(i).at(chordNotesIndexes.at(i)) = 4;
							foundSameNote = true;
						}
						else {
							accidentalsForScore.at(i).at(chordNotesIndexes.at(i)) = -1;
							foundSameNote = true;
						}
						break;
					}
				}
				if (foundSameNote) break;
			}
			if (!foundSameNote) accidentalsForScore.at(i).at(chordNotesIndexes.at(i)) = -1;
		}
		if (slurStarted) {
			isSlurred.at(i) = true;
		}
	}
	// a line that stops a slur before starting one is inside a slur from the previous bar until that stop
	// so the notes before the stop are slurred too (the note of the stop isn't, as it is the last note of the slur)
	for (size_t s = 0; s < slurEndingsIndexes.size(); s++) {
		if (slurBeginningsIndexes.at(s) > -1 && slurEndingsIndexes.at(s) == -1) break;
		if (slurEndingsIndexes.at(s) > -1) {
			for (size_t n = 0; n < s && n < isSlurred.size(); n++) isSlurred.at(n) = true;
			break;
		}
	}

	if (dynamicsRampStarted) {
		dynamicsRampIndexes.at(dynamicsRampCounter-1).second = i - 1;
		dynamicsRampEnd.back() = i - 1;
		dynamicsRampEndForScore.back() = i - 1;
	}

	// check if there are any unmatched quote signs
	if (quotesCounter > 0) {
		return std::make_pair(3, "unmatched quote sign");
	}

	// once all elements have been parsed we can determine whether we're fine to go on
	for (i = 0; i < tokens.size(); i++) {
		melodicToken = tokens[i];
		if (!foundNotes.at(i) && !foundDynamics.at(i) && !foundAccidentals.at(i) && !foundOctaves.at(i)) {
			return std::make_pair(3, tokens.at(i) + (std::string)": unknown token");
		}
	}

	if (numDurs == 0) {
		return std::make_pair(3, "no durations added");
	}

	// fill in possible empty slots of durations
	// a token without a duration takes the duration of the previous token, with its dots (e.g. the r in 16. r is a dotted 16th)
	// so the first token must have a duration of its own (e.g. r 4 is a rest without a duration and a note of a quarter, not a quarter rest)
	if (!tokens.empty() && durIndexes.at(0) != 0) {
		if (errorCause.empty()) errorCause = tokens.at(0);
		return std::make_pair(3, tokens.at(0) + ": the first note doesn't have a duration");
	}
	for (i = 0; i < tokens.size(); i++) {
		melodicToken = tokens[i];
		if ((int)i != durIndexes.at(i)) {
			dursData.at(i) = dursData.at(i-1);
			if (dotsCounter.at(i) == 0) {
				dotIndexes.at(i) = dotIndexes.at(i-1);
				dotsCounter.at(i) = dotsCounter.at(i-1);
			}
		}
	}

	// fill in possible empty slots of dynamics
	if (numDynamics == 0) {
		for (i = 0; i < tokens.size(); i++) {
		melodicToken = tokens[i];
			// if this is not the very first bar get the last value of the previous bar
			int prevBar = getPrevBarIndex();
			Instrument& prevInst = sharedData.instruments.at(lastInstrumentIndex);
			if (prevBar >= 0 && prevInst.dynamics.count(prevBar) && !prevInst.dynamics.at(prevBar).empty() &&
					prevInst.midiVels.count(prevBar) && !prevInst.midiVels.at(prevBar).empty()) {
				// get the last stored dynamic
				dynamicsData.at(i) = sharedData.instruments.at(lastInstrumentIndex).dynamics.at(prevBar).back();
				// do the same for the MIDI velocities
				midiVels.at(i) = sharedData.instruments.at(lastInstrumentIndex).midiVels.at(prevBar).back();
			}
			else {
				// fill in a default value of halfway from min to max dB
				dynamicsData.at(i) = (float)mappedScoreDynamics[0] / 127.0;
				// calculate half way between mp and mf in MIDI velocity
				midiVels.at(i) = ((128 - MIDIVELSTEP) / 2) + MIDIVELSTEP;
			}
		}
	}
	else {
		for (i = 0; i < tokens.size(); i++) {
		melodicToken = tokens[i];
			// if a dynamic has not been stored, fill in the last
			// stored dynamic in this empty slot
			if ((int)i != dynamicsIndexes.at(i)) {
				// we don't want to add data for the score, only for the sequencer
				if (i > 0) {
					dynamicsData.at(i) =  dynamicsData.at(i-1);
					midiVels.at(i) = midiVels.at(i-1);
				}
				else {
					// fill in a default value of halfway from min to max dB
					dynamicsData.at(i) = (float)mappedScoreDynamics[0] / 127.0;
					// calculate half way between mp and mf in MIDI velocity
					midiVels.at(i) = ((128 - MIDIVELSTEP) / 2) + MIDIVELSTEP;
				}
			}
		}
	}

	// a crescendo or diminuendo that is left open at the end of the bar goes on to the first note of the bar that comes next
	// which is known only when the bar is played, so the sequencer calculates its dynamics (see Sequencer::noteDynamics())
	// and its notes keep the dynamic of its start here
	std::pair<int, int> openDynamicsRamp = std::make_pair(-1, -1);
	if (dynamicsRampStarted && dynamicsRampCounter > 0) {
		int rampStart = (int)dynamicsRampIndexes.at(dynamicsRampCounter-1).first;
		openDynamicsRamp = std::make_pair(rampStart, dynamicsRampDirForScore.at(rampStart));
	}
	// correct dynamics in case of crescendi or decrescendi
	for (i = 0; i < dynamicsRampCounter; i++) {
		if (dynamicsRampStarted && i == dynamicsRampCounter - 1) continue;
		unsigned startNdx = dynamicsRampIndexes.at(i).first;
		unsigned endNdx = dynamicsRampIndexes.at(i).second;
		// check if any crescendi/diminuendi are left hanging
		int numSteps = endNdx - startNdx;
		float valsDiff = dynamicsData.at(endNdx) - dynamicsData.at(startNdx);
		// if a crescendo/diminuendo has not been explicitly defined (either left hanging or ended with an exclamation mark)
		// then we add or subtract the next dynamic from the one where the crescendo/diminuendo starts to the closing of the ramp
		// we get this value by multiplying by 127 to get back to the MIDI range, then add MIDIVELSTEP (defined in session.h), which is one dynamics step
		// set the sign for this one step (see the contiuation of this comment) and then divide by 127
		// to bring it back to a range between 0 and 1
		// to determine whether we need to add or subtract, we use dynamicsRampDirForScore
		// this is 1 for crescendo and 0 for diminuendo (-1 for nothing)
		// to get a 1 or a -1, depending on the dynamics direction, we multiply by 2 and subtract 1
		if (valsDiff == 0) {
			dynamicsData.at(endNdx) += ((float)(MIDIVELSTEP * ((dynamicsRampDirForScore.at(startNdx) * 2) - 1)) / 127.0);
			valsDiff = dynamicsData.at(endNdx) - dynamicsData.at(startNdx);
		}
		int midiVelsDiff = midiVels.at(endNdx) - midiVels.at(startNdx);
		float step = valsDiff / std::max(numSteps, 1);
		int midiVelsStep = midiVelsDiff / std::max(numSteps, 1);
		index2 = 1;
		for (j = startNdx+1; j < endNdx; j++) {
			dynamicsData.at(j) += (step * (float)index2);
			midiVels.at(j) += (midiVelsStep * index2);
			index2++;
		}
	}
	// store the next dynamic in case of the dynamics ramps
	// replace all values within a ramp with the dynamic value of the next index
	for (i = 0; i < dynamicsRampCounter; i++) {
		for (j = dynamicsRampIndexes.at(i).first; j < dynamicsRampIndexes.at(i).second; j++) {
			// if a ramp ends at the end of the bar without setting a new dynamic
			// go back to the pre-last dynamic
			if (j == notesData.size()-1) {
				// if there's only one ramp in the bar store the first dynamic
				if (i == 0) {
					dynamicsRampData.at(j) = dynamicsData.at(0);
				}
				else {
					dynamicsRampData.at(j) = dynamicsData.at(dynamicsRampIndexes.at(i-1).first);
				}
			}
			// otherwise store the next dynamic so that the receiving program
			// ramps from its current dynamic to the next one in the duration
			// of the current note (retrieved by the sharedData.durs std::vector)
			else {
				dynamicsRampData.at(j) = dynamicsData.at(j+1);
			}
		}
	}
	// get the tempo of the minimum duration
	// barIndex has been defined at the beginning of parseMelodicLine() after done expanding commands
	if (sharedData.numerator.find(barIndex) == sharedData.numerator.end()) {
		sharedData.numerator.at(barIndex) = sharedData.denominator.at(barIndex) = 4;
	}
	int dursAccum = 0;
	int scoreDur; // durations for score should not be affected by tuplet calculations
	int halfDur; // for halving for every dot
	// the duration of a note in a tuplet is multiplied by the ratio of every tuplet it is in (e.g. by 2/3 in a 3/2 tuplet)
	// these durations are not whole numbers (e.g. a triplet eighth is 32 * 2 / 3), so they are accumulated exactly
	// as fractions with a common denominator, and every note gets the difference between the rounded accumulated durations
	// this way, every tuplet and the whole bar add up exactly, with tuplets nested to any depth
	std::vector<int64_t> tupletFactorNum(tokens.size(), 1);
	std::vector<int64_t> tupletFactorDen(tokens.size(), 1);
	for (size_t t = 0; t < tupletRatiosLocal.size(); t++) {
		for (int n = tupletRanges[t].first; n <= tupletRanges[t].second; n++) {
			tupletFactorNum.at(n) *= tupletRatiosLocal[t].second;
			tupletFactorDen.at(n) *= tupletRatiosLocal[t].first;
		}
	}
	int64_t commonDen = 1;
	for (int64_t den : tupletFactorDen) {
		commonDen = std::lcm(commonDen, den);
		if (commonDen > ((int64_t)1 << 40)) {
			return std::make_pair(3, "tuplets are nested too deeply");
		}
	}
	int64_t exactAccum = 0; // in units of 1/commonDen of the minimum duration
	int64_t roundedAccum = 0;
	// convert durations to number of beats with respect to minimum duration
	// a beam connects notes of an eighth or shorter (the written durations, before they are turned to ticks below)
	for (const std::pair<int, int>& beam : beamRanges) {
		for (int n = beam.first; n <= beam.second; n++) {
			if (dursData.at(n) < 8) {
				if (errorCause.empty()) errorCause = tokens.at(n);
				return std::make_pair(3, "a beam connects notes of an eighth or shorter, not " + tokens.at(n));
			}
		}
	}
	for (i = 0; i < tokens.size(); i++) {
		melodicToken = tokens[i];
		dursData.at(i) = MINDUR / dursData.at(i);
		halfDur = dursData.at(i) / 2;
		if (dotIndexes.at(i) == 1) {
			for (j = 0; j < dotsCounter.at(i); j++) {
				dursData.at(i) += halfDur;
				halfDur /= 2;
			}
		}
		scoreDur = dursData.at(i);
		exactAccum += (int64_t)dursData.at(i) * tupletFactorNum.at(i) * (commonDen / tupletFactorDen.at(i));
		int64_t rounded = (exactAccum + commonDen / 2) / commonDen;
		dursData.at(i) = (int)(rounded - roundedAccum);
		roundedAccum = rounded;
		dursAccum += dursData.at(i);
		dursForScore.at(i) = scoreDur;
		dursDataWithoutSlurs.at(i) = dursData.at(i);
	}
	// if all we have is "r1", then it's a tacet, otherwise, we need to check the durations sum
	if (!(tokens.size() == 1 && tokens.at(0).compare("r1") == 0)) {
		// if it's the first bar, it can be incomplete, but it's name must be "0"
		if (dursAccum < sharedData.numBeats.at(barIndex)) {
			if (sharedData.barsOrdered[barIndex].compare("\\0") == 0) {
				if (numInstsParsed == 0) {
					sharedData.numBeats.at(barIndex) = dursAccum;
					sharedData.numerator.at(barIndex) = (MINDUR / dursAccum) / sharedData.denominator.at(barIndex);
				}
				else if (sharedData.numBeats.at(barIndex) != dursAccum) {
					return std::make_pair(3, "durations sum is not equal between all instruments");
				}
			}
			else {
				return std::make_pair(3, "durations sum is less than bar duration");
			}
		}
		if (dursAccum > sharedData.numBeats.at(barIndex)) {
			return std::make_pair(3, "durations sum is greater than bar duration");
		}
	}

	// check if a chord is a cluster and insert all intermediate notes
	// in semitones, or in quarter tones with \cluster.microtones on, which sound with the MIDI note below them, bent up a quarter tone
	// (see Sequencer::sendChordBends()), and the notes of Pyo and OSC as they are
	for (size_t i = 0; i < tokens.size(); i++) {
		if (isCluster.at(i)) {
			// clusters are defined by two notes only
			// if more have been provided by the user, this error has already been checked
			// in the parseCommands() function
			// a cluster whose two ends are the same note (e.g. <e' e'>) is that note alone
			if (notesData[i].size() == 2 && notesData[i][0] == notesData[i][1]) {
				notesData.at(i).pop_back();
				midiNotesData.at(i).pop_back();
				continue;
			}
			if (clusterMicrotones) {
				float from = notesData[i][0], to = notesData[i][1];
				float step = (to >= from ? 0.5f : -0.5f);
				// the notes between the two ends, on the quarter tones (the ends can be quarter tones themselves, e.g. cih')
				float first = (step > 0 ? std::floor(from * 2.0f) / 2.0f + step : std::ceil(from * 2.0f) / 2.0f + step);
				size_t at = 1;
				for (float note = first; (step > 0 ? note < to : note > to); note += step) {
					notesData.at(i).insert(notesData.at(i).begin() + at, note);
					midiNotesData.at(i).insert(midiNotesData.at(i).begin() + at, (int)std::floor(note));
					at++;
				}
				continue;
			}
			int noteDiff = midiNotesData[i][1] - midiNotesData[i][0];
			if (noteDiff > 0) noteDiff--;
			else noteDiff++;
			for (int j = 0; j < abs(noteDiff); j++) {
				int sign = 1;
				if (noteDiff < 0) sign = -1;
				notesData.at(i).insert(notesData.at(i).begin()+1+j, notesData.at(i).at(0)+(j*sign)+sign);
				midiNotesData.at(i).insert(midiNotesData.at(i).begin()+1+j, midiNotesData.at(i).at(0)+(j*sign)+sign);
			}
		}
	}

	// determine the duration of possible glissandi in ms
	for (size_t i = 0; i < glissandiIndexes.size(); i++) {
		if (glissandiIndexes.at(i) == 1) {
			glissDursMs.at(i) = (uint64_t)((double)dursData.at(i) * (sharedData.tempo[barIndex]));
		}
	}

	// now we can create a vector of pairs with the indexes of the slurs
	// every slur is a pair of its start and stop notes, in the order they appear
	// a stop before any start belongs to a slur from the previous bar (-1 for its start), and a start without a stop goes on to the next bar
	// a note can stop a slur and start the next one (e.g. c'4)( ), in which case the stop comes first
	std::vector<std::pair<int, int>> slurIndexes;
	bool slurOpen = false;
	for (i = 0; i < numNotesVertical; i++) {
		if (slurEndingsIndexes.at(i) > -1) {
			if (slurOpen) slurIndexes.back().second = slurEndingsIndexes.at(i);
			else slurIndexes.push_back(std::make_pair(-1, slurEndingsIndexes.at(i)));
			slurOpen = false;
		}
		if (slurBeginningsIndexes.at(i) > -1) {
			slurIndexes.push_back(std::make_pair(slurBeginningsIndexes.at(i), -1));
			slurOpen = true;
		}
	}
	// a bar without slurs has one pair of -1s, as the score expects at least one (see Notes::storeSlurCoords())
	if (slurIndexes.empty()) slurIndexes.push_back(std::make_pair(-1, -1));

	// once the melodic line has been parsed, we can insert the new data to the maps of the Instrument object
	std::map<std::string, int>::iterator it = sharedData.instrumentIndexes.find(lastInstrument);
	if (it == sharedData.instrumentIndexes.end()) {
		return std::make_pair(3, "instrument does not exist");
	}
	int thisInstIndex = it->second;
	// the notes sound as written, with a transposition that only the score shows (see above)
	if (transposition != 0) {
		for (std::vector<float>& chord : notesData) for (float& note : chord) if (note >= 0) note -= (float)transposition;
		for (std::vector<int>& chord : midiNotesData) for (int& note : chord) if (note >= 0) note -= transposition;
	}
	sharedData.instruments.at(thisInstIndex).notes[barIndex] = std::move(notesData);
	sharedData.instruments.at(thisInstIndex).midiNotes[barIndex] = std::move(midiNotesData);
	sharedData.instruments.at(thisInstIndex).durs[barIndex] = std::move(dursData);
	sharedData.instruments.at(thisInstIndex).dursWithoutSlurs[barIndex] = std::move(dursDataWithoutSlurs);
	sharedData.instruments.at(thisInstIndex).midiDursWithoutSlurs[barIndex] = std::move(midiDursDataWithoutSlurs);
	sharedData.instruments.at(thisInstIndex).dynamics[barIndex] = std::move(dynamicsData);
	sharedData.instruments.at(thisInstIndex).midiVels[barIndex] = std::move(midiVels);
	sharedData.instruments.at(thisInstIndex).pitchBendVals[barIndex] = std::move(pitchBendVals);
	sharedData.instruments.at(thisInstIndex).dynamicsRamps[barIndex] = std::move(dynamicsRampData);
	sharedData.instruments.at(thisInstIndex).openDynamicsRamp[barIndex] = openDynamicsRamp;
	sharedData.instruments.at(thisInstIndex).glissandi[barIndex] = std::move(glissandiIndexes);
	sharedData.instruments.at(thisInstIndex).glissDursMs[barIndex] = std::move(glissDursMs);
	sharedData.instruments.at(thisInstIndex).midiGlissDurs[barIndex] = std::move(midiGlissDurs);
	sharedData.instruments.at(thisInstIndex).midiDynamicsRampDurs[barIndex] = std::move(midiDynamicsRampDurs);
	sharedData.instruments.at(thisInstIndex).articulations[barIndex] = std::move(articulationIndexes);
	sharedData.instruments.at(thisInstIndex).midiArticulationVals[barIndex] = std::move(midiArticulationVals);
	sharedData.instruments.at(thisInstIndex).isSlurred[barIndex] = std::move(isSlurred);
	sharedData.instruments.at(thisInstIndex).isCluster[barIndex] = std::move(isCluster);
	sharedData.instruments.at(thisInstIndex).text[barIndex] = std::move(texts);
	sharedData.instruments.at(thisInstIndex).textIndexes[barIndex] = std::move(textIndexesLocal);
	sharedData.instruments.at(thisInstIndex).slurIndexes[barIndex] = std::move(slurIndexes);
	sharedData.instruments.at(thisInstIndex).tieIndexes[barIndex] = std::move(tieIndexes);
	sharedData.instruments.at(thisInstIndex).scoreNotes[barIndex] = std::move(notesForScore);
	sharedData.instruments.at(thisInstIndex).scoreDurs[barIndex] = std::move(dursForScore);
	sharedData.instruments.at(thisInstIndex).scoreDotIndexes[barIndex] = std::move(dotIndexes);
	sharedData.instruments.at(thisInstIndex).scoreDotsCounter[barIndex] = std::move(dotsCounter);
	sharedData.instruments.at(thisInstIndex).scoreAccidentals[barIndex] = std::move(accidentalsForScore);
	sharedData.instruments.at(thisInstIndex).scoreNaturalSignsNotWritten[barIndex] = std::move(naturalSignsNotWrittenForScore);
	sharedData.instruments.at(thisInstIndex).scoreOctaves[barIndex] = std::move(octavesForScore);
	sharedData.instruments.at(thisInstIndex).scoreOttavas[barIndex] = std::move(ottavas);
	sharedData.instruments.at(thisInstIndex).scoreGlissandi[barIndex] = std::move(glissandiIndexesForScore);
	sharedData.instruments.at(thisInstIndex).scoreHarmonics[barIndex] = std::move(harmonicIndexesForScore);
	//sharedData.instruments.at(thisInstIndex).scoreArticulations[barIndex] = std::move(articulationIndexes);
	sharedData.instruments.at(thisInstIndex).scoreDynamics[barIndex] = std::move(dynamicsForScore);
	sharedData.instruments.at(thisInstIndex).scoreDynamicsIndexes[barIndex] = std::move(dynamicsForScoreIndexes);
	sharedData.instruments.at(thisInstIndex).scoreDynamicsRampStart[barIndex] = std::move(dynamicsRampStartForScore);
	sharedData.instruments.at(thisInstIndex).scoreDynamicsRampEnd[barIndex] = std::move(dynamicsRampEndForScore);
	sharedData.instruments.at(thisInstIndex).scoreDynamicsRampDir[barIndex] = std::move(dynamicsRampDirForScore);
	sharedData.instruments.at(thisInstIndex).scoreTupletRatios[barIndex] = std::move(tupletRatios);
	sharedData.instruments.at(thisInstIndex).scoreTupletStartStop[barIndex] = std::move(tupletStartStop);
	sharedData.instruments.at(thisInstIndex).scoreBeams[barIndex] = std::move(beamRanges);
	sharedData.instruments.at(thisInstIndex).scoreTexts[barIndex] = std::move(textsForScore);
	sharedData.instruments.at(thisInstIndex).isWholeBarSlurred[barIndex] = false;
	// in case we have no slurs, we must check if there is a slurred note that is not closed in the previous bar
	// or if the whole previous bar is slurred
	if (slurIndexes.size() == 1 && slurIndexes.at(0).first == -1 && slurIndexes.at(0).second == -1) {
		int prevBar = getPrevBarIndex();
		// not for the first bar, which has no bar before it
		if (prevBar >= 0 && sharedData.instruments.at(thisInstIndex).slurIndexes.count(prevBar) &&
				!sharedData.instruments.at(thisInstIndex).slurIndexes.at(prevBar).empty() &&
				sharedData.instruments.at(thisInstIndex).isWholeBarSlurred.count(prevBar) &&
				((sharedData.instruments.at(thisInstIndex).slurIndexes.at(prevBar).back().first > -1 &&
				sharedData.instruments.at(thisInstIndex).slurIndexes.at(prevBar).back().second == -1) ||
				sharedData.instruments.at(thisInstIndex).isWholeBarSlurred.at(prevBar))) {
			sharedData.instruments.at(thisInstIndex).isWholeBarSlurred.at(barIndex) = true;
		}
	}

	sharedData.instruments.at(thisInstIndex).setPassed(true);
	// the line of the editor, which for a bar defined in a function body is the line that calls the function
	int editorBarLine = editorLine(lineNum);
	if (!restoringBar && editorBarLine > -1) frontend->connectLineToBar(whichPane, editorBarLine, thisInstIndex, barIndex);
	// the tokens of the notes, for highlighting them in the editor while they play (see \editor.animate)
	if (!restoringBar && editorBarLine > -1) frontend->storeEditorNoteSpans(editorBarLine, thisInstIndex, barIndex, (int)numNotesVertical);
	numInstsParsed++;
	return std::make_pair(0, "");
}

//--------------------------------------------------------------
std::pair<int, std::string> Session::parseBarLoop(std::string str, int lineNum, int numLines)
{
	// first check if there is anything after the closing bracket
	size_t closingBracketIndex = str.find("}");
	// a loop is parsed in one line (see normalizeDefinitionLines()), so without a closing bracket the loop is not closed
	if (closingBracketIndex == std::string::npos) {
		return std::make_pair(3, "missing closing curly bracket for the loop");
	}
	if (closingBracketIndex > 0 && str.substr(closingBracketIndex-1, 1).compare(" ") == 0) {
		str = str.substr(0, closingBracketIndex-1) + str.substr(closingBracketIndex);
		closingBracketIndex--;
	}
	size_t strLength = str.size();
	std::string restOfCommand = "";
	// storing anything after a closing bracket enables us
	// to call a loop in the same line we define it, like this
	// \loop name {\bar1 \bar2} \name
	if (closingBracketIndex != std::string::npos) {
		restOfCommand = str.substr(closingBracketIndex);
		strLength = closingBracketIndex;
	}
	std::string wildCardStr = (endsWith(str, "}") ? str.substr(0, str.size()-1) : str);
	// if we get only an asterisk, it means we want to create a loop with all the bars
	if (wildCardStr.compare("*") == 0) {
		std::vector<int> thisBarIndexes;
		for (auto it = sharedData.barsOrdered.begin(); it != sharedData.barsOrdered.end(); ++it) {
			// the first, default bar (a tacet) has index 0, which we must ignore here
			if (it->first > 0) thisBarIndexes.push_back(it->first);
		}
		// find the last index of the stored loops and store the vector we just created to the value of loopData
		int loopNdx = getLastLoopIndex();
		sharedData.loopData[loopNdx] = thisBarIndexes;
		return std::make_pair(0, "");
	}
	// if we get only two asterisks, it means we want to create a loop with all the bars and loops
	if (wildCardStr.compare("**") == 0) {
		// find the last index of the stored loops to avoid storing its own data into itself
		int loopNdx = getLastLoopIndex();
		std::vector<int> thisLoopIndexes;
		for (auto it = sharedData.loopsOrdered.begin(); it != sharedData.loopsOrdered.end(); ++it) {
			// the first, default bar (a tacet) has index 0, which we must ignore here
			if (it->first > 0 && it->first != loopNdx) thisLoopIndexes.push_back(it->first);
		}
		std::vector<int> v;
		sharedData.loopData[loopNdx] = v;
		for (int thisLoopNdx : thisLoopIndexes) {
			for (int barNdx : sharedData.loopData[thisLoopNdx]) {
				sharedData.loopData[loopNdx].push_back(barNdx);
			}
		}
		return std::make_pair(0, "");
	}
	// check if the asterisk is used as a wild card
	size_t multIndex = wildCardStr.find("*");
	std::vector<std::string> names;
	if (multIndex != std::string::npos) {
		std::string restOfStr;
		if (multIndex < wildCardStr.size()-1 && multIndex > 0) {
			size_t whiteSpaceNdx = wildCardStr.substr(multIndex+1).find(" ");
			if (whiteSpaceNdx == std::string::npos) {
				restOfStr = wildCardStr.substr(multIndex+1);
			}
			else {
				restOfStr = wildCardStr.substr(multIndex+1, whiteSpaceNdx);
			}
		}
		if (!isNumber(restOfStr)) {
			// look for file names that include the characters of the wild card
			std::vector<int> multNdxs = findIndexesOfCharInStr(wildCardStr, "*");
			std::vector<std::string> strParts(multNdxs.size(), "");
			int prevMultNdx = 0;
			for (unsigned i = 0; i < multNdxs.size(); i++) {
				if (wildCardStr.substr(prevMultNdx, multNdxs[i]-prevMultNdx).size() > 0) {
					strParts[i] = wildCardStr.substr(prevMultNdx, multNdxs[i]-prevMultNdx);
				}
				prevMultNdx = multNdxs[i]+1;
			}
			if (wildCardStr.substr(multNdxs.back()+1).size() > 0) {
				strParts.back() = wildCardStr.substr(multNdxs.back()+1);
			}
			for (auto it = sharedData.loopsOrdered.begin(); it != sharedData.loopsOrdered.end(); ++it) {
				if (sharedData.barsIndexes.find(it->second) == sharedData.barsIndexes.end()) {
					// look for bars only, not for loops
					continue;
				}
				bool matches = true;
				for (auto it2 = strParts.begin(); it2 != strParts.end(); ++it2) {
					// in case the pattern doesn't match
					if (it->second.find(*it2) == std::string::npos) {
						matches = false;
						break;
					}
				}
				if (matches) {
					names.push_back(it->second);
				}
			}
		}
		else {
			names = tokenizeString(str.substr(0, strLength), " ");
		}
	}
	else {
		names = tokenizeString(str.substr(0, strLength), " ");
	}
	size_t nameLength;
	int howManyTimes;
	std::map<std::string, int>::iterator thisBarLoopIndexIt;
	std::map<int, std::vector<int>>::iterator thisBarLoopDataIt;
	std::vector<int>::iterator barIndex;
	int i;
	std::vector<int> thisBarIndexes;
	for (std::string name : names) {
		nameLength = name.size();
		multIndex = name.find("*");
		howManyTimes = 1;
		if (multIndex != std::string::npos && multIndex < name.size()-1) {
			std::string repeatCoeff = name.substr(multIndex+1);
			if (endsWith(repeatCoeff, "}")) repeatCoeff.pop_back();
			nameLength = multIndex;
			if (!isNumber(repeatCoeff)) {
				return std::make_pair(3, "repetition coefficient not an int");
			}
			else if (multIndex == 0) {
				// the multiplication symbol cannot be the first symbol in the token
				return std::make_pair(3, "the multiplication character must be concatenated to the bar/loop name");
			}
			howManyTimes = stoi(name.substr(multIndex+1));
		}
		else if (multIndex == name.size()-1) {
			// the multiplication symbol must be followed by a number
			return std::make_pair(3, "the multiplication symbol must be concatenated to a number");
		}
		// first check for barLoops because when we define a bar with data
		// and not with combinations of other bars, we create a barLoop with the same name
		thisBarLoopIndexIt = sharedData.loopsIndexes.find(name.substr(0, nameLength));
		if (thisBarLoopIndexIt == sharedData.loopsIndexes.end()) {
			// check if the substd::string ends with a closing curly bracket, in which case we must remove it
			if (endsWith(name.substr(0, nameLength), "}")) {
				thisBarLoopIndexIt = sharedData.loopsIndexes.find(name.substr(0, nameLength-1));
			}
			else {
				if (errorCause.empty()) errorCause = name.substr(0, nameLength);
				return std::make_pair(3, name.substr(0, nameLength) + (std::string)" doesn't exist");
			}
		}
		// find the std::map of the loop with the std::vector that contains indexes of bars
		thisBarLoopDataIt = sharedData.loopData.find(thisBarLoopIndexIt->second);
		// then iterate over the number of repetitions of this loop
		for (i = 0; i < howManyTimes; i++) {
			// and push back every item in the std::vector that contains the indexes of bars
			for (barIndex = thisBarLoopDataIt->second.begin(); barIndex != thisBarLoopDataIt->second.end(); ++barIndex) {
				thisBarIndexes.push_back(*barIndex);
			}
		}
	}
	// a bar with a slur left open at its end used to be "linked" to the bar after it, and could only be followed by that bar in a loop
	// now a slur left open at the end of a bar goes on to whichever bar comes next (see Sequencer::fireNote())
	// and the score draws it to the end of the bar if the next bar is not the one it goes on in (see Notes::drawSlurs()), so any order is fine
	// find the last index of the stored loops and store the vector we just created to the value of loopData
	int loopNdx = getLastLoopIndex();
	sharedData.loopData[loopNdx] = thisBarIndexes;
	if (restOfCommand.size() > 0) {
		// falsify this so that the name of the loop is treated properly in parseString()
		// otherwise, parseString() will again call this function
		parsingLoop = false;
		parseString(restOfCommand, lineNum, numLines);
	}
	if (!sequencer.isThreadRunning()) {
		sharedData.loopIndex = sharedData.tempLoopIndex;
	}
	sendLoopToParts();
	return std::make_pair(0, "");
}

//--------------------------------------------------------------
std::pair<bool, CmdOutput> Session::isInstrument(std::vector<std::string>& originalCommands, int lineNum, int numLines)
{
	CmdOutput cmdOutput = CmdOutput();
	bool hasDot = false;
	std::vector<std::string> commands;
	// the initial command is \instname which might be followed by a method
	// to separate the method we create a new vector that will copy the originalCommands vector
	// except from the first item where we trim the \instname. part
	for (unsigned i = 0; i < originalCommands.size(); i++) {
		if (!i) {
			// separate the name of the instrument from a possible method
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
	bool instrumentExists = false;
	unsigned commandNdxOffset = 1;
	std::pair<int, std::string> error = std::make_pair(0, "");
	if (sharedData.instruments.size() > 0) {
		if (sharedData.instrumentIndexes.find(commands[0]) != sharedData.instrumentIndexes.end()) {
			instrumentExists = true;
			lastInstrument = commands[0];
			lastInstrumentIndex = sharedData.instrumentIndexes[commands[0]];
			if (commands.size() > 1) {
				if (commands[1].compare("rhythm") == 0) {
					// \instname.rhythm makes the instrument a rhythm staff, a method as the others
					if (!hasDot) {
						return std::make_pair(instrumentExists, genError("\"rhythm\" is a method, must be concatenated to instrument name with a dot, e.g. " +
								originalCommands[0] + ".rhythm"));
					}
					if (commands.size() > 2) {
						return std::make_pair(instrumentExists, genErrorAt(commands[2], "\"rhythm\" takes no arguments"));
					}
					sharedData.instruments[lastInstrumentIndex].setRhythm(true);
					// its part draws a rhythm staff too, and reads its lines as durations (see sendRhythmToPart())
					sendRhythmToPart(lastInstrumentIndex);
				}
				else if (commands[1].compare("transpose") == 0) {
					if (!hasDot) {
						return std::make_pair(instrumentExists, genError("\"transpose\" is a method, must be concatenated to instrument name with a dot"));
					}
					if (commands.size() != 3) {
						return std::make_pair(instrumentExists, genError("\"transpose\" command takes one argument"));
					}
					if (!isNumber(commands[2])) {
						return std::make_pair(instrumentExists, genError("argument to \"transpose\" command must be a number"));
					}
					int transposition = stoi(commands[2]);
					if (transposition < -11 || transposition > 11) {
						return std::make_pair(instrumentExists, genError("argument to \"transpose\" command must be between -11 and 11"));
					}
					// for the bars defined after it, which the score shows transposed, and which sound as written (see parseMelodicLine())
					// also in the part of the instrument (LiveLily-part), if it has one, which parses the bars itself
					int prevTransposition = sharedData.instruments[lastInstrumentIndex].getTransposition();
					sharedData.instruments[lastInstrumentIndex].setTransposition(transposition);
					if (sharedData.instruments[lastInstrumentIndex].sendToPart) {
						CmdOutput partOutput = askPart(lastInstrumentIndex, "\\" + sharedData.instruments[lastInstrumentIndex].getName() + ".transpose " + commands[2]);
						if (partOutput.errorCode == 3) return std::make_pair(instrumentExists, partOutput);
					}
					// 0 takes an earlier transposition back
					if (transposition == 0 && prevTransposition == 0) {
						return std::make_pair(instrumentExists, genWarning("0 \"transpose\" has no effect"));
					}
				}
				else if (commands[1].compare("sendmidi") == 0) {
					// \instname.sendmidi sends the notes of the instrument by OSC as MIDI notes, a method as the others
					if (!hasDot) {
						return std::make_pair(instrumentExists, genError("\"sendmidi\" is a method, must be concatenated to instrument name with a dot, e.g. " +
								originalCommands[0] + ".sendmidi"));
					}
					if (commands.size() > 2) {
						return std::make_pair(instrumentExists, genErrorAt(commands[2], "\"sendmidi\" takes no arguments"));
					}
					sharedData.instruments[lastInstrumentIndex].setSendMIDI(true);
				}
				else if (commands[1].compare("sndfont") == 0) {
					if (!hasDot) {
						return std::make_pair(instrumentExists, genError("\"sndfont\" is a method, must be concatenated to instrument name with a dot"));
					}
					if (commands.size() < 3) {
						return std::make_pair(instrumentExists, genError("no SoundFont path provided"));
					}
					if (commands.size() > 5) {
						return std::make_pair(instrumentExists, genError("\"sndfont\" takes the path to a SoundFont, and optionally a preset and a bank number"));
					}
					// the path is a string, in double quotes (e.g. "~/sf2/piano.sf2", or a list item that is one), which can start with ~
					// for the home directory, or be relative to the data directory of LiveLily (bin/data)
					std::string path = commands[2];
					if (path.size() < 3 || path.front() != '"' || path.back() != '"') {
						return std::make_pair(instrumentExists, genError("the path to the SoundFont must be a string, in double quotes, e.g. \"~/sf2/piano.sf2\""));
					}
					path = path.substr(1, path.size()-2);
					if (startsWith(path, "~")) path = homeDirectory() + path.substr(1);
					else if (!std::filesystem::path(path).is_absolute()) path = (std::filesystem::path(dataDirectory) / path).string();
					// the preset (e.g. an instrument of a General MIDI SoundFont) and its bank, 0 by default
					int preset = 0, bank = 0;
					if (commands.size() > 3) {
						if (!isNumber(commands[3]) || stoi(commands[3]) < 0 || stoi(commands[3]) > 127) {
							return std::make_pair(instrumentExists, genErrorAt(commands[3], "the SoundFont preset must be a number from 0 to 127, not " + commands[3]));
						}
						preset = stoi(commands[3]);
					}
					if (commands.size() > 4) {
						if (!isNumber(commands[4]) || stoi(commands[4]) < 0 || stoi(commands[4]) > 16383) {
							return std::make_pair(instrumentExists, genErrorAt(commands[4], "the SoundFont bank must be a number from 0 to 16383, not " + commands[4]));
						}
						bank = stoi(commands[4]);
					}
					// a stack starts with a SoundFont or with ugen, so an instrument whose stack is made with ugen can't play a SoundFont
					// (one whose stack is made on its SoundFont can load another, which goes through the stack)
					if (!sharedData.instruments[lastInstrumentIndex].pyoStack.empty() && sharedData.instruments[lastInstrumentIndex].soundFontSlot < 0 &&
							stackHasSource(sharedData.instruments[lastInstrumentIndex].getName())) {
						const std::string instName = sharedData.instruments[lastInstrumentIndex].getName();
						return std::make_pair(instrumentExists, genError("\\" + instName + " has a stack made with ugen, so it can't play a SoundFont, "
									"as a stack starts with a SoundFont or with ugen"));
					}
					// the instrument plays on its own channel of the SoundFont synthesizer, which it keeps if it loads another SoundFont
					int channel = sharedData.instruments[lastInstrumentIndex].getSoundFontChannel();
					// the SoundFonts play through the audio output of LiveLily (see SoundFontPlayer::render()), which starts if it hasn't
					startSoundStream();
					std::string error = sharedData.soundFonts.assign(path, bank, preset, channel, sampleRate);
					if (!error.empty()) {
						return std::make_pair(instrumentExists, genError(error));
					}
					Instrument& soundFontInst = sharedData.instruments[lastInstrumentIndex];
					// a SoundFont that goes through the stack already (another SoundFont loaded), stays in its slot (see routeSoundFont())
					bool throughStack = (soundFontInst.soundFontSlot >= 0);
					if (throughStack) {
						error = sharedData.soundFonts.setDestination(channel, SoundFontPlayer::toStack + soundFontInst.soundFontSlot);
						if (!error.empty()) return std::make_pair(instrumentExists, genError(error));
					}
					// where it plays, and its position, if they were set before it loaded a SoundFont (see \instname.out and \instname.pan)
					else if (soundFontInst.out != 0) {
						error = sharedData.soundFonts.setDestination(channel, soundFontInst.out);
						if (!error.empty()) return std::make_pair(instrumentExists, genError(error));
					}
					soundFontInst.setSoundFontChannel(channel);
					// its position, if it was set before it loaded a SoundFont (see \instname.pan)
					if (!throughStack) {
						error = placeSoundFont(soundFontInst);
						if (!error.empty()) return std::make_pair(instrumentExists, genError(error));
					}
					// its level, if it was set before it loaded a SoundFont (see \instname.level)
					if (!throughStack && soundFontInst.level >= 0) sharedData.soundFonts.setLevel(channel, soundFontInst.level);
					// and its bend range (see \instname.bendrange)
					sharedData.soundFonts.setBendRange(channel, sharedData.instruments[lastInstrumentIndex].bendRange);
					// the instrument sends MIDI, which the sequencer sends to its SoundFont instead of a MIDI port
					sharedData.instruments[lastInstrumentIndex].setMidi(true);
					sharedData.instruments[lastInstrumentIndex].setSendMIDI(true);
					// a stack of filters and effects without a source (see \instname.remove) has the SoundFont as its first stage
					if (!throughStack && !soundFontInst.pyoStack.empty()) {
						CmdOutput routed = routeSoundFont(soundFontInst);
						if (routed.errorCode == 3) return std::make_pair(instrumentExists, routed);
						std::string stages;
						for (const Instrument::PyoStage& stage : soundFontInst.pyoStack) stages += (stages.empty() ? "" : ", ") + stage.name;
						return std::make_pair(instrumentExists, genNote("the SoundFont goes first in the stack of \\" + soundFontInst.getName() + ": " + stages));
					}
				}
				else if (commands[1].compare("sendto") == 0) {
					if (!hasDot) {
						return std::make_pair(instrumentExists, genError("\"sendto\" is a method, must be concatenated to instrument name with a dot"));
					}
					int sendNotice = 0;
					if (commands.size() > 4) {
						return std::make_pair(instrumentExists, genError("\"sendto\" takes zero to two arguments, remote IP and/or port\nor \"python\" without quotes, to send sequencer data straight to Python"));
					}
					if (commands.size() == 3 && commands[2].compare("python") == 0) {
						sharedData.instruments[lastInstrumentIndex].setSendToPython(true);
						return std::make_pair(instrumentExists, cmdOutput);
					}
					std::string remoteIP;
					int port;
					if (commands.size() < 3) {
						remoteIP = "127.0.0.1";
						port = SCOREPARTPORT;
						sendNotice = 1;
					}
					else if (commands.size() > 2) {
						if (commands.size() == 4) {
							if (isNumber(commands[2]) || !isNumber(commands[3])) {
								return std::make_pair(instrumentExists, genError("if two arguments are provided, first argument must be remote IP and second must be port number"));
							}
							remoteIP = commands[2];
							port = stoi(commands[3]);
						}
						else {
							if (isNumber(commands[2])) {
								remoteIP = "127.0.0.1";
								port = stoi(commands[2]);
								sendNotice = 2;
							}
							else {
								remoteIP = commands[2];
								port = SCOREPARTPORT;
								sendNotice = 3;
							}
						}
					}
					std::pair<std::string, int> IPAndPort = std::make_pair(remoteIP, port);
					bool clientExists = false;
					for (auto it = instrumentOSCHostPorts.begin(); it != instrumentOSCHostPorts.end(); ++it) {
						if (IPAndPort == it->second) {
							// if there is already a client that sends to the same server
							// ignore this instrument, as the already existing client will send
							// the generic OSC messages
							clientExists = true;
							break;
						}
					}
					if (!clientExists) {
						sharedData.grouppedOSCClients.push_back(lastInstrumentIndex);
					}
					instrumentOSCHostPorts[lastInstrumentIndex] = IPAndPort;
					sharedData.instruments[lastInstrumentIndex].sendToPart = true;
					sharedData.instruments[lastInstrumentIndex].scorePartSender->setup(remoteIP, port);
					numScorePartSenders++;
					OscMessage m;
					m.setAddress("/initinst");
					m.addIntArg(lastInstrumentIndex);
					m.addStringArg(sharedData.instruments[lastInstrumentIndex].getName());
					sharedData.instruments[lastInstrumentIndex].scorePartSender->send(m);
					m.clear();
					// a rhythm staff is one in its part too, otherwise the part can't read its bars (durations without notes)
					sendRhythmToPart(lastInstrumentIndex);
					if (sendNotice > 0) {
						switch (sendNotice) {
							case 1:
								cmdOutput = genNote("setting localhost and port 9000");
								break;
							case 2:
								cmdOutput = genNote("setting localhost");
								break;
							case 3:
								cmdOutput = genNote("setting port 9000");
								break;
							default:
								break;
						}
						return std::make_pair(instrumentExists, cmdOutput);
					}
				}
				else if (commands[1].compare("fullscreen") == 0) {
					if (!hasDot) {
						return std::make_pair(instrumentExists, genError("\"fullscreen\" is a method, must be concatenated to instrument name with a dot"));
					}
					if (!sharedData.instruments[lastInstrumentIndex].sendToPart) {
						return std::make_pair(instrumentExists, genError("instrument doesn't have OSC set"));
					}
					if (commands.size() < 3) {
						return std::make_pair(instrumentExists, genError("\"fullscreen\" takes one argument, on or off"));
					}
					if (commands.size() > 3) {
						return std::make_pair(instrumentExists, genError("\"fullscreen\" takes one argument only"));
					}
					if (commands[2].compare("on") == 0) {
						sendFullscreenToPart(lastInstrumentIndex, true);
					}
					else if (commands[2].compare("off") == 0) {
						sendFullscreenToPart(lastInstrumentIndex, false);
					}
					else {
						return std::make_pair(instrumentExists, genError("unknown argument to \"fullscreen\""));
					}
				}
				else if (commands[1].compare("cursor") == 0) {
					if (!hasDot) {
						return std::make_pair(instrumentExists, genError("\"cursor\" is a method, must be concatenated to instrument name with a dot"));
					}
					if (!sharedData.instruments[lastInstrumentIndex].sendToPart) {
						return std::make_pair(instrumentExists, genError("instrument doesn't have OSC set"));
					}
					if (commands.size() < 3) {
						return std::make_pair(instrumentExists, genError("\"cursor\" takes one argument, show or hide "));
					}
					if (commands.size() > 3) {
						return std::make_pair(instrumentExists, genError("\"cursor\" takes one argument only"));
					}
					if (commands[2].compare("show") == 0) {
						sendCursorToPart(lastInstrumentIndex, true);
					}
					else if (commands[2].compare("hide") == 0) {
						sendCursorToPart(lastInstrumentIndex, false);
					}
					else {
						return std::make_pair(instrumentExists, genError("unknown argument to \"cursor\""));
					}
				}
				else if (commands[1].compare("bendrange") == 0) {
					// the pitch bend range of its MIDI channels, from as many semitones down as up (e.g. {-24 24}), as MIDI bends the same
					// both ways, which its bends are made for, and its MIDI port or SoundFont is set to (12 by default)
					// without an argument, it gives the range
					Instrument& inst = sharedData.instruments[lastInstrumentIndex];
					const std::string example = "e.g. \\" + inst.getName() + ".bendrange {-24 24}";
					if (commands.size() == 2) return std::make_pair(instrumentExists, genOutput({std::to_string(-inst.bendRange), std::to_string(inst.bendRange)}));
					if (commands.size() != 4) {
						return std::make_pair(instrumentExists, genError("\"bendrange\" takes the lowest and the highest bend in semitones, " + example));
					}
					for (size_t i = 2; i < 4; i++) {
						if (!isNumber(commands[i])) return std::make_pair(instrumentExists, genErrorAt(commands[i], "the bend range is whole semitones, not " + commands[i] + ", " + example));
					}
					int low = std::stoi(commands[2]), high = std::stoi(commands[3]);
					if (low != -high) {
						return std::make_pair(instrumentExists, genErrorAt(commands[2], "MIDI bends as many semitones down as up, so the range is from -" +
								commands[3] + " to " + commands[3] + ", not from " + commands[2] + ", " + example));
					}
					if (high < 1 || high > 127) {
						return std::make_pair(instrumentExists, genErrorAt(commands[3], "the bend range is from 1 to 127 semitones up and down, not " + commands[3]));
					}
					inst.bendRange = high;
					if (inst.getSoundFontChannel() >= 0) sharedData.soundFonts.setBendRange(inst.getSoundFontChannel(), high);
					// a MIDI port is sent the range before the next bend
					sequencer.resetBendRanges();
					return std::make_pair(instrumentExists, CmdOutput());
				}
				else if (commands[1].compare("level") == 0) {
					// the level of the instrument, MIDI controller 7 (the volume of its channel), from 0 to 127, of its SoundFont, or sent
					// to its MIDI port; without an argument, it gives the level (100, the default of SoundFonts, if it has none)
					if (!hasDot) {
						return std::make_pair(instrumentExists, genError("\"level\" is a method, must be concatenated to instrument name with a dot"));
					}
					Instrument& inst = sharedData.instruments[lastInstrumentIndex];
					if (commands.size() == 2) {
						return std::make_pair(instrumentExists, genOutput(std::to_string(inst.level < 0 ? 100 : inst.level)));
					}
					if (commands.size() != 3 || !isNumber(commands[2]) || stoi(commands[2]) < 0 || stoi(commands[2]) > 127) {
						return std::make_pair(instrumentExists, genError("\"level\" takes one argument, a number from 0 to 127"));
					}
					inst.level = stoi(commands[2]);
					// to all that it plays with: its SoundFont, its MIDI port, and its stack of pyo
					bool applied = false;
					// (a SoundFont that goes through the stack is at the level of the stack, see Session::routeSoundFont())
					if (inst.getSoundFontChannel() >= 0) {
						if (inst.soundFontSlot < 0) sharedData.soundFonts.setLevel(inst.getSoundFontChannel(), inst.level);
						applied = true;
					}
					else if (inst.isMidi() && inst.getMidiPort() >= 0 && midi->isOpen(inst.getMidiPort())) {
						// on the channels of its voices, as the sequencer sends its notes (see Sequencer::midiVoiceChannel())
						for (int voice = 0; voice < std::max(1, inst.numMidiVoices); voice++) {
							midi->controlChange(inst.getMidiPort(), ((inst.getMidiChan() - 1 + voice) % 16) + 1, 7, inst.level);
						}
						applied = true;
					}
#ifdef USEPYO
					// (with the same curve as a SoundFont, see setLevel() of the stack in pyo_classes.cpp)
					if (!inst.pyoStack.empty()) {
						std::string answer = sharedData.pyo.eval("_livelily_stack_level_('" + inst.getName() + "', " + std::to_string(inst.level) + ")");
						if (startsWith(answer, "error: ")) return std::make_pair(instrumentExists, genError("level: " + answer.substr(7)));
						applied = true;
					}
#endif
					if (!applied) {
						return std::make_pair(instrumentExists, genWarning("\\" + inst.getName() + " has no SoundFont, MIDI port, or stack yet, "
								"the level applies to what it plays with"));
					}
				}
				else if (commands[1].compare("pan") == 0) {
					// the position of the instrument between the two channels it plays from (its stack of Pyo and its SoundFont), see Session::setPan()
					if (!hasDot) {
						return std::make_pair(instrumentExists, genError("\"pan\" is a method, must be concatenated to instrument name with a dot"));
					}
					if (commands.size() != 3) {
						return std::make_pair(instrumentExists, genError("\"pan\" takes one argument, left, center, right, a position from -1 (left) to 1 (right), or a ugen"));
					}
					return std::make_pair(instrumentExists, setPan(lastInstrumentIndex, commands[2]));
				}
				else if (commands[1] == "remove" || commands[1] == "clear") {
					// a stage of its stack, or the whole stack and its SoundFont (see Session::removeStackStage() and clearStack())
					if (!hasDot) {
						return std::make_pair(instrumentExists, genError("\"" + commands[1] + "\" is a method, must be concatenated to instrument name with a dot"));
					}
					const std::string owner = "\\" + sharedData.instruments[lastInstrumentIndex].getName();
					if (commands[1] == "clear") {
						if (commands.size() != 2) return std::make_pair(instrumentExists, genErrorAt(commands[2], "clear takes no arguments, it clears the stack of " + owner + " and its SoundFont"));
						return std::make_pair(instrumentExists, clearStack(lastInstrumentIndex));
					}
					if (commands.size() != 3) return std::make_pair(instrumentExists, genError("remove takes the name of a stage of the stack, e.g. " + owner + ".remove lowpass"));
					return std::make_pair(instrumentExists, removeStackStage(lastInstrumentIndex, commands[2]));
				}
				else if (commands[1].compare("out") == 0) {
					// the channels the instrument plays from, see Session::setOut()
					if (!hasDot) {
						return std::make_pair(instrumentExists, genError("\"out\" is a method, must be concatenated to instrument name with a dot"));
					}
					return std::make_pair(instrumentExists, setOut(lastInstrumentIndex, {commands.begin() + 2, commands.end()}));
				}
				else if (commands[1].compare("stack") == 0 || commands[1].compare("ugen") == 0) {
					// classes of Pyo (pyo_classes.cpp), or ugens, in the stack of the instrument, which the sequencer sends its notes to
					// ugen makes the stack, and stack adds to it (see Session::stackPyo())
					bool make = (commands[1] == "ugen");
					if (!hasDot) {
						return std::make_pair(instrumentExists, genError("\"" + commands[1] + "\" is a method, must be concatenated to instrument name with a dot"));
					}
					if (commands.size() < 3) {
						return std::make_pair(instrumentExists, genError("\"" + commands[1] + "\" takes the names of classes of Pyo, or of ugens, and the most notes it plays at once, e.g. " +
								(make ? "sineloop lowpass 3" : "freeverb")));
					}
					return std::make_pair(instrumentExists, stackPyo(lastInstrumentIndex, {commands.begin() + 2, commands.end()}, make));
				}
				else if (commands[1].compare("note") == 0) {
					// the MIDI note a rhythmic instrument plays, instead of the one of its staff, e.g. 42 for a closed hi-hat
					// so that several rhythmic instruments can play one drum kit, of a SoundFont or on one MIDI port and channel
					// with off for the note of its staff again
					if (!hasDot) {
						return std::make_pair(instrumentExists, genError("\"note\" is a method, must be concatenated to instrument name with a dot"));
					}
					Instrument& inst = sharedData.instruments[lastInstrumentIndex];
					if (!inst.isRhythm()) {
						return std::make_pair(instrumentExists, genError("\"note\" is for rhythmic instruments, see \\" + inst.getName() + " rhythm"));
					}
					if (commands.size() != 3) {
						return std::make_pair(instrumentExists, genError("\"note\" takes one argument, a MIDI note from 0 to 127, or off"));
					}
					if (commands[2] == "off") {
						inst.rhythmNote = -1;
					}
					else {
						if (!isNumber(commands[2]) || stoi(commands[2]) < 0 || stoi(commands[2]) > 127) {
							return std::make_pair(instrumentExists, genErrorAt(commands[2], commands[2] + ": the note must be a MIDI note from 0 to 127, or off"));
						}
						inst.rhythmNote = stoi(commands[2]);
					}
				}
				else if (commands[1].compare("xnote") == 0) {
					// x noteheads for all the notes of the instrument (e.g. for a drum staff), also in its part (LiveLily-part), if it has one
					if (!hasDot) {
						return std::make_pair(instrumentExists, genError("\"xnote\" is a method, must be concatenated to instrument name with a dot"));
					}
					if (commands.size() != 3 || (commands[2] != "on" && commands[2] != "off")) {
						return std::make_pair(instrumentExists, genError("\"xnote\" takes one argument, \"on\" or \"off\""));
					}
					sharedData.instruments[lastInstrumentIndex].setXNoteheads(commands[2] == "on");
					frontend->scoreMustUpdate();
					if (sharedData.instruments[lastInstrumentIndex].sendToPart) {
						return std::make_pair(instrumentExists, askPart(lastInstrumentIndex, "\\" + sharedData.instruments[lastInstrumentIndex].getName() + ".xnote " + commands[2]));
					}
				}
				else if (commands[1].compare("brightness") == 0) {
					// the brightness of the part of the instrument (LiveLily-part), as a percentage, as Ctrl+Alt+= and - set LiveLily's
					if (!hasDot) {
						return std::make_pair(instrumentExists, genError("\"brightness\" is a method, must be concatenated to instrument name with a dot"));
					}
					if (commands.size() != 3) {
						return std::make_pair(instrumentExists, genError("\"brightness\" takes one argument, the brightness of the part in percent, from 0 to 100"));
					}
					if (!sharedData.instruments[lastInstrumentIndex].sendToPart) {
						return std::make_pair(instrumentExists, genError(sharedData.instruments[lastInstrumentIndex].getName() + " has no part, see \\" +
									sharedData.instruments[lastInstrumentIndex].getName() + ".sendto"));
					}
					bool truncated = false;
					if (!isNumber(commands[2])) {
						if (!isFloat(commands[2])) {
							return std::make_pair(instrumentExists, genErrorAt(commands[2], commands[2] + " is not a number"));
						}
						truncated = true;
					}
					double value = std::stod(commands[2]);
					if (value < 0 || value > 100) {
						return std::make_pair(instrumentExists, genErrorAt(commands[2], "the brightness of a part must be between 0 and 100, not " + commands[2]));
					}
					int percent = (int)value;
					OscMessage m;
					m.setAddress("/brightness");
					m.addIntArg(percent);
					sharedData.instruments[lastInstrumentIndex].scorePartSender->send(m);
					if (truncated) {
						return std::make_pair(instrumentExists, genWarning("the brightness is a whole percentage, " + commands[2] + " is truncated to " + std::to_string(percent)));
					}
				}
				else if (commands[1] == "clicktrack" || commands[1] == "volume" || commands[1] == "listaudiodev" || commands[1] == "setaudiodev" ||
						commands[1] == "setoutaudiodev" || commands[1] == "samplerate" || commands[1] == "buffersize") {
					// the click track and the audio of the part of the instrument (LiveLily-part), which runs the command in its own session
					// and answers with its note, warning, or error (see askPart()): \instname.clicktrack on|off, \instname.volume x
					// (of the click track), \instname.listaudiodev, and \instname.setaudiodev, setoutaudiodev, samplerate, buffersize n
					if (!hasDot) {
						return std::make_pair(instrumentExists, genErrorAt(commands[1], "\"" + commands[1] + "\" is a method, must be concatenated to instrument name with a dot"));
					}
					std::string line;
					if (commands[1] == "listaudiodev") {
						if (commands.size() != 2) return std::make_pair(instrumentExists, genError("\"listaudiodev\" takes no arguments"));
						line = "\\listaudiodev";
					}
					else {
						if (commands.size() != 3) return std::make_pair(instrumentExists, genError("\"" + commands[1] + "\" takes one argument"));
						if (commands[1] == "clicktrack") {
							if (commands[2] != "on" && commands[2] != "off") {
								return std::make_pair(instrumentExists, genError("\"clicktrack\" takes one argument, \"on\" or \"off\""));
							}
							line = "\\clicktrack " + commands[2];
						}
						else if (commands[1] == "volume") line = "\\clicktrack.volume " + commands[2];
						else line = "\\" + commands[1] + " " + commands[2];
					}
					return std::make_pair(instrumentExists, askPart(lastInstrumentIndex, line));
				}
				else if (commands[1].compare("update") == 0) {
					if (!hasDot) {
						return std::make_pair(instrumentExists, genError("\"update\" is a method, must be concatenated to instrument name with a dot"));
					}
					if (commands.size() < 3) {
						return std::make_pair(instrumentExists, genError("\"update\" takes one argument, \"onlast\", \"immediately\", or \"below\""));
					}
					// how the part of the instrument (LiveLily-part) shows what comes: in the row of the bars that play, at the places
					// that have played (onlast, or immediately), or in a row of its own below them (below, see Views::scoreBelow)
					if (commands[2].compare("onlast") == 0) {
						sendScoreBelowToPart(lastInstrumentIndex, false);
						sendScoreChangeToPart(lastInstrumentIndex, true);
					}
					else if (commands[2].compare("immediately") == 0) {
						sendScoreBelowToPart(lastInstrumentIndex, false);
						sendScoreChangeToPart(lastInstrumentIndex, false);
					}
					else if (commands[2].compare("below") == 0) {
						sendScoreBelowToPart(lastInstrumentIndex, true);
					}
					else if (commands[2].compare("help") == 0) {
						std::string noteStr = "sets when the connected LiveLily-Part score will be update\n";
						noteStr += "arguments are \"onlast\", \"immediately\", or \"below\"\n";
						noteStr += "\"onlast\" sets the update to happen when last visible part is playing, \"immediately\" sets the update to happen immediately\n";
						noteStr += "\"below\" shows the bars that play at the top of the part, and what comes after them below them";
						return std::make_pair(instrumentExists, genNote(noteStr));
					}
					else {
						return std::make_pair(instrumentExists, genErrorAt(commands[2], commands[2] + (std::string)": unknown argument to \"update\", must be \"onlast\", \"immediately\", or \"below\""));
					}
				}
				else if (commands[1].compare("beatcolor") == 0) {
					if (!hasDot) {
						return std::make_pair(instrumentExists, genError("\"beatcolor\" is a method, must be concatenated to instrument name with a dot"));
					}
					if (commands.size() < 3) {
						return std::make_pair(instrumentExists, genError("\"beatcolor\" takes one argument, \"change\" or \"keep\""));
					}
					if (commands[2].compare("change") == 0) {
						sendChangeBeatColorToPart(lastInstrumentIndex, true);
					}
					else if (commands[2].compare("keep") == 0) {
						sendChangeBeatColorToPart(lastInstrumentIndex, false);
					}
					else {
						return std::make_pair(instrumentExists, genErrorAt(commands[2], commands[2] + (std::string)": unknown argument to \"beatcolor\", must be \"change\" or \"keep\""));
					}
				}
				else if (commands[1].compare("midiport") == 0) {
					if (!hasDot) {
						return std::make_pair(instrumentExists, genError("\"midiport\" is a method, must be concatenated to instrument name with a dot"));
					}
					if (commands.size() != 3) {
						return std::make_pair(instrumentExists, genError("\"midiport\" takes one argument, the MIDI port to open"));
					}
					if (!isNumber(commands[2])) {
						return std::make_pair(instrumentExists, genErrorAt(commands[2], "the MIDI port must be a number, not " + commands[2]));
					}
					// the port counts from 1, as \\listmidiports shows it
					int midiPort = stoi(commands[2]) - 1;
					if (midiPort < 0) {
						return std::make_pair(instrumentExists, genErrorAt(commands[2], "the MIDI port must be 1 or more, not " + commands[2]));
					}
					if (midiPort >= (int)sequencer.midiOutPorts.size()) {
						return std::make_pair(instrumentExists, genError("MIDI port doesn't exist"));
					}
					bool openedMidiPort = false;
					if (!midi->isOpen(midiPort)) {
						midi->open(midiPort);
						openedMidiPort = true;
					}
					sharedData.instruments[lastInstrumentIndex].setMidiPort(midiPort);
					if (openedMidiPort) {
						return std::make_pair(instrumentExists, genNote("opened MIDI port " + commands[2]));
					}
				}
				else if (commands[1].compare("midichan") == 0) {
					if (!hasDot) {
						return std::make_pair(instrumentExists, genError("\"midichan\" is a method, must be concatenated to instrument name with a dot"));
					}
					if (commands.size() == 2) {
						return std::make_pair(instrumentExists, genError("no MIDI channel set"));
					}
					if (commands.size() > 3) {
						return std::make_pair(instrumentExists, genError("\"midichan\" takes one argument only"));
					}
					if (!isNumber(commands[2])) {
						return std::make_pair(instrumentExists, genErrorAt(commands[2], "the MIDI channel must be a number, not " + commands[2]));
					}
					if (sharedData.instruments[lastInstrumentIndex].getMidiPort() < 0) {
						return std::make_pair(instrumentExists, genError("no MIDI port has been set for this instrument"));
					}
					int midiChan = stoi(commands[2]);
					if (midiChan < 1 || midiChan > 16) {
						return std::make_pair(instrumentExists, genErrorAt(commands[2], "the MIDI channel must be between 1 and 16, not " + commands[2]));
					}
					sharedData.instruments[lastInstrumentIndex].setMidiChan(midiChan);
					sharedData.instruments[lastInstrumentIndex].setMidi(true);
				}
				else if (commands[1].compare("size") == 0) {
					if (!hasDot) {
						return std::make_pair(instrumentExists, genError("\"size\" is a method, must be concatenated to instrument name with a dot"));
					}
					if (!sharedData.instruments[lastInstrumentIndex].sendToPart) {
						return std::make_pair(instrumentExists, genError("instrument doesn't have OSC set"));
					}
					if (commands.size() != 3) {
						return std::make_pair(instrumentExists, genError("\"size\" command takes one argument, the size value"));
					}
					if (!isNumber(commands[2])) {
						return std::make_pair(instrumentExists, genErrorAt(commands[2], commands[2] + " is not a number"));
					}
					sendSizeToPart(lastInstrumentIndex, stoi(commands[2]));
				}
				else if (commands[1].compare("numbars") == 0) {
					if (!hasDot) {
						return std::make_pair(instrumentExists, genError("\"numbars\" is a method, must be concatenated to instrument name with a dot"));
					}
					if (!sharedData.instruments[lastInstrumentIndex].sendToPart) {
						return std::make_pair(instrumentExists, genError("instrument doesn't have OSC set"));
					}
					if (commands.size() != 3) {
						return std::make_pair(instrumentExists, genError("\"numbars\" command takes one argument, the number of bars to display"));
					}
					if (!isNumber(commands[2])) {
						return std::make_pair(instrumentExists, genErrorAt(commands[2], commands[2] + " is not a number"));
					}
					sendNumBarsToPart(lastInstrumentIndex, stoi(commands[2]));
				}
				else if (commands[1].compare("accoffset") == 0) {
					if (!hasDot) {
						return std::make_pair(instrumentExists, genError("\"accoffset\" is a method, must be concatenated to instrument name with a dot"));
					}
					if (!sharedData.instruments[lastInstrumentIndex].sendToPart) {
						return std::make_pair(instrumentExists, genError("instrument doesn't have OSC set"));
					}
					if (commands.size() != 3) {
						return std::make_pair(instrumentExists, genError("\"accoffset\" command takes one argument, the offset for accidentals that are close together"));
					}
					if (!isFloat(commands[2])) {
						return std::make_pair(instrumentExists, genErrorAt(commands[2], commands[2] + " is not a number"));
					}
					sendAccOffsetToPart(lastInstrumentIndex, std::stof(commands[2]));

				}
				else if (commands[1].compare("ahead") == 0) {
					// how long ahead of the score an instrument plays, as it needs this time to sound its notes (e.g. a Yamaha Disklavier)
					if (!hasDot) {
						return std::make_pair(instrumentExists, genError("\"ahead\" is a method, must be concatenated to instrument name with a dot"));
					}
					if (commands.size() != 3) {
						return std::make_pair(instrumentExists, genError("\"ahead\" takes one argument, the time in milliseconds the instrument needs to sound its notes"));
					}
					if (!isNumber(commands[2]) && !isFloat(commands[2])) {
						return std::make_pair(instrumentExists, genErrorAt(commands[2], commands[2] + " is not a number"));
					}
					double delayMs = std::stod(commands[2]);
					if (delayMs < 0) {
						return std::make_pair(instrumentExists, genErrorAt(commands[2], "the time ahead must be 0 or more, not " + commands[2]));
					}
					// the sequencer plays this instrument ahead of the score (see Sequencer::playDelayedInstrument()), from its own position
					// and timing, which a change while it plays would put out of place (e.g. back to 0, its notes would wait for the times it
					// had ahead, and miss a bar), so it is changed while the sequencer is stopped only
					if (sequencer.isThreadRunning()) {
						return std::make_pair(instrumentExists, genError("\"ahead\" can't change while the sequencer plays, stop it first (\\score.stop)"));
					}
					std::lock_guard<std::recursive_mutex> lock(sharedData.instrumentsMutex);
					Instrument& inst = sharedData.instruments[lastInstrumentIndex];
					int64_t newDelay = (int64_t)std::llround(delayMs * 1000.0); // in microseconds
					if (newDelay == inst.getDelayTime()) return std::make_pair(instrumentExists, cmdOutput);
					// back with the score, it takes the timing of the score again when the sequencer starts (see Sequencer::threadedFunction())
					if (newDelay == 0) inst.timeSynced = false;
					inst.setDelay(newDelay);
				}
				else if (hasDot && std::any_of(sharedData.instruments[lastInstrumentIndex].pyoStack.begin(), sharedData.instruments[lastInstrumentIndex].pyoStack.end(),
							[&](const Instrument::PyoStage& stage) { return stage.name == commands[1]; })) {
					// an attribute of a stage of the stack of the instrument (see Session::setPyoStage())
					return std::make_pair(instrumentExists, setPyoStage(lastInstrumentIndex, commands[1], {commands.begin() + 2, commands.end()}));
				}
				else if (hasDot && isPyoStageName(commands[1])) {
					// the name of a stage, which the instrument's stack doesn't have
					// (delay was the method that plays an instrument ahead of the score, which is now ahead)
					std::string name = sharedData.instruments[lastInstrumentIndex].getName();
					std::string hint = (commands[1] == "delay" ? ", or to play it ahead of the score, see \\" + name + ".ahead" : "");
					return std::make_pair(instrumentExists, genErrorAt(commands[1], name + " has no " + commands[1] + " in its stack, see \\" + name + ".stack" + hint));
				}
				// a word after a dot is a method, and one that is none of the above is unknown (and not a melodic line)
				else if (hasDot) {
					return std::make_pair(instrumentExists, genErrorAt(commands[1], commands[1] + ": unknown method of " + commands[0]));
				}
				else {
					if (parsingBars && barsIterCounter == 1 && !firstInstForBarsSet) {
						firstInstForBarsIndex = lastInstrumentIndex;
						firstInstForBarsSet = true;
					}
					std::pair<int, std::string> p = parseMelodicLine({commands.begin()+commandNdxOffset, commands.end()}, lineNum, numLines);
					// a line without errors shows the warning of a command in it, if there is one
					if (p.first == 0 && !melodicLineWarning.empty()) p = std::make_pair(2, melodicLineWarning);
					if (p.first > 0) return std::make_pair(instrumentExists, genOutputFuncs(p));
					else return std::make_pair(instrumentExists, genOutput(p.second));
				}
			}
			else {
				cmdOutput.outputVec = commands;
				return std::make_pair(instrumentExists, cmdOutput);
			}
		}
	}
	return std::make_pair(instrumentExists, cmdOutput);
}

//--------------------------------------------------------------
//--------------------------------------------------------------
// \monitor.setup gives an instrument a sound of its own in the monitor, in place of its own sound (see monitorBarLoop()): a ugen,
// with the most notes it plays at once (those of the instrument by default), a SoundFont, as \instname.sndfont takes it, or off
// e.g. \monitor.setup {\violin \softsine}, \monitor.setup {\violin "~/sf2/piano.sf2" 0}, \monitor.setup {\violin off}
CmdOutput Session::monitorSetup(std::vector<std::string> args)
{
	if (args.size() >= 2 && args.front() == "{" && args.back() == "}") args = {args.begin() + 1, args.end() - 1};
	const std::string usage = "\\monitor.setup takes an instrument and the sound it is monitored with: a ugen, and the most notes it plays at once, "
		"a SoundFont, with its path, preset, and bank, or off, e.g. \\monitor.setup {\\violin \\softsine}";
	if (args.size() < 2) return genError(usage);
	std::string instName = (args[0][0] == '\\' ? args[0] : "\\" + args[0]);
	auto instIt = sharedData.instrumentIndexes.find(instName);
	if (instIt == sharedData.instrumentIndexes.end()) return genErrorAt(args[0], args[0] + " is not an instrument: " + usage);
	int index = instIt->second;
	Instrument& inst = sharedData.instruments[index];
	// the SoundFont of a setup before, which the next setup with a SoundFont gets again
	// and the stack slot it went through, if it had effects
	auto releaseSoundFont = [&]() {
		auto handle = monitorSetupSoundFonts.find(index);
		if (handle != monitorSetupSoundFonts.end()) sharedData.soundFonts.release(handle->second);
		freeMonitorSetupSlot(index);
	};
	if (args[1] == "off") {
		if (args.size() > 2) return genErrorAt(args[2], "\\monitor.setup with off takes nothing else");
		releaseSoundFont();
		monitorSetups.erase(index);
		return CmdOutput();
	}
	std::string ugenName = (args[1][0] == '\\' ? args[1] : "\\" + args[1]);
	if (ugens.count(ugenName)) {
		MonitorSetup setup;
		setup.ugen = ugenName;
		if (args.size() > 3) return genErrorAt(args[3], "\\monitor.setup with a ugen takes the most notes it plays at once after it, and nothing else");
		if (args.size() == 3) {
			if (!isNumber(args[2]) || std::stoi(args[2]) < 1 || std::stoi(args[2]) > 32) {
				return genErrorAt(args[2], "the most notes the ugen plays at once must be a whole number between 1 and 32, not " + args[2]);
			}
			setup.voices = std::stoi(args[2]);
		}
		if (!stackHasSource(ugenName.substr(1))) return genErrorAt(args[1], args[1] + " has no tone generator to play the notes of " + instName);
		releaseSoundFont();
		monitorSetups[index] = setup;
		return CmdOutput();
	}
	std::string path = args[1];
	if (path.size() < 3 || path.front() != '"' || path.back() != '"') {
		return genErrorAt(args[1], args[1] + " is not a ugen, or a SoundFont in a string: " + usage);
	}
	path = path.substr(1, path.size() - 2);
	if (startsWith(path, "~")) path = homeDirectory() + path.substr(1);
	else if (!std::filesystem::path(path).is_absolute()) path = (std::filesystem::path(dataDirectory) / path).string();
	// the preset and the bank, the numbers right after the path, and then the stack the SoundFont goes through: classes of Pyo and
	// ugens (e.g. freeverb, or \headverb), whose tone generators are layered with the SoundFont, and the most notes they play at once
	// after them (those of the instrument by default)
	int preset = 0, bank = 0;
	size_t at = 2;
	if (args.size() > at && (isNumber(args[at]) || isFloat(args[at]))) {
		if (!isNumber(args[at]) || std::stoi(args[at]) < 0 || std::stoi(args[at]) > 127) {
			return genErrorAt(args[at], "the SoundFont preset must be a number from 0 to 127, not " + args[at]);
		}
		preset = std::stoi(args[at++]);
		if (args.size() > at && (isNumber(args[at]) || isFloat(args[at]))) {
			if (!isNumber(args[at]) || std::stoi(args[at]) < 0 || std::stoi(args[at]) > 16383) {
				return genErrorAt(args[at], "the SoundFont bank must be a number from 0 to 16383, not " + args[at]);
			}
			bank = std::stoi(args[at++]);
		}
	}
	std::vector<std::string> classes(args.begin() + at, args.end());
	int voices = 0;
	if (!classes.empty() && (isNumber(classes.back()) || isFloat(classes.back()))) {
		const std::string& given = classes.back();
		if (!isNumber(given) || std::stoi(given) < 1 || std::stoi(given) > 32) {
			return genErrorAt(given, "the most notes the stack of the SoundFont plays at once must be a whole number between 1 and 32, not " + given);
		}
		voices = std::stoi(given);
		classes.pop_back();
		if (classes.empty()) return genErrorAt(given, "\\monitor.setup takes the most notes after the classes of Pyo or the ugens the SoundFont goes through, e.g. \\monitor.setup {" + instName + " \"piano.sf2\" 0 freeverb 3}");
	}
	if (!classes.empty()) {
#ifdef USEPYO
		// checked now, and resolved again every time the instrument is monitored, so that a ugen is copied as it is then
		ResolvedStages resolved;
		CmdOutput checked = resolveStackClasses(classes, resolved);
		if (checked.errorCode == 3) return checked;
#else
		return genError("a SoundFont goes through a stack with Python and pyo, which this LiveLily is built without");
#endif
	}
	// loaded now, as loading a file takes time, on a channel of its own that plays to the monitor
	startSoundStream();
	auto known = monitorSetupSoundFonts.find(index);
	int handle = (known != monitorSetupSoundFonts.end() ? known->second : -1);
	std::string error = sharedData.soundFonts.assign(path, bank, preset, handle, sampleRate);
	if (handle >= 0) monitorSetupSoundFonts[index] = handle;
	if (!error.empty()) return genErrorAt(args[1], error);
	// with a stack, the SoundFont goes through a stack slot of its own, kept for the next time, at the level of the stack (see
	// routeSoundFont()), and without one it plays to the monitor
	int destination = monitorOut;
	if (!classes.empty()) {
		auto slot = monitorSetupSlots.find(index);
		if (slot == monitorSetupSlots.end()) {
			auto free = std::find(soundFontSlots.begin(), soundFontSlots.end(), false);
			if (free == soundFontSlots.end()) {
				sharedData.soundFonts.release(handle);
				return genError("the SoundFont can't go through a stack: the SoundFonts of " + std::to_string(SoundFontPlayer::stackSlots) +
						" instruments, and of their sounds in the monitor, go through stacks already, which is the most");
			}
			*free = true;
			slot = monitorSetupSlots.emplace(index, (int)(free - soundFontSlots.begin())).first;
		}
		destination = SoundFontPlayer::toStack + slot->second;
	}
	else freeMonitorSetupSlot(index);
	error = sharedData.soundFonts.setDestination(handle, destination);
	if (!error.empty()) return genError(error);
	if (!classes.empty()) sharedData.soundFonts.setLevel(handle, 100);
	sharedData.soundFonts.setBendRange(handle, inst.bendRange);
	MonitorSetup setup;
	setup.soundFont = true;
	setup.classes = classes;
	setup.voices = voices;
	monitorSetups[index] = setup;
	return CmdOutput();
}

//--------------------------------------------------------------
// \monitor \barname plays a bar or loop through the channels of the monitor (see \monitor.out), while the performance plays on,
// e.g. \monitor \mybar, \monitor {\mybar \violin \viola 2}: instrument names, with or without a backslash, play it (all instruments
// if none is named), and a number is how many times it plays (once if none is given), and \monitor stop stops what is monitored
CmdOutput Session::monitorBarLoop(const std::string& barLoopName, int loopIndex, const std::vector<std::string>& args)
{
	MonitorRequest request;
	request.loop = loopIndex;
	if (args.size() == 1 && args[0] == "stop") request.stop = true;
	else {
		bool timesGiven = false;
		for (const std::string& arg : args) {
			if (arg == "stop") return genErrorAt(arg, "\\monitor stop takes nothing else, as it stops what is monitored");
			if (isNumber(arg) || isFloat(arg)) {
				if (timesGiven) return genErrorAt(arg, "\\monitor takes one number, how many times " + barLoopName + " plays");
				if (arg.find('.') != std::string::npos || std::stoi(arg) < 1) return genErrorAt(arg, "\\monitor plays " + barLoopName + " a whole number of times, from 1");
				request.times = std::stoi(arg);
				timesGiven = true;
				continue;
			}
			std::string name = (arg.size() > 0 && arg[0] == '\\' ? arg : "\\" + arg);
			auto it = sharedData.instrumentIndexes.find(name);
			if (it == sharedData.instrumentIndexes.end()) {
				return genErrorAt(arg, arg + ": \\monitor takes, after " + barLoopName + ", names of instruments and how many times it plays, "
						"e.g. \\monitor {" + barLoopName + " \\" + sharedData.instruments.begin()->second.getName() + " 2}");
			}
			if (std::find(request.instruments.begin(), request.instruments.end(), it->second) != request.instruments.end()) {
				return genErrorAt(arg, arg + " is named twice");
			}
			request.instruments.push_back(it->second);
		}
		if (sharedData.instruments.empty()) return genError("there are no instruments to monitor " + barLoopName + " with");
		bool named = !request.instruments.empty();
		if (!named) for (auto& inst : sharedData.instruments) request.instruments.push_back(inst.first);
		std::vector<int> instruments;
		for (int index : request.instruments) {
			Instrument& inst = sharedData.instruments[index];
			// a sound of its own for the monitor (see monitorSetup()), in place of a twin of its own sound
			auto setup = monitorSetups.find(index);
			if (setup != monitorSetups.end()) {
				if (setup->second.soundFont) {
					int handle = monitorSetupSoundFonts[index];
					sharedData.soundFonts.setBendRange(handle, inst.bendRange);
					request.soundFontTwins[index] = handle;
#ifdef USEPYO
					// the stack the SoundFont goes through, made again every time, so that its ugens are copied as they are now, with the SoundFont
					// as its first stage, reading the stack slot of the setup, and its tone generators, which play the notes too (see MonitorRequest)
					if (!setup->second.classes.empty()) {
						const std::string twinName = monitorTwinName(inst.getName());
						int voices = (setup->second.voices > 0 ? setup->second.voices : (inst.pyoStack.empty() ? 1 : inst.pyoVoices));
						ResolvedStages resolved;
						CmdOutput checked = resolveStackClasses(setup->second.classes, resolved);
						if (checked.errorCode == 3) return genError("\\" + inst.getName() + " can't play in the monitor: " + checked.errorStr);
						sharedData.pyo.eval("_livelily_stack_remove_('" + twinName + "')");
						int input = sharedData.pyo.soundFontInput() + monitorSetupSlots[index] * 2;
						std::string answer = sharedData.pyo.eval("_livelily_stack_soundfont_('" + twinName + "', " + std::to_string(input) + ", " + std::to_string(voices) + ")");
						if (startsWith(answer, "error: ")) return genError("\\" + inst.getName() + " can't play in the monitor: " + answer.substr(7));
						std::vector<Instrument::PyoStage> stack;
						CmdOutput built = addResolvedStages(twinName, stack, resolved, voices, false);
						if (built.errorCode == 3) return genError("\\" + inst.getName() + " can't play in the monitor: " + built.errorStr);
						sharedData.pyo.eval("_livelily_stack_out_('" + twinName + "', " + std::to_string(monitorOut) + ")");
						monitorPyoTwins.insert(twinName);
						request.pyoTwins[index] = twinName;
						for (const auto& values : resolved.values) {
							for (const auto& value : values) {
								if (!envelopesIn(value.second).empty()) request.envelopes.push_back(index);
							}
						}
					}
#endif
				}
				else {
#ifdef USEPYO
					if (!ugens.count(setup->second.ugen)) {
						return genError("\\" + inst.getName() + " is monitored with " + setup->second.ugen + ", which doesn't exist any more (see \\monitor.setup)");
					}
					int voices = (setup->second.voices > 0 ? setup->second.voices : (inst.pyoStack.empty() ? 1 : inst.pyoVoices));
					std::string twinName = monitorTwinName(inst.getName());
					std::string answer = sharedData.pyo.eval("_livelily_stack_twin_('" + setup->second.ugen.substr(1) + "', '" + twinName + "', " +
							std::to_string(monitorOut) + ", -1, " + std::to_string(voices) + ")");
					if (startsWith(answer, "error: ")) return genError("\\" + inst.getName() + " can't play in the monitor: " + answer.substr(7));
					monitorPyoTwins.insert(twinName);
					request.pyoTwins[index] = twinName;
					for (const Instrument::PyoStage& stage : ugens[setup->second.ugen].stages) {
						for (const auto& value : stage.values) {
							if (!envelopesIn(value.second).empty()) request.envelopes.push_back(index);
						}
					}
#endif
				}
				request.setups.push_back(index);
				instruments.push_back(index);
				continue;
			}
			if (inst.isMidi() && inst.getSoundFontChannel() < 0 && monitorMidiPort < 0) {
				return genError("\\" + inst.getName() + " plays MIDI, which the monitor plays to the port set with \\monitor.midiport, e.g. \\monitor.midiport 2");
			}
			// an instrument that only sends OSC has nothing to play in the monitor, which is fine when all instruments are monitored
			if (!inst.isMidi() && inst.pyoStack.empty()) {
				if (named) return genError("\\" + inst.getName() + " has no sound of its own (a SoundFont, a Pyo stack, or MIDI) to play in the monitor");
				continue;
			}
			const std::string name = "\\" + inst.getName();
			// the twin of a SoundFont is another channel of the synthesizer with the same program, which plays to the monitor
			// or, when the SoundFont goes through the stack of the instrument, to the copy of the stack, through a stack slot of its own
			// (both kept for the next time)
			bool throughStack = (inst.getSoundFontChannel() >= 0 && inst.soundFontSlot >= 0);
			if (inst.getSoundFontChannel() >= 0) {
				int destination = monitorOut;
				if (throughStack) {
					auto slot = monitorStackSlots.find(index);
					if (slot == monitorStackSlots.end()) {
						auto free = std::find(soundFontSlots.begin(), soundFontSlots.end(), false);
						if (free == soundFontSlots.end()) {
							return genError(name + " can't play in the monitor: the SoundFonts of " + std::to_string(SoundFontPlayer::stackSlots) +
									" instruments, and of their twins in the monitor, go through stacks already, which is the most");
						}
						*free = true;
						slot = monitorStackSlots.emplace(index, (int)(free - soundFontSlots.begin())).first;
					}
					destination = SoundFontPlayer::toStack + slot->second;
				}
				auto twin = monitorSoundFontTwins.find(index);
				int handle = (twin != monitorSoundFontTwins.end() ? twin->second : -1);
				std::string error = sharedData.soundFonts.twin(inst.getSoundFontChannel(), handle, destination);
				if (handle >= 0) monitorSoundFontTwins[index] = handle;
				if (!error.empty()) return genError(name + " can't play in the monitor: " + error);
				// its level is that of the stack, as for the SoundFont of the instrument (see routeSoundFont())
				if (throughStack) sharedData.soundFonts.setLevel(handle, 100);
				request.soundFontTwins[index] = handle;
			}
			// the twin of a Pyo stack is a copy of it, made again every time, so that it is the stack as it is now
			if (!inst.pyoStack.empty()) {
#ifdef USEPYO
				std::string twinName = monitorTwinName(inst.getName());
				int input = (throughStack ? sharedData.pyo.soundFontInput() + monitorStackSlots[index] * 2 : -1);
				std::string answer = sharedData.pyo.eval("_livelily_stack_twin_('" + inst.getName() + "', '" + twinName + "', " + std::to_string(monitorOut) +
						", " + std::to_string(input) + ")");
				if (startsWith(answer, "error: ")) return genError(name + " can't play in the monitor: " + answer.substr(7));
				monitorPyoTwins.insert(twinName);
				request.pyoTwins[index] = twinName;
#else
				if (named) return genError(name + " plays through Pyo, which this LiveLily is built without");
				continue;
#endif
			}
			instruments.push_back(index);
		}
		if (instruments.empty()) return genError("none of the instruments has a sound of its own (a SoundFont, a Pyo stack, or MIDI) to play in the monitor");
		request.instruments = instruments;
		request.midiPort = monitorMidiPort;
	}
	std::lock_guard<std::mutex> lock(sharedData.monitorMutex);
	sharedData.monitorRequests.push_back(request);
	sharedData.monitorPending = true;
	return CmdOutput();
}

std::pair<bool, CmdOutput> Session::isBarLoop(std::vector<std::string>& originalCommands, bool isMainCmd, int lineNum, int numLines)
{
	bool barLoopExists = false;
	CmdOutput cmdOutput = CmdOutput();
	if (sharedData.loopsIndexes.size() > 0) {
		std::string barLoopName;
		if (originalCommands[0].find(".") != std::string::npos) barLoopName = originalCommands[0].substr(0, originalCommands[0].find("."));
		else barLoopName = originalCommands[0];
		if (sharedData.loopsIndexes.find(barLoopName) != sharedData.loopsIndexes.end()) {
			barLoopExists = true;
			int indexLocal = sharedData.loopsIndexes[barLoopName];
			// the initial command is \barloopname which might be followed by a method
			// to separate the method we create a new vector that will copy the originalCommands vector
			// except from the first item where we trim the \barloopname. part
			bool hasDot = false;
			std::vector<std::string> commands;
			for (unsigned i = 0; i < originalCommands.size(); i++) {
				if (!i) {
					// separate the name of the bar/loop from the method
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
			// monitoring the bar or loop, through the channels of the monitor (see monitorBarLoop())
			if (hasDot && commands.size() > 1 && commands[1] == "monitor") {
				return std::make_pair(barLoopExists, genErrorAt(originalCommands[0], "a bar or loop is monitored with \\monitor, e.g. \\monitor " + barLoopName));
			}
			// a bar that is being defined, written in its own definition (also the bar a next version is defined for, which is the
			// bar the lines name, see cmdBar()), gives only the lines of its instruments that come before, e.g. \3.\inst1 in \bar 3 { }
			int definingIndex = (parsingBar ? (deferredTarget >= 0 ? deferredTarget : getLastLoopIndex()) : -1);
			if (definingIndex >= 0 && indexLocal == definingIndex && sharedData.barsIndexes.find(barLoopName) != sharedData.barsIndexes.end()) {
				bool instrumentMethod = (hasDot && commands.size() > 1 && sharedData.instrumentIndexes.find(commands[1]) != sharedData.instrumentIndexes.end());
				if (!instrumentMethod) {
					return std::make_pair(barLoopExists, genErrorAt(originalCommands[0], barLoopName + " is being defined, so in its lines it takes an instrument whose line "
							"comes before, e.g. " + barLoopName + ".\\" + sharedData.instruments.begin()->second.getName()));
				}
				if (!sharedData.instruments[sharedData.instrumentIndexes[commands[1]]].hasPassed()) {
					return std::make_pair(barLoopExists, genErrorAt(originalCommands[0], commands[1] + " has no line in " + barLoopName + " yet, its line must come before " +
							barLoopName + "." + commands[1]));
				}
				// the lines of the next version of a bar that plays are in that version
				if (deferredTarget >= 0) {
					std::vector<std::string> v = originalCommands;
					v[0] = nextVersionName(barLoopName) + "." + commands[1];
					return isBarLoop(v, isMainCmd, lineNum, numLines);
				}
			}
			if (commands.size() > 1) {
				if (!hasDot) {
					// in certain cases we might use a bar name as an argument with more arguments following
					// in such a case we must ignore all following arguments that are not concatenated with a dot
					unsigned sizeBeforeDeleting = commands.size();
					for (unsigned j = 1; j < sizeBeforeDeleting; j++) {
						commands.pop_back();
					}
				}
				else if (sharedData.loopsIndexes.find(commands[0]) != sharedData.loopsIndexes.end() && sharedData.instrumentIndexes.find(commands[1]) != sharedData.instrumentIndexes.end()) {
					unsigned sizeBeforeDeleting = commands.size();
					for (unsigned j = 2; j < sizeBeforeDeleting; j++) {
						commands.pop_back();
					}
				}
			}
			// \barname.export xml|mxl|midi and \loopname.export: the bars as a MusicXML file (.musicxml, or compressed, .mxl), or a MIDI
			// file (.mid), named after the bar or loop, or at a path, which is relative to the folder of the file of the pane (or to the
			// home folder, if it has no file), see ScoreExporter
			if (commands.size() > 1 && commands[1] == "export") {
				if (!hasDot) return std::make_pair(barLoopExists, genError("\"export\" is a method, must be concatenated to the bar or loop name with a dot"));
				// a bar is a loop of itself
				std::vector<ExportBar> bars;
				for (int bar : sharedData.loopData[indexLocal]) bars.push_back({bar, {}});
				if (bars.empty()) return std::make_pair(barLoopExists, genErrorAt(barLoopName, barLoopName + " has no bars"));
				return std::make_pair(barLoopExists, exportScore(bars, commands[0].substr(1), {commands.begin() + 2, commands.end()}));
			}
			// \barname.insert \inst c'4 d' e' f' inserts the melodic line of an instrument in a bar, and \barname.change replaces the line
			// it has (see addLineToBar())
			if (commands.size() > 1 && (commands[1] == "insert" || commands[1] == "change") && hasDot) {
				if (sharedData.barsIndexes.find(commands[0]) == sharedData.barsIndexes.end()) {
					return std::make_pair(barLoopExists, genErrorAt(commands[0], "\"" + commands[1] + "\" is a method of bars, and " + commands[0] + " is a loop"));
				}
				if (!isMainCmd) return std::make_pair(barLoopExists, genError(originalCommands[0] + " must be at the start of a line"));
				return std::make_pair(barLoopExists, addLineToBar(commands[0], {commands.begin() + 2, commands.end()}, lineNum, numLines, commands[1] == "change"));
			}
			// goto and locate have raw arguments (see CommandSpec): they take a bar or loop name as it is written, or a value, which is evaluated here
			// e.g. \myloop.goto \1, or \myloop.goto {\rand 1 4}
			if (commands.size() > 2 && (commands[1] == "goto" || commands[1] == "locate") && sharedData.loopsIndexes.find(commands[2]) == sharedData.loopsIndexes.end()) {
				std::vector<std::string> args = {commands.begin()+2, commands.end()};
				if (args.size() > 1 && args.front() == "{" && args.back() == "}") args = {args.begin()+1, args.end()-1};
				CmdOutput evaluated = evalArgs(args, lineNum, numLines);
				if (evaluated.errorCode == 3) return std::make_pair(barLoopExists, evaluated);
				commands.resize(2);
				commands.insert(commands.end(), evaluated.outputVec.begin(), evaluated.outputVec.end());
			}
			if (commands.size() > 1) {
				if (commands[1].compare("goto") == 0 || commands[1].compare("locate") == 0) {
					if (!hasDot) {
						return std::make_pair(barLoopExists, genError("\"goto\" and \"locate\" and instrument names as methods must be concatenated to the loop name with a dot"));
					}
					if ((commands[1].compare("goto") == 0 || commands[1].compare("locate") == 0) && sharedData.barsIndexes.find(commands[0]) != sharedData.barsIndexes.end()) {
						return std::make_pair(barLoopExists, genError("\"goto\" and \"locate\" methods are aimed at loops, not bars"));
					}
				}
				else if (sharedData.instrumentIndexes.find(commands[1]) == sharedData.instrumentIndexes.end()) {
					return std::make_pair(barLoopExists, genError("if methods or arguments are provided to a bar/loop, first must be \"goto\", \"locate\", or name of instrument"));
				}
				if (commands.size() < 3 && commands[1].compare("goto") == 0) {
					return std::make_pair(barLoopExists, genError("\"goto\" takes one argument, the bar/loop-name/index to go to"));
				}
				if (commands.size() < 3 && commands[1].compare("locate") == 0) {
					return std::make_pair(barLoopExists, genError("\"locate\" takes one argument, the bar/loop name to locate"));
				}
				if (commands.size() == 3) {
					{
						if (sharedData.instrumentIndexes.find(commands[1]) != sharedData.instrumentIndexes.end()) {
							return std::make_pair(barLoopExists, genError("a bar/loop with an instrument name as a method takes no arguments"));
						}
						// find() and not [], which would add the argument to the loops, if it is not a bar or loop
						auto argIt = sharedData.loopsIndexes.find(commands[2]);
						auto it = (argIt == sharedData.loopsIndexes.end() ? sharedData.loopData[indexLocal].end() :
								find(sharedData.loopData[indexLocal].begin(), sharedData.loopData[indexLocal].end(), argIt->second));
						int gotoIndexOrBarName = 0;
						if (it == sharedData.loopData[indexLocal].end()) {
							// "locate" gives the index of a bar or loop, so it takes a name, and only "goto" takes an index
							if (isNumber(commands[2]) && commands[1].compare("locate") == 0) {
								return std::make_pair(barLoopExists, genError("\"locate\" takes the name of a bar or loop, not an index"));
							}
							if (isNumber(commands[2])) {
								size_t indexToGoto = stoi(commands[2]);
								if (indexToGoto < 1) {
									return std::make_pair(barLoopExists, genError("index to \"goto\" must be greater than 0"));
								}
								if (indexToGoto <= sharedData.loopData[indexLocal].size()) {
									sharedData.thisBarIndex = indexToGoto - 1; // argument is 1-based
									gotoIndexOrBarName = 1;
								}
								else {
									return std::make_pair(barLoopExists, genError("index to \"goto\" is greater than loop's size"));
								}
							}
							else {
								return std::make_pair(barLoopExists, genErrorAt(commands[2], commands[2] + " doesn't exist in " + sharedData.loopsOrdered[indexLocal]));
							}
						}
						if (commands[1].compare("goto") == 0) {
							if (gotoIndexOrBarName == 0) sharedData.thisBarIndex = it - sharedData.loopData[indexLocal].begin();
							OscMessage m;
							m.setAddress("/thisloopndx");
							m.addIntArg(sharedData.thisBarIndex);
							sendToParts(m, false);
							m.clear();
						}
						else {
							return std::make_pair(barLoopExists, genOutput(std::to_string(it - sharedData.loopData[indexLocal].begin() + 1)));
						}
					}
				}
				else if (commands.size() == 2) {
					if (sharedData.instrumentIndexes.find(commands[1]) == sharedData.instrumentIndexes.end()) {
						return std::make_pair(barLoopExists, genErrorAt(commands[1], commands[1] + ": unknown method of " + commands[0]));
					}
					{
						// first check if this is a loop and not a bar
						if (sharedData.barsIndexes.find(barLoopName) == sharedData.barsIndexes.end()) {
							std::vector<std::string> v;
							for (int i : sharedData.loopData[sharedData.loopsIndexes[barLoopName]]) {
								v.push_back(sharedData.loopsOrdered.at(i) + "." + commands[1]);
								v.push_back("|");
							}
							// remove the last slash
							v.pop_back();
							return std::make_pair(barLoopExists, genOutput(v, true)); // a bar or loop name ignores what follows it, which stays in the line
						}
						std::vector<std::string> barLinesTokens = tokenizeString(sharedData.barLines[barLoopName], "\n");
						for (auto it = barLinesTokens.begin(); it != barLinesTokens.end(); ++it) {
							std::vector<std::string> instBarLinesTokens = tokenizeLine(*it);
							size_t instNameNdx = 0;
							// bar definitions have their lines indented by a horizontal tab written as single white spaces
							// these white spaces have been left out when the string is tokenized
							// below we determine which token in the vector to look at, which must be the first after these spaces
							if (instBarLinesTokens.size() > 0 && startsWith(instBarLinesTokens.at(0), "\t")) instNameNdx++;
							if (instBarLinesTokens.size() > 0 && instBarLinesTokens.at(0).substr(instNameNdx) == commands[1]) {
								std::vector<std::string> v = {instBarLinesTokens.begin()+1, instBarLinesTokens.end()};
								return std::make_pair(barLoopExists, genOutput(v, true)); // a bar or loop name ignores what follows it, which stays in the line
							}
						}
						return std::make_pair(barLoopExists, genErrorAt(commands[1], "couldn't find " + commands[1] + " in " + barLoopName));
					}
				}
			}
			else {
				if (isMainCmd) {
					// without any arguments and as a main command we're calling a loop to be played
					sharedData.tempLoopIndex = sharedData.loopsIndexes[commands[0]];
					if (sequencer.isThreadRunning()) {
						sequencer.update();
						frontend->scoreMustUpdate();
						OscMessage m;
						m.setAddress("/update");
						m.addIntArg(sharedData.tempLoopIndex);
						sendToParts(m, true);
						m.clear();
						// ties at the end of bars that are followed by other notes are ignored
						// (with the sequencer idle, this is checked when it starts, see \score.play)
						std::string warning = tieWarning(sharedData.tempLoopIndex);
						if (!warning.empty()) return std::make_pair(barLoopExists, genWarning(warning));
					}
					else {
						sharedData.loopIndex = sharedData.tempLoopIndex;
						sendLoopIndexToParts();
						frontend->loopChanged();
					}
				}
				else {
					std::vector<std::string> v;
					// first check if this is a loop and not a bar
					if (sharedData.barsIndexes.find(barLoopName) == sharedData.barsIndexes.end()) {
						for (int i : sharedData.loopData[sharedData.loopsIndexes[barLoopName]]) {
							v.push_back(sharedData.loopsOrdered.at(i));
							v.push_back("|");
						}
						// remove the last slash
						v.pop_back();
					}
					else {
						v = tokenizeLine(sharedData.barLines[barLoopName]);
					}
					return std::make_pair(barLoopExists, genOutput(v, true)); // a bar or loop name ignores what follows it, which stays in the line
				}
			}
		}
	}
	return std::make_pair(barLoopExists, cmdOutput);
}

//--------------------------------------------------------------
std::pair<bool, CmdOutput> Session::isFunction(std::vector<std::string>& commands, int lineNum, int numLines)
{
	bool functionExists = false;
	bool executeFunction = false;
	CmdOutput cmdOutput = CmdOutput();
	// this function is called from both the main and the sequencer thread
	// so we copy what we need from the function while holding the lock
	// and then execute its body without holding it, as executing it calls parseString()
	int funcNdx = -1;
	std::string calledFunction;
	std::string functionBody;
	std::vector<int> bodyLineOffsets;
	std::vector<std::string> storedArgs;
	std::string onReleaseFuncName;
	{
		std::lock_guard<std::mutex> lock(sharedData.functionsMutex);
		if (functionIndexes.size() > 0) {
			std::string functionName;
			if (commands[0].find(".") != std::string::npos) functionName = commands[0].substr(0, commands[0].find("."));
			else functionName = commands[0];
			if (functionIndexes.find(functionName) != functionIndexes.end()) {
				functionExists = true;
				executeFunction = true;
				lastFunctionIndex = functionIndexes[functionName];
				funcNdx = lastFunctionIndex;
				// functionFuncs() uses lastFunctionIndex, so it must be called while holding the lock
				onReleaseFuncNdx = -1;
				cmdOutput = functionFuncs(commands);
				if (cmdOutput.errorCode > 0) return std::make_pair(functionExists, std::move(cmdOutput));
				// a function unbound with \func.unbind runs the function set with its .onrelease, by its name, after the lock is released (below)
				if (onReleaseFuncNdx > -1) {
					auto onReleaseIt = sharedData.functions.find(onReleaseFuncNdx);
					if (onReleaseIt != sharedData.functions.end()) onReleaseFuncName = onReleaseIt->second.getName();
					onReleaseFuncNdx = -1;
				}
				if (!cmdOutput.outputVec.empty() && cmdOutput.outputVec[0].compare("noexec") == 0) executeFunction = false;
				if (executeFunction) {
					functionBody = sharedData.functions[funcNdx].printStr();
					calledFunction = functionName;
					bodyLineOffsets = sharedData.functions[funcNdx].getLineOffsets();
					for (int i = 0; i < sharedData.functions[funcNdx].getNumArgs(); i++) {
						storedArgs.push_back(sharedData.functions[funcNdx].getArgument(i));
					}
				}
			}
		}
	}
	if (!onReleaseFuncName.empty()) {
		CmdInput cmdInput = {{onReleaseFuncName}, std::vector<std::string>(), false, true};
		return std::make_pair(functionExists, parseCommand(cmdInput, lineNum, numLines));
	}
	if (functionExists && executeFunction) {
		// the return value of this call (see \return), which a function called inside its body doesn't change, as it has its own
		FunctionReturnFrame returnFrame;
		// its arguments, as $1, $2, etc. give them, for $n and $.traverse (see cmdRepeat())
		std::vector<std::string> args;
		size_t numArgs = std::max(storedArgs.size(), commands.size() > 0 ? commands.size() - 1 : 0);
		for (size_t i = 0; i < numArgs; i++) args.push_back(i < storedArgs.size() ? storedArgs[i] : commands[i+1]);
		FunctionCallFrame callFrame(args);
		FunctionListsFrame listsFrame(*this);
		std::vector<std::string> functionLines = tokenizeString(functionBody, "\n");
		// the lines of the body give their tracebacks at their lines in the definition, counted from its \function line
		// and the call gives an error of the body at its own line too (see setTracebackAt())
		bool atBodyLines = bodyLineOffsets.size() == functionLines.size();
		// the bound function called by callBoundFunction(), whose call is its \function line
		bool boundCall = atBodyLines && bodyFrames.empty() && calledFunction == currentBoundFunction;
		struct FrameGuard {
			bool pushed;
			FrameGuard(bool push, const std::string& name, int line) : pushed(push) { if (pushed) bodyFrames.push_back({name, line}); }
			~FrameGuard() { if (pushed) bodyFrames.pop_back(); }
		} frameGuard(atBodyLines, calledFunction, lineNum);
		std::pair<int, std::string> p = std::make_pair(0, "");
		// the lines of the body with their $ arguments replaced
		std::vector<std::string> bodyLines;
		for (std::string line : functionLines) {
			// detect $ args and replace them with actual args
			// a $ arg is a $ followed by digits (e.g. $1 or $12), and inside a string, in curly brackets (e.g. "{$1}")
			// $n is replaced by the n-th argument set with .setargs, if there are at least n such arguments,
			// otherwise by the n-th argument the function is called with (commands[n], as commands[0] is the function name),
			// otherwise by 0
			// $0 is not an argument and is left as is
			// $# is the number of arguments: those the function is called with, or those set with .setargs, if there are more
			// (as in a shell), e.g. \print $# prints 2 for \myfunc a b
			// the line is scanned once from left to right, so text inserted by an argument is never scanned again
			// inside a string, only {$1} (or {$#}) is replaced, by the argument without its quotes, as in an f-string of Python
			// and $1 and $# inside {$[...]} and inside an expression in curly brackets (e.g. "{\\add $1 1}", see interpolateArgIndexes())
			// without quotes too, so that the string isn't closed, and any other $ in a string stays as it is
			std::string lineWithArgs;
			size_t pos = 0;
			bool inString = false;
			int quoteDepth = 0;
			// the depth of the square brackets of {$[...]} in a string, and of the curly brackets of {\\expression} in a string
			int argDepth = 0, exprDepth = 0;
			while (pos < line.size()) {
				if (line[pos] == '"') {
					// (a pair of quotes nested in the string, after ^ or _, doesn't start or end it, see stepQuotes())
					int before = quoteDepth;
					inString = stepQuotes(line, pos, quoteDepth);
					if (before == 0 || quoteDepth == 0) argDepth = exprDepth = 0;
				}
				if (inString && line.compare(pos, 3, "{$[") == 0) {
					argDepth = 1;
					lineWithArgs += "{$[";
					pos += 3;
					continue;
				}
				if (inString && argDepth == 0 && exprDepth == 0 && isStringExpressionAt(line, pos)) {
					exprDepth = 1;
					lineWithArgs += "{\\";
					pos += 2;
					continue;
				}
				if (inString && argDepth > 0) {
					if (line[pos] == '[') argDepth++;
					else if (line[pos] == ']') argDepth--;
				}
				if (inString && exprDepth > 0) {
					if (line[pos] == '{') exprDepth++;
					else if (line[pos] == '}') exprDepth--;
				}
				if (inString && !((argDepth > 0 || exprDepth > 0) && line[pos] == '$')) {
					if (line[pos] == '{' && pos + 2 < line.size() && line[pos+1] == '$') {
						size_t close = line.find('}', pos);
						std::string inner = (close == std::string::npos ? "" : line.substr(pos + 2, close - pos - 2));
						if (inner == "#") {
							lineWithArgs += std::to_string(std::max(storedArgs.size(), commands.size() > 0 ? commands.size() - 1 : 0));
							pos = close + 1;
							continue;
						}
						if (!inner.empty() && inner.size() <= 6 && inner.find_first_not_of("0123456789") == std::string::npos && stoi(inner) > 0) {
							size_t dollarVal = (size_t)stoi(inner);
							if (dollarVal <= storedArgs.size()) lineWithArgs += unquoted(storedArgs[dollarVal-1]);
							else if (dollarVal < commands.size()) lineWithArgs += unquoted(commands[dollarVal]);
							else lineWithArgs += "0";
							pos = close + 1;
							continue;
						}
					}
					lineWithArgs += line[pos++];
					continue;
				}
				if (line[pos] != '$') {
					lineWithArgs += line[pos++];
					continue;
				}
				if (pos + 1 < line.size() && line[pos+1] == '#') {
					size_t numArgs = std::max(storedArgs.size(), commands.size() > 0 ? commands.size() - 1 : 0);
					lineWithArgs += std::to_string(numArgs);
					pos += 2;
					continue;
				}
				// the digits after the $, up to the first character that isn't one, so that an argument can be inside a string
				// (e.g. "$1", or "$1 c'4") or followed by other characters
				size_t endNdx = pos + 1;
				while (endNdx < line.size() && isdigit((unsigned char)line[endNdx])) endNdx++;
				std::string digits = line.substr(pos+1, endNdx-pos-1);
				// limit the number of digits so that stoi() can't overflow
				if (digits.empty() || digits.size() > 6 || stoi(digits) == 0) {
					lineWithArgs += line[pos++];
					continue;
				}
				size_t dollarVal = (size_t)stoi(digits);
				std::string arg = "0";
				if (dollarVal <= storedArgs.size()) arg = storedArgs[dollarVal-1];
				else if (dollarVal < commands.size()) arg = commands[dollarVal];
				lineWithArgs += (inString ? unquoted(arg) : arg);
				pos = endNdx;
			}
			bodyLines.push_back(lineWithArgs);
		}
		// split the body into chunks the same way the editor does (definitions like bars, and single lines)
		// and parse each chunk separately, so that each definition is finished before the next chunk is parsed
		for (const BracketChunk& chunk : CodeText::findBracketChunksInLines(bodyLines)) {
			if (chunk.errorLine > -1) {
				return std::make_pair(functionExists, genError(chunk.errorStr + " in the body of the function"));
			}
			std::vector<std::pair<int, std::string>> chunkLines;
			for (int i = chunk.top; i <= chunk.bottom; i++) {
				// the lines of a function body get their line numbers in the definition, or the line number of the call if they are not known
				chunkLines.push_back(std::make_pair(atBodyLines ? bodyLineOffsets[i] : lineNum, bodyLines[i]));
			}
			p = parseLines(chunkLines, numLines, true);
			if (p.first == 3) { // on error, return
				// the error of a line of a bound function's body is shown at that line, so it is not given again at the call
				// which would show it at the \function line too, unless the line is the \function line (e.g. \function f { \print \x })
				// where the call, which ends without an error, would clear it
				if (boundCall && bodyLineOffsets[chunk.top] != 0) return std::make_pair(functionExists, CmdOutput());
				return std::make_pair(functionExists, genError(p.second));
			}
			// \return ends the function, and the lines after it are not run
			if (functionReturns.back().returned) break;
		}
		// the value given with \return, which replaces the function and its arguments when it is called inside a line
		bool hasReturnValue = functionReturns.back().returned;
		std::vector<std::string> returnValue = functionReturns.back().value;
		int onUnbindFuncNdx = -1;
		std::string onUnbindFuncName;
		{
			std::lock_guard<std::mutex> lock(sharedData.functionsMutex);
			// use find() instead of [], as the functions might have been cleared while the body was executing
			auto funcIt = sharedData.functions.find(funcNdx);
			if (funcIt != sharedData.functions.end()) {
				onUnbindFuncNdx = funcIt->second.incrementCallCounter();
				if (onUnbindFuncNdx > -1) {
					auto onUnbindIt = sharedData.functions.find(onUnbindFuncNdx);
					if (onUnbindIt != sharedData.functions.end()) onUnbindFuncName = onUnbindIt->second.getName();
					else onUnbindFuncNdx = -1;
				}
			}
		}
		if (onUnbindFuncNdx > -1) {
			CmdInput cmdInput = {{onUnbindFuncName}, std::vector<std::string>(), false, true};
			CmdOutput unbound = parseCommand(cmdInput, lineNum, numLines);
			if (hasReturnValue && unbound.errorCode < 3) return std::make_pair(functionExists, genOutput(returnValue));
			return std::make_pair(functionExists, unbound);
		}
		else {
			if (hasReturnValue) return std::make_pair(functionExists, genOutput(returnValue));
			// if we're not unbinding the function, a warning of its last line is given again
			// (its notes, e.g. of \print, stay at the line of the call, as its lines print them, see lineNotes)
			if (p.first == 2 && !boundCall) return std::make_pair(functionExists, genWarning(p.second));
		}
	}
	return std::make_pair(functionExists, std::move(cmdOutput));
}

//--------------------------------------------------------------
std::pair<bool, CmdOutput> Session::isList(std::vector<std::string>& originalCommands, int lineNum, int numLines)
{
	bool listExists = false;
	CmdOutput cmdOutput = CmdOutput();
	if (listIndexes.size() > 0) {
		std::string listName;
		if (originalCommands[0].find(".") != std::string::npos) listName = originalCommands[0].substr(0, originalCommands[0].find("."));
		else listName = originalCommands[0];
		if (listIndexes.find(listName) != listIndexes.end()) {
			listExists = true;
			lastListIndex = listIndexes[listName];
			// the initial command is listname which might be followed by a method
			// to separate the method we create a new vector that will copy the originalCommands vector
			// except from the first item where we trim the \listname. part
			bool hasDot = false;
			std::vector<std::string> commands;
			for (unsigned i = 0; i < originalCommands.size(); i++) {
				if (!i) {
					// separate the name of the list from the method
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
			// a list alone gives its items (e.g. \print \files), as it does as an argument of a function
			if (commands.size() < 2) {
				const std::list<std::string>& items = listMap[lastListIndex];
				cmdOutput.outputVec.assign(items.begin(), items.end());
				return std::make_pair(listExists, cmdOutput);
			}
			if (hasDot && (commands[1] == "append" || commands[1] == "insert" || commands[1] == "index" || commands[1] == "remove" || commands[1] == "clear" || commands[1] == "len")) {
				return std::make_pair(listExists, listMethod(listName, commands[1], {commands.begin() + 2, commands.end()}, lineNum, numLines));
			}
			if (commands[1].compare("traverse") == 0) {
				if (!hasDot) {
					return std::make_pair(listExists, genError("methods must be concatenated to the list name with a dot"));
				}
				// the lines to execute for every item are in curly brackets, in this line or in the lines below it
				std::string body = genStrFromVec({commands.begin()+2, commands.end()});
				size_t firstNonSpace = body.find_first_not_of(" \t");
				if (firstNonSpace == std::string::npos || body[firstNonSpace] != '{') {
					return std::make_pair(listExists, genError("\"traverse\" takes the lines to execute for every item in curly brackets"));
				}
				body = body.substr(firstNonSpace + 1);
				listIndexCounter = 0;
				traverseLines.clear();
				traverseDepth = 1 + curlyBracketBalance(body);
				if (traverseDepth > 0) {
					// the closing curly bracket is in a line below, so the lines are collected until then (see parseString())
					while (!body.empty() && isspace(body.front())) body.erase(0, 1);
					while (!body.empty() && isspace(body.back())) body.pop_back();
					if (!body.empty()) traverseLines.push_back(std::make_pair(lineNum, body));
					traversingList = true;
					return std::make_pair(listExists, cmdOutput);
				}
				// all in this line
				size_t closing = body.rfind('}');
				body = body.substr(0, closing);
				while (!body.empty() && isspace(body.back())) body.pop_back();
				if (!body.empty()) traverseLines.push_back(std::make_pair(lineNum, body));
				cmdOutput = traverseList(numLines);
				return std::make_pair(listExists, cmdOutput);
			}
			else if (isNumber(commands[1])) {
				std::pair<int, std::string> p = listItemExists(stoi(commands[1]), listName);
				// the item (code 0) or the error of a wrong index
				return std::make_pair(listExists, listItemOutput(p, lineNum, numLines));
			}
			else {
				// the index alone (e.g. the variable \i of \l.\i), as what follows it in the line (e.g. \equal {\l.\i "a"}) is not its argument
				std::vector<std::string> v = {commands[1]};
				cmdOutput = parseCommand(genCmdInput(v), lineNum, numLines);
				if (cmdOutput.errorCode > 0) {
					return std::make_pair(listExists, cmdOutput);
				}
				else {
					if (!isNumber(cmdOutput.outputVec[0])) {
						return std::make_pair(listExists, genError("a list can only be indexed with an integer"));
					}
					long listItemNdx = stoi(cmdOutput.outputVec[0]);
					std::pair<int, std::string> p = listItemExists(listItemNdx, listName);
					// the item (code 0) or the error of a wrong index
					return std::make_pair(listExists, listItemOutput(p, lineNum, numLines));
				}
			}
		}
	}
	return std::make_pair(listExists, cmdOutput);
}

//--------------------------------------------------------------
CmdOutput Session::listValues(std::vector<std::string> args, bool spliceLists, std::vector<std::string>& values, int lineNum, int numLines)
{
	// the values of the items of a list (see listMethod() and cmdList()): evaluated (e.g. \add \x 1 is a number, and \bars gives the
	// names of the bars, each one an item), but a name of a bar, a loop, or a function stays as it is written, as the items of \list are,
	// and a name of a list gives its items with spliceLists (or stays as it is written)
	std::vector<std::string> names;
	for (std::string& arg : args) {
		NameKind kind = nameKind(arg);
		if (arg.find('.') == std::string::npos && (kind == NameKind::loop || kind == NameKind::function || kind == NameKind::list)) {
			names.push_back(arg);
			arg = "\x01" + std::to_string(names.size() - 1);
		}
	}
	CmdOutput evaluated = evalArgs(args, lineNum, numLines);
	if (evaluated.errorCode == 3) return evaluated;
	values.clear();
	for (const std::string& value : evaluated.outputVec) {
		if (value.size() > 1 && value[0] == '\x01') {
			const std::string& name = names.at(std::stoul(value.substr(1)));
			auto list = listIndexes.find(name);
			if (spliceLists && list != listIndexes.end()) {
				const std::list<std::string>& listItems = listMap[list->second];
				values.insert(values.end(), listItems.begin(), listItems.end());
			}
			else {
				values.push_back(name);
			}
		}
		else {
			values.push_back(value);
		}
	}
	return CmdOutput();
}

//--------------------------------------------------------------
CmdOutput Session::listMethod(const std::string& listName, const std::string& method, std::vector<std::string> args, int lineNum, int numLines)
{
	// \l.append x (one or more items at the end), \l.insert x y (items y at index x, from 1, the last index + 1 at the end),
	// \l.index y (the index of the first item y, from 1, or 0 if the list has none), and \l.remove y (the first item y)
	// and \l.clear (no items); the values are evaluated (e.g. \l.append \add \x 1 appends a number, and \l.append \bars the names of the
	// bars), but a name of a bar, a loop, or a function stays as it is written (e.g. \l.append \b8 appends the bar, not its notes), as the
	// items of \list are, and a name of a list gives its items to append and insert (see listValues())
	std::list<std::string>& items = listMap[listIndexes.at(listName)];
	if (args.size() >= 2 && args.front() == "{" && args.back() == "}") args = {args.begin() + 1, args.end() - 1};
	// len gives the number of items
	if (method == "len") {
		if (!args.empty()) return genErrorAt(args[0], "len takes no arguments");
		return genOutput(std::to_string(items.size()));
	}
	// clear empties the list
	if (method == "clear") {
		if (!args.empty()) return genErrorAt(args[0], "clear takes no arguments");
		items.clear();
		return CmdOutput();
	}
	const std::string usage = (method == "insert" ? listName + ".insert takes an index and the items to insert at it, e.g. " + listName + ".insert 2 foo" :
			listName + "." + method + " takes " + (method == "append" ? "the items to append" : "an item") + ", e.g. " + listName + "." + method + " foo");
	if (args.empty() || (method == "insert" && args.size() < 2)) return genError(usage);
	// append and insert add the items of a list (e.g. \l.append \other), and the others look for the name of the list
	std::vector<std::string> values;
	CmdOutput evaluated = listValues(args, method == "append" || method == "insert", values, lineNum, numLines);
	if (evaluated.errorCode == 3) return evaluated;
	if (method == "append") {
		items.insert(items.end(), values.begin(), values.end());
		return CmdOutput();
	}
	if (method == "insert") {
		if (values.size() < 2) return genError(usage);
		if (!isNumber(values[0])) return genErrorAt(values[0], "the index of insert is a whole number, from 1, not " + values[0]);
		long index = std::stol(values[0]);
		if (index < 1 || index > (long)items.size() + 1) {
			return genErrorAt(values[0], "the index of insert is from 1 to " + std::to_string(items.size() + 1) + " (the end of " + listName + "), not " + values[0]);
		}
		items.insert(std::next(items.begin(), index - 1), values.begin() + 1, values.end());
		return CmdOutput();
	}
	if (values.size() != 1) return genError(usage);
	auto found = std::find(items.begin(), items.end(), values[0]);
	if (method == "index") {
		return genOutput(found == items.end() ? "0" : std::to_string(std::distance(items.begin(), found) + 1));
	}
	// remove
	if (found == items.end()) return genErrorAt(args[0], listName + " has no item " + values[0]);
	items.erase(found);
	return CmdOutput();
}

//--------------------------------------------------------------
CmdOutput Session::listItemOutput(std::pair<int, std::string> item, int lineNum, int numLines)
{
	// the items of a list are stored as they are written (see CommandSpec), so an item that is a command (e.g. a bar or an instrument name)
	// is evaluated when it is read, and gives its output (e.g. the lines of the bar), as if it were written in its place
	const std::string& str = item.second;
	bool isCommand = isCommandToken(str);
	// an item ignores what follows it, which stays in the line (see genOutput())
	if (item.first > 0) return genOutputFuncs(item);
	if (!isCommand) return genOutput(str, true);
	CmdOutput evaluated = evalArgs({str}, lineNum, numLines);
	evaluated.keepsArgs = true;
	return evaluated;
}

//--------------------------------------------------------------
std::pair<int, std::string> Session::listItemExists(long listItemNdx, const std::string& listName)
{
	if (listItemNdx < 1) {
		return std::make_pair(3, "lists are 1-based indexed, the first item is 1");
	}
	if ((size_t)listItemNdx > listMap[lastListIndex].size()) {
		size_t size = listMap[lastListIndex].size();
		if (errorCause.empty()) errorCause = std::to_string(listItemNdx);
		return std::make_pair(3, listName + " has " + std::to_string(size) + (size == 1 ? " item, not " : " items, not ") + std::to_string(listItemNdx));
	}
	listItemNdx--; // LiveLily is 1-based counting
	auto lit = listMap[lastListIndex].begin();
	std::advance(lit, listItemNdx);
	return std::make_pair(0, *lit);
}

//--------------------------------------------------------------
std::pair<bool, CmdOutput> Session::isOscClient(std::vector<std::string>& originalCommands, int lineNum, int numLines)
{
	bool oscClientExists = false;
	CmdOutput cmdOutput = CmdOutput();
	if (oscClients.size() > 0) {
		std::string oscClientName;
		if (originalCommands[0].find(".") != std::string::npos) oscClientName = originalCommands[0].substr(0, originalCommands[0].find("."));
		else oscClientName = originalCommands[0];
		if (oscClients.find(oscClientName) != oscClients.end()) {
			oscClientExists = true;
			// the initial command is \oscclientname which might be followed by a method
			// to separate the method we create a new vector that will copy the originalCommands vector
			// except from the first item where we trim the \oscclientname. part
			bool hasDot = false;
			std::vector<std::string> commands;
			for (unsigned i = 0; i < originalCommands.size(); i++) {
				if (!i) {
					// separate the name of the OSC client from the method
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
			if (!hasDot) {
				return std::make_pair(oscClientExists, genError("OSC client name and method must be concatenated with a dot"));
			}
			if (commands.size() < 2) {
				return std::make_pair(oscClientExists, genWarning("no methods provided"));
			}
			bool sendingBar = false;
			for (unsigned i = 1; i < commands.size(); i++) {
				if (commands[i].compare("setup") == 0) {
					if (i > 1) {
						return std::make_pair(oscClientExists, genError("\"setup\" can't be combined with other commands"));
					}
					if (commands.size() > i+3) {
						return std::make_pair(oscClientExists, genError("\"setup\" takes two arguments maximum, host IP and port"));
					}
					if (commands.size() < i+2) {
						return std::make_pair(oscClientExists, genError("\"setup\" takes the port number, and optionally the host IP before it"));
					}
					std::string host;
					int port;
					if (commands.size() > i+2) {
						if (isNumber(commands[i+1]) || !isNumber(commands[i+2])) {
							return std::make_pair(oscClientExists, genError("when two arguments are provided to \"setup\", the first must be the IP address"));
						}
						host = commands[i+1];
						port = stoi(commands[i+2]);
					}
					else {
						if (isNumber(commands[i+1])) {
							host = "localhost";
							port = stoi(commands[i+1]);
						}
						else {
							return std::make_pair(oscClientExists, genError("if one argument is provided to \"setup\", this must be the port number"));
						}
					}
					oscClients[commands[0]]->setup(host, port);
					return std::make_pair(oscClientExists, cmdOutput);
				}
				else if (commands[i].compare("send") == 0) {
					if (i > 1) {
						return std::make_pair(oscClientExists, genError("\"send\" can't be combined with other commands"));
					}
					if (commands.size() < i+2) {
						return std::make_pair(oscClientExists, genError("no OSC address specified, must begin with \"/\" and be inside quotes"));
					}
					if (isQuoted(commands[i+1]) && startsWith(commands[i+1], "\"/")) {
						if (commands.size() < i+3) {
							return std::make_pair(oscClientExists, genWarning("no data specified, not sending message"));
						}
						OscMessage m;
						m.setAddress(commands[i+1].substr(1, commands[i+1].size()-2));
						// create an empty string to concatenate all vector items that are not numbers
						// but are not defined as strings either, in case they are missing quotes
						std::string oscStr = "";
						for (unsigned j = i+2; j < commands.size(); j++) {
							if (isNumber(commands[j]) && !sendingBar) {
								m.addIntArg(stoi(commands[j]));
							}
							else if (isFloat(commands[j]) && !sendingBar) {
								m.addFloatArg(stof(commands[j]));
							}
							else if (isQuoted(commands[j])) {
								m.addStringArg(commands[j].substr(1, commands[j].size()-2));
							}
							else {
								if (commands[j].compare("\\bar") == 0 || commands[j].compare("\\bars") == 0) {
									sendingBar = true;
								}
								if (!oscStr.empty()) oscStr += " ";
								oscStr += commands[j];
							}
						}
						// after running through all vector items, check if the string has been populated
						// if it has, store it
						if (!oscStr.empty()) m.addStringArg(oscStr);
						oscClients[commands[0]]->send(m);
						m.clear();
					}
					else {
						return std::make_pair(oscClientExists, genError("no OSC address specified, must begin with \"/\" and be inside quotes"));
					}
				}
			}
		}
	}
	return std::make_pair(oscClientExists, cmdOutput);
}

//--------------------------------------------------------------
std::pair<bool, CmdOutput> Session::isOscServer(std::vector<std::string>& originalCommands, int lineNum, int numLines)
{
	bool oscServerExists = false;
	CmdOutput cmdOutput = CmdOutput();
	if (oscServers.size() > 0) {
		std::string oscServerName;
		if (originalCommands[0].find(".") != std::string::npos) oscServerName = originalCommands[0].substr(0, originalCommands[0].find("."));
		else oscServerName = originalCommands[0];
		if (oscServers.find(oscServerName) != oscServers.end()) {
			oscServerExists = true;
			// the initial command is \oscclientname which might be followed by a method
			// to separate the method we create a new vector that will copy the originalCommands vector
			// except from the first item where we trim the \oscclientname. part
			bool hasDot = false;
			std::vector<std::string> commands;
			for (unsigned i = 0; i < originalCommands.size(); i++) {
				if (!i) {
					// separate the name of the OSC client from the method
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
			if (!hasDot) {
				return std::make_pair(oscServerExists, genError("OSC server name and method must be concatenated with a dot"));
			}
			if (commands.size() < 2) {
				return std::make_pair(oscServerExists, genWarning("no methods provided"));
			}
			std::string command = commands.at(1);
			if (command.compare("setup") == 0) {
				if (commands.size() != 3) {
					return std::make_pair(oscServerExists, genError("\"setup\" takes one argument, the port number"));
				}
				if (!isNumber(commands.at(2))) {
					return std::make_pair(oscServerExists, genErrorAt(commands.at(2), "the port must be a number, not " + commands.at(2)));
				}
				int port = std::stoi(commands.at(2));
				if (port < 1024) {
					return std::make_pair(oscServerExists, genErrorAt(commands.at(2), "the port must be 1024 or more, not " + commands.at(2)));
				}
				// the port might be used by another program, or by another OSC server
				if (!oscServers[oscServerName]->setup(port)) {
					return std::make_pair(oscServerExists, genError("could not listen to port " + std::to_string(port) + ", it might be used by another program"));
				}
			}
			else if (command.compare("map") == 0) {
				if (commands.size() < 4) {
					return std::make_pair(oscServerExists, genError("\"map\" takes two arguments, the OSC address and the function to map that address to"));
				}
				if (!isQuoted(commands.at(2))) {
					return std::make_pair(oscServerExists, genErrorAt(commands.at(2), "the OSC address is a string in double quotes, not " + commands.at(2)));
				}
				if (!startsWith(commands.at(2), "\"/")) {
					return std::make_pair(oscServerExists, genError("the OSC address must start with a forward slash"));
				}
				std::string oscFuncName;
				{
					std::lock_guard<std::mutex> lock(sharedData.functionsMutex);
					auto funcIndexIt = functionIndexes.find("\\"+commands.at(3));
					if (funcIndexIt == functionIndexes.end()) {
						return std::make_pair(oscServerExists, genErrorAt(commands.at(3), commands.at(3) + ": function doesn't exist"));
					}
					oscFuncName = sharedData.functions[funcIndexIt->second].getName();
				}
				// an address is mapped to one function, so mapping it again (e.g. executing the same line again) replaces the function
				std::string address = commands.at(2).substr(1, commands.at(2).size()-2);
				bool replaced = false;
				for (auto& mapping : oscServerFuncs[oscServerName]) {
					if (mapping.first == address) {
						mapping.second = oscFuncName;
						replaced = true;
					}
				}
				if (!replaced) oscServerFuncs[oscServerName].push_back(std::make_pair(address, oscFuncName));
			}
		}
	}
	return std::make_pair(oscServerExists, cmdOutput);
}

//--------------------------------------------------------------
std::pair<bool, CmdOutput> Session::isGroup(std::vector<std::string>& originalCommands, int lineNum, int numLines)
{
	bool groupExists = false;
	CmdOutput cmdOutput = CmdOutput();
	if (instGroups.size() > 0) {
		std::string groupName;
		if (originalCommands[0].find(".") != std::string::npos) groupName = originalCommands[0].substr(0, originalCommands[0].find("."));
		else groupName = originalCommands[0];
		if (instGroups.find(groupName) != instGroups.end()) {
			groupExists = true;
			// the initial command is \groupname which might be followed by a method
			// to separate the method we create a new vector that will copy the originalCommands vector
			// except from the first item where we trim the \groupname. part
			bool hasDot = false;
			std::vector<std::string> commands;
			for (unsigned i = 0; i < originalCommands.size(); i++) {
				if (!i) {
					// separate the name of the group from the method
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
			if (commands.size() == 1) {
				return std::make_pair(groupExists, genWarning("group called with no methods or arguments"));
			}
			for (std::string inst : instGroups[groupName]) {
				size_t cmdOffset = 1;
				std::vector<std::string> v;
				if (hasDot) {
					v.push_back(inst + "." + commands[1]);
					cmdOffset = 2;
				}
				else {
					v.push_back(inst);
				}
				if (cmdOffset < commands.size()) {
					v.insert(v.end(), commands.begin()+cmdOffset, commands.end());
				}
				std::pair<bool, CmdOutput> p = isInstrument(v, lineNum, numLines);
				if (p.second.errorCode == 3) {
					return p;
				}
				if (p.second.errorCode > cmdOutput.errorCode) {
					cmdOutput.errorCode = p.second.errorCode;
					cmdOutput.errorStr = p.second.errorStr;
				}
			}
		}
	}
	return std::make_pair(groupExists, cmdOutput);
}

//--------------------------------------------------------------
std::pair<bool, CmdOutput> Session::isVariable(std::vector<std::string>& originalCommands, bool isMainCmd, int lineNum, int numLines)
{
	bool varExists = false;
	CmdOutput cmdOutput = CmdOutput();
	{
		std::string varName;
		if (originalCommands[0].find(".") != std::string::npos) varName = originalCommands[0].substr(0, originalCommands[0].find("."));
		else varName = originalCommands[0];
		variable* varPtr = findVariable(varName);
		if (varPtr != nullptr) {
			varExists = true;
			// the initial command is \varname which might be followed by a method
			// to separate the method we create a new vector that will copy the originalCommands vector
			// except from the first item where we trim the \varname. part
			// for now variables don't have their own methods, so we don't need to check for a dot
			// this is left here for a possible future development
			bool hasDot = false;
			std::vector<std::string> commands;
			for (unsigned i = 0; i < originalCommands.size(); i++) {
				if (!i) {
					// separate the name of the group from the method
					std::vector<std::string> tokens = tokenizeString(originalCommands[i], ".");
					for (unsigned j = 0; j < tokens.size(); j++) {
						commands.push_back(tokens[j]);
					}
					if (tokens.size() > 1) hasDot = true;
				}
				else {
					commands.push_back(std::move(originalCommands[i])); // (only the name is read after this)
				}
			}
			// assigning a new value with \var = value, or \var.val = value, is the same as var = value
			// (e.g. inside a function, \var.val = $1), including arithmetic (e.g. \var.val = $1 * 2)
			// a new value is given with \var, and the arithmetic is done with \add, \subtract, \multiply, \divide, and \modulo
			// (e.g. \var x \add \x 1), so =, +=, -=, *= and /= after a variable are errors
			{
				static const std::vector<std::string> symbols = {"=", "+=", "-=", "*=", "/="};
				size_t symbolNdx = (hasDot && commands.size() > 1 && commands[1] == "val" ? 2 : 1);
				if (commands.size() > symbolNdx && std::find(symbols.begin(), symbols.end(), commands[symbolNdx]) != symbols.end()) {
					std::string plain = varName.substr(1);
					return std::make_pair(varExists, genErrorAt(commands[symbolNdx], "a variable is given a new value with its methods, e.g. \\" + plain + ".set 5, or \\" +
							plain + ".add 1"));
				}
			}
			// \x.set value gives the variable a new value, as \var gives it its first one (see variableValue())
			if (hasDot && commands.size() > 1 && commands[1] == "set") {
				if (!isMainCmd) return std::make_pair(varExists, genError(originalCommands[0] + " must be at the start of a line"));
				if (commands.size() < 3) {
					return std::make_pair(varExists, genError(originalCommands[0] + " takes the new value, e.g. " + originalCommands[0] + " 0"));
				}
				variable var;
				CmdOutput value = variableValue({commands.begin() + 2, commands.end()}, originalCommands[0], var, lineNum, numLines);
				if (value.errorCode == 3) return std::make_pair(varExists, value);
				*varPtr = var;
				return std::make_pair(varExists, CmdOutput());
			}
			// \x.add, \x.sub, \x.mul, \x.div, and \x.mod give the variable the result of its value and the values after the method
			// as \var x \add \x 1 does (see cmdArithmetic()), e.g. \x.add 1 increments it, and \s.add " bar" joins a string to it
			static const std::map<std::string, std::string> operations = {
				{"add", "\\add"}, {"sub", "\\subtract"}, {"mul", "\\multiply"}, {"div", "\\divide"}, {"mod", "\\modulo"}
			};
			auto operation = (hasDot && commands.size() > 1 ? operations.find(commands[1]) : operations.end());
			if (operation != operations.end()) {
				// (the usage is made only for an error)
				auto usage = [&]() {
					return originalCommands[0] + " takes " + (commands[1] == "mod" ? "a value" : "values") + ", e.g. " +
						originalCommands[0] + (commands[1] == "add" ? " 1, or " + originalCommands[0] + " \" bar\" for a string" : " 2");
				};
				if (!isMainCmd) return std::make_pair(varExists, genError(originalCommands[0] + " must be at the start of a line"));
				if (commands.size() < 3) return std::make_pair(varExists, genError(usage()));
				CmdOutput evaluated = evalArgs({commands.begin() + 2, commands.end()}, lineNum, numLines);
				if (evaluated.errorCode == 3) return std::make_pair(varExists, evaluated);
				if (commands[1] == "mod" && evaluated.outputVec.size() != 1) return std::make_pair(varExists, genError(usage()));
				CmdInput arithmetic = {{operation->second, quotedValue(*varPtr)}, std::vector<std::string>(), false, false};
				arithmetic.inputVec.insert(arithmetic.inputVec.end(), evaluated.outputVec.begin(), evaluated.outputVec.end());
				CmdOutput result = cmdArithmetic(arithmetic, lineNum, numLines);
				if (result.errorCode == 3) {
					result.errorStr = originalCommands[0] + result.errorStr.substr(result.errorStr.find(':'));
					return std::make_pair(varExists, result);
				}
				const std::string& value = result.outputVec[0];
				(*varPtr).isString = isQuoted(value);
				(*varPtr).varStr = ((*varPtr).isString ? value.substr(1, value.size() - 2) : value);
				return std::make_pair(varExists, CmdOutput());
			}
			// \x.yank copies the value, a string without its quotes (see plainText()), as the editor yanks text, so that p pastes it
			// (e.g. a melodic line, \var x "{\b1.\inst1}")
			if (hasDot && commands.size() > 1 && commands[1] == "yank") {
				if (commands.size() > 2) return std::make_pair(varExists, genErrorAt(commands[2], originalCommands[0] + " takes no arguments"));
				frontend->setYanked((*varPtr).varStr);
				return std::make_pair(varExists, CmdOutput());
			}
			{
				if (commands.size() == 2) {
					if (!hasDot) {
						if (commands[1].compare("}") == 0) {
							// in case a variable name is inside brackets (in case of calling it with \expand)
							// remove the closing bracket and treat it as if it is called without methods
							commands.pop_back();
							goto checkVarType;
						}
						return std::make_pair(varExists, genError("methods to variable must be concatenated with a dot"));
					}
					if (commands[1].compare("val") == 0) {
						cmdOutput.outputVec = {quotedValue((*varPtr))};
						return std::make_pair(varExists, std::move(cmdOutput));
					}
					else {
						goto checkVarType;
					}
				}
				else {
				checkVarType:
					// a variable holds a value, a number or a string, and has no methods but its own (add, div, mod, mul, set, sub
					// and val); bars, loops, functions, and lists are called by their names, or through the items of a list
					bool withMethod = (hasDot && commands.size() > 1 && commands[1] != "val");
					if (withMethod) {
						return std::make_pair(varExists, genErrorAt(commands[1], commands[1] + ": unknown method of " + varName +
								", a variable holds a value, and its methods are " + methodsOf(NameKind::variable)));
					}
					cmdOutput.outputVec.push_back(quotedValue((*varPtr)));
					// \x.val gives the value, and what follows it in a line, which is not an assignment or an operation (see above)
					// stays in the line after the value (e.g. \print \x.val \y.val prints both values)
					if (hasDot && commands.size() > 2 && commands[1] == "val") cmdOutput.keepsArgs = true;
				}
			}
		}
	}
	return std::make_pair(varExists, std::move(cmdOutput));
}

//--------------------------------------------------------------
std::vector<std::filesystem::path> Session::allSearchPaths() const
{
	std::vector<std::filesystem::path> paths = userPaths;
	paths.insert(paths.end(), searchPaths.begin(), searchPaths.end());
	return paths;
}

//--------------------------------------------------------------
CmdOutput Session::cmdPaths(CmdInput& cmdInput, int lineNum, int numLines)
{
	// \paths.append "path" ..., \paths.remove "path" ..., and \paths.clear, of the paths the user adds to the search paths, which come
	// before them, in the order they are appended (see allSearchPaths()), and \paths alone gives all of them
	// a path is a string in double quotes, which starts with ~ for the home folder, and a relative one starts from the folder
	// of the file of the pane (or the user's folder of LiveLily, if the pane has no file), and it must be a folder that exists
	const std::string& command = cmdInput.inputVec[0];
	if (command == "\\paths") {
		if (cmdInput.inputVec.size() > 1) return genError("\\paths takes a method, e.g. \\paths.append \"~/lyv\", and alone it gives the search paths");
		std::vector<std::string> quoted;
		for (const std::filesystem::path& path : allSearchPaths()) quoted.push_back("\"" + path.string() + "\"");
		// at the start of a line it is printed, and inside a line it gives them (e.g. \print \paths)
		if (cmdInput.isMainCmd) return genNote(genStrFromVec(quoted));
		return genOutput(quoted);
	}
	std::string method = command.substr(command.find('.') + 1);
	if (method != "append" && method != "remove" && method != "clear") {
		return genErrorAt(method, method + ": unknown method of \\paths, which has append, remove, and clear");
	}
	if (method == "clear") {
		if (cmdInput.inputVec.size() > 1) return genError("\\paths.clear takes no arguments");
		userPaths.clear();
		return CmdOutput();
	}
	if (cmdInput.inputVec.size() < 2) {
		return genError("\\paths." + method + " takes paths in double quotes, e.g. \\paths." + method + " \"~/lyv\"");
	}
	std::vector<std::filesystem::path> paths;
	// as they are written, for the errors
	std::vector<std::string> writtenPaths;
	for (size_t i = 1; i < cmdInput.inputVec.size(); i++) {
		const std::string& arg = cmdInput.inputVec[i];
		if (!isQuoted(arg)) return genErrorAt(arg, "a path is a string in double quotes, e.g. \"~/lyv\"");
		std::string pathStr = arg.substr(1, arg.size() - 2);
		if (pathStr.empty()) return genError("the path is empty");
		if (pathStr[0] == '~' && (pathStr.size() == 1 || pathStr[1] == '/' || pathStr[1] == '\\')) {
#ifdef _WIN32
			const char* home = std::getenv("USERPROFILE");
#else
			const char* home = std::getenv("HOME");
#endif
			if (home != nullptr) pathStr = std::string(home) + pathStr.substr(1);
		}
		const std::string written = arg;
		std::filesystem::path path(pathStr);
		if (path.is_relative()) {
			std::string paneFile = frontend->paneFilePath(whichPane);
			std::filesystem::path base = (!paneFile.empty() ? std::filesystem::path(paneFile).parent_path() : std::filesystem::path(dataDirectory));
			path = base / path;
		}
		path = path.lexically_normal();
		if (path.has_filename() == false && path.has_parent_path()) path = path.parent_path();
		std::error_code error;
		if (method != "remove" && !std::filesystem::is_directory(path, error)) {
			return genErrorAt(written, written + " is not a folder");
		}
		paths.push_back(path);
		writtenPaths.push_back(written);
	}
	for (size_t i = 0; i < paths.size(); i++) {
		const std::filesystem::path& path = paths[i];
		auto found = std::find(userPaths.begin(), userPaths.end(), path);
		if (method == "remove") {
			if (found == userPaths.end()) return genErrorAt(writtenPaths[i], writtenPaths[i] + " is not in the paths");
			userPaths.erase(found);
		}
		else if (found == userPaths.end()) userPaths.push_back(path);
	}
	return CmdOutput();
}

//--------------------------------------------------------------
std::filesystem::path Session::findImportFile(const std::string& name)
{
	// the name of the file, without .lyv (which is added), in the folder of the file of the pane, and then in the search paths
	std::filesystem::path relative(endsWith(name, ".lyv") ? name : name + ".lyv");
	std::error_code error;
	if (relative.is_absolute()) return (std::filesystem::is_regular_file(relative, error) ? relative : std::filesystem::path());
	std::vector<std::filesystem::path> folders;
	std::string paneFile = frontend->paneFilePath(whichPane);
	if (!paneFile.empty()) folders.push_back(std::filesystem::path(paneFile).parent_path());
	std::vector<std::filesystem::path> paths = allSearchPaths();
	folders.insert(folders.end(), paths.begin(), paths.end());
	return Paths::find(folders, relative);
}

//--------------------------------------------------------------
CmdOutput Session::importFile(const std::filesystem::path& file, const std::vector<std::string>& functions, int numLines)
{
	std::ifstream stream(file);
	if (!stream) return genError("couldn't read " + file.string());
	std::vector<std::pair<int, std::string>> lines;
	std::string text;
	int lineNum = 0;
	while (std::getline(stream, text)) {
		if (!text.empty() && text.back() == '\r') text.pop_back();
		// with spaces for the tabs, as the editor gives its lines (see Workspace::parseStrings())
		std::string withSpaces;
		for (char c : text) {
			if (c == '\t') withSpaces += std::string(std::max(frontend->tabSize(whichPane), 1), ' ');
			else withSpaces += c;
		}
		lines.push_back(std::make_pair(lineNum++, withSpaces));
	}
	// with names of functions, only the lines of their definitions run: a line that starts with \function and the name, at the top
	// of the file, up to the line that closes its curly brackets (outside strings, and before a comment)
	if (!functions.empty()) {
		std::vector<std::pair<int, std::string>> definitions;
		std::set<std::string> found;
		int depth = 0;
		bool inDefinition = false;
		for (const auto& line : lines) {
			std::string trimmed = line.second;
			trimmed.erase(0, std::min(trimmed.find_first_not_of(" \t"), trimmed.size()));
			if (!inDefinition && depth == 0 && startsWith(trimmed, "\\function")) {
				std::vector<std::string> words = tokenizeString(trimmed, " ");
				std::string name = (words.size() > 1 ? words[1] : "");
				if (name.find('{') != std::string::npos) name = name.substr(0, name.find('{'));
				if (std::find(functions.begin(), functions.end(), name) != functions.end()) {
					inDefinition = true;
					found.insert(name);
				}
			}
			bool inString = false;
			int quoteDepth = 0;
			for (size_t ci = 0; ci < line.second.size(); ci++) {
				char c = line.second[ci];
				if (c == '"') inString = stepQuotes(line.second, ci, quoteDepth);
				else if (!inString && c == '%') break;
				else if (!inString && c == '{') depth++;
				else if (!inString && c == '}') depth--;
			}
			if (inDefinition) definitions.push_back(line);
			if (depth <= 0) {
				depth = 0;
				inDefinition = false;
			}
		}
		for (const std::string& name : functions) {
			if (found.find(name) == found.end()) return genErrorAt(name, file.filename().string() + " has no function " + name);
		}
		lines = definitions;
	}
	if (lines.empty()) return CmdOutput();
	struct ImportGuard {
		std::vector<ImportState>& states;
		ImportGuard(std::vector<ImportState>& s, size_t level) : states(s) { states.push_back(ImportState{level}); }
		~ImportGuard() { states.pop_back(); }
	} importGuard(importStates, bodyFrames.size());
	codeOutsideEditor++;
	struct OutsideGuard {
		int& depth;
		~OutsideGuard() { depth--; }
	} outsideGuard{codeOutsideEditor};
	// in chunks, as the editor runs a file (definitions like bars and functions, and single lines), up to the first error
	std::vector<std::string> texts;
	for (const auto& line : lines) texts.push_back(line.second);
	// the state of this file is found by its index every time, as the lines it runs can import other files (or run the lines of \after),
	// whose states are added after it, which can move the states in memory, so a reference to it would point to where it was
	const size_t stateIndex = importStates.size() - 1;
	for (const BracketChunk& chunk : CodeText::findBracketChunksInLines(texts)) {
		if (chunk.errorLine > -1) {
			importStates[stateIndex].firstError = std::make_pair(3, chunk.errorStr);
			importStates[stateIndex].errorLine = lines[chunk.errorLine].first;
			break;
		}
		std::vector<std::pair<int, std::string>> chunkLines;
		for (int i = chunk.top; i <= chunk.bottom; i++) chunkLines.push_back(lines[i]);
		parseLines(chunkLines, (int)lines.size(), true);
		if (importStates[stateIndex].firstError.first == 3) break;
	}
	const ImportState& state = importStates[stateIndex];
	if (state.firstError.first >= 2) {
		CmdOutput output;
		output.errorCode = state.firstError.first;
		output.errorStr = file.filename().string() + ", line " + std::to_string(state.errorLine + 1) + ": " + state.firstError.second;
		return output;
	}
	return CmdOutput();
}

//--------------------------------------------------------------
CmdOutput Session::cmdImport(CmdInput& cmdInput, int lineNum, int numLines)
{
	// \import name [name ...]: runs the LiveLily files of the names, as Python's import does with a module
	// e.g. \import decoder runs decoder.lyv (see findImportFile()), which defines its functions, lists, and variables
	if (!cmdInput.isMainCmd) return genError("\\import must be at the start of a line, or after \\from and the name of a file");
	if (cmdInput.inputVec.size() < 2) return genError("\\import takes the name of a LiveLily file, without .lyv, e.g. \\import decoder");
	for (size_t i = 1; i < cmdInput.inputVec.size(); i++) {
		std::string name = cmdInput.inputVec[i];
		if (isQuoted(name)) name = name.substr(1, name.size() - 2);
		std::filesystem::path file = findImportFile(name);
		if (file.empty()) return genErrorAt(cmdInput.inputVec[i], "couldn't find " + name + ".lyv in the folder of this file or in the search paths (see \\paths)");
		// a file is run once, so running the lines that import it again doesn't define its lists or OSC servers again
		// (\from defines its functions again, e.g. after they are changed in the file)
		std::error_code error;
		std::string key = std::filesystem::weakly_canonical(file, error).string();
		if (importedFiles.find(key) != importedFiles.end()) continue;
		CmdOutput output = importFile(file, {}, numLines);
		if (output.errorCode == 3) return output;
		importedFiles.insert(key);
		if (output.errorCode == 2) return output;
	}
	return CmdOutput();
}

//--------------------------------------------------------------
CmdOutput Session::cmdAfter(CmdInput& cmdInput, int lineNum, int numLines)
{
	// \after 500 { lines }: the lines run once 500 milliseconds have passed, and the lines after \after go on at once, so the editor
	// and the score go on too (unlike \wait), as a timer of Python (threading.Timer); the lines are collected as \repeat collects its
	// lines, in this line or in the lines below it (see runRepeat()), and run in the main thread (see runScheduledLines())
	// $1 and $n in them are replaced when the lines that hold \after run (e.g. the arguments of the function \after is in)
	const std::string usage = "\\after takes the milliseconds to wait, and the lines to run then in curly brackets, e.g. \\after 500 { \\print done }";
	if (!cmdInput.isMainCmd) return genError("\\after must be at the start of a line");
	std::vector<std::string> tokens(cmdInput.inputVec.begin() + 1, cmdInput.inputVec.end());
	size_t open = linesBracket(tokens);
	if (open == 0 || open >= tokens.size()) return genError(usage);
	CmdOutput evaluated = evalArgs({tokens.begin(), tokens.begin() + open}, lineNum, numLines);
	if (evaluated.errorCode == 3) return evaluated;
	if (evaluated.outputVec.size() != 1 || (!isNumber(evaluated.outputVec[0]) && !isFloat(evaluated.outputVec[0])) || std::stod(evaluated.outputVec[0]) < 0) {
		return genErrorAt(genStrFromVec(evaluated.outputVec), "\\after waits a number of milliseconds, from 0, not " + genStrFromVec(evaluated.outputVec));
	}
	double ms = std::stod(evaluated.outputVec[0]);
	int depth = 0;
	size_t close = 0;
	for (size_t i = open; i < tokens.size(); i++) {
		if (tokens[i] == "{") depth++;
		else if (tokens[i] == "}" && --depth == 0) {
			close = i;
			break;
		}
	}
	repeatLines.clear();
	repeatCount = 1;
	repeatVariable.clear();
	repeatAfterMs = ms;
	afterPane = whichPane;
	afterLine = (runningAfterLine >= 0 ? runningAfterLine : editorLine(lineNum));
	if (close == 0) {
		std::string bodyStr = genStrFromVec({tokens.begin() + open + 1, tokens.end()});
		while (!bodyStr.empty() && isspace(bodyStr.front())) bodyStr.erase(0, 1);
		while (!bodyStr.empty() && isspace(bodyStr.back())) bodyStr.pop_back();
		if (!bodyStr.empty()) repeatLines.push_back(std::make_pair(lineNum, bodyStr));
		repeatDepth = 1 + curlyBracketBalance(bodyStr);
		collectingRepeat = true;
		return CmdOutput();
	}
	if (close + 1 < tokens.size()) {
		repeatAfterMs = -1;
		return genError("nothing can come after the lines of \\after");
	}
	std::string bodyStr = genStrFromVec({tokens.begin() + open + 1, tokens.begin() + close});
	if (!bodyStr.empty()) repeatLines.push_back(std::make_pair(lineNum, bodyStr));
	return runRepeat(numLines);
}

//--------------------------------------------------------------
void Session::runScheduledLines(bool all)
{
	// the lines whose time has come, taken out first, as their lines may schedule more (e.g. \after in a function they call)
	// which run in a later frame, or, with all, after these (as many times as they schedule more, up to a limit)
	for (int round = 0; round < (all ? 100 : 1); round++) {
	std::vector<ScheduledLines> due;
	{
		std::lock_guard<std::mutex> lock(scheduledLinesMutex);
		if (scheduledLines.empty()) return;
		auto now = std::chrono::steady_clock::now();
		std::stable_sort(scheduledLines.begin(), scheduledLines.end(), [](const ScheduledLines& a, const ScheduledLines& b) { return a.due < b.due; });
		size_t n = 0;
		while (n < scheduledLines.size() && (all || scheduledLines[n].due <= now)) n++;
		due.assign(std::make_move_iterator(scheduledLines.begin()), std::make_move_iterator(scheduledLines.begin() + n));
		scheduledLines.erase(scheduledLines.begin(), scheduledLines.begin() + n);
	}
	for (ScheduledLines& scheduled : due) {
		int pane = whichPane;
		whichPane = scheduled.pane;
		CmdOutput output;
		ImportState captured{bodyFrames.size()};
		{
			// the lines are not lines of the pane, as those of an imported file (see importFile()), so their first error and their notes
			// are kept, and shown at the line of \after
			struct ImportGuard {
				std::vector<ImportState>& states;
				ImportGuard(std::vector<ImportState>& s, size_t level) : states(s) { states.push_back(ImportState{level}); states.back().keepNotes = true; }
				~ImportGuard() { states.pop_back(); }
			} importGuard(importStates, bodyFrames.size());
			struct OutsideGuard {
				int& depth;
				OutsideGuard(int& d) : depth(d) { depth++; }
				~OutsideGuard() { depth--; }
			} outsideGuard(codeOutsideEditor);
			int outerLine = runningAfterLine;
			runningAfterLine = scheduled.line;
			output = runLines(scheduled.lines, 1, "\\after");
			runningAfterLine = outerLine;
			captured = importStates.back();
		}
		if (scheduled.line >= 0) {
			if (output.errorCode == 3 || captured.firstError.first >= 2) {
				int code = (output.errorCode == 3 ? 3 : captured.firstError.first);
				std::string message = (output.errorCode == 3 ? output.errorStr : captured.firstError.second);
				setTracebackAt(-1, code, "\\after: " + message, scheduled.line);
			}
			else if (!captured.notes.empty()) setTracebackAt(-1, 1, captured.notes, scheduled.line);
		}
		whichPane = pane;
	}
	}
}

//--------------------------------------------------------------
CmdOutput Session::cmdReload(CmdInput& cmdInput, int lineNum, int numLines)
{
	// \reload name [name ...]: runs imported LiveLily files again, as importlib.reload() of Python does with a module, e.g. after
	// they are changed: their bars, functions, and anything else they define are defined again, and the definitions that can't be
	// made twice replace what they made before: \var gives a variable its new value, \list makes a list again, \osc and \oscserver
	// keep their client or server (their methods in the file set them up again), and \insts.init of instruments that exist does nothing
	if (!cmdInput.isMainCmd) return genError("\\reload must be at the start of a line");
	if (cmdInput.inputVec.size() < 2) return genError("\\reload takes the name of an imported LiveLily file, without .lyv, e.g. \\reload decoder");
	for (size_t i = 1; i < cmdInput.inputVec.size(); i++) {
		std::string name = cmdInput.inputVec[i];
		if (isQuoted(name)) name = name.substr(1, name.size() - 2);
		std::filesystem::path file = findImportFile(name);
		if (file.empty()) return genErrorAt(cmdInput.inputVec[i], "couldn't find " + name + ".lyv in the folder of this file or in the search paths (see \\paths)");
		std::error_code error;
		std::string key = std::filesystem::weakly_canonical(file, error).string();
		if (importedFiles.find(key) == importedFiles.end()) {
			return genErrorAt(cmdInput.inputVec[i], name + " hasn't been imported, so there is nothing to reload, import it with \\import " + cmdInput.inputVec[i]);
		}
		struct ReloadGuard {
			int& depth;
			ReloadGuard(int& d) : depth(d) { depth++; }
			~ReloadGuard() { depth--; }
		} reloadGuard(reloadDepth);
		CmdOutput output = importFile(file, {}, numLines);
		if (output.errorCode > 1) return output;
	}
	return CmdOutput();
}

//--------------------------------------------------------------
CmdOutput Session::cmdFrom(CmdInput& cmdInput, int lineNum, int numLines)
{
	// \from name \import function [function ...]: defines only these functions of the LiveLily file of the name
	// as Python's from module import name does, and the rest of the file doesn't run (e.g. lists the functions use, see \import)
	const std::string usage = "\\from takes the name of a LiveLily file, and \\import with the functions to define, e.g. \\from decoder \\import decbar";
	if (!cmdInput.isMainCmd) return genError("\\from must be at the start of a line");
	if (cmdInput.inputVec.size() < 4 || cmdInput.inputVec[2] != "\\import") return genError(usage);
	std::string name = cmdInput.inputVec[1];
	if (isQuoted(name)) name = name.substr(1, name.size() - 2);
	std::vector<std::string> functions;
	for (size_t i = 3; i < cmdInput.inputVec.size(); i++) {
		std::string function = cmdInput.inputVec[i];
		if (startsWith(function, "\\")) function = function.substr(1);
		functions.push_back(function);
	}
	std::filesystem::path file = findImportFile(name);
	if (file.empty()) return genErrorAt(cmdInput.inputVec[1], "couldn't find " + name + ".lyv in the folder of this file or in the search paths (see \\paths)");
	return importFile(file, functions, numLines);
}

//--------------------------------------------------------------
std::string Session::expandEscapes(const std::string& text)
{
	// \n is a new line and \t a horizontal tab (e.g. in a string received with OSC), unless they start a word that is a command
	// or a name of the session (e.g. \time, \then, \notedur, or an instrument called trumpet), which stays as it is
	// and any other backslash stays (e.g. \bar, of LiveLily code)
	std::string expanded;
	for (size_t i = 0; i < text.size(); i++) {
		if (text[i] == '\\' && i + 1 < text.size() && (text[i+1] == 'n' || text[i+1] == 't')) {
			// the word from the backslash, as a name is written (a method after a dot is not part of it)
			size_t end = i + 1;
			while (end < text.size() && (isalnum((unsigned char)text[end]) || text[end] == '-' || text[end] == '_')) end++;
			std::string word = text.substr(i, end - i);
			if (commandHandler(word) == nullptr && nameKind(word) == NameKind::none) {
				expanded += (text[i+1] == 'n' ? '\n' : '\t');
				i++;
				continue;
			}
		}
		expanded += text[i];
	}
	return expanded;
}

//--------------------------------------------------------------
CmdOutput Session::cmdEval(CmdInput& cmdInput, int lineNum, int numLines)
{
	// the argument is evaluated here (\eval is raw, see commandTable()), so that an error of the code it runs is highlighted at the
	// argument as it is written (e.g. the string, or the variable that holds the code), as the code is not in the line
	if (cmdInput.inputVec.size() < 2) return genError("\\eval takes code in a string, e.g. \\eval \"\\print 1\", or a variable that holds it");
	std::vector<std::string> written = {cmdInput.inputVec.begin() + 1, cmdInput.inputVec.end()};
	if (written.size() >= 2 && written.front() == "{" && written.back() == "}") written = {written.begin() + 1, written.end() - 1};
	CmdOutput evaluated = evalArgs(written, lineNum, numLines);
	if (evaluated.errorCode == 3) return evaluated;
	CmdInput codeInput = cmdInput;
	codeInput.inputVec.resize(1);
	codeInput.inputVec.insert(codeInput.inputVec.end(), evaluated.outputVec.begin(), evaluated.outputVec.end());
	CmdOutput output = runEvalCode(codeInput, lineNum, numLines);
	if (output.errorCode == 3) {
		errorCause = genStrFromVec(written);
		lineErrorHints.erase(lineNum);
	}
	return output;
}

//--------------------------------------------------------------
CmdOutput Session::runEvalCode(CmdInput& cmdInput, int lineNum, int numLines)
{
	// \eval "code" runs a string as LiveLily code, as if it were written in the pane, without typing it (see \editor.type)
	// e.g. \eval \code, of a bar assembled in a variable, where \n is a new line and \t a tab, as \editor.type has them
	// its lines run at the line of \eval, which shows their notes and their first error, and they are not lines of the pane
	// (e.g. a bar they define is not animated in the pane), and inside a line, \eval of one line gives its value, e.g. \eval "\add 1 2"
	if (cmdInput.inputVec.size() < 2) return genError("\\eval takes code in a string, e.g. \\eval \"\\print 1\", or a variable that holds it");
	std::vector<std::string> args = {cmdInput.inputVec.begin() + 1, cmdInput.inputVec.end()};
	std::string text = genStrFromVec(args);
	if (isQuoted(text)) text = text.substr(1, text.size() - 2);
	text = expandEscapes(text);
	struct OutsideGuard {
		int& depth;
		OutsideGuard(int& d) : depth(d) { depth++; }
		~OutsideGuard() { depth--; }
	} outsideGuard(codeOutsideEditor);
	if (!cmdInput.isMainCmd) {
		if (text.find('\n') != std::string::npos) return genError("\\eval inside a line takes one line of code, whose value it gives");
		std::vector<std::string> tokens = tokenizeLine(text);
		if (tokens.empty()) return genError("\\eval has no code to evaluate");
		CmdOutput evaluated = evalArgs(tokens, lineNum, numLines);
		if (evaluated.errorCode == 3) return evaluated;
		return genOutput(evaluated.outputVec);
	}
	// the lines, with spaces for the tabs, as the editor gives its lines (see Workspace::parseStrings()), all at the line of \eval
	std::vector<std::pair<int, std::string>> lines;
	std::string tab(std::max(frontend->tabSize(whichPane), 1), ' ');
	for (const std::string& line : tokenizeString(text, "\n")) {
		std::string withSpaces;
		for (char c : line) {
			if (c == '\t') withSpaces += tab;
			else withSpaces += c;
		}
		lines.push_back(std::make_pair(lineNum, withSpaces));
	}
	if (lines.empty()) return genError("\\eval has no code to run");
	return runLines(lines, numLines, "\\eval");
}

//--------------------------------------------------------------
CmdOutput Session::addLineToBar(const std::string& barName, const std::vector<std::string>& args, int lineNum, int numLines, bool change)
{
	// insert adds the line of an instrument that the bar doesn't have, and change (\b1.change \vla c4 d e f) replaces the line it has
	// the melodic line is written as in a bar, with its instrument, e.g. \b1.insert \vla c4 d e f, or is the string of a variable
	// (e.g. \b1.insert \line), and the bar is defined again from its text with the line added, as if it were written in it
	// so as a bar is defined again, also while the sequencer plays it (from the next time it starts), and an error in the line leaves
	// the bar as it was
	const std::string method = (change ? ".change" : ".insert");
	const std::string usage = barName + method + " takes the melodic line of an instrument, e.g. " + barName + method + " \\" +
		(sharedData.instruments.empty() ? std::string("inst") : sharedData.instruments.begin()->second.getName()) + " c'4 d' e' f'";
	if (args.empty()) return genError(usage);
	std::string line;
	if (sharedData.instrumentIndexes.find(args[0].substr(0, args[0].find('.'))) != sharedData.instrumentIndexes.end()) {
		line = genStrFromVec(args);
	}
	else {
		CmdOutput evaluated = evalArgs(args, lineNum, numLines);
		if (evaluated.errorCode == 3) return evaluated;
		line = genStrFromVec(evaluated.outputVec);
		if (isQuoted(line)) line = line.substr(1, line.size() - 2);
		line = expandEscapes(line);
	}
	// the instrument of the line, which the bar must not have a line of already
	std::string instName = line.substr(0, line.find_first_of(" \t."));
	if (sharedData.instrumentIndexes.find(instName) == sharedData.instrumentIndexes.end()) return genError(usage);
	// the instrument with its notes, as a line of an instrument without them would be left out of the bar
	if (line.find_first_not_of(" \t", instName.size()) == std::string::npos) return genErrorAt(instName, usage);
	// a bar that plays gets the line from the next time it starts, as \bar defines it (see cmdBar())
	// (a bar that plays, with a next version that waits to be copied to it, gets the line in that version, see cmdBar())
	auto textIt = sharedData.barLines.find(nextVersionName(barName));
	bool fromNextVersion = (textIt != sharedData.barLines.end());
	if (!fromNextVersion) textIt = sharedData.barLines.find(barName);
	if (textIt == sharedData.barLines.end()) return genError("bar " + barName.substr(1) + " has no text to add to");
	std::string text = textIt->second;
	if (fromNextVersion) {
		std::string head = "\\bar " + nextVersionName(barName).substr(1);
		if (text.compare(0, head.size(), head) == 0) text = "\\bar " + barName.substr(1) + text.substr(head.size());
	}
	size_t closing = text.rfind('}');
	if (closing == std::string::npos) return genError("bar " + barName.substr(1) + " has no text to add to");
	// the line of the instrument in the bar, which change replaces, and insert must not find
	std::vector<std::string> barLines = tokenizeString(text, "\n");
	int instLine = -1;
	for (size_t i = 0; i < barLines.size(); i++) {
		size_t first = barLines[i].find_first_not_of(" \t");
		if (first == std::string::npos) continue;
		std::string word = barLines[i].substr(first, barLines[i].find_first_of(" \t.", first) - first);
		if (word == instName) {
			instLine = (int)i;
			break;
		}
	}
	if (!change && instLine >= 0) {
		return genErrorAt(instName, "bar " + barName.substr(1) + " has a line of " + instName + " already, which " + barName + ".change replaces");
	}
	if (change && instLine < 0) {
		return genErrorAt(instName, "bar " + barName.substr(1) + " has no line of " + instName + ", which " + barName + ".insert adds");
	}
	if (change) {
		// the line in its place, with the indentation it had
		std::string& old = barLines[instLine];
		old = old.substr(0, old.find_first_not_of(" \t")) + line;
		text.clear();
		for (size_t i = 0; i < barLines.size(); i++) text += (i > 0 ? "\n" : "") + barLines[i];
	}
	else {
		text = text.substr(0, closing);
		if (!text.empty() && text.back() != '\n') text += '\n';
		text += "\t" + line + "\n}";
	}
	// the lines of the bar run at the line of the method, and are not lines of the pane (as those of \eval, see cmdEval())
	struct OutsideGuard {
		int& depth;
		OutsideGuard(int& d) : depth(d) { depth++; }
		~OutsideGuard() { depth--; }
	} outsideGuard(codeOutsideEditor);
	std::vector<std::pair<int, std::string>> lines;
	std::string tab(std::max(frontend->tabSize(whichPane), 1), ' ');
	for (const std::string& barLine : tokenizeString(text, "\n")) {
		std::string withSpaces;
		for (char c : barLine) {
			if (c == '\t') withSpaces += tab;
			else withSpaces += c;
		}
		lines.push_back(std::make_pair(lineNum, withSpaces));
	}
	return runLines(lines, numLines, barName + method);
}

//--------------------------------------------------------------
bool Session::valueHolds(const std::string& value)
{
	// a value holds (is true) unless it is 0 (or 0.0), or empty, as the condition of \if
	std::string unquoted = (isQuoted(value) ? value.substr(1, value.size() - 2) : value);
	return !(unquoted.empty() || ((isNumber(unquoted) || isFloat(unquoted)) && std::stod(unquoted) == 0));
}

//--------------------------------------------------------------
CmdOutput Session::cmdLogic(CmdInput& cmdInput, int lineNum, int numLines)
{
	// \and a b, \or a b, and \xor a b, of two or more values, give 1 or 0: \and if all the values hold, \or if any holds, and \xor if
	// an odd number of them hold, where a value holds unless it is 0 or empty (see valueHolds()), as the condition of \if
	// \bitand, \bitor, and \bitxor, of two or more whole numbers, give their bits and, or, and exclusive or, from left to right
	// and \bitleft a n and \bitright a n give the bits of a whole number moved n places to the left or the right
	// they take everything written after them in a line, as the arithmetic (see cmdArithmetic()), and the bitwise operations
	// check that their values are whole numbers before they do anything
	const std::string& command = cmdInput.inputVec[0];
	std::vector<std::string> values = {cmdInput.inputVec.begin() + 1, cmdInput.inputVec.end()};
	if (values.size() >= 2 && values.front() == "{" && values.back() == "}") values = {values.begin() + 1, values.end() - 1};
	// \not a gives 1 if a doesn't hold, and 0 if it does, and \bitnot a the one's complement of a whole number (its bits inverted)
	if (command == "\\not" || command == "\\bitnot") {
		if (values.size() != 1) return genError(command + " takes one value, e.g. " + command + (command == "\\not" ? " \\equal {\\x 3}" : " 5"));
		if (command == "\\not") return genOutput(valueHolds(values[0]) ? "0" : "1");
		if (!isNumber(values[0])) return genErrorAt(values[0], command + " takes a whole number, not " + values[0]);
		try {
			return genOutput(std::to_string(~std::stoll(values[0])));
		}
		catch (const std::out_of_range&) {
			return genErrorAt(values[0], command + ": " + values[0] + " is too large");
		}
	}
	bool shift = (command == "\\bitleft" || command == "\\bitright");
	if (shift && values.size() != 2) {
		return genError(command + " takes two whole numbers, the number and how many places its bits move, e.g. " + command + " 5 1");
	}
	if (values.size() < 2) return genError(command + " takes two or more values, e.g. " + command + " 1 0");
	if (!startsWith(command, "\\bit")) {
		int numHolding = 0;
		for (const std::string& value : values) numHolding += (valueHolds(value) ? 1 : 0);
		bool result;
		if (command == "\\and") result = (numHolding == (int)values.size());
		else if (command == "\\or") result = (numHolding > 0);
		else result = (numHolding % 2 == 1);
		return genOutput(result ? "1" : "0");
	}
	std::vector<long long> numbers;
	for (const std::string& value : values) {
		if (!isNumber(value)) return genErrorAt(value, command + " takes whole numbers, not " + value);
		try {
			numbers.push_back(std::stoll(value));
		}
		catch (const std::out_of_range&) {
			return genErrorAt(value, command + ": " + value + " is too large");
		}
	}
	long long result = numbers[0];
	if (shift) {
		if (numbers[1] < 0 || numbers[1] > 63) return genErrorAt(values[1], command + " moves the bits 0 to 63 places, not " + values[1]);
		// to the left as an unsigned number, so the bits that go past the highest one are dropped
		if (command == "\\bitleft") result = (long long)((unsigned long long)result << numbers[1]);
		else result = result >> numbers[1];
		return genOutput(std::to_string(result));
	}
	for (size_t i = 1; i < numbers.size(); i++) {
		if (command == "\\bitand") result &= numbers[i];
		else if (command == "\\bitor") result |= numbers[i];
		else result ^= numbers[i];
	}
	return genOutput(std::to_string(result));
}

//--------------------------------------------------------------
std::string Session::rewriteArgIndexes(const std::string& str)
{
	// $[x], outside strings, as \arg {x}, and the $[...] inside x too (the square brackets are counted, so x can have its own)
	if (str.find("$[") == std::string::npos) return str;
	std::string out;
	bool inString = false;
	int quoteDepth = 0;
	size_t i = 0;
	while (i < str.size()) {
		char c = str[i];
		if (c == '"') inString = stepQuotes(str, i, quoteDepth);
		if (!inString && str.compare(i, 2, "$[") == 0) {
			int depth = 0;
			size_t j = i + 1;
			for (; j < str.size(); j++) {
				if (str[j] == '[') depth++;
				else if (str[j] == ']' && --depth == 0) break;
			}
			// without its closing square bracket, it stays as it is written, and \arg gives the error of what it is
			if (j >= str.size()) {
				out += str.substr(i);
				break;
			}
			out += "\\arg { " + rewriteArgIndexes(str.substr(i + 2, j - i - 2)) + " }";
			i = j + 1;
			continue;
		}
		out += c;
		i++;
	}
	return out;
}

//--------------------------------------------------------------
CmdOutput Session::argAtIndex(const std::string& index)
{
	// as $1 gives the first argument: the arguments the function is called with, or those set with .setargs, and 0 past the last one
	if (functionArgs.empty()) return genError("$[...] and \\arg give the arguments of a function, inside its lines");
	if (!isNumber(index) || std::stoll(index) < 1) return genErrorAt(index, "the index of an argument is a whole number from 1, not " + index);
	const std::vector<std::string>& args = functionArgs.back();
	long long ndx = std::stoll(index);
	if (ndx > (long long)args.size()) return genOutput("0");
	return genOutput(args[(size_t)ndx - 1]);
}

//--------------------------------------------------------------
CmdOutput Session::cmdArg(CmdInput& cmdInput, int lineNum, int numLines)
{
	// \arg x, or $[x]: the argument at the index x, a value, e.g. $[3], $[\i], or $[\add \i 1]
	std::vector<std::string> args = {cmdInput.inputVec.begin() + 1, cmdInput.inputVec.end()};
	if (args.size() >= 2 && args.front() == "{" && args.back() == "}") args = {args.begin() + 1, args.end() - 1};
	if (args.size() != 1) {
		return genError("$[...] takes one value, the index of an argument, e.g. $[3], $[\\i], or $[\\add \\i 1], and arithmetic is done with commands");
	}
	return argAtIndex(args[0]);
}

//--------------------------------------------------------------
std::string Session::expandListStars(std::vector<std::string>& tokens, std::string& cause)
{
	// *\l is the items of the list \l, as they are written (see storeList()), in its place, as an argument is in Python,
	// e.g. \map x {*\l} of \list l {-1 1 0 200}; a list can hold other lists (e.g. \list l {\l1 \l2}), and *\l.2 is the items
	// of its second item, which is a list, and so on (*\l.2.1); an item that is *\name itself is expanded too, a few lists deep
	auto isStar = [](const std::string& token) { return token.size() >= 3 && token[0] == '*' && token[1] == '\\'; };
	if (std::none_of(tokens.begin(), tokens.end(), isStar)) return "";
	for (int depth = 0; depth < 64; depth++) {
		bool expanded = false;
		std::vector<std::string> out;
		for (const std::string& token : tokens) {
			if (token.size() < 3 || token[0] != '*' || token[1] != '\\') {
				out.push_back(token);
				continue;
			}
			cause = token;
			// each index after a dot leads into the item of the list at it, which must be a list too
			std::vector<std::string> parts = tokenizeString(token.substr(1), ".");
			std::string list = parts[0];
			if (listIndexes.count(list) == 0) return token + ": * expands a list, and " + list + " is not a list";
			for (size_t p = 1; p < parts.size(); p++) {
				std::string index = parts[p];
				if (startsWith(index, "\\")) {
					variable* var = findVariable(index);
					if (var == nullptr || !isNumber(var->varStr)) {
						return token + ": the index of " + list + " is a whole number, or a variable that holds one, not " + parts[p];
					}
					index = var->varStr;
				}
				if (!isNumber(index)) return token + ": the index of " + list + " is a whole number, from 1, not " + parts[p];
				const std::list<std::string>& items = listMap[listIndexes.at(list)];
				long n = std::stol(index);
				if (n < 1 || n > (long)items.size()) {
					return token + ": " + list + " has " + std::to_string(items.size()) + (items.size() == 1 ? " item" : " items") + ", not " + index;
				}
				const std::string& item = *std::next(items.begin(), n - 1);
				if (listIndexes.count(item) == 0) return token + ": item " + index + " of " + list + " is " + item + ", which is not a list";
				list = item;
			}
			const std::list<std::string>& items = listMap[listIndexes.at(list)];
			out.insert(out.end(), items.begin(), items.end());
			expanded = true;
		}
		tokens = std::move(out);
		if (!expanded) {
			cause.clear();
			return "";
		}
	}
	return cause + ": * expands lists only a few lists deep, and these lists hold each other";
}

//--------------------------------------------------------------
CmdOutput Session::interpolateArgIndexes(std::string& token, int lineNum, int numLines)
{
	// {$[x]} in a string, where x is evaluated as any argument, and the argument at its index replaces it, without its quotes
	// and {\expression} in a string (e.g. "bar {\barnum}", or "{\add \x 1} times"), evaluated as an argument is, whose values
	// replace it, without their quotes, separated by spaces, as in an f-string of Python ({\n} and {\t} stay, a new line and a tab)
	if (!isQuoted(token) || (token.find("{$[") == std::string::npos && token.find("{\\") == std::string::npos)) return CmdOutput();
	// a string that starts with a command (after \n, \t, and white space, see expandEscapes()) is LiveLily code, e.g. for \eval or
	// \editor.type, whose curly brackets are its own (e.g. "\loop l {\b1 \b2}"), so they stay, and its expressions run with the code
	std::string text = expandEscapes(token.substr(1, token.size() - 2));
	size_t first = text.find_first_not_of(" \t\n");
	bool isCode = (first != std::string::npos && text[first] == '\\');
	std::string out;
	size_t i = 0;
	while (i < token.size()) {
		if (!isCode && isStringExpressionAt(token, i)) {
			// the curly bracket that closes it, counting the ones of the expression (e.g. {\random {1 6}})
			int depth = 0;
			size_t j = i;
			for (; j < token.size() - 1; j++) {
				if (token[j] == '{') depth++;
				else if (token[j] == '}' && --depth == 0) break;
			}
			std::string expression = token.substr(i + 1, j - i - 1);
			if (j < token.size() - 1) {
				CmdOutput value = evalArgs(tokenizeLine(rewriteArgIndexes(expression)), lineNum, numLines);
				if (value.errorCode == 3) return value;
				std::string joined;
				for (const std::string& v : value.outputVec) joined += (joined.empty() ? "" : " ") + unquoted(v);
				out += joined;
				i = j + 1;
				continue;
			}
		}
		if (token.compare(i, 3, "{$[") == 0) {
			int depth = 0;
			size_t j = i + 2;
			for (; j < token.size(); j++) {
				if (token[j] == '[') depth++;
				else if (token[j] == ']' && --depth == 0) break;
			}
			if (j + 1 < token.size() && token[j+1] == '}') {
				std::string expression = rewriteArgIndexes(token.substr(i + 3, j - i - 3));
				CmdOutput index = evalArgs(tokenizeLine(expression), lineNum, numLines);
				if (index.errorCode == 3) return index;
				if (index.outputVec.size() != 1) {
					return genError("{$[...]} takes one value, the index of an argument, e.g. {$[\\i]}, and arithmetic is done with commands");
				}
				CmdOutput value = argAtIndex(index.outputVec[0]);
				if (value.errorCode == 3) return value;
				out += unquoted(value.outputVec.empty() ? std::string() : value.outputVec[0]);
				i = j + 2;
				continue;
			}
		}
		out += token[i];
		i++;
	}
	token = out;
	return CmdOutput();
}

//--------------------------------------------------------------
std::string Session::strayRoundError(const std::vector<std::string>& tokens)
{
	for (const std::string& token : tokens) {
		if (token.size() >= 2 && token[0] == '$' && token[1] == 'n' && (token.size() == 2 || !isalnum((unsigned char)token[2]))) {
			if (token.size() > 2 && std::string("+-*/%").find(token[2]) != std::string::npos) {
				return token + ": arithmetic is done with commands, e.g. $[\\mult $n 7] in place of $n*7, see \\help \\repeat";
			}
			return "$n is the number of the round of \\repeat, in its lines";
		}
	}
	return "";
}

//--------------------------------------------------------------
CmdOutput Session::variableValue(const std::vector<std::string>& valueTokens, const std::string& command, variable& var,
		int lineNum, int numLines)
{
	// the value of a variable, evaluated as an argument is (e.g. a command and its arguments, or another variable, which gives
	// its value): a number, a string in double quotes, stored without them, the name of something defined (e.g. a bar), what a
	// command gives, as a string (e.g. a note of \mtol, c'), and 0 without a value; a word written as the value that isn't
	// defined is an error, as a string is written in quotes
	// a variable holds a value: a function given to it runs, and it gets what the function returns (e.g. \var x \pick), as any
	// command written as an argument gives its value, and bars, loops, functions, and lists are not stored by name in variables
	std::string token = "0";
	// the value is taken as the arguments of a command at the start of a line (see takeLineArgs()), so it can be in curly brackets
	// (e.g. \var x {5}, or \x.set {\add \x 1})
	std::vector<std::string> grouped = valueTokens;
	bool inBrackets = false;
	CmdOutput taken = takeLineArgs(grouped, 0, command, inBrackets);
	if (taken.errorCode == 3) return taken;
	if (!grouped.empty()) {
		CmdOutput evaluated = evalArgs(grouped, lineNum, numLines);
		if (evaluated.errorCode == 3) return evaluated;
		if (evaluated.outputVec.size() != 1) {
			// (e.g. a bar, which gives its notes, or a list, which gives its items, as a variable holds a value, not a name)
			size_t n = evaluated.outputVec.size();
			return genErrorAt(valueTokens[0], command + " takes one value, a number, a string in double quotes, or what a command gives, and " +
					genStrFromVec(valueTokens) + " gives " + (n == 0 ? std::string("none") : std::to_string(n) + " values"));
		}
		token = evaluated.outputVec[0];
	}
	var = variable();
	if (isQuoted(token)) {
		var.varStr = token.substr(1, token.size() - 2);
		var.isString = true;
	}
	else if (isFloat(token) || nameKind("\\" + token) != NameKind::none || nameKind(token) != NameKind::none) {
		var.varStr = token;
	}
	else if (!grouped.empty() && isCommandToken(grouped[0])) {
		var.varStr = token;
		var.isString = true;
	}
	else {
		return genErrorAt(token, token + " is not defined, a string is written in double quotes, e.g. \"" + token + "\"");
	}
	return CmdOutput();
}

//--------------------------------------------------------------
CmdOutput Session::genErrorAt(const std::string& cause, const std::string& message)
{
	// an error whose cause is written in the line (e.g. a value, or a name), which the editor highlights (see errorCause), the cause
	// of the innermost command that gives an error, as the errors of the commands around it come from it
	if (errorCause.empty()) {
		errorCause = cause;
		setErrorTarget(cause);
	}
	return genError(message);
}

//--------------------------------------------------------------
void Session::setErrorTarget(const std::string& cause)
{
	// the characters of the line to highlight for the error of the command that runs (see errorTarget), from the places of its tokens:
	// the cause where it is written among its arguments, or the command that has given it, if it is a value of a command (e.g. \x of
	// \mtol \x), or the cause written after the command, if it is a part of a token (e.g. the method of \score.nomethod), and with no
	// cause, the command itself; the first error, of the innermost command, keeps its target
	if (errorTargetIndex >= 0 || commandContexts.empty() || cause == "\x02") return;
	const CmdInput& in = *commandContexts.back();
	if (in.positions.size() != in.inputVec.size() || in.positions.empty()) return;
	const std::string& line = currentLine;
	// the text of the line at a place, without white spaces around it, and its column
	auto writtenAt = [&line](const TokenPos& p, size_t& col) -> std::string {
		if (p.col < 0 || (size_t)(p.col + p.len) > line.size()) return std::string();
		size_t first = line.find_first_not_of(" \t", p.col);
		size_t last = line.find_last_not_of(" \t", p.col + p.len - 1);
		if (first == std::string::npos || last == std::string::npos || last < first || first >= (size_t)(p.col + p.len)) return std::string();
		col = first;
		return line.substr(first, last - first + 1);
	};
	std::string target;
	size_t col = 0;
	if (!cause.empty()) {
		for (size_t i = 1; i < in.inputVec.size() && target.empty(); i++) {
			if (in.inputVec[i] == cause) target = writtenAt(in.positions[i], col);
		}
		if (target.empty() && in.positions[0].col >= 0) {
			// a part of a token, written after the command (or in it, e.g. the method of the command)
			for (size_t at = line.find(cause, in.positions[0].col); at != std::string::npos; at = line.find(cause, at + 1)) {
				if (CodeText::standsAlone(line, at, cause.size())) {
					target = cause;
					col = at;
					break;
				}
			}
		}
	}
	if (target.empty()) target = writtenAt(in.positions[0], col);
	if (target.empty()) return;
	errorTarget = target;
	errorTargetIndex = CodeText::occurrenceIndex(line, target, col);
	errorTargetLine = line;
}

//--------------------------------------------------------------
void Session::openBarScope()
{
	// a bar (or \bars) is defined with a scope of variables of its own, as a function call is, so \var defines a variable that is
	// local to the definition, and \global declares a global one (see findVariable() and variableScopeFor()), and the scope ends
	// when the bar does (see parseLines()), once for a bar that is being defined (a bar of \bars, or a bar restored, is in it)
	if (barScopeOpen) return;
	variableFrames.push_back(VariableFrame());
	barScopeOpen = true;
}
