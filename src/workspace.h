#ifndef WORKSPACE_H
#define WORKSPACE_H

#include "editor.h"
#include "cellgrid.h"
#include "color.h"
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

class Session;

// a message of a line set or cleared outside the main thread (e.g. by a function called from the sequencer)
// which is stored and applied to its editor on the main thread (see Workspace::applyPendingTracebacks())
struct PendingTraceback
{
	int pane;
	int lineNum;
	bool release; // true to release the traceback, false to set it with the two fields below
	int errorCode;
	std::string errorStr;
	// name of the bound function that was running when this traceback was set, empty if none
	// if not empty, the traceback goes to the line where this function is defined, if that line still defines it
	std::string boundFunction;
	// for an error, the word that caused it, as the parser hints it, which the editor highlights (see Editor::setErrorSpan())
	std::string hint;
};


// what the panes ask of the front end that shows them: the size of the window and of a character cell, where the score is,
// and what the front end does when the panes change (see Workspace)
class WorkspaceHost
{
	public:
		virtual ~WorkspaceHost() = default;
		// the size of the window and of a cell of the editor's font, in the units the front end draws in (pixels for the app)
		struct Metrics
		{
			float width;
			float height;
			float cellWidth;
			float cellHeight;
		};
		virtual Metrics workspaceMetrics() = 0;
		// whether the score is shown beside the panes, its orientation (0 beside them, 1 below or above them)
		// and whether it is at the start of the window (on the left, or at the top), which leaves the other side to the panes
		struct ScorePlacement
		{
			bool visible;
			int orientation;
			bool atStart;
			// the rectangle the score covers, in pixels
			float x = 0;
			float y = 0;
			float width = 0;
			float height = 0;
		};
		virtual ScorePlacement scorePlacement() = 0;
		// moves the score to the other side of the window, in the same orientation (it lays out the panes again)
		virtual void swapScorePosition(int orientation) = 0;
		// moves the score away from the active pane, if it covers it
		virtual void revealActivePane() = 0;
		// gives the panes the font of the editor, loaded again if reload is true, and lays out the panes if layout is true
		virtual void applyFont(bool reload, bool layout) = 0;
		// quits at once (:q! and :qa!, or after asking to save the files, see Workspace::requestQuit())
		virtual void quitNow() = 0;
		// what keys change in the front end: the size of the font of the editor (Ctrl+= and Ctrl+-), the size of the score
		// (Ctrl+Shift+= and Ctrl+Shift+-), the brightness (Ctrl+Alt+= and Ctrl+Alt+-), full screen (Ctrl+f in insert mode)
		// and hiding the score (Ctrl+n, which starts a new session)
		virtual void changeFontSize(int delta) = 0;
		virtual void changeScoreSize(int delta) = 0;
		virtual void changeBrightness(float delta) = 0;
		virtual void toggleFullscreen() = 0;
		virtual void hideScore() = 0;
		// the area below the panes has moved from a previous top (it has more or fewer lines), or is back at its base
		// so the score can move with it
		virtual void belowAreaMoved(float prevTop) = 0;
		virtual void belowAreaReset() = 0;
		// the background of the window, for the character under the cursor of the shell
		virtual Color belowAreaBackground() = 0;
};

// the panes of LiveLily (the editors), their layout in the window, and the area below them (the messages of the lines, or the shell)
// with no framework, for every front end (see doc/stage4_inventory.md)
// the panes are laid out by the order of their keys in editors, row by row (or column by column with paneSplitOrientation 1)
// with numPanes holding how many panes every row (or column) has
class Workspace
{
	public:
		Workspace(Session& session, WorkspaceHost& host) : session(session), host(host) {}

		std::map<int, Editor> editors;
		// rows (or columns) of panes, and how many panes each has
		std::map<int, int> numPanes;
		// 0 when rows of panes are stacked, 1 when columns of panes are side by side (set by the first split, see addPane())
		int paneSplitOrientation = 0;
		// the pane that has all the width (Ctrl+w |) and the one that has all the height (Ctrl+w _), as in Vim, -1 for none
		// the panes beside it show their line numbers and their first character, and the panes above and below it one line
		// Ctrl+w = makes them equal again, as does adding or removing a pane (see layoutMaximized())
		int maximizedWidthPane = -1;
		int maximizedHeightPane = -1;
		// Ctrl+w |, Ctrl+w _, and Ctrl+w =
		void maximizePane(bool width);
		void equalizePanes();

