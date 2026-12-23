#ifndef VIEWS_H
#define VIEWS_H

#include "canvas.h"
#include "color.h"
#include "view_state.h"
#include "score_view.h"
#include "workspace.h"
#include <atomic>
#include <map>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

class Session;

// the views of LiveLily beside (or below) the panes: the score, the piano roll, the sequencer, and the oscilloscope
// their layout, what the engine tells them (see FrontendHost), and their drawing (see doc/stage4_inventory.md, step 7)
class Views
{
	public:
		// the views read some values of the front end: the brightness, the width of the lines, the size of a cell of the editor's font
		// and whether it is quitting (they draw with the canvas the front end sets, see canvas.h)
		// with the panes of a workspace, the score is beside, above or below them, and arranges them around it (see swapScorePosition())
		// without one (nullptr, e.g. in LiveLily-part), the score fills the window
		Views(Session& session, Workspace* workspace, float& brightnessCoeff, int& lineWidth, float& oneCharacterWidth, float& cursorHeight,
				bool& exiting)
			: session(session), workspace(workspace), brightnessCoeff(brightnessCoeff), lineWidth(lineWidth),
			  oneCharacterWidth(oneCharacterWidth), cursorHeight(cursorHeight), exiting(exiting) {}

		// the state of the view: the window, the positions of the staffs, the piano roll, the beat visualization and the area below the panes
		ViewState view;

		// the size of the window, which the front end gives when it starts, before it lays out the panes
		void setWindow(int width, int height);
		// the state of the score, the beat, and the piano roll when LiveLily starts, once the panes are laid out
		// (the score takes the height of the panes), and the font of the names of the instruments
		void setup();

		// the views, which the front end draws in every frame
		void drawScore();
		// the line that separates the score from the panes, and the staves of the instruments before any bar is defined
		void drawScoreSeparator();
		// \score.show with an argument, without the orientation of a view (see scoreViewCommand())
		std::string showScoreMode(const std::vector<std::string>& commands);
		void drawEmptyStaves();
		void updateBeatVizDegrade();
		void drawPianoRoll();
		void drawScope();
		void drawSequencer();
		void drawPolygon();

		// the area below the panes moved (it has more or fewer lines), so the score moves with it, or it is back at its base
		void moveScoreWithTraceback(float prevTracebackYCoord);
		void resetScoreYOffset();
		// sets the range of the keys of the piano roll (MIDI notes), from a white key to a white key, and the size of the keys
		void setPianoRollRange(int lowestKey, int highestKey);
		// a note name with its octave (e.g. c1, fis4, a5) as a MIDI note, or -1
		int noteNameToMidi(const std::string& name);
		// the place of a note on the keyboard of the piano roll, in widths of white keys from the lowest white key
		// for the lane it rolls in (and the black key, for a black key), as on a piano, where the three white keys from C to E
		// have five equal lanes, and the four white keys from F to B have seven, so black keys lean towards the outer keys of their group
		std::pair<float, float> pianoRollLane(int note);
		void sendBeatVizInfo(int bar);
		// moves the score away from the active pane, if it covers it (with Alt+number and Ctrl+w)
		void revealActivePane();

		// what the engine asks of the views (see FrontendHost in frontend.h)
		std::string scoreViewCommand(const std::vector<std::string>& methodAndArgs);
		void instrumentCreated(int instNdx);
		void instrumentRemoved(int instNdx);
		void layoutInstrumentBar(int instNdx, int bar);
		bool scoreShown();
		void sequencerStarted(float beatStepsPerMs, uint64_t beatRampStart);
		void beat(uint64_t timeStamp, float stepsPerMs, uint64_t rampStart);
		void barStarted(uint64_t timeStamp);
		void loopChanged();
		// what the panes ask of the views (see WorkspaceHost in workspace.h)
		WorkspaceHost::ScorePlacement scorePlacement();
		void changeScoreSize(int delta);
		// what the editors ask (see EditorHost in editor_host.h)
		int scoreBesidePanesWidth();

		// coordinates/positions/sizes functions
		void setScoreCoords();
		void setScoreNotes(int barIndex);
		void setNotePositions(int bar);
		void setNotePositions(int bar, int numBars);
		void swapScorePosition(int orientation);
		void setScoreSizes();
		void calculateStaffPositions(int bar, bool windowChanged);
		void setShowScore(int ndx);
		bool isScoreVisible();
		// moves note heads of the voices of a staff that sound together so they don't collide, as LilyPond does by default
		void applyMergeLayout(int bar);

		// the note that sounds of every instrument, as its bar and index, from its note on to its note off, as the editor highlights it
		// (see \editor.animation), for the polygon view (see drawPolygon()), set by the sequencer thread (see App::notePlaying())
		void noteSounding(int instNdx, int bar, int noteNdx, bool sounding);
		void nothingSounding(int instNdx);
		std::map<int, std::pair<int, int>> soundingNotes;
		std::mutex soundingMutex;

