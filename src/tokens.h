#ifndef TOKENS_H
#define TOKENS_H

#include <algorithm>
#include <string>
#include <vector>
#include <cctype>

// a token of a line of the editor and where it starts
// for finding the tokens of the notes of a bar (see storeEditorNoteSpans()), and for aligning bars (see alignment.cpp)
struct PositionedToken
{
	std::string text;
	int start;
};

// splits a line into tokens, as the parser does: at white space and at the brackets of repetitions ([ and ]), tuplets ({ and })
// and bars (|), but not inside chords (<...>) or quoted text, and up to a comment (%)
inline std::vector<PositionedToken> positionedTokens(const std::string& str)
{
	std::vector<PositionedToken> tokens;
	size_t i = 0;
	while (i < str.size()) {
		while (i < str.size() && isspace((unsigned char)str[i])) i++;
		if (i >= str.size() || str[i] == '%') break;
		char c = str[i];
		if (c == '[' || c == ']' || c == '{' || c == '}' || c == '|') {
			tokens.push_back({std::string(1, c), (int)i});
			i++;
			continue;
		}
		size_t start = i;
		bool insideQuotes = false;
		int chordDepth = 0;
		while (i < str.size()) {
			c = str[i];
			if (c == '"') {
				insideQuotes = !insideQuotes;
			}
			else if (!insideQuotes) {
				// a '<' after a backslash is a crescendo, and a '>' after a backslash or a hyphen a diminuendo or an accent
				bool notChordBracket = (i > 0 && (str[i-1] == '\\' || (c == '>' && str[i-1] == '-')));
				if (c == '<' && !notChordBracket) chordDepth++;
				else if (c == '>' && chordDepth > 0 && !notChordBracket) chordDepth--;
				else if (chordDepth == 0 && (isspace((unsigned char)c) || c == '[' || c == ']' || c == '{' || c == '}' || c == '|')) break;
			}
			i++;
		}
		tokens.push_back({str.substr(start, i - start), (int)start});
	}
	return tokens;
}

// a step of the x - notation of rhythm staffs (e.g. x - x x-x-): a hit (x, or X for an accented hit) or a rest (-), each one step of \score.seqres
// a hit can be followed by what follows a note: articulations (e.g. x->, x-.), a dynamic (e.g. x\f), text (e.g. x^"text"), a tie, or a slur
// (a - followed by an articulation symbol is an articulation, and any other - is a rest, so tenuto (--) can't be written on an x)
// a = holds the step before it for one more step (e.g. x = = = is one hit four steps long, and - = a rest two steps long)
struct Step
{
	bool hit;
	std::string suffix;
	// where the step starts in its token, and how many characters it has (e.g. 2 for x- in x-x-, and 3 for x\f)
	size_t start = 0;
	size_t length = 1;
	// a = (see above), which is neither a hit nor a rest of its own
	bool hold = false;
};

// the steps of a token written in the x - notation, which can be one step (x or -) or more steps joined (e.g. x-x-)
// or none, if the token is not written in it
inline std::vector<Step> stepTokens(const std::string& token)
{
	std::vector<Step> steps;
	if (token.empty() || (token[0] != 'x' && token[0] != 'X' && token[0] != '-' && token[0] != '=')) return steps;
	static const std::string articulationSymbols = "^+!>._";
	size_t i = 0;
	while (i < token.size()) {
		char c = token[i];
		if (c == '-') {
			steps.push_back({false, "", i, 1});
			i++;
			continue;
		}
		if (c == '=') {
			// a hold can tie the hit it holds to the next one (e.g. x = =~ x, which can tie across a bar line)
			size_t length = (i + 1 < token.size() && token[i+1] == '~' ? 2 : 1);
			steps.push_back({false, (length == 2 ? "~" : ""), i, length, true});
			i += length;
			continue;
		}
		if (c != 'x' && c != 'X') return std::vector<Step>();
		Step step = {true, (c == 'X' ? "->" : ""), i, 1};
		i++;
		while (i < token.size()) {
			if (token[i] == '-' && i + 1 < token.size() && articulationSymbols.find(token[i+1]) != std::string::npos) {
				step.suffix += token.substr(i, 2);
				i += 2;
			}
			else if (token[i] == '\\') {
				// a dynamic: a backslash with its letters (e.g. \f or \mf), or with <, >, or ! (\<, \>, \!), so a hold, a tie
				// or a slur right after it is read on its own (e.g. x\f===)
				size_t end = i + 1;
				while (end < token.size() && isalpha((unsigned char)token[end])) end++;
				if (end == i + 1 && end < token.size() && std::string("<>!").find(token[end]) != std::string::npos) end++;
				step.suffix += token.substr(i, end - i);
				i = end;
			}
			else if ((token[i] == '^' || token[i] == '_') && i + 1 < token.size() && token[i+1] == '"') {
				size_t close = token.find('"', i + 2);
				if (close == std::string::npos) return std::vector<Step>();
				step.suffix += token.substr(i, close - i + 1);
				i = close + 1;
			}
			else if (token[i] == '~' || token[i] == '(' || token[i] == ')') {
				step.suffix += token[i];
				i++;
			}
			else {
				break;
			}
		}
		step.length = i - step.start;
		steps.push_back(step);
	}
	return steps;
}