		// the area below the panes: its top when it has the fewest lines (MINTRACEBACKLINES), and its top now
		// which moves up when it has more lines (see layoutPanesForShell())
		float belowBase = 0;
		float belowTop = 0;
		// the bottom of the status lines of the panes above the area below them, where the line that separates them is drawn
		// (with rows of panes that don't divide the lines evenly, the panes leave a few pixels above that area), at most belowTop
		float panesBottom();
		// the number of lines of the area below the panes for the messages of the lines and for the shell, -1 to calculate them again
		// (e.g. after the panes are laid out again, see layout())
		int tracebackNumLinesShown = 0;
		int shellNumLinesShown = 0;

		// the one pane LiveLily starts with, made active, which the front end lays out once it has set the font (see layout())
		void setupFirstPane();
		// sets the position and size of every pane, from the layout of the panes and the size of the window, leaving room to the score
		void layout();
		// the layout with a maximized pane (see maximizedWidthPane), in the half of the window that the score leaves, if it shows
		void layoutMaximized(float cellWidth, float cellHeight, float windowWidth, int maxNumLines);
		// a pane the score covers in part (e.g. a pane of a column, with the score above or below all columns) gets the part
		// the score doesn't cover, so that it scrolls and its terminal is as large as that part, as if it were split there
		// (see layout(), which arranges the panes around the score itself with one pane, or two)
		void fitPanesToScore(const WorkspaceHost::ScorePlacement& score, float cellWidth, float cellHeight);
		// the parts of the bottom row of the panes (their left edge and width) whose panes are above the score, below them
		// (see fitPanesToScore()), where the status lines of those panes were, and which are drawn as empty status lines
		// so that the status lines of the other panes in that row aren't cut (see App::drawPanes())
		std::vector<std::pair<float, float>> statusGaps;
		// sets the row and column of every pane from the layout of the panes
		void setPanesRowsAndCols();
		// adds a pane next to the active one, side by side (Ctrl+Shift+V, :vsplit) or one above the other (Ctrl+Shift+H, :split), as in Vim
		void addPane(bool sideBySide);
		// closes the active pane, or quits if it is the only one
		void removePane();
		// makes the pane in a direction from the active one active (0 left, 1 down, 2 up, 3 right), the one by the cursor if there are more
		void moveToPane(int direction);
		// makes a pane active, which gets the modifier keys that are held
		void setActivePane(int pane);
		// closes a pane that may not be the active one (a terminal pane whose shell has ended), keeping the active pane active
		void closePane(int pane);

		// the terminal panes (:vert term, :horz term, see terminal.h): a new one next to the active pane, side by side or one below the other
		// returns false with an error message if the terminal can't start
		bool openTerminal(bool sideBySide, std::string& error);
		// gives every terminal what its shell has written, and closes the panes whose shells have ended (e.g. with exit), in every frame
		void updateTerminals();
		// text to type in a pane (\editor.type), which is typed once no modifier key is held in the pane (Ctrl, Shift, or Alt)
		// as the line that types it is executed with Ctrl+Return or Shift+Return, and a held key would change what the text does
		// it can come from the sequencer thread (a function bound to the beat), so it waits in a queue, and is typed on the main
		// thread, in every frame (updateTyping(), from App::update())
		void typeInPane(int pane, const std::string& text);
		// the mode to set a pane to (\editor.mode insert), in the same queue as the text to type, so they come in the order
		// they are given: normal, insert, visual, visualline, or visualblock (see setModeOfPane())
		void setModeInPane(int pane, const std::string& mode);
		// runs the code at the cursor of a pane (\\editor.run), as Ctrl+Return does, or Shift+Return with move, once no modifier key is held
		// in the order it comes with the text of \\editor.type (see updateTyping()), and returns an error, or an empty string
		std::string runInPane(int pane, bool move);
		// the pane that has the keys, and making a pane the one that has them, after the code that asks it has run (\editor.pane)
		int focusedPane();
		void focusPaneLater(int pane);
		void updateTyping();

