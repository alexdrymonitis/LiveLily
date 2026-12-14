// test mode, in the app and in the headless runner alike (see test_run.h)
#include "test_run.h"
#include "workspace.h"
#include "session.h"
#include "session_dump.h"
#include "codetext.h"
#include <map>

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
		writeLineMessage(out, line.first, line.second.str, line.second.tracebackColor, line.second.tracebackStr);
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
	out << "=== lines\n";
	if (!editor.allLines.empty()) {
		std::vector<BracketChunk> chunks = editor.findBracketChunks(editor.allLines.begin()->first, editor.allLines.rbegin()->first);
		for (const BracketChunk& chunk : chunks) {
			workspace.parseStrings(chunk.top, chunk.bottom - chunk.top + 1);
			// the errors, warnings, and notes (or outputs) of the lines of the chunk, as the editor shows them (see Editor::setTraceback())
			for (int lineNdx = chunk.top; lineNdx <= chunk.bottom; lineNdx++) {
				auto it = editor.allLines.find(lineNdx);
				if (it == editor.allLines.end() || it->second.tracebackStr.empty()) continue;
				writeLineMessage(out, lineNdx, it->second.str, it->second.tracebackColor, it->second.tracebackStr);
			}
		}
	}
	// the messages of lines of function bodies, which are queued while the lines that call the functions run
	// and applied as the front end does (see Session::setTracebackAt()), written only if there are any
	writeChangedLines(workspace, editor, out, "=== function lines");
	// playback: what the sequencer sends, if the file started it, from the state at the end of the file
	if (session.startSequencer) {
		session.startSequencer = false;
		std::vector<std::string> playback = session.sequencer.dryRun();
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