		// oscilloscope drawing stuff
		// the last output buffer, copied by the audio thread for the oscilloscope, and its number of channels
		std::vector<float> scopeSamples;
		int scopeChannels = 0;
		std::mutex scopeMutex;
		// the waveforms of the channels, as points, which the front end makes from scopeSamples
		std::vector<std::vector<std::pair<float, float>>> scopeWaveforms;
		float scopeRms = 0;
		// the amplitude the height of the oscilloscope shows (\scope.range), 1 by default, and 0.5 makes the waveforms twice as tall
		float scopeRange = 1;

		Color backgroundColor = Colors::black;
		Color foregroundColor = Colors::white;
		Color beatColor = Colors::paleGreen;
		// whether the pulse of the beat is red while the line of bars that ends the score plays (see \score.finish)
		// which LiveLily-part sets, as its performer sees the score end coming, and LiveLily doesn't
		bool redPulseAtScoreEnd = false;
		// whether the pulse is cyan while the line of bars that ends the loop plays, once another loop has been called to play after it
		// so that the performer of a part sees the change coming (see \instname.beatcolor change, which sets it in the part, and /update)
		bool cyanPulseOnUpdate = false;
		Color scoreBackgroundColor = Colors::white;
		// the font of the names of the instruments, and the font of the editor, for labels (e.g. of the oscilloscope)
		// which the front end loads again when its size changes
		std::shared_ptr<Font> instFont = noFont();
		std::shared_ptr<Font> labelFont = noFont();
		// the font of the bar count (\score.show barcount), which changes size with the score (see changeScoreSize())
		std::shared_ptr<Font> barCountFont = noFont();
		int instFontSize = 14; // the size of the font of the names of the instruments (see instrumentNameFontSize() in views.cpp)

		// variables for the score (with values before setup(), as the panes are laid out before it, and ask whether the score is shown)
		bool showScore = false;
		// whether the score (or one of its views) is shown at a point of the window, where it covers the panes (see App::mousePressed())
		bool scoreContains(float x, float y) const
		{
			return showScore && x >= scoreXOffset && x < scoreXOffset + scoreBackgroundWidth && y >= scoreYOffset && y < scoreYOffset + scoreBackgroundHeight;
		}
		int scoreType = 0;
		// whether the oscilloscope is the view shown (see setShowScore()), which the audio thread reads to copy the output for it
		std::atomic<bool> showScope{false};
		// showNotes is in ViewState (view_state.h), and the sequencer asks for it with scoreShown()
		float scoreXOffset = 0;
		float scoreYOffset = 0;
		float scoreBackgroundWidth = 0;
		float scoreBackgroundHeight = 0;
		// variables to determine whether we call a command for moving the score
		bool scoreMoveXCommand = false;
		bool scoreMoveYCommand = false;
		int scoreOrientation = 0;
		float scoreXStartPnt = 0;
		int numBarsToDisplay = 2;
		float notesLength = 0; // used to derive the ratio when we display more than two bars horizontally
		bool mustUpdateScore = false;
		// the sequencer of another program plays (LiveLily's, for LiveLily-part, which doesn't run its own), see playing()
		bool externallyPlaying = false;
		bool scoreUpdated = false;
		bool scoreChangeOnLastBar = false;
		// LiveLily-part's \instname.update below: in horizontal view, the bars that play in a row at the top of the score
		// and what comes after them (the next group of the loop, or the loop that is called) in a row below it, each row in half
		// of the score (see drawScore() and calculateStaffPositions()); LiveLily itself never sets it
		bool scoreBelow = false;
		// the distance of the row below from the row of the bars that play, with scoreBelow
		float scoreRowHeight = 0;
		std::map<int, int> instNameWidths;
		bool showBarCount = false;
		bool showTempo = false;

	private:
		Session& session;
		Workspace* workspace;
		// whether the sequencer plays, for the repeat signs and the places of single bars
		bool playing() const;
		// the two places of a loop of a single bar in horizontal view (see loopChanged()), and the one of the current single bar
		std::pair<int, int> singleBarSlots() const;
		int currentSingleBarSlot() const;
		// the bottom of the area the score may fill (the top of the area below the panes when it has the fewest lines), the top of that area now
		// and the bottom of the panes (see Workspace), which are the bottom of the window without a workspace
		float areaBottom() const { return (workspace ? workspace->belowBase : (float)view.screenHeight); }
		float belowTop() const { return (workspace ? workspace->belowTop : (float)view.screenHeight); }
		float panesBottom() const { return (workspace ? workspace->panesBottom() : (float)view.screenHeight); }
		// what the front end has, which the views read
		float& brightnessCoeff;
		int& lineWidth;
		float& oneCharacterWidth;
		float& cursorHeight;
		bool& exiting;
};

#endif