		// makes the panes shorter so that the shell area below them gets the number of lines it wants
		// as long as every row of panes keeps two lines, one for its text and one for the line with its file name
		// the rows shrink from the bottom up, and the row of the active pane last, so it keeps its height the longest
		// as with Ctrl+w followed by _ in Vim, which leaves one line to the other panes
		// returns the number of lines the shell area gets
		int layoutPanesForShell(int wanted);
		// gives the panes back the layout they had before the shell made them shorter
		void restorePaneLayout();

		// the area below the panes, as a grid of cells (see cellgrid.h), whose rows start at belowTop, which the front end paints
		CellGrid belowGrid;
		// fills belowGrid with the shell, if the active pane shows it, or else with the messages of the lines of the active pane
		// and makes room for them, making the panes shorter (see layoutPanesForShell())
		void fillBelowArea();

		// a message shown in the shell area for a while, e.g. the welcome text of LiveLily when it starts (see App::setup())
		// it disappears when its time is up, or with Esc, as the output of a command does
		void showTimedMessage(const std::string& text, uint64_t durationMs);
		// hides the message once its time is up, unless the shell shows something else by then (called in every frame, see App::update())
		void updateTimedMessage();
		// hides the shell and gives the panes back the lines they gave to it, as Esc does
		void hideShell();
		std::string timedMessage;
		uint64_t timedMessageEnd = 0;

		// the shell: a command typed after a colon (an editor command, as in Vim, or a program), and its output
		// the command (or its output, or an error message), and the output of :ls and of Tab completion, which is shown below it
		std::string shellStr;
		std::string shellLsOutputStr;
		int numShellLines = 0;
		int numShellLsOutputLines = 0;
		// the number of Tab presses since the last other key (the second lists the matches, see completeShellCommand())
		int shellTabCounter = 0;
		int shellStrCursorPos = 0;
		// the width of the area below the panes in characters, which the lines of the shell are broken to fit
		size_t maxShellChars = 1;
		Color shellStrColor = Colors::white;
		// the output of a shell command that doesn't fit the area below the panes scrolls with the arrow keys (see executeKeyPressed())
		// shellScroll is its first line that is shown, of shellTotalLines, of which shellVisibleLines are shown
		int shellScroll = 0;
		int shellTotalLines = 0;
		int shellVisibleLines = 2;
		// the pane that was active when the panes were made shorter for the shell, which keeps its height the longest (see layoutPanesForShell())
		int shellLayoutPane = -1;
		// whether the shell was shown in the last frame (see fillBelowArea())
		bool shellWasShown = false;
		// the command typed is the action of a binding (see :bind), which is executed as LiveLily code
		bool executingBind = false;
		// the commands of the editor, which are completed with the Tab key together with the programs in the directories of PATH
		// (see completeShellCommand()), other shell commands (e.g. :ls or :pwd) are executed by the shell
		std::vector<std::string> shellCommands = {":save", ":w", ":wq", ":wa", ":wqa", ":x", ":xa", ":load", ":q", ":q!", ":qa", ":qa!", ":set", ":bind", ":unbind", ":cd", ":vs", ":vsplit", ":sp", ":split", ":vert", ":horz"};
		// the working directory before the last :cd, for :cd -
		std::string prevWorkingDir;
		// a key typed in the shell: Return executes the command, Backspace and Delete erase, Tab completes, and a colon starts a command
		void typeShellCommand(int key);
		// completes the last word of a shell command with the Tab key
		void completeShellCommand();
		void executeShellCommand();
		// shows the output of a shell command below the panes
		void setShellOutput(const std::string& output, bool error);
		// lists strings in columns that fit the width of the area below the panes, as ls does in a terminal
		void formatShellLsOutput(std::vector<std::string> lsOutputTokens);
		// breaks the lines of a string of the shell to fit the width of the window (maxShellChars), and counts them
		// the strings are broken only when they are shown, so that they fit the window also after it is resized
		std::string wrapShellLines(const std::string& str, int& numLines);
		// runs a command of the system's shell, with its output and its errors in output, and returns its exit code
		int runCommand(const std::string& cmd, std::string& output);

