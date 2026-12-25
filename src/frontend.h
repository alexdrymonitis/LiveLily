#ifndef FRONTEND_H
#define FRONTEND_H

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

// what the engine (the parser and the sequencer) asks of the user interface, which the front end implements (App, see app.h)
// so that the engine doesn't depend on the front end (see doc/stage1_inventory.md)
class FrontendHost
{
	public:
		virtual ~FrontendHost() = default;
		// the note of an instrument that plays, which the editor highlights, by its bar and its index in the bar
		// called from the sequencer thread, when the note starts (playing is true) and when it stops
		virtual void notePlaying(int instNdx, int bar, int noteNdx, bool playing) = 0;
		// the same for a rest, which stays highlighted until the next note or rest replaces it
		virtual void restPlaying(int instNdx, int bar, int noteNdx) = 0;
		// nothing of an instrument is highlighted (e.g. a rest followed by a muted note)
		virtual void nothingPlaying(int instNdx) = 0;
		// the message (a note, a warning, or an error, see errorCode) shown at a line of the code that ran in a pane, or none
		// called from any thread: boundFunction is the name of the function the sequencer called (e.g. bound to an instrument)
		// whose message goes to the line where the function is defined, or empty
		// errorCode is 1 for a note, 2 for a warning, 3 for an error (see Editor::setTraceback())
		virtual void setLineMessage(int pane, int line, int errorCode, const std::string& text, const std::string& boundFunction) = 0;
		virtual void clearLineMessage(int pane, int line, const std::string& boundFunction) = 0;
		// an error at a line, with a hint of the word that caused it (e.g. the command that gave it), from which the editor finds
		// the characters to highlight (see Editor::setErrorSpan()), and a front end without editors shows it as any message
		virtual void setLineError(int pane, int line, const std::string& text, const std::string& hint, const std::string& boundFunction)
		{
			(void)hint;
			setLineMessage(pane, line, 3, text, boundFunction);
		}
		// the window: the mouse cursor over it (\cursor), and how many times a second it is drawn (\framerate)
		virtual void showMouseCursor(bool show) = 0;
		virtual float frameRate() = 0;
		virtual void setFrameRate(int framesPerSecond) = 0;
		// the amplitude range of the oscilloscope (\scope.range), greater than 0, 1 by default; a front end without an oscilloscope
		// (e.g. LiveLily-part) keeps it here, and doesn't need to implement them
		virtual void setScopeRange(float range) { defaultScopeRange = range; }
		virtual float scopeRange() { return defaultScopeRange; }
		// what the editor pastes (p in normal mode), as yanked text, set by \varname.yank; a front end without editors (e.g. LiveLily-part)
		// doesn't need to implement it
		virtual void setYanked(const std::string& text) { (void)text; }
		// the language of the code of a pane: 0 for LiveLily, 1 for Python (\livelily, \python)
		virtual void setPaneLanguage(int pane, int language) = 0;
		// opens a help file in a pane, in place of its text, or in a new pane beside it (newPane is 1) or below it (newPane is 2)
		// and returns false if the file can't be opened (\help)
		virtual bool openHelp(int pane, const std::string& filePath, int newPane) = 0;
		// an option of the editor of a pane (\editor), which the parser has checked:
		// alignment (on, off, short, or long), animation, autobrackets, or autocomplete (on or off)
		virtual void setEditorOption(int pane, const std::string& option, const std::string& value) = 0;
		// text to type in the editor of a pane (\editor.type), once no modifier key is held in it (see Workspace::typeInPane())
		// a front end without editors (e.g. LiveLily-part) ignores it
		virtual void typeInEditor(int pane, const std::string& text) { (void)pane; (void)text; }
		// the mode of the editor of a pane as one word (\editor.mode, see Editor::modeName()), or an empty string without editors
		virtual std::string editorMode(int pane) { (void)pane; return ""; }
		// the full path of the file of a pane, or an empty string if it has none (e.g. for \barname.export)
		virtual std::string paneFilePath(int pane) { (void)pane; return ""; }
		// sets the mode of the editor of a pane (\editor.mode insert), once no modifier key is held (see Workspace::setModeInPane())
		virtual void setEditorMode(int pane, const std::string& mode) { (void)pane; (void)mode; }
		// the pane that has the keys (counted from 0, as the panes are), the number of panes, and making a pane the one that has the keys,
		// after the line that asks it has run, so its messages stay in its pane (\editor.pane); a front end without editors has none
		virtual int focusedPane() { return -1; }
		virtual int paneCount() { return 0; }
		virtual void focusPane(int pane) { (void)pane; }
		// runs the code at the cursor of the editor of a pane, as Ctrl+Return does, or as Shift+Return does with move (\editor.run)
		// once no modifier key is held, after the text typed before it (see Workspace::runInPane()), and returns an error or ""
		virtual std::string runInEditor(int pane, bool move) { (void)pane; (void)move; return "there are no panes to run code in"; }
		// whether the code of a pane runs (\active and \inactive)
		virtual void setPaneActive(int pane, bool active) = 0;
		// sends the keys typed in a pane, or the lines executed in it, to a pane of LiveLily on another computer (\sendkeys, \sendlines)
		virtual void sendKeysTo(int pane, const std::string& host, int targetPane) = 0;
		virtual void sendLinesTo(int pane, const std::string& host, int targetPane) = 0;
		// the number of spaces of a tab in a pane, for the lines the parser writes (e.g. a bar of one line split into lines)
		virtual int tabSize(int pane) = 0;
		// a line of a pane is the melodic line of an instrument in a bar, for the animation of the editor
		virtual void connectLineToBar(int pane, int line, int instNdx, int bar) = 0;
		// a method of \score that concerns only what is shown (colors, show, hide, beattype, movex, movey, recenter, numbars, update, view)
		// with its arguments, which the parser has evaluated, and returns an error message, or an empty string
		virtual std::string scoreViewCommand(const std::vector<std::string>& methodAndArgs) = 0;
		// the layout of the score after bars are defined: the notes of a bar for the score, the positions of the notes of one bar
		// or of the bars of \bars, and the positions of the staves
		virtual void setScoreNotes(int bar) = 0;
		virtual void setNotePositions(int bar) = 0;
		virtual void setNotePositions(int bar, int numBars) = 0;
		virtual void calculateStaffPositions(int bar, bool windowChanged) = 0;
		// the score draws the loop again (a loop is called while the sequencer plays)
		virtual void scoreMustUpdate() = 0;
		// an instrument is created, or removed (the instruments after it get the indexes before), for what the front end shows of it
		virtual void instrumentCreated(int instNdx) = 0;
		virtual void instrumentRemoved(int instNdx) = 0;
		virtual void instrumentsCleared() = 0;
		// lays out a bar of one instrument in the score (e.g. the empty bars of an instrument added after the bars were defined)
		virtual void layoutInstrumentBar(int instNdx, int bar) = 0;
		// the position of the mouse over the window (\mousex, \mousey, \mouse)
		virtual std::pair<int, int> mousePosition() = 0;
		// a pane gets what is typed in it from OSC messages to an address (\fromosc)
		virtual void setPaneFromOsc(int pane, const std::string& address) = 0;
		// the tokens of the line of a pane that play the notes of an instrument in a bar, for highlighting them (see Workspace::getActiveEditorNoteSpans())
		virtual void storeEditorNoteSpans(int lineNum, int instNdx, int barNdx, int numNotes) = 0;
		// playback, as the score and the piano roll show it
		// these are called from the sequencer's thread, except loopChanged(), which a loop called while the sequencer is idle calls from the parser
		// whether the score is shown, as the instruments are animated only then
		virtual bool scoreShown() = 0;
		// the sequencer starts, with the beat's ramp of the beat visualization (see beat())
		virtual void sequencerStarted(float beatStepsPerMs, uint64_t beatRampStart) = 0;
		// a beat, at a time stamp of the score in milliseconds (see Sequencer::scoreMillis()), after which the beat visualization fades
		// in steps per millisecond from a ramp start in milliseconds
		virtual void beat(uint64_t timeStamp, float stepsPerMs, uint64_t rampStart) = 0;
		// a bar starts, at a time stamp of the score in milliseconds (see Sequencer::scoreMillis())
		virtual void barStarted(uint64_t timeStamp) = 0;
		// the loop that plays changes
		virtual void loopChanged() = 0;
		// the lines of the panes that a bar's notes highlight are now of another bar (the next version of a bar that plays, which has
		// been copied to it, see Session::finishBarSwaps())
		virtual void moveBarOfEditors(int fromBar, int toBar) { (void)fromBar; (void)toBar; }
		// text typed from Python into a pane is typed one character at a time, or one line at a time (\pystr)
		virtual void setPythonTyping(bool charByChar) = 0;
		// binds keys of normal mode in a pane to a line of code (\shellbind, as :bind does), and returns an error or an empty string
		// (a front end without panes, e.g. LiveLily-part, has no keys to bind)
		virtual std::string bindKeys(int pane, const std::vector<std::string>& keys, const std::vector<std::string>& action)
		{
			(void)pane; (void)keys; (void)action;
			return "there are no panes to bind keys in";
		}
		// removes the binding of keys in a pane (\shellunbind, as :unbind does), and returns an error or an empty string
		virtual std::string unbindKey(int pane, const std::vector<std::string>& keys)
		{
			(void)pane; (void)keys;
			return "there are no panes to unbind keys in";
		}

	private:
		// the range of the oscilloscope of a front end that doesn't have one (see setScopeRange())
		float defaultScopeRange = 1;
};

#endif