// the durations of the x - notation are counted in ticks of a whole note: 384, so that the values down to 64ths, dotted once or twice
// and the beats of every meter, are whole numbers of ticks
constexpr int wholeTicks = 384;

// the lengths of the beats of a bar, in ticks, from its meter and its \beatat (its values in units of the denominator of the meter
// e.g. {3, 3} for \beatat 4. 4. in 6/8, one unit for every beat without it), repeated until they fill the bar (the last can be shorter)
inline std::vector<int> barBeats(int numerator, int denominator, const std::vector<int>& beatAt)
{
	int unit = wholeTicks / std::max(1, denominator);
	int barTicks = std::max(1, numerator) * unit;
	std::vector<int> beats;
	int total = 0;
	for (size_t i = 0; total < barTicks; i++) {
		int beat = (beatAt.empty() ? 1 : std::max(1, beatAt[i % beatAt.size()])) * unit;
		beat = std::min(beat, barTicks - total);
		beats.push_back(beat);
		total += beat;
	}
	return beats;
}

// a length in ticks as the fewest durations, the longest first (e.g. 72 ticks is 8., 120 is 4 and 32 is 16, as 4 16)
// each a duration of LiveLily (e.g. 8., or 16..), and none if it isn't a whole number of 64ths
inline std::vector<std::string> splitDuration(int ticks)
{
	std::vector<std::pair<int, std::string>> values;
	for (int base = 1; base <= 64; base *= 2) {
		int plain = wholeTicks / base;
		values.push_back({plain, std::to_string(base)});
		if (plain % 2 == 0) values.push_back({plain * 3 / 2, std::to_string(base) + "."});
		if (plain % 4 == 0) values.push_back({plain * 7 / 4, std::to_string(base) + ".."});
	}
	std::sort(values.begin(), values.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
	std::vector<std::string> durations;
	while (ticks > 0) {
		auto value = std::find_if(values.begin(), values.end(), [&](const auto& v) { return v.first <= ticks; });
		if (value == values.end()) return {};
		durations.push_back(value->second);
		ticks -= value->first;
	}
	return durations;
}

// a note of a melodic line once its x - notation is translated (see translateSteps()): its token (e.g. 8., r8., or 4~ for the first
// of tied notes), and the steps it is made of, as the index of their token in the line and of the step in the token
// a token that isn't in the x - notation is a note of its own, unchanged (passthrough), with its index and no step
struct StepNote
{
	std::string text;
	std::vector<std::pair<size_t, size_t>> steps;
	bool passthrough = false;
	size_t token = 0;
};

// translates the x - notation of the tokens of a melodic line (in the order they play) into durations, each step one step of
// \score.seqres long: a hit, with the steps that hold it (=), is one note, or tied notes if its length isn't one duration
// (e.g. x = = = = in 16ths is 4~ 16), with what follows the x on the first (a tie written on it, on the last)
// and the rests (- and the steps that hold them) are joined in every beat of the bar (beats, see barBeats()), as long as the steps
// start the line, so that their places in the bar are known (otherwise every rest is a note of its own, as long as it is held)
// e.g. x - - - in 4/4 with 16ths is 16 r8., and x = = = x = = = x = - - x = - - is 4 4 8 r8 8 r8
// returns the notes, or an error
inline std::pair<std::vector<StepNote>, std::string> translateSteps(const std::vector<std::string>& tokens, int seqResolution, const std::vector<int>& beats)
{
	std::vector<StepNote> notes;
	int stepTicks = wholeTicks / std::max(1, seqResolution);
	// the ends of the beats in the bar, in ticks
	std::vector<int> beatEnds;
	int end = 0;
	for (int beat : beats) beatEnds.push_back(end += beat);
	auto beatEndAfter = [&](int position) {
		for (int beatEnd : beatEnds) if (beatEnd > position) return beatEnd;
		return -1;
	};
	bool positionKnown = true;
	int position = 0;
	// the note being written: a hit or a rest, its length in ticks, where it starts in the bar, its steps, and what follows its x
	enum class Kind { none, hit, rest };
	Kind kind = Kind::none;
	int length = 0;
	int noteStart = 0;
	std::vector<std::pair<size_t, size_t>> noteSteps;
	std::string suffix;
	auto flush = [&]() -> bool {
		if (kind == Kind::none) return true;
		std::vector<std::string> durations = splitDuration(length);
		if (durations.empty()) return false;
		// a rest of more than one value shows where the beat is, as engravers write rests: one that starts a beat has its longest value first
		// and one that doesn't, its longest value last (e.g. a 16th and five 16ths of rest in a beat of a dotted quarter is 16 r16 r4)
		if (kind == Kind::rest && durations.size() > 1 && positionKnown) {
			bool startsBeat = (noteStart == 0 || std::find(beatEnds.begin(), beatEnds.end(), noteStart) != beatEnds.end());
			if (!startsBeat) std::reverse(durations.begin(), durations.end());
		}
		for (size_t d = 0; d < durations.size(); d++) {
			StepNote note;
			note.steps = noteSteps;
			if (kind == Kind::rest) {
				note.text = "r" + durations[d];
			}
			else {
				// what follows the x on the first of tied notes, apart from a tie, which goes on the last
				std::string pieceSuffix;
				bool last = (d + 1 == durations.size());
				std::string withoutTie = suffix;
				bool tied = (withoutTie.find('~') != std::string::npos);
				withoutTie.erase(std::remove(withoutTie.begin(), withoutTie.end(), '~'), withoutTie.end());
				if (d == 0) pieceSuffix += withoutTie;
				if (!last || tied) pieceSuffix += "~";
				note.text = durations[d] + pieceSuffix;
			}
			notes.push_back(note);
		}
		kind = Kind::none;
		length = 0;
		noteSteps.clear();
		suffix.clear();
		return true;
	};
	for (size_t t = 0; t < tokens.size(); t++) {
		std::vector<Step> steps = stepTokens(tokens[t]);
		if (steps.empty()) {
			if (!flush()) return {{}, tokens[t] + ": a length that isn't a whole number of 64ths"};
			// the places of the steps after it in the bar aren't known (e.g. after a note written with its duration, or a tuplet)
			positionKnown = false;
			StepNote note;
			note.text = tokens[t];
			note.passthrough = true;
			note.token = t;
			notes.push_back(note);
			continue;
		}
		for (size_t i = 0; i < steps.size(); i++) {
			const Step& step = steps[i];
			if (step.hold) {
				if (kind == Kind::none) return {{}, "=: holds the step before it, and there is none"};
				if (step.suffix == "~") {
					if (kind != Kind::hit) return {{}, "=~: only a hit can be tied, not a rest"};
					if (suffix.find('~') == std::string::npos) suffix += "~";
				}
				// a held rest is joined with the rests of its beat, as a rest is
				if (kind == Kind::rest && positionKnown && position == beatEndAfter(position - 1) && position > 0) {
					if (!flush()) return {{}, tokens[t] + ": a length that isn't a whole number of 64ths"};
					kind = Kind::rest;
					noteStart = position;
				}
			}
			else if (step.hit) {
				if (!flush()) return {{}, tokens[t] + ": a length that isn't a whole number of 64ths"};
				kind = Kind::hit;
				noteStart = position;
				suffix = step.suffix;
			}
			else {
				// a rest joins the rest before it, in the same beat (or always, if the places aren't known, only if it is held)
				bool joins = (kind == Kind::rest && positionKnown && beatEndAfter(position - 1) == beatEndAfter(position) && position > 0);
				if (!joins) {
					if (!flush()) return {{}, tokens[t] + ": a length that isn't a whole number of 64ths"};
					kind = Kind::rest;
					noteStart = position;
				}
			}
			length += stepTicks;
			noteSteps.push_back({t, i});
			position += stepTicks;
		}
	}
	if (!flush()) return {{}, "a length that isn't a whole number of 64ths"};
	return {notes, ""};
}

// the indexes of the notes of a melodic line in the order they play, with the repetitions of a token (e.g. c4*3) or of tokens
// in curly brackets expanded, from ndx on, up to a closing bracket if stopAtClosingBracket is true (in parser.cpp)
void expandRepetitions(const std::vector<PositionedToken>& tokens, size_t& ndx, bool stopAtClosingBracket, std::vector<int>& out);

#endif