		// the keys (with the codes of keys.h), pressed and released in the active pane, which also go to another LiveLily if its keys are sent
		// (see \sendkeys), or in a pane that may not be the active one (from OSC, or typed from Python)
		void keyPressed(int key);
		void keyReleased(int key);
		void keyPressedInPane(int key, int pane);
		void keyReleasedInPane(int key, int pane);
		// the mouse, as in Neovim: pressing makes the pane under the pointer active and moves its cursor there (in a terminal pane
		// that takes the keys, it only makes it active), dragging selects characters in visual mode (in a terminal pane, in its copy
		// mode), and the wheel scrolls the pane under the pointer, without making it active (lines positive towards the top)
		// points are in the units of the window, and the score, when it covers a pane, takes them first (see App::mousePressed())
		void mousePressed(float x, float y);
		void mouseDragged(float x, float y);
		void mouseReleased(float x, float y);
		void mouseWheel(float x, float y, int lines);
		// the pane that was pressed, until the mouse is released, and whether it has been dragged since
		int mousePane = -1;
		bool mouseDragging = false;
		float mousePressX = 0;
		float mousePressY = 0;
		// the pane whose text has a point of the window, or -1
		int paneAt(float x, float y);
		// the modifier keys that are held, which the pane that becomes active gets
		bool shiftPressed = false;
		bool ctrlPressed = false;
		bool altPressed = false;
		// true after g is pressed in normal mode, so that a second g moves the cursor to the first line, as in Vim
		bool gPressed = false;
		// true after d is pressed in normal mode without a selection, so that a second d deletes the line, as in Vim
		bool dPressed = false;
		// true after Ctrl+w in normal mode, so that h, j, k, or l moves to the pane on the left, below, above, or on the right, as in Vim
		bool ctrlWPressed = false;
		// the first key of a binding of two keys that is held (see :bind), and the second key it waits for, or any digit with $
		int editorBindingKey = -1;
		int editorBindingArg = -1;
		bool editorBindingIsDollar = false;

		// quitting asks to save every pane with changes that are not saved, before quitting (see WorkspaceHost::quitNow())
		// with "save file? y/n" in the shell, where y saves the file (asking for a path if it has none, see quitPromptKey()) and n doesn't
		// Esc cancels quitting
		void requestQuit();
		// binds keys of normal mode in a pane (the first key, and the keys after it) to a line of code, as :bind and \shellbind do
		// and returns an error, or an empty string
		std::string bindKeys(int pane, const std::vector<std::string>& keys, const std::vector<std::string>& action);
		// removes the binding of keys in a pane (all its keys, e.g. q 2), as :unbind and \shellunbind do, and returns an error, or an empty string
		std::string unbindKey(int pane, const std::vector<std::string>& keys);
		// closing the active pane asks the same about it, if it has changes that are not saved (:q, Ctrl+w q, as in Vim)
		// and closing the last pane quits; y saves the file and closes the pane, n closes it without saving, and Esc keeps it
		void requestClosePane();
		// closes the help file open in the active pane, unless it has changes that are not saved and force is false
		void closeHelp(bool force);
		// 0 when not quitting, 1 when asking whether to save a pane, 2 when asking for the path to save it to
		int quitPromptState = 0;
		// Ctrl+n asks the same about every pane, before it closes all panes but one and clears the session
		void requestNewSession();
		// Ctrl+w o closes all panes but the active one, as in Vim, after asking the same about every other pane
		void requestOnlyPane();
		void closeOtherPanes();
		// what the question is asked for: quitting, closing the active pane, a new session, or closing all other panes
		enum class QuitPromptFor { quit, closePane, newSession, otherPanes };
		QuitPromptFor quitPromptFor = QuitPromptFor::quit;
		// the pane that stays with Ctrl+w o, as the questions make the pane they ask for active
		int onlyPane = 0;
		// the panes that are left to ask for
		std::vector<int> quitPromptPanes;


