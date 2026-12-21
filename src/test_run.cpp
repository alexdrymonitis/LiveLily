// test mode, in the app and in the headless runner alike (see test_run.h)
#include "test_run.h"
#include "workspace.h"
#include "session.h"
#include "session_dump.h"
#include "score_view.h"
#include "codetext.h"
#include <map>
#include "clock.h"
#include <functional>
#include <cmath>
#include <sstream>

namespace TestRun {

//--------------------------------------------------------------
// applies the queued messages of lines (see Workspace::applyPendingTracebacks()) and writes those of the lines whose message changed
// under the title, which is written only if there are any, so the files without such messages don't get this part
static void writeChangedLines(Workspace& workspace, Editor& editor, std::ostream& out, const std::string& title)
{
	std::map<int, std::string> before;
	for (const auto& line : editor.allLines) before[line.first] = line.second.tracebackStr;
	workspace.applyPendingTracebacks();
	bool written = false;
	for (const auto& line : editor.allLines) {
		if (line.second.tracebackStr == before[line.first]) continue;
		if (!written) out << title << "\n";
		written = true;
		writeLineMessage(out, line.first, line.second.str, line.second.tracebackColor, line.second.tracebackStr,
				line.second.errorCol, line.second.errorText);
	}
}

//--------------------------------------------------------------
bool runFile(Workspace& workspace, Session& session, const std::string& file, std::ostream& out, std::vector<KeyEvent>& keys)
{
	Editor& editor = workspace.editors[session.whichPane];
	if (!editor.loadFile(file)) {
		out << "could not load " << file << "\n";
		return false;
	}
	// keys to type after the file has run, from lines like "% test keys: v$d" (see keys.h), which the front end types
	// and the state and the screen are written once they have been typed (see writeState() and writeScreen())
	// they are read before the file runs, as running it can replace the text of the pane (e.g. \help)
	keys.clear();
	std::string keysErrors;
	static const std::string keysPrefix = "% test keys: ";
	for (const auto& line : editor.allLines) {
		if (line.second.str.compare(0, keysPrefix.size(), keysPrefix) != 0) continue;
		std::string error;
		std::vector<KeyEvent> events = parseKeys(line.second.str.substr(keysPrefix.size()), error);
		if (!error.empty()) keysErrors += "line " + std::to_string(line.first + 1) + " keys error: " + error + "\n";
		keys.insert(keys.end(), events.begin(), events.end());
	}
	// the rates of the score clock in the dry run, from lines like "% test scorerate: 0.5" (from the start)
	// or "% test scorerate: 1.5 at 2000" (from 2000 milliseconds of the real time on), see Sequencer::dryRun() and ScoreClock
	std::vector<std::pair<int64_t, double>> scoreRates;
	static const std::string ratePrefix = "% test scorerate: ";
	for (const auto& line : editor.allLines) {
		if (line.second.str.compare(0, ratePrefix.size(), ratePrefix) != 0) continue;
		std::istringstream words(line.second.str.substr(ratePrefix.size()));
		double rate = 0;
		std::string at;
		int64_t ms = 0;
		if (!(words >> rate) || rate <= 0 || ((words >> at) && (at != "at" || !(words >> ms) || ms < 0))) {
			keysErrors += "line " + std::to_string(line.first + 1) + " scorerate error: a rate greater than 0, and \"at\" with milliseconds\n";
			continue;
		}
		scoreRates.push_back(std::make_pair(ms, rate));
	}
	// the MIDI messages played into the MIDI in ports in the dry run (see Sequencer::dryRun()), from lines like
	// "% test midi: 2000 on 60" (a note on of middle C at 2000 milliseconds of the real time), with "vel", "ch", and "port" (from 1, as \\listmidiports numbers them)
	// e.g. "% test midi: 2600 on 62 vel 80 ch 2 port 1", or "off" for a note off
	std::vector<std::pair<int64_t, MidiInMessage>> midiIn;
	static const std::string midiPrefix = "% test midi: ";
	for (const auto& line : editor.allLines) {
		if (line.second.str.compare(0, midiPrefix.size(), midiPrefix) != 0) continue;
		std::istringstream words(line.second.str.substr(midiPrefix.size()));
		int64_t ms = -1;
		std::string kind;
		int note = -1, velocity = 100, channel = 1, port = 1;
		bool valid = (bool)(words >> ms >> kind >> note) && ms >= 0 && (kind == "on" || kind == "off") && note >= 0 && note < 128;
		std::string key;
		int value;
		while (valid && words >> key) {
			if (!(words >> value)) valid = false;
			else if (key == "vel") velocity = value;
			else if (key == "ch") channel = value;
			else if (key == "port") port = value;
			else valid = false;
		}
		if (!valid || velocity < 0 || velocity > 127 || channel < 1 || channel > 16 || port < 1) {
			keysErrors += "line " + std::to_string(line.first + 1) + " midi error: milliseconds, on or off, a note, and vel, ch, and port\n";
			continue;
		}
		MidiInMessage message;
		message.port = port - 1;
		message.status = (unsigned char)((kind == "on" ? 0x90 : 0x80) | (channel - 1));
		message.data1 = (unsigned char)note;
		message.data2 = (unsigned char)(kind == "on" ? velocity : 0);
		midiIn.push_back(std::make_pair(ms, message));
	}
	// tones played into the audio input in the dry run, for \score.follow, from lines like "% test tone: 2000 400 60"
	// (middle C from 2000 milliseconds of the real time on, for 400 milliseconds), with "amp" (from 0 to 1) and "ch" (from 1)
	struct Tone { int64_t startMs; int64_t durMs; int note; double amp; int channel; };
	std::vector<Tone> tones;
	static const std::string tonePrefix = "% test tone: ";
	for (const auto& line : editor.allLines) {
		if (line.second.str.compare(0, tonePrefix.size(), tonePrefix) != 0) continue;
		std::istringstream words(line.second.str.substr(tonePrefix.size()));
		Tone tone{-1, -1, -1, 0.3, 1};
		bool valid = (bool)(words >> tone.startMs >> tone.durMs >> tone.note) && tone.startMs >= 0 && tone.durMs > 0 && tone.note >= 0 && tone.note < 128;
		std::string key;
		while (valid && words >> key) {
			if (key == "amp") valid = (bool)(words >> tone.amp) && tone.amp > 0 && tone.amp <= 1;
			else if (key == "ch") valid = (bool)(words >> tone.channel) && tone.channel >= 1;
			else valid = false;
		}
		if (!valid) {
			keysErrors += "line " + std::to_string(line.first + 1) + " tone error: milliseconds, a duration in milliseconds, a note, and amp and ch\n";
			continue;
		}
		tones.push_back(tone);
	}
	out << "=== lines\n";
	if (!editor.allLines.empty()) {
		std::vector<BracketChunk> chunks = editor.findBracketChunks(editor.allLines.begin()->first, editor.allLines.rbegin()->first);
		for (const BracketChunk& chunk : chunks) {
			workspace.parseStrings(chunk.top, chunk.bottom - chunk.top + 1);
			// the errors, warnings, and notes (or outputs) of the lines of the chunk, as the editor shows them (see Editor::setTraceback())
			for (int lineNdx = chunk.top; lineNdx <= chunk.bottom; lineNdx++) {
				auto it = editor.allLines.find(lineNdx);
				if (it == editor.allLines.end() || it->second.tracebackStr.empty()) continue;
				writeLineMessage(out, lineNdx, it->second.str, it->second.tracebackColor, it->second.tracebackStr,
						it->second.errorCol, it->second.errorText);
			}
		}
	}
	// the lines of \after, all of them, in the order of their times, without waiting for them, as the app runs them later
	// with their messages at the lines of \after, written only if there are any
	{
		std::map<int, std::string> before;
		for (const auto& line : editor.allLines) before[line.first] = line.second.tracebackStr;
		session.runScheduledLines(true);
		bool written = false;
		for (const auto& line : editor.allLines) {
			if (line.second.tracebackStr == before[line.first]) continue;
			if (!written) out << "=== after lines\n";
			written = true;
			writeLineMessage(out, line.first, line.second.str, line.second.tracebackColor, line.second.tracebackStr,
					line.second.errorCol, line.second.errorText);
		}
	}
	// the messages of lines of function bodies, which are queued while the lines that call the functions run
	// and applied as the front end does (see Session::setTracebackAt()), written only if there are any
	writeChangedLines(workspace, editor, out, "=== function lines");
	// playback: what the sequencer sends, if the file started it, from the state at the end of the file
	if (session.startSequencer) {
		session.startSequencer = false;
		// the tones, as the audio input gives them: blocks of the buffer size, at the sample rate, in the channels of the input
		// a tone has its fundamental and two partials, and starts and ends in 5 milliseconds, so it doesn't click
		std::function<void(int64_t)> playTones = nullptr;
		int64_t framesPlayed = 0;
		std::vector<float> block;
		if (!tones.empty()) {
			playTones = [&](int64_t elapsedUs) {
				const int rate = std::max(8000, session.sampleRate);
				const int frames = std::max(32, session.bufferSize);
				const int channels = std::max(1, session.inChannels);
				while ((framesPlayed + frames) * 1000000 / rate <= elapsedUs) {
					block.assign((size_t)frames * channels, 0.0f);
					for (const Tone& tone : tones) {
						if (tone.channel > channels) continue;
						double hz = 440.0 * std::pow(2.0, (tone.note - 69) / 12.0);
						for (int f = 0; f < frames; f++) {
							double t = (double)(framesPlayed + f) / rate - tone.startMs / 1000.0;
							double length = tone.durMs / 1000.0;
							if (t < 0 || t >= length) continue;
							double envelope = std::min({1.0, t / 0.005, (length - t) / 0.005});
							double phase = 2.0 * M_PI * hz * t;
							double sample = std::sin(phase) + 0.5 * std::sin(2.0 * phase) + 0.25 * std::sin(3.0 * phase);
							block[(size_t)f * channels + (tone.channel - 1)] += (float)(tone.amp * envelope * sample / 1.75);
						}
					}
					framesPlayed += frames;
					session.noteInput.push(block.data(), frames, channels, Clock::micros());
				}
			};
		}
		std::vector<std::string> playback = session.sequencer.dryRun(scoreRates, midiIn, playTones);
		out << "=== playback\n";
		for (const std::string& line : playback) out << line << "\n";
		// the messages the playback set (e.g. an error of a bound function), which are queued and applied as the front end does
		writeChangedLines(workspace, editor, out, "=== playback lines");
	}
	// the area below the panes lists the messages by the millisecond they were set in, and by their lines within one millisecond
	// (see Workspace::fillMessages()), so the messages of the file get the same time, to be listed by their lines every time
	// and not by how fast the lines ran (e.g. the messages of a function body, which are applied after the file has run)
	// the messages of the keys typed after this get later times, so they are listed after them, as they are in the app
	for (auto& line : editor.allLines) {
		if (!line.second.tracebackStr.empty()) editor.setTracebackTimeStamp(line.first, 1);
	}
	// the errors of the keys, after the rest, where they were written before the keys were read first
	out << keysErrors;
	return true;
}

//--------------------------------------------------------------
void writeState(Workspace& workspace, Session& session, std::ostream& out, float frameRate)
{
	dumpSession(out, session, frameRate, workspace.editors[session.whichPane].getSessionActivity());
	// the groups of notes the score beams, as their first and last notes, in the bars that have beams written with square brackets
	// (see Notes::setNotePositions()), only if there are any, so the dumps of other tests are as they were
	std::ostringstream beams;
	for (auto& inst : session.sharedData.instruments) {
		std::shared_ptr<ScoreView> view = std::dynamic_pointer_cast<ScoreView>(inst.second.display);
		if (!view) continue;
		for (const auto& bar : inst.second.scoreBeams) {
			if (bar.second.empty()) continue;
			beams << "inst " << inst.first << " bar " << bar.first << ":";
			for (const std::vector<int>& group : view->beamGroups(bar.first)) {
				beams << " (" << group.front() << "," << group.back() << ")";
			}
			beams << "\n";
		}
	}
	if (!beams.str().empty()) out << "=== score beams\n" << beams.str();
	// the tokens of the editor every note highlights, by instrument and bar (see storeEditorNoteSpans()), e.g. c'4 or \1+c'4 for a copied bar
	out << "=== editor highlights\n";
	for (const auto& bar : workspace.editorNoteSpans) {
		out << "inst " << bar.first.first << " bar " << bar.first.second << ":";
		for (const auto& note : bar.second) {
			out << " ";
			for (size_t k = 0; k < note.size(); k++) out << (k > 0 ? "+" : "") << escapedForDump(note[k].text) << "@" << note[k].start;
		}
		out << "\n";
	}
	// every highlighted token must be in the editor where the note highlights it, also after its line changed (e.g. by \editor.alignment)
	std::map<int, std::string> linesById;
	for (auto& line : workspace.editors[session.whichPane].allLines) linesById[workspace.editors[session.whichPane].getLineId(line.first)] = withSpaces(line.second.str);
	for (const auto& bar : workspace.editorNoteSpans) {
		for (size_t n = 0; n < bar.second.size(); n++) {
			for (const EditorNoteSpan& span : bar.second[n]) {
				if (span.pane != session.whichPane) continue;
				auto line = linesById.find(span.lineId);
				std::string shown = (line == linesById.end() || span.start < 0 || span.start >= (int)line->second.size() ? std::string("(no line)") : line->second.substr(span.start, span.length));
				if (shown != span.text) {
					out << "highlight mismatch: inst " << bar.first.first << " bar " << bar.first.second << " note " << n + 1 << ": "
						<< escapedForDump(span.text) << "@" << span.start << ", the editor has " << escapedForDump(shown) << "\n";
				}
			}
		}
	}
	// the text of the editor at the end, which commands like \editor.alignment change
	out << "=== editor\n";
	for (const auto& line : workspace.editors[session.whichPane].allLines) out << withSpaces(line.second.str) << "\n";
	// lines that replaced others when they moved (see Editor::changeMapKeys()), written only if there were any, so that a test that has them
	// differs from its snapshot
	for (auto& editor : workspace.editors) {
		if (editor.second.getReplacedLines() > 0) {
			out << "=== pane " << editor.first + 1 << ": " << editor.second.getReplacedLines() << " lines replaced by moved lines\n";
		}
	}
}

//--------------------------------------------------------------
void writeScreen(Workspace& workspace, std::ostream& out)
{
	// what the editor shows, which the snapshots compare too: every pane (its text, line numbers, and status line) and the area below the panes
	out << "=== screen\n";
	for (auto& editor : workspace.editors) {
		std::string pane = "pane " + std::to_string(editor.first + 1);
		dumpGrid(out, pane + " text", editor.second.getTextGrid());
		dumpGrid(out, pane + " line numbers", editor.second.getGutterGrid());
		dumpGrid(out, pane + " status line", editor.second.getStatusGrid());
	}
	dumpGrid(out, "below the panes", workspace.belowGrid);
}

}