		// what the editors and the engine ask of the workspace, which the front end passes on (see workspace_editors.cpp)
		// running lines of the active pane (Ctrl+Return), and sending them to another LiveLily if its lines are sent (see \\sendlines)
		void parseStrings(int index, int numLines);
		// the message of a line, set or cleared from any thread, and applied on the main thread (by applyPendingTracebacks() from other threads)
		void setLineMessage(int pane, int line, int errorCode, const std::string& text, const std::string& boundFunction);
		void setLineError(int pane, int line, const std::string& text, const std::string& hint, const std::string& boundFunction);
		void clearLineMessage(int pane, int line, const std::string& boundFunction);
		void applyPendingTracebacks();
		// returns the pane and line where a function is defined, searching its pane if the definition has moved
		// returns {-1, -1} if the definition is no longer in the pane
		std::pair<int, int> findFunctionDefinitionLine(const std::string& funcName);
		bool lineDefinesFunction(const std::string& str, const std::string& funcName);
		// the thread that made the workspace, the main thread of the front end
		std::thread::id mainThreadId = std::this_thread::get_id();
		std::mutex pendingTracebacksMutex;
		// the text that waits to be typed, by the pane it is typed in, in the order it came (see typeInPane())
		// a text to type, or a mode to set (see setModeInPane())
		// text to type, a mode to set, or the code at the cursor to run (1, as Ctrl+Return, or 2, as Shift+Return, see runInPane())
		struct PendingInput {
			int pane;
			std::string text;
			std::string mode;
			int run = 0;
			// the pane becomes the one that has the keys (see focusPaneLater())
			bool focus = false;
		};
		// whether code run by \editor.run runs now, in which \editor.run would run again and again (see runInPane())
		bool runningFromQueue = false;
		std::vector<PendingInput> pendingTyping;
		// sets the mode of a pane with the keys that set it: Esc to normal mode, and then i, v, V, or Ctrl+v
		void setModeOfPane(int pane, const std::string& mode);
		std::mutex pendingTypingMutex;
		std::vector<PendingTraceback> pendingTracebacks;
		// what the engine asks of the panes (see FrontendHost in frontend.h), which every front end passes on
		void setPaneLanguage(int pane, int language);
		bool openHelp(int pane, const std::string& filePath, int newPane);
		void setEditorOption(int pane, const std::string& option, const std::string& value);
		void setPaneActive(int pane, bool active);
		void sendKeysTo(int pane, const std::string& host, int targetPane);
		void sendLinesTo(int pane, const std::string& host, int targetPane);
		int tabSize(int pane);
		void connectLineToBar(int pane, int line, int instNdx, int bar);
		// an instrument is removed (the ones after it get the indexes before), or all are, for the note highlights
		// and the lines of the editors that are connected to the bars of the instruments
		void instrumentRemoved(int instNdx);
		void instrumentsCleared();
		// fills the grids of all the panes and of the area below them, as a front end that draws does in every frame, in the same order
		// for a front end that doesn't paint them (the headless runner), as filling them also scrolls the panes to their cursors
		void fillGrids();
		// the note of an instrument that plays, which the editor highlights, by its bar and its index in the bar
		void storeActiveEditorElement(int instNdx, int barNdx, int dataCounter, bool state);
		// the same for a rest, which stays highlighted until the next note or rest replaces it
		void storeActiveEditorRest(int instNdx, int barNdx, int dataCounter);
		// stops highlighting the element of an instrument (e.g. a rest followed by a muted note)
		void clearActiveEditorElement(int instNdx);
		// highlighting the tokens of the notes that play in the editor, as in Strudel (see \editor.animate)
		// when a bar is parsed, the place of the token of every note of every instrument is stored (more than one token for a note
		// of a bar that copies another bar, e.g. both \1 and the note in bar 1), and the sequencer sets which note plays
		void storeEditorNoteSpans(int lineNum, int instNdx, int barNdx, int numNotes);
		std::vector<EditorNoteSpan> getActiveEditorNoteSpans(int paneNdx);
		// the tokens of every note, by instrument and bar
		std::map<std::pair<int, int>, std::vector<std::vector<EditorNoteSpan>>> editorNoteSpans;
		// the lines and tokens the notes of a bar highlight are of another bar (see FrontendHost::moveBarOfEditors())
		void moveBarOfEditors(int fromBar, int toBar);
		// the note that plays for every instrument, as its bar and its index, set by the sequencer thread, so guarded by a mutex
		std::map<int, std::pair<int, int>> activeEditorNotes;
		// the instruments whose active element is a rest, which is highlighted only if it is written as a rest in the line (see getActiveEditorNoteSpans())
		std::set<int> activeEditorRests;
		std::mutex activeEditorNotesMutex;
		// suggestions for the autocompletion of LiveLily panes (see Editor::updateCompletions())
		// all commands, with their backslash, and the methods of a command or of an object (an instrument, a function, etc.), by its name with a backslash
		std::vector<std::string> getCommandCompletions();
		// the arguments of commands and methods, and the methods (the names of commandsMap without a backslash, e.g. pianoroll)
		std::vector<std::string> getArgumentCompletions();
		// whether a line that starts with this word is a melodic line (it is an instrument or a group of instruments)
		bool startsMelodicLine(const std::string& word);
		std::vector<std::string> getMethodCompletions(const std::string& name);
		// suggestions for the autocompletion of Python panes, from the Python interpreter, so they are what executed code imported or defined
		// the names of __main__ and the builtins for an empty dotted name, or the attributes of the object of a dotted name (e.g. a or np.random)
		// empty if the interpreter is not running, or the first name is not known to it (its code hasn't been executed)
		std::vector<std::string> pythonNames(const std::string& dotted);
		// the parameters of a callable (e.g. Sine), as name=default or name, for the hint of its arguments (see Editor::argHintText())
		std::vector<std::string> pythonSignature(const std::string& dotted);
		// what autocompletion knows of the interpreter: all its names, and the attributes and parameters that have been asked for
		// it is made again, when it is used, after any execution of Python code (from a pane, the sequencer, or LiveLily, see Pyo::getExecutions())
		// so that it follows the objects that are created, changed, or deleted, and the interpreter is asked only about names it has
		struct PythonTable {
			bool made = false;
			unsigned executions = 0;
			std::set<std::string> names;
			std::map<std::string, std::vector<std::string>> attributes;
			std::map<std::string, std::vector<std::string>> signatures;
		} pythonTable;
		// makes the table again if Python code has been executed since it was made, returns false if the interpreter is not running
		bool refreshPythonTable();
		// aligning the melodic lines of bar definitions in a pane to a grid of durations (see \editor.alignment and alignment.cpp)
		// all of them, the one with the cursor after its text is edited (space is true for a space), and back to single spaces
		void alignBars(int pane);
		void alignAfterEdit(int pane, bool space);
		// after pasting, which can add lines to more than one bar definition (e.g. a whole bar), all of them, with the cursor staying where it is
		void alignAfterPaste(int pane);
		void unalignBars(int pane);
		// aligns the lines of a bar definition (from firstLine to lastLine), and gives the new column of the cursor if it is in one of them
		// the cursor goes to the token after it (after a space), or with keepInToken, stays in the token it is in (after any other edit)
		// with keepInToken, nothing is aligned if the line of the cursor can't be read (e.g. a token that is half typed)
		bool alignBarLines(int pane, int firstLine, int lastLine, int cursorLine, int cursorCol, int& newCursorCol, bool keepInToken = false);
		// moves the tokens the notes highlight (see storeEditorNoteSpans()) in a line whose tokens have moved, from their old starts to their new ones
		void moveHighlights(int pane, int lineNdx, const std::map<int, int>& newStarts);

	private:
		// a key typed in a terminal pane: while the terminal takes the keys, every key goes to it, apart from Alt with a digit
		// (which makes another pane active) and Ctrl+\ Ctrl+N, after which the pane takes the keys of the panes (Ctrl+w, :, Ctrl+Shift+V)
		// until i, a, or Return gives them to the terminal again, as in Vim; returns false for the keys that LiveLily handles as in any pane
		bool terminalKey(int key);
		// Ctrl+\ was typed in a terminal, and Ctrl+N would make the pane take the keys of the panes
		bool terminalEscapePending = false;
		// what a key does, and what releasing it does
		void executeKeyPressed(int key);
		void executeKeyReleased(int key);
		// in normal mode, Shift makes cursor moves select text only in visual mode
		void setNormalModeShift();
		// closes all panes but one, clears the session, and empties the pane (Ctrl+n, see requestNewSession())
		void newSession();
		// the keys typed while asking to save before quitting
		void quitPromptKey(int key);
		// asks to save the next pane with changes that are not saved, or quits if there are none left
		void quitPromptNext();
		// goes on from the pane that was asked for, which asks again for the file under its help file, if it has changes
		void quitPromptPaneDone();
		// the messages of the lines of the active pane, or the shell, in belowGrid (see fillBelowArea())
		void fillMessages();
		void fillShell();
		// writes the lines of a string (folded to the width of the window) to belowGrid, from a row on
		void writeBelowRows(const std::string& lines, int firstRow, Color color);

		Session& session;
		WorkspaceHost& host;
		// the number of lines, the vertical position, and the height of every pane before the shell made them shorter, by pane index
		// empty while the panes have the layout of layout()
		struct PaneBase
		{
			int lines;
			float y;
			float height;
		};
		std::map<int, PaneBase> paneBase;
};

#endif
