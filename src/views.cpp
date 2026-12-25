// the views of LiveLily (see views.h): the score, the piano roll, the sequencer, the oscilloscope, and the beat
#include "views.h"
#include "session.h"
#include "clock.h"
#include "utils.h"
#include <algorithm>
#include <cfloat>
#include <cmath>
#include <set>

namespace {

// the smallest scale of the height a score that is higher than its place is drawn at, below which it would be too squashed to read
// (see Views::calculateStaffPositions())
constexpr float minScoreScale = 0.4f;

// the size of the font of the names of the instruments beside their staves, which follows the size of the score
// 14 at the default size of the score (35), and one more or less for about every step of its size (see changeScoreSize())
// whose staff lines are one pixel further apart or closer, which makes the score font 3 or 4 larger or smaller
int instrumentNameFontSize(int scoreFontSize)
{
	return std::max(1, (int)(scoreFontSize / 3.5) + 4);
}
// what the views draw with (see canvas.h)
Canvas& cv() { return *Canvas::current; }
}

//--------------------------------------------------------------
void Views::setWindow(int width, int height)
{
	view.screenWidth = width;
	view.screenHeight = height;
	view.middleOfScreenX = view.screenWidth / 2;
	view.middleOfScreenY = view.screenHeight / 2;
	view.staffXOffset = view.middleOfScreenX;
	view.staffWidth = view.screenWidth;
	numBarsToDisplay = 2;
}

//--------------------------------------------------------------
void Views::setup()
{
	view.numBars = 1;
	view.singleBarSlot = -1;
	view.prevLoopSingle = false;
	view.comingSingleSlot = -1;
	showBarCount = false;
	showTempo = false;
	showScore = false;
	scoreType = 0;
	view.longestInstNameWidth = 0;
	view.staffLinesDist = 10.0;
	view.scoreFontSize = 35;
	instFontSize = instrumentNameFontSize(view.scoreFontSize);
	instFont = cv().loadFont("fonts/LiberationSerif-Regular.ttf", instFontSize);
	// as large as the font of the editor (18) at the default size of the score
	barCountFont = cv().loadFont("fonts/DroidSansMono.ttf", std::max(6, (int)std::lround(view.scoreFontSize * 18.0 / 35.0)));
	view.notesXStartPnt = 0;
	view.blankSpace = 10;
	view.beatAnimate = false;
	view.setBeatAnimation = false;
	view.beatViz = false;
	view.beatTypeCommand = false;
	view.beatVizType = 1;
	view.beatVizDegrade = BEATVIZBRIGHTNESS;
	view.beatVizTimeStamp = 0;
	view.beatVizStepsPerMs = (float)BEATVIZBRIGHTNESS / ((float)session.sharedData.tempoMs[0] / 4.0);
	view.beatVizRampStart = session.sharedData.tempoMs[0] / 4;
	view.beatUpdated = false;
	view.noteWidth = 0;
	view.noteHeight = 0;
	view.allStaffDiffs = 0;
	view.yStartPnts[0] = view.yStartPnts[1] = view.yStartPnts[2] = 0;
	view.scoreScales[0] = view.scoreScales[1] = view.scoreScales[2] = 1;
	view.maxBarFirstStaffAnchor = 0;

	// various score variables
	scoreOrientation = 0;
	scoreXOffset = view.screenWidth / 2;
	scoreYOffset = 0;
	scoreXStartPnt = 0;
	scoreBackgroundWidth = view.screenWidth/2;
	scoreBackgroundHeight = areaBottom(); // - cursorHeight;
	scoreMoveXCommand = false;
	scoreMoveYCommand = false;
	mustUpdateScore = false;
	scoreUpdated = false;
	scoreChangeOnLastBar = false;
	// piano roll variables, with the keys of a piano, from A0 to C8 (see setPianoRollRange())
	view.pianoRollKeysWidth = scoreBackgroundWidth / KEYSWIDTHCOEFF;
	setPianoRollRange(21, 108);

	// create the beat rectangle transparency cosine table
	for (int i = 0; i <= BEATVIZBRIGHTNESS; i++) {
		view.beatVizCosTab[i] = (int)(((cos(((float)i/(float)(BEATVIZBRIGHTNESS+1))*M_PI) * -0.5) + 0.5) * 255);
	}
}

//--------------------------------------------------------------
void Views::drawScore()
{
	cv().setLineWidth(lineWidth);
	cv().setColor(atBrightness(scoreBackgroundColor, brightnessCoeff));
	cv().rect(scoreXOffset, scoreYOffset, scoreBackgroundWidth, scoreBackgroundHeight);
	// before any bar is defined, the staves of the instruments are drawn empty
	if (session.sharedData.loopData.find(session.sharedData.loopIndex) == session.sharedData.loopData.end() ||
			session.sharedData.loopData[session.sharedData.loopIndex].empty()) {
		drawEmptyStaves();
		drawScoreSeparator();
		return;
	}
	// a score higher than its place is drawn lower (see calculateStaffPositions()), from the top of its place, and as wide as before
	// so that it still fills the width of its place, with the notes, clefs, and text squashed vertically
	float scale = view.scoreScales[scoreOrientation];
	cv().push();
	if (scale < 1) {
		cv().translate(0, scoreYOffset);
		cv().scale(1, scale);
		cv().translate(0, -scoreYOffset);
	}
	//------------- variables for horizontal score view ------------------
	//int numBars = 1;
	// the repeat signs show only while the sequencer plays
	bool drawLoopStartEnd = playing();
	bool horizontalLoopSigns = false;
	int bar; //, prevBar = 0;
	int ndx = session.sharedData.thisBarIndex;
	if (scoreOrientation > 0) {
		// numBars is part of Views and it's used to be compared to the previous number of bars displayed
		// which is necessary to properly position single bars in horizontal view
		view.numBars = std::min(numBarsToDisplay, (int)session.sharedData.loopData[session.sharedData.loopIndex].size());
		// the repeat signs are drawn by the place of every bar in the loop, as more bars are shown (see Staff::drawStaff())
		horizontalLoopSigns = true;
		// the equation below yields the first bar to display
		// the rest will be calculated by adding the loop variable i
		// e.g. for an 8-bar loop with two bars being displayed
		// the line below yields 0, 2, 4, 6, every other index (it actually ignores the odd indexes)
		ndx = ((session.sharedData.thisBarIndex - (session.sharedData.thisBarIndex % view.numBars)) / view.numBars) * view.numBars;
		// in the if test below we set the number of bars to be displayed to fit the remaining bars
		// e.g. in a six-bar loop, when the first four bars have been played, we need to display two bars only
		// not four bars which is the maximum number of bars to display (these numbers are hypothetical)
		view.numBars = std::min(view.numBars, (int)session.sharedData.loopData[session.sharedData.loopIndex].size() - ndx);
	}
	else {
		view.numBars = 1;
	}
	// in a part, the pulse of the beat is red while the line of bars that ends the score plays (see \score.finish and redPulseAtScoreEnd)
	// (a part has the end of the score from when \score.finish is called, see /finish)
	Color pulseColor = beatColor;
	// and cyan while it plays the line that ends the loop, once another loop has been called (see cyanPulseOnUpdate)
	if (!session.sharedData.instruments.empty() && !session.sharedData.loopData[session.sharedData.loopIndex].empty()) {
		bool lastLine = (ndx + view.numBars >= (int)session.sharedData.loopData[session.sharedData.loopIndex].size());
		bool scoreEnds = session.sharedData.instruments.begin()->second.displayAs<ScoreView>().showsScoreEnd(-1, 0);
		bool loopCalled = (mustUpdateScore && session.sharedData.tempLoopIndex != session.sharedData.loopIndex);
		if (redPulseAtScoreEnd && scoreEnds && lastLine) pulseColor = Colors::red;
		else if (cyanPulseOnUpdate && loopCalled && lastLine) pulseColor = Colors::cyan;
	}
	// a loop of a single bar in horizontal view is at one of its two places (see loopChanged()), and the loop called after it
	// is shown before it starts, where it will be when it does: a single bar at the other place, and the bars of a longer loop
	// on the left of the single bar, from the start of the score (or right of it, when it is at the start, with two bars shown)
	struct ScorePlace {
		bool show = false;
		int bar = 0;
		int loop = 0;
		int barOfLoop = 0;
		int loopLength = 1;
		bool current = false;
	};
	std::vector<ScorePlace> singlePlaces;
	int singleSlot = 0;
	const SharedData& data = session.sharedData;
	// LiveLily-part's \instname.update below: the bars that play in a row at the top, and what comes in a row below (see below)
	bool belowMode = (scoreBelow && scoreOrientation > 0);
	bool singleMode = (scoreOrientation > 0 && data.loopData.at(data.loopIndex).size() == 1 && !belowMode);
	if (singleMode) {
		singleSlot = currentSingleBarSlot();
		auto place = [&](int pos) -> ScorePlace& {
			if ((int)singlePlaces.size() <= pos) singlePlaces.resize(pos + 1);
			return singlePlaces[pos];
		};
		ScorePlace& current = place(singleSlot);
		current = {true, data.loopData.at(data.loopIndex).front(), data.loopIndex, 0, 1, true};
		auto comingIt = data.loopData.find(data.tempLoopIndex);
		if (mustUpdateScore && playing() && data.tempLoopIndex != data.loopIndex && comingIt != data.loopData.end() && !comingIt->second.empty()) {
			const std::vector<int>& coming = comingIt->second;
			int comingLength = (int)coming.size();
			if (comingLength == 1) {
				std::pair<int, int> slots = singleBarSlots();
				int other = (singleSlot == slots.first ? slots.second : slots.first);
				if (other != singleSlot) place(other) = {true, coming.front(), data.tempLoopIndex, 0, 1, false};
			}
			else if (singleSlot > 0) {
				for (int k = 0; k < singleSlot && k < comingLength; k++) place(k) = {true, coming[k], data.tempLoopIndex, k, comingLength, false};
			}
			else {
				for (int k = 1; k < numBarsToDisplay && k - 1 < comingLength; k++) place(k) = {true, coming[k-1], data.tempLoopIndex, k - 1, comingLength, false};
			}
			// the score has shown the loop that comes, so it stops showing it once that loop plays (see the bars of more than one bar below)
			scoreUpdated = true;
		}
		else if (mustUpdateScore && data.tempLoopIndex == data.loopIndex) {
			// the loop that came plays now
			mustUpdateScore = scoreUpdated = false;
		}
		view.numBars = (int)singlePlaces.size();
	}
	// with a loop of more bars, a single bar that comes is shown only in the last group of bars of the loop (while the others play
	// the next group of the loop is shown, see below): at one of its two places right of the group, if there is one (e.g. the third
	// with four bars shown and the last two bars of a six-bar loop), from when the group is drawn, or else at the first of them left
	// of the bar that plays, once the bar at that place has played (or at the start of the score, if that is where the bar plays)
	// it plays where it is shown (see loopChanged()); the places of the group keep their bars, so that no bar after an empty place
	// starts with a clef while it plays (which would move its notes closer together)
	int groupBars = view.numBars;
	int singlePreviewPlace = -1;
	bool singleComingInLastGroup = false;
	// a loop of more bars that comes is shown in the last group of the loop that plays too (see comingShown() below)
	bool multiComingInLastGroup = false;
	// a loop is called in the last group of the loop that plays, which then doesn't show its own first group (it doesn't play again)
	bool comingInLastGroup = false;
	if (!singleMode && !belowMode && scoreOrientation > 0) {
		int loopSize = (int)data.loopData.at(data.loopIndex).size();
		int playingPlace = (int)data.thisBarIndex - ndx;
		auto comingIt = data.loopData.find(data.tempLoopIndex);
		bool comingQueued = (ndx + groupBars >= loopSize && mustUpdateScore && playing() && data.tempLoopIndex != data.loopIndex &&
				comingIt != data.loopData.end() && !comingIt->second.empty());
		comingInLastGroup = comingQueued;
		if (comingQueued && comingIt->second.size() > 1) multiComingInLastGroup = true;
		// with \score.update onlast, a single bar that comes too is shown only once the last bar of the loop plays
		if (comingQueued && comingIt->second.size() == 1 && (!scoreChangeOnLastBar || (int)data.thisBarIndex == loopSize - 1)) {
			singleComingInLastGroup = true;
			std::pair<int, int> slots = singleBarSlots();
			int placeNow = -1;
			if (slots.first >= groupBars) placeNow = slots.first;
			else if (slots.second >= groupBars) placeNow = slots.second;
			else {
				int place = (slots.first < groupBars - 1 ? slots.first : 0);
				if (playingPlace > place) placeNow = place;
			}
			if (placeNow >= 0) {
				singlePreviewPlace = placeNow;
				view.comingSingleSlot = ((placeNow == slots.first || placeNow == slots.second) ? placeNow : -1);
				view.numBars = std::max(groupBars, placeNow + 1);
				scoreUpdated = true;
			}
		}
	}
	// with \instname.update below, the row at the top has the group of bars that plays, as it plays, and the row below what comes
	// after it: the next group of the loop, or, from the last group of the loop on, the loop that is called (its first group)
	// or the first group of the loop again, if it doesn't fit in one row, and nothing for a loop that fits in one row and plays again
	// when what comes plays, it is the group of bars that plays, at the top
	std::vector<std::vector<ScorePlace>> belowRows;
	if (belowMode) {
		const std::vector<int>& loop = data.loopData.at(data.loopIndex);
		int loopSize = (int)loop.size();
		int groupSize = std::min(numBarsToDisplay, loopSize);
		std::vector<ScorePlace> playingRow, comingRow;
		for (int k = 0; k < view.numBars; k++) playingRow.push_back({true, loop[ndx + k], data.loopIndex, ndx + k, loopSize, true});
		auto comingIt = data.loopData.find(data.tempLoopIndex);
		bool loopComes = (mustUpdateScore && data.tempLoopIndex != data.loopIndex && comingIt != data.loopData.end() && !comingIt->second.empty());
		if (ndx + groupSize < loopSize) {
			for (int k = ndx + groupSize; k < std::min(loopSize, ndx + (2 * groupSize)); k++) comingRow.push_back({true, loop[k], data.loopIndex, k, loopSize, false});
		}
		else if (loopComes) {
			const std::vector<int>& coming = comingIt->second;
			int comingSize = (int)coming.size();
			for (int k = 0; k < std::min(numBarsToDisplay, comingSize); k++) comingRow.push_back({true, coming[k], data.tempLoopIndex, k, comingSize, false});
			scoreUpdated = true;
		}
		else if (loopSize > groupSize) {
			for (int k = 0; k < groupSize; k++) comingRow.push_back({true, loop[k], data.loopIndex, k, loopSize, false});
		}
		// the loop that came plays now
		if (mustUpdateScore && data.tempLoopIndex == data.loopIndex) mustUpdateScore = scoreUpdated = false;
		belowRows.push_back(playingRow);
		if (!comingRow.empty()) belowRows.push_back(comingRow);
	}
	// the places of the bars of a row are given (singlePlaces) with a single bar, and in every row with \instname.update below
	bool explicitPlaces = (singleMode || belowMode);
	//--------------- end of horizontal score view variables --------------
	//---------------- variables for the beat visualization ---------------
	float beatPulseStartX = 0, beatPulseEndX = 0, noteSize, beatPulseSizeX;
	float beatPulsePosX = 0;
	float beatPulseMaxPosY = 0;
	float beatPulseMinPosY = FLT_MAX;
	float beatPulseSizeY = 0;
	//------------ end of variables for the beat visualization ------------
	// show the animated beat
	if (session.sharedData.instruments.size() > 0) {
		if (view.beatAnimate) {
			beatPulseMinPosY = view.yStartPnts[scoreOrientation] - view.noteHeight;
			beatPulseMaxPosY = view.yStartPnts[scoreOrientation] + (view.staffLinesDist * 4);
			// one staff for every instrument that is not merged into the staff of another one (see \merge)
			bool firstStaff = true;
			for (auto it = session.sharedData.instruments.begin(); it != session.sharedData.instruments.end(); ++it) {
				if (session.mergeHostOf(it->first) != it->first) continue;
				if (!firstStaff) beatPulseMaxPosY += (view.allStaffDiffs + (view.staffLinesDist * 2));
				firstStaff = false;
			}
			beatPulseMaxPosY += view.noteHeight;
			beatPulseSizeY = beatPulseMaxPosY - beatPulseMinPosY;
			if (view.beatViz) {
				switch (view.beatVizType) {
					case 1:
						beatPulseStartX = scoreXStartPnt + scoreXOffset;
						beatPulseEndX = scoreXStartPnt + scoreXOffset + session.sharedData.instruments.begin()->second.displayAs<ScoreView>().getStaffXLength();
						if (singleMode) {
							// over the place of the single bar
							float slotOffset = session.sharedData.instruments.begin()->second.displayAs<ScoreView>().getStaffXLength() * (float)singleSlot;
							beatPulseStartX += slotOffset;
							beatPulseEndX += slotOffset;
						}
						else if (scoreOrientation == 1) {
							// over the bar that plays only, at its place in the row (every bar of the row is as long)
							float playingOffset = session.sharedData.instruments.begin()->second.displayAs<ScoreView>().getStaffXLength() * (float)((int)session.sharedData.thisBarIndex - ndx);
							beatPulseStartX += playingOffset;
							beatPulseEndX += playingOffset;
						}
						// a little wider than the bar, as in vertical view
						beatPulsePosX = beatPulseStartX - view.staffLinesDist;
						beatPulseSizeX = beatPulseEndX - beatPulseStartX;
						beatPulseSizeX += view.staffLinesDist;
						beatPulseMinPosY += scoreYOffset;
						cv().setColor(rgba(pulseColor.r*brightnessCoeff, pulseColor.g*brightnessCoeff, pulseColor.b*brightnessCoeff, view.beatVizCosTab[view.beatVizDegrade] * BEATVIZCOEFF));
						cv().rect(beatPulsePosX, beatPulseMinPosY, beatPulseSizeX, beatPulseSizeY);
						break;
					default:
						break;
				}
				// regardless of the beattype, we calculate the alpha value here
				updateBeatVizDegrade();
			}
		}
		// the rows of the score: one, or with \instname.update below, the row of the bars that play and the row of what comes below it
		// which is the same row moved down by half of the score (in the units of the scale of the score, see calculateStaffPositions())
		int numRows = (belowMode ? (int)belowRows.size() : 1);
		for (int row = 0; row < numRows; row++) {
			if (belowMode) {
				singlePlaces = belowRows[row];
				view.numBars = (int)singlePlaces.size();
				if (row > 0) {
					cv().push();
					cv().translate(0, scoreRowHeight / (scale > 0 ? scale : 1));
				}
			}
			// then we display the score
			float staffOffsetX = scoreXStartPnt + scoreXOffset;
			float notesOffsetX = staffOffsetX;
			//notesOffsetX += sharedData.instruments.begin()->second.getClefXOffset();
			//notesOffsetX += sharedData.instruments.begin()->second.getMeterXOffset();
			notesOffsetX += (view.staffLinesDist * NOTESXOFFSETCOEF);
			//float prevNotesOffsetX = notesOffsetX;
			//float notesXCoef = (sharedData.instruments.begin()->second.getStaffXLength() + staffOffsetX - notesOffsetX) / notesLength;
			if (showBarCount && session.sharedData.instruments.size() > 0 && row == 0) {
				Color color = session.sharedData.instruments[0].displayAs<ScoreView>().getStaffColor();
				cv().setColor(rgba(color.r*brightnessCoeff, color.g*brightnessCoeff, color.b*brightnessCoeff));
				std::string barCountStr = "(" + std::to_string(session.sharedData.thisBarIndex+1) + "/" + std::to_string(session.sharedData.loopData[session.sharedData.loopIndex].size()) + ") " + std::to_string(session.sharedData.barCounter);
				barCountFont->draw(barCountStr, scoreXOffset+scoreBackgroundWidth-barCountFont->width(barCountStr)-20, scoreYOffset+10+barCountFont->height("0"));
			}
			std::pair prevMeter = std::make_pair(4, 4);
			std::pair prevTempo = std::make_pair(0, 0);
			std::vector<int> prevClefs (session.sharedData.instruments.size(), 0);
			bool prevDrawClef = false, prevDrawMeter = false;
			bool prevShown = false;
			// whether a place before this one has shown a bar, as the names of the instruments and the line on the left of the staves
			// are drawn next to the first bar shown (which isn't at the start of the score with a single bar in the second or third place)
			bool barShownBefore = false;
			// whether the place shows a bar of the next group of the loop (see below)
			auto nextGroupShown = [&](int place) {
				int loopSize = (int)session.sharedData.loopData[session.sharedData.loopIndex].size();
				int nextGroupStart = (ndx + groupBars >= loopSize ? 0 : ndx + groupBars);
				int nextGroupBars = std::min(std::min(numBarsToDisplay, loopSize), loopSize - nextGroupStart);
				int playingPlace = (int)session.sharedData.thisBarIndex - ndx;
				if (scoreChangeOnLastBar && playingPlace < groupBars - 1) return false;
				return place < nextGroupBars && place < playingPlace;
			};
			// whether the place shows a bar of the loop of more bars that comes (see multiComingInLastGroup below)
			auto comingShown = [&](int place) {
				const std::vector<int>& coming = session.sharedData.loopData[session.sharedData.tempLoopIndex];
				int loopSize = (int)session.sharedData.loopData[session.sharedData.loopIndex].size();
				int playingPlace = (int)session.sharedData.thisBarIndex - ndx;
				if (scoreChangeOnLastBar && (int)session.sharedData.thisBarIndex < loopSize - 1) return false;
				return place < (int)coming.size() && place < playingPlace;
			};
			for (int i = 0; i < view.numBars; i++) {
				bool drawClef = false, drawMeter = false, animate = false;
				bool drawTempo = false;
				bool showBar = true;
				// safety test to avoid division by zero, in case something went wrong when setting a loop
				if (session.sharedData.loopData[session.sharedData.loopIndex].size() == 0) break;
				int barNdx = (ndx + i) % (int)session.sharedData.loopData[session.sharedData.loopIndex].size();
				bar = session.sharedData.loopData[session.sharedData.loopIndex][barNdx];
				// the bar of this place with a single bar (see singlePlaces above), and the place of the bar in its loop, for its repeat signs
				bool currentPlace = true;
				// the place of the bar among the bars of its loop shown before it, for the natural signs after accidentals of those bars
				// and the slurs and ties from them (see Notes::drawNotes()), which is its place in the row, except for a single bar
				// and the loop that comes after it, whose places in the row aren't the bars of one loop
				int naturalsPlace = i;
				// the repeat signs of a loop by the group of its bars that plays: its start at the left of the row while its first group plays
				// and its end (or the end of the score) at the right of the row while its last group plays, and none for the groups between them
				// so that bars shown before they play (see nextGroupShown below) don't move them (a place past the end of the loop has no signs)
				int signsLoopLength = (int)session.sharedData.loopData[session.sharedData.loopIndex].size();
				int signsBarOfLoop = signsLoopLength;
				if (ndx == 0 && i == 0) signsBarOfLoop = 0;
				if (ndx + view.numBars >= signsLoopLength && i == view.numBars - 1) signsBarOfLoop = signsLoopLength - 1;
				if (explicitPlaces) {
					const ScorePlace& place = singlePlaces[i];
					showBar = place.show;
					currentPlace = place.current;
					// a row of a group of bars has the natural signs of the bars shown before it in the row, as without explicit places
					naturalsPlace = (belowMode ? i : place.barOfLoop);
					if (place.show) {
						bar = place.bar;
						barNdx = place.barOfLoop;
						signsBarOfLoop = place.barOfLoop;
						signsLoopLength = place.loopLength;
					}
				}
				if (i == 0) {
					drawClef = true;
					for (auto it = session.sharedData.instruments.begin(); it != session.sharedData.instruments.end(); ++it) {
						prevClefs[it->first] = it->second.getClef(bar);
					}
				}
				else {
					drawClef = false;
					for (auto it = session.sharedData.instruments.begin(); it != session.sharedData.instruments.end(); ++it) {
						if (prevClefs[it->first] != it->second.getClef(bar)) {
							drawClef = true;
							break;
						}
					}
					for (auto it = session.sharedData.instruments.begin(); it != session.sharedData.instruments.end(); ++it) {
						prevClefs[it->first] = it->second.getClef(bar);
					}
				}
				// get the meter of this bar to determine if it has changed and thus it has be to written
				std::pair<int, int> thisMeter = session.sharedData.instruments.begin()->second.displayAs<ScoreView>().getMeter(bar);
				std::pair<int, int> thisTempo = std::make_pair(session.sharedData.tempoBaseForScore[bar], session.sharedData.BPMTempi[bar]);
				if (i > 0 && scoreOrientation > 0) {
					if (prevMeter.first != thisMeter.first || prevMeter.second != thisMeter.second) {
						drawMeter = true;
					}
					else {
						drawMeter = false;
					}
				}
				else if (i == 0) {
					drawMeter = true;
				}
				if (showTempo) {
					if (prevTempo.first != thisTempo.first || prevTempo.second != thisTempo.second) {
						drawTempo = true;
					}
				}
				if (barNdx == (int)session.sharedData.thisBarIndex && currentPlace) animate = true;
				// the index below is used in insertNaturalSigns() in Notes() in score.cpp to deterimine if we must
				// insert a natural sign at the beginning of a bar in case the same note appears
				// in a previous bar with an accidental (this concerns only the visible bars, e.g. 4 bars in one row)
				// mainly used in LiveLily Part
				int insertNaturalsNdx = (explicitPlaces && showBar ? singlePlaces[i].loop : session.sharedData.loopIndex);
				const std::vector<int>& comingLoop = session.sharedData.loopData[session.sharedData.tempLoopIndex];
				if (explicitPlaces) {
					// the places of a single bar and the loop that comes, and the rows with \instname.update below, are set above
				}
				else if (singleComingInLastGroup) {
					// a single bar that comes, in the last group of the loop (see singlePreviewPlace above), and the other places keep their bars
					if (i == singlePreviewPlace) {
						bar = comingLoop.front();
						insertNaturalsNdx = session.sharedData.tempLoopIndex;
						signsBarOfLoop = 0;
						signsLoopLength = 1;
						naturalsPlace = 0;
						currentPlace = false;
						showBar = true;
					}
					else if (i >= groupBars) {
						showBar = false;
					}
					// shown at a place that has played, left of the bar that plays, the bars on its left go, as they don't play again
					// (not when it is shown right of the group, whose bars on its left play)
					else if (i < singlePreviewPlace && singlePreviewPlace < (int)session.sharedData.thisBarIndex - ndx) {
						showBar = false;
					}
				}
				else if (multiComingInLastGroup) {
					// the bars of a loop of more bars that comes, in the last group of the loop that plays, so that performers following the score
					// see on the left what comes after the bar that plays: with \score.update immediately (the default), every place that has played
					// shows the bar of the loop that comes at it, and with onlast, all of them once the last bar of the loop plays
					// the places it has no bars for keep theirs
					if (comingShown(i)) {
						bar = comingLoop[i];
						insertNaturalsNdx = session.sharedData.tempLoopIndex;
						// the repeat signs of the bar by its place in the loop that comes
						signsBarOfLoop = i;
						signsLoopLength = (int)comingLoop.size();
						naturalsPlace = i;
						scoreUpdated = true;
					}
				}
				else if (mustUpdateScore && scoreUpdated && session.sharedData.thisBarIndex == 0) {
					mustUpdateScore = scoreUpdated = false;
				}
				else if (comingInLastGroup) {
					// a single bar that comes with onlast, before the last bar of the loop plays: the places keep their bars
				}
				// if we're staying in the same loop, the next group of its bars (or its first group, after its last) is shown on the left
				// with \score.update immediately (the default), at every place that has played: e.g. with four bars shown, the fifth bar
				// of a six-bar loop once its second bar plays, and its sixth once its third plays; with onlast, all of them once the last bar of the group plays
				// the other places keep the bars that have played, so that the bar that plays doesn't come after an empty place
				// (where it would start with a clef, which would move its notes closer together)
				else if (nextGroupShown(i)) {
					int loopSize = (int)session.sharedData.loopData[session.sharedData.loopIndex].size();
					int nextGroupStart = (ndx + groupBars >= loopSize ? 0 : ndx + groupBars);
					bar = session.sharedData.loopData[session.sharedData.loopIndex][nextGroupStart + i];
					// the repeat signs stay those of the group that plays (see signsBarOfLoop above)
					showBar = true;
				}
				if (scoreOrientation > 0) {
					// an empty place leaves the clef and the meter as they were, and a bar after an empty place starts with them
					// (a single bar, the loop that comes after a single bar or a longer loop, or the last bars of a loop that don't fill the row)
					// as does a bar of another loop than the bar before it, with a single bar and the loop that comes after it
					// so that a bar looks the same when it is shown before it plays and when it plays, and the change of the loop is clear
					if (!showBar) {
						drawClef = prevDrawClef;
						drawMeter = prevDrawMeter;
					}
					// a single bar that comes, shown in the last group of a loop of more bars, starts with them too, as it does when it plays
					// (but not the bars of the loop that plays, which would move their notes while they play)
					else if (!prevShown || (explicitPlaces && singlePlaces[i].loop != singlePlaces[i-1].loop) ||
							(singleComingInLastGroup && i == singlePreviewPlace)) {
						drawClef = drawMeter = true;
					}
				}
				// like with the beat visualization, accumulate X offsets for all bars but the first
				if (i > 0) {
					// only the notes need to go back some pixels, in case the clef or meter is not drawn
					// so we use a separate value for the X coordinate
					staffOffsetX += session.sharedData.instruments.begin()->second.displayAs<ScoreView>().getStaffXLength();
					notesOffsetX += session.sharedData.instruments.begin()->second.displayAs<ScoreView>().getStaffXLength();
				}
				if (prevDrawClef != drawClef) {
					if (drawClef) notesOffsetX += session.sharedData.instruments.begin()->second.displayAs<ScoreView>().getClefXOffset();
					else notesOffsetX -= session.sharedData.instruments.begin()->second.displayAs<ScoreView>().getClefXOffset();
				}
				if (prevDrawMeter != drawMeter) {
					if (drawMeter) notesOffsetX += session.sharedData.instruments.begin()->second.displayAs<ScoreView>().getMeterXOffset();
					else notesOffsetX -= session.sharedData.instruments.begin()->second.displayAs<ScoreView>().getMeterXOffset();
				}
				float notesXCoef = notesLength * session.sharedData.instruments.begin()->second.displayAs<ScoreView>().getXCoef(); // sharedData.instruments.begin()->second.getStaffXLength();
				if (drawClef) notesXCoef -= session.sharedData.instruments.begin()->second.displayAs<ScoreView>().getClefXOffset();
				if (drawMeter) notesXCoef -= session.sharedData.instruments.begin()->second.displayAs<ScoreView>().getMeterXOffset();
				notesXCoef /= notesLength; // (notesLength * sharedData.instruments.begin()->second.getXCoef());
				// if we're displaying the beat pulse on each beat instead of a rectangle that encloses the whole score
				// we need to display it here, in case we display the score horizontally, where we need to give
				// an offset to the pulse so it is displayed on top of the currently playing bar
				if (view.beatAnimate && view.beatViz && view.beatVizType == 2) {
					// draw only for the currenlty playing bar, whichever that is in the horizontal line
					if (barNdx == (int)session.sharedData.thisBarIndex && currentPlace) {
						beatPulseStartX = notesOffsetX + ((notesLength  / session.sharedData.numerator[session.getPlayingBarIndex()]) * session.sharedData.beatCounter) * notesXCoef;
						//beatPulseStartX = ((notesLength * notesXCoef)  / sharedData.numerator[getPlayingBarIndex()]) * sharedData.beatCounter;
						//beatPulseStartX *= notesXCoef;
						//beatPulseStartX += notesOffsetX;
						if (session.sharedData.beatCounter == -1) beatPulseStartX = notesOffsetX - session.sharedData.instruments.begin()->second.displayAs<ScoreView>().getClefXOffset();
						noteSize = session.sharedData.instruments.begin()->second.displayAs<ScoreView>().getNoteWidth();
						beatPulsePosX = beatPulseStartX - noteSize;
						beatPulseSizeX = noteSize * 2;
						beatPulseMinPosY += scoreYOffset;
						cv().setColor(rgba(pulseColor.r*brightnessCoeff, pulseColor.g*brightnessCoeff, pulseColor.b*brightnessCoeff, view.beatVizCosTab[view.beatVizDegrade] * BEATVIZCOEFF));
						cv().rect(beatPulsePosX, beatPulseMinPosY, beatPulseSizeX, beatPulseSizeY);
					}
				}
				// the bar that is played after this one, towards which glissandi, ties, slurs, and crescendi or diminuendi at its end go
				// it is the next bar of the loop this bar is shown from, or the first bar of a loop that has been called, at the end of the loop
				int nextBarOfScore = -1;
				{
					const std::vector<int>& loop = session.sharedData.loopData[insertNaturalsNdx];
					size_t pos = loop.size();
					if (insertNaturalsNdx == session.sharedData.loopIndex && barNdx < (int)loop.size() && loop[barNdx] == bar) pos = barNdx;
					else pos = std::find(loop.begin(), loop.end(), bar) - loop.begin();
					if (pos < loop.size()) {
						if (pos + 1 < loop.size()) nextBarOfScore = loop[pos+1];
						else if (insertNaturalsNdx == session.sharedData.loopIndex && session.sharedData.tempLoopIndex != session.sharedData.loopIndex &&
								playing() && !session.sharedData.loopData[session.sharedData.tempLoopIndex].empty()) {
							nextBarOfScore = session.sharedData.loopData[session.sharedData.tempLoopIndex].front();
						}
						else nextBarOfScore = loop.front();
					}
				}
				float yStartPnt = view.yStartPnts[scoreOrientation];
				// the Y coordinate of every staff, by the instrument it belongs to
				// instruments merged into the staff of another one (see \merge) are drawn on that staff, below
				std::map<int, float> staffYOf;
				{
					float staffY = yStartPnt;
					for (auto it = session.sharedData.instruments.begin(); it != session.sharedData.instruments.end(); ++it) {
						if (session.mergeHostOf(it->first) != it->first) continue;
						staffYOf[it->first] = staffY;
						staffY += (view.allStaffDiffs + (view.staffLinesDist * 2));
					}
				}
				bool firstShownPlace = (showBar && !barShownBefore);
				float placeOffsetX = staffOffsetX - (scoreXStartPnt + scoreXOffset);
				unsigned j = 0;
				std::map<int, Instrument>::iterator prevInst;
				for (auto it = session.sharedData.instruments.begin(); it != session.sharedData.instruments.end(); ++it) {
					int host = session.mergeHostOf(it->first);
					if (host != it->first) {
						// a voice of the staff of another instrument has no staff, name, or connecting lines of its own
						if (showBar && staffYOf.find(host) != staffYOf.end()) {
							it->second.displayAs<ScoreView>().drawNotes(bar, naturalsPlace, &session.sharedData.loopData[insertNaturalsNdx], notesOffsetX, staffYOf[host], scoreYOffset, animate, notesXCoef, nextBarOfScore);
						}
						continue;
					}
					if (firstShownPlace) {
						// write the names of the instruments without the backslash and get the longest name
						// only at the first place that shows a bar, next to its staves
						// a staff with merged instruments (see \merge) has their names one below the other, in the order of their voices
						// centered on the staff, where the name of a single instrument is
						std::vector<int> staffInsts = {it->first};
						for (const auto& group : session.mergeGroups) {
							if (group.size() > 1 && group.front() == it->first) staffInsts = group;
						}
						float lineHeight = instFont->lineHeight();
						float firstYPos = yStartPnt + (view.staffLinesDist*2.5) + scoreYOffset - (lineHeight * (float)(staffInsts.size() - 1) / 2.0f);
						for (size_t k = 0; k < staffInsts.size(); k++) {
							Instrument& inst = session.sharedData.instruments[staffInsts[k]];
							float xPos = scoreXOffset + placeOffsetX + (view.blankSpace * 0.75) + (view.longestInstNameWidth - instNameWidths[staffInsts[k]]);
							float yPos = firstYPos + (lineHeight * (float)k);
							Color color = inst.displayAs<ScoreView>().getStaffColor();
							cv().setColor(rgba(color.r*brightnessCoeff, color.g*brightnessCoeff, color.b*brightnessCoeff));
							instFont->draw(inst.getName(), xPos, yPos);
						}
					}
					// then draw one line at each side of the staffs to connect them
					// we draw the first one here, and the rest inside the for loop below
					// the line goes from the top line of this staff to the bottom line of the previous one
					// at the same X and Y coordinates the staves are drawn at:
					// staffOffsetX includes the X offset of all previous bars (and of a single bar in horizontal view)
					// and scoreYOffset is the Y offset of the score (e.g. when the score is at the bottom in horizontal view)
					// the start of the staff can also be moved with \movex, so we include this too
					float connectingLineX = staffOffsetX + it->second.displayAs<ScoreView>().getStaffXStartOffset();
					float connectingLineY1 = yStartPnt + scoreYOffset;
					float connectingLineY2 = connectingLineY1 - view.allStaffDiffs + (view.staffLinesDist * 2);
					// each staff draws its own vertical lines at its sides (from its top to its bottom line) in Staff::drawStaff()
					// here we draw the lines between the staves:
					// on the left side of the score (the first bar), all staves are connected, from the top line of the top staff
					// to the bottom line of the bottom staff, by connecting each staff to the previous one
					// on the right side of every bar (and between bars in horizontal view), only groupped staves are connected
					if (j > 0 && showBar) {
						if (firstShownPlace) {
							cv().line(connectingLineX, connectingLineY1, connectingLineX, connectingLineY2);
						}
						// if this instrument is groupped with the previous one, connect them at the end of the bar
						if (it->second.getGroup() == prevInst->second.getID() && it->second.getGroup() > -1) {
							float connectingLineXEnd = staffOffsetX + session.sharedData.instruments.begin()->second.displayAs<ScoreView>().getStaffXLength();
							cv().line(connectingLineXEnd, connectingLineY1, connectingLineXEnd, connectingLineY2);
							// the end of the score (see \finish) goes on between the staves of the group, as its staves are connected
							int barOfLoop = (horizontalLoopSigns ? signsBarOfLoop : -1);
							ScoreView& staffView = it->second.displayAs<ScoreView>();
							if (staffView.showsScoreEnd(barOfLoop, signsLoopLength) && prevInst->second.displayAs<ScoreView>().showsScoreEnd(barOfLoop, signsLoopLength)) {
								staffView.drawScoreEndJoint(connectingLineXEnd, connectingLineY1, connectingLineY2);
							}
						}
					}
					// the tempo belongs to the bar and not to an instrument, so it is drawn once, above the top staff
					// drawn above every other staff, it would fall on the staff above it
					bool drawTempoLocal = (showTempo && drawTempo && j == 0);
					if (showBar) {
						if (horizontalLoopSigns) {
							it->second.displayAs<ScoreView>().drawStaff(bar, staffOffsetX, yStartPnt, scoreYOffset, drawClef, drawMeter, drawLoopStartEnd, drawTempoLocal,
									signsBarOfLoop, signsLoopLength);
						}
						else {
							it->second.displayAs<ScoreView>().drawStaff(bar, staffOffsetX, yStartPnt, scoreYOffset, drawClef, drawMeter, drawLoopStartEnd, drawTempoLocal);
						}
						it->second.displayAs<ScoreView>().drawNotes(bar, naturalsPlace, &session.sharedData.loopData[insertNaturalsNdx], notesOffsetX, yStartPnt, scoreYOffset, animate, notesXCoef, nextBarOfScore);
					}
					yStartPnt += (view.allStaffDiffs + (view.staffLinesDist * 2));
					j++;
					prevInst = it;
				}
				prevMeter.first = thisMeter.first;
				prevMeter.second = thisMeter.second;
				prevTempo.first = thisTempo.first;
				prevTempo.second = thisTempo.second;
				prevDrawClef = drawClef;
				prevDrawMeter = drawMeter;
				prevShown = showBar;
				if (showBar) barShownBefore = true;
				//prevNotesOffsetX = notesOffsetX;
				//prevBar = bar;
			}
			if (belowMode && row > 0) cv().pop();
		}
	}
	cv().pop();
	drawScoreSeparator();
}

//--------------------------------------------------------------
void Views::drawScoreSeparator()
{
	// once done drawing the score, draw the line that separates it from the editor
	// this is important in case of changing the color of the score, to clearly separate the two
	if (scoreOrientation < 2) {
		Color color;
		color.r = 255 - scoreBackgroundColor.r;
		color.g = 255 - scoreBackgroundColor.g;
		color.b = 255 - scoreBackgroundColor.b;
		// draw this separating line only if its color is different than the background color of the editor
		if (color != backgroundColor) {
			cv().setColor(atBrightness(color, brightnessCoeff));
			if (scoreOrientation == 0) {
				// down to the area below the panes (the messages of the lines, or the shell), as the line that separates the panes
				cv().line(view.middleOfScreenX, 0, view.middleOfScreenX, panesBottom());
			}
			else {
				cv().line(0, scoreBackgroundHeight, view.screenWidth, scoreBackgroundHeight);
			}
		}
	}
}

//--------------------------------------------------------------
void Views::drawEmptyStaves()
{
	// the staves of the instruments before any bar is defined: their names, and every staff with its clef and the common time
	// signature, without notes, connected on their left side, where the staves of the first bar are (see drawScore())
	if (session.sharedData.instruments.empty()) return;
	float staffOffsetX = scoreXStartPnt + scoreXOffset;
	float yStartPnt = view.yStartPnts[scoreOrientation];
	float scale = view.scoreScales[scoreOrientation];
	cv().push();
	if (scale < 1) {
		cv().translate(0, scoreYOffset);
		cv().scale(1, scale);
		cv().translate(0, -scoreYOffset);
	}
	bool first = true;
	for (auto it = session.sharedData.instruments.begin(); it != session.sharedData.instruments.end(); ++it) {
		// instruments merged into the staff of another one have no staff of their own
		if (session.mergeHostOf(it->first) != it->first) continue;
		ScoreView& scoreView = it->second.displayAs<ScoreView>();
		Color color = scoreView.getStaffColor();
		cv().setColor(rgba(color.r*brightnessCoeff, color.g*brightnessCoeff, color.b*brightnessCoeff));
		float xPos = scoreXOffset + (view.blankSpace * 0.75) + (view.longestInstNameWidth - instNameWidths[it->first]);
		instFont->draw(it->second.getName(), xPos, yStartPnt + (view.staffLinesDist * 2.5) + scoreYOffset);
		if (!first) {
			// from the top line of this staff to the bottom line of the previous one
			float x = staffOffsetX + scoreView.getStaffXStartOffset();
			float y1 = yStartPnt + scoreYOffset;
			cv().line(x, y1, x, y1 - view.allStaffDiffs + (view.staffLinesDist * 2));
		}
		scoreView.drawEmptyStaff(staffOffsetX, yStartPnt, scoreYOffset);
		yStartPnt += (view.allStaffDiffs + (view.staffLinesDist * 2));
		first = false;
	}
	cv().pop();
}

//--------------------------------------------------------------
void Views::drawPianoRoll()
{
	cv().setLineWidth(lineWidth);
	// draw the background of the piano roll
	cv().setColor(atBrightness(backgroundColor, brightnessCoeff));
	cv().rect(scoreXOffset, scoreYOffset, scoreBackgroundWidth, scoreBackgroundHeight);
	bool vertical = (scoreOrientation == 0);
	// the width of a white key along the keyboard, and the depth of the keys (from the side of the notes to the front of the keys)
	float whiteKeyWidth = (vertical ? view.pianoRollKeysHeight : view.pianoRollKeysWidth);
	float keysDepth = (vertical ? view.pianoRollKeysWidth : view.pianoRollKeysHeight);
	// the keyboard is at the right side of the score in vertical view, with the lowest key at the bottom
	// and at the bottom of the score in horizontal view, with the lowest key on the left
	// the black keys are at the side of the keyboard that faces the notes, two thirds of its depth
	float keyboardStart = (vertical ? scoreXOffset + scoreBackgroundWidth - keysDepth : scoreYOffset + scoreBackgroundHeight - keysDepth);
	const float blackKeysDepth = 2.0f / 3.0f;
	// draws a rectangle on the keyboard, from start to end along it (in widths of white keys)
	// and from depthStart to depthEnd across it (0 at the side of the notes, 1 at the front of the keys)
	auto keyRect = [&](float start, float end, float depthStart, float depthEnd) {
		if (vertical) {
			float y1 = scoreYOffset + scoreBackgroundHeight - (end * whiteKeyWidth);
			cv().rect(keyboardStart + (depthStart * keysDepth), y1, (depthEnd - depthStart) * keysDepth, (end - start) * whiteKeyWidth);
		}
		else {
			cv().rect(scoreXOffset + (start * whiteKeyWidth), keyboardStart + (depthStart * keysDepth), (end - start) * whiteKeyWidth, (depthEnd - depthStart) * keysDepth);
		}
	};
	auto isBlack = [](int note) { int pc = note % 12; return pc == 1 || pc == 3 || pc == 6 || pc == 8 || pc == 10; };
	static const int whiteIndex[12] = {0, 0, 1, 1, 2, 3, 3, 4, 4, 5, 5, 6};
	auto whiteKeyStart = [&](int note) {
		return (float)((note / 12) * 7 + whiteIndex[note % 12]) - view.pianoRollOrigin;
	};
	float keyboardLength = view.pianoRollLength;
	// the notes that play, highlighted on the keyboard with the color of their instrument, as opaque as their velocity
	// by key and by instrument, so that a key that more instruments play is highlighted with their colors mixed (see highlightKey below)
	struct ActiveKey {
		Color color;
		int velocity;
	};
	std::map<int, std::map<int, ActiveKey>> activeKeys;
	// the notes of the roll, collected before they are drawn, so that notes of different instruments on the same key at the same time
	// share the lane of the key, side by side, instead of hiding one another (see below)
	struct RollNote {
		int inst;
		int key;
		float pos;
		float length;
		Color color;
		int velocity;
	};
	std::vector<RollNote> rollNotes;
	// then draw the notes of all instruments
	if (session.sharedData.instruments.size() > 0 && session.sharedData.loopData.size() > 0) {
		// in the time of the score, as the start of the bar (see barStarted()), so the notes move at the rate the score plays at
		uint64_t timeStamp = session.sequencer.scoreMillis();
		// the movement of the notes depends on the tempo of the currently playing bar
		int thisBar = session.sharedData.loopData[session.sharedData.loopIndex][session.sharedData.thisBarIndex];
		// the length of the area of the notes, from the edge of the score to the keyboard
		float rollLength = (vertical ? scoreBackgroundWidth - view.pianoRollKeysWidth : scoreBackgroundHeight - view.pianoRollKeysHeight);
		float rollStart = (vertical ? scoreXOffset : scoreYOffset);
		// with the piano roll we show one bar only
		// but as the notes roll, we start showing the next bar too
		// so we need two bars (or the same bar twice, in case of a single-bar loop)
		// hence the two iteration loop below
		for (int i = 0; i < 2; i++) {
			int bar = session.sharedData.loopData[session.sharedData.loopIndex][session.sharedData.thisBarIndex];
			if (mustUpdateScore && session.sharedData.thisBarIndex == session.sharedData.loopData[session.sharedData.loopIndex].size()-1 && i > 0) {
				scoreUpdated = true;
			}
			else if (mustUpdateScore && session.sequencer.isUpdated() && session.sharedData.thisBarIndex == 0) {
				mustUpdateScore = scoreUpdated = false;
			}
			if (i) {
				if (scoreUpdated) {
					bar = session.sharedData.loopData[session.sharedData.tempLoopIndex][0];
				}
				else {
					if (session.sharedData.thisBarIndex+1 >= session.sharedData.loopData[session.sharedData.loopIndex].size()) {
						bar = session.sharedData.loopData[session.sharedData.loopIndex][0];
					}
					else {
						bar = session.sharedData.loopData[session.sharedData.loopIndex][session.sharedData.thisBarIndex+1];
					}
				}
			}
			for (auto instIt = session.sharedData.instruments.begin(); instIt != session.sharedData.instruments.end(); ++instIt) {
				// a muted instrument is not shown, as it doesn't play
				if (instIt->second.isMuted()) continue;
				cv().setColor(atBrightness(instIt->second.getColor(), brightnessCoeff));
				float posAccum = 0;
				// safety test to ensure the bar we're trying to display actually exists
				if (instIt->second.notes.find(bar) == instIt->second.notes.end()) {
					continue;
				}
				// every bar fills the roll, whatever its meter, as the roll moves by its length in the time of a bar
				// (numBeats is the length of a bar in the units of the durations, MINDUR for a whole note)
				float barUnits = (session.sharedData.numBeats[bar] > 0 ? (float)session.sharedData.numBeats[bar] : (float)MINDUR);
				float unitLength = rollLength / barUnits;
				for (size_t j = 0; j < instIt->second.notes.at(bar).size(); j++) {
					float noteLength = (float)instIt->second.durs.at(bar).at(j) * unitLength;
					float durPercentage = instIt->second.durPercentages[instIt->second.articulations[bar][j][0]];
					// the position of the note along the roll, towards the keyboard
					// the ADSR release part is removed from the length of the note, so its start moves by as much
					float pos = rollStart + rollLength - posAccum - noteLength + (noteLength * (1 - durPercentage));
					if (playing()) {
						// advance according to the elapsed time since the start of the bar
						pos += ((rollLength * (timeStamp - view.pianoRollTimeStamp)) / (session.sharedData.tempoMs[thisBar] * session.sharedData.numerator[thisBar]));
					}
					float length = noteLength * durPercentage;
					// the key of a note is lit while its lane is at the keyboard (its end past the edge of the keyboard, and its start not yet),
					// so the keys move with the lanes, in the time of the score, also for an instrument that plays ahead of the score, whose
					// notes the sequencer sends earlier (see \instname.ahead)
					bool active = (playing() && i == 0 && pos < rollStart + rollLength && pos + length >= rollStart + rollLength);
					if (i == 0) {
						// a note of this bar ends at the keyboard
						float diff = length - (rollStart + rollLength - pos);
						if (diff > 0) length -= diff;
						// and is not drawn beyond the edge of the score
						if (pos < rollStart) {
							length -= (rollStart - pos);
							pos = rollStart;
						}
					}
					else {
						// a note of the next bar starts at the edge of the score
						pos -= rollLength;
						length = std::min(length, pos - (rollStart - length));
						pos = std::max(pos, rollStart);
					}
					const std::vector<int>& velocities = instIt->second.midiVels[bar];
					int velocity = (j < velocities.size() ? velocities[j] : 127);
					for (size_t k = 0; k < instIt->second.notes.at(bar).at(j).size(); k++) {
						int note = (int)instIt->second.notes.at(bar).at(j).at(k);
						if (note < view.pianoRollLowestKey || note > view.pianoRollHighestKey) continue; // -1 is a rest
						if (length <= 0) continue;
						rollNotes.push_back({instIt->first, note, pos, length, atBrightness(instIt->second.getColor(), brightnessCoeff), velocity});
						if (active) activeKeys[note][instIt->first] = {atBrightness(instIt->second.getColor(), brightnessCoeff), velocity};
					}
					posAccum += noteLength;
				}
			}
		}
	}
	// the notes, each in its lane, a little narrower, so that notes of neighbouring lanes are apart
	// where notes of different instruments are on the same key at the same time, the lane is split between them, for as long as they overlap
	// with the instruments in the order of their indexes, and every note is as opaque as its MIDI velocity (127 is opaque, as in drawSequencer())
	// colors with alpha blend with what is under them (see canvas.h)
	for (const RollNote& note : rollNotes) {
		// the points where the notes of other instruments on the same key start and end during this note
		std::vector<float> points = {note.pos, note.pos + note.length};
		for (const RollNote& other : rollNotes) {
			if (other.key != note.key || other.inst == note.inst) continue;
			if (other.pos >= note.pos + note.length || note.pos >= other.pos + other.length) continue;
			if (other.pos > note.pos) points.push_back(other.pos);
			if (other.pos + other.length < note.pos + note.length) points.push_back(other.pos + other.length);
		}
		std::sort(points.begin(), points.end());
		std::pair<float, float> lane = pianoRollLane(note.key);
		float laneStart = lane.first + (lane.second * 0.1f);
		float laneWidth = lane.second * 0.8f;
		int alpha = std::clamp((int)std::lround((float)note.velocity * 255.0f / 127.0f), 0, 255);
		cv().setColor(rgba(note.color.r, note.color.g, note.color.b, alpha));
		for (size_t p = 0; p + 1 < points.size(); p++) {
			float start = points[p], end = points[p+1];
			if (end - start <= 0) continue;
			// the instruments that play this key during this part of the note, and the place of this note among them
			float middle = (start + end) / 2.0f;
			// along the roll, the part starts and ends on whole pixels, so that a note that ends where the next one starts (e.g. with
			// \notedur.normal 100) touches it, as two edges inside a pixel would leave it half covered twice, which shows as a thin line
			start = std::round(start);
			end = std::round(end);
			if (end - start <= 0) continue;
			std::set<int> insts;
			for (const RollNote& other : rollNotes) {
				if (other.key == note.key && other.pos <= middle && middle < other.pos + other.length) insts.insert(other.inst);
			}
			insts.insert(note.inst);
			int place = (int)std::distance(insts.begin(), insts.find(note.inst));
			float partWidth = laneWidth / (float)insts.size();
			float partStart = laneStart + (partWidth * (float)place);
			if (vertical) {
				cv().rect(start, scoreYOffset + scoreBackgroundHeight - ((partStart + partWidth) * whiteKeyWidth), end - start, partWidth * whiteKeyWidth);
			}
			else {
				cv().rect(scoreXOffset + (partStart * whiteKeyWidth), start, partWidth * whiteKeyWidth, end - start);
			}
		}
	}
	// highlights a part of a key that plays, from start to end along the keyboard and from depthStart to depthEnd across it
	// with the instruments that play it mixed in one color: their colors weighted by how opaque their notes are (by their velocities)
	// and as opaque as the notes would be if they were laid over one another, over the color of the key
	// so one instrument has its own color and the opacity of its note, as the notes of the lanes (see above)
	auto highlightKey = [&](const std::map<int, ActiveKey>& insts, float start, float end, float depthStart, float depthEnd) {
		float r = 0, g = 0, b = 0, weights = 0, transparency = 1;
		for (const auto& inst : insts) {
			float opacity = std::clamp((float)inst.second.velocity / 127.0f, 0.0f, 1.0f);
			r += inst.second.color.r * opacity;
			g += inst.second.color.g * opacity;
			b += inst.second.color.b * opacity;
			weights += opacity;
			transparency *= 1.0f - opacity;
		}
		if (weights <= 0) return;
		cv().setColor(rgba(std::lround(r / weights), std::lround(g / weights), std::lround(b / weights), std::lround((1.0f - transparency) * 255.0f)));
		keyRect(start, end, depthStart, depthEnd);
	};
	// the white keys, with the notes that play highlighted
	cv().setColor(atBrightness(Colors::white, brightnessCoeff));
	keyRect(0, keyboardLength, 0, 1);
	for (auto& key : activeKeys) {
		if (isBlack(key.first)) continue;
		float start = whiteKeyStart(key.first);
		// the front of the key is its whole width, and its part between the black keys is from the black key below to the one above
		// within the keyboard, which might start or end with a black key
		highlightKey(key.second, std::max(0.0f, start), std::min(keyboardLength, start + 1), blackKeysDepth, 1);
		float backStart = std::max(0.0f, start), backEnd = std::min(keyboardLength, start + 1);
		if (key.first - 1 >= view.pianoRollLowestKey && isBlack(key.first - 1)) {
			std::pair<float, float> below = pianoRollLane(key.first - 1);
			backStart = below.first + below.second;
		}
		if (key.first + 1 <= view.pianoRollHighestKey && isBlack(key.first + 1)) {
			backEnd = pianoRollLane(key.first + 1).first;
		}
		highlightKey(key.second, backStart, backEnd, 0, blackKeysDepth);
	}
	// the lines between the white keys
	cv().setColor(atBrightness((backgroundColor == Colors::white ? Colors::black : backgroundColor), brightnessCoeff));
	// at the start of every white key of the range, except at the start of the keyboard
	// and at the end of its last white key, if it ends with a black key (e.g. at the end of c4, when the keyboard ends with cis4)
	for (int note = view.pianoRollLowestKey; note <= view.pianoRollHighestKey + 1; note++) {
		if (isBlack(note)) continue;
		float k = whiteKeyStart(note);
		if (k <= 0.001f || k >= keyboardLength - 0.001f) continue;
		if (vertical) {
			float y = scoreYOffset + scoreBackgroundHeight - (k * whiteKeyWidth);
			cv().line(keyboardStart, y, keyboardStart + keysDepth, y);
		}
		else {
			float x = scoreXOffset + (k * whiteKeyWidth);
			cv().line(x, keyboardStart, x, keyboardStart + keysDepth);
		}
	}
	// the black keys, each over its lane, with the notes that play highlighted
	for (int note = view.pianoRollLowestKey; note <= view.pianoRollHighestKey; note++) {
		if (!isBlack(note)) continue;
		std::pair<float, float> lane = pianoRollLane(note);
		auto activeIt = activeKeys.find(note);
		cv().setColor(Colors::black);
		keyRect(lane.first, lane.first + lane.second, 0, blackKeysDepth);
		if (activeIt != activeKeys.end()) {
			highlightKey(activeIt->second, lane.first, lane.first + lane.second, 0, blackKeysDepth);
			// the outline of a highlighted black key, so it is distinguished from the white keys next to it
			cv().setFill(false);
			cv().setColor(Colors::black);
			keyRect(lane.first, lane.first + lane.second, 0, blackKeysDepth);
			cv().setFill(true);
		}
	}
	// a line that separates the keyboard from the notes, if the background of the editor is white
	if (backgroundColor == Colors::white) {
		cv().setColor(Colors::black);
		if (vertical) cv().line(keyboardStart, scoreYOffset, keyboardStart, scoreYOffset + scoreBackgroundHeight);
		else cv().line(scoreXOffset, keyboardStart, scoreXOffset + scoreBackgroundWidth, keyboardStart);
	}
	// with \score.show barcount, the bar count at the top right of the area of the notes, as in the score (left of the keyboard in vertical
	// view): the place of the bar that plays in its loop, and the bars played
	if (showBarCount && session.sharedData.loopData.count(session.sharedData.loopIndex)) {
		cv().setColor(atBrightness(foregroundColor, brightnessCoeff));
		const std::vector<int>& loop = session.sharedData.loopData[session.sharedData.loopIndex];
		std::string barCountStr = "(" + std::to_string(session.sharedData.thisBarIndex+1) + "/" + std::to_string(loop.size()) + ") " + std::to_string(session.sharedData.barCounter);
		float margin = 10;
		float right = (vertical ? keyboardStart : scoreXOffset + scoreBackgroundWidth) - margin;
		barCountFont->draw(barCountStr, right - barCountFont->width(barCountStr), scoreYOffset + margin + (float)barCountFont->height("0"));
	}
	// draw a line that separates the piano roll from the editor
	cv().setColor(atBrightness(foregroundColor, brightnessCoeff));
	if (scoreOrientation == 0 && scoreXOffset > 0) {
		cv().line(scoreXOffset, 0, scoreXOffset, scoreBackgroundHeight);
	}
	else if (scoreYOffset > 0) {
		cv().line(0, scoreYOffset, scoreBackgroundWidth, scoreYOffset);
	}
}

//--------------------------------------------------------------
void Views::drawScope()
{
	// draw the background
	cv().setColor(atBrightness(backgroundColor, brightnessCoeff));
	cv().rect(scoreXOffset, scoreYOffset, scoreBackgroundWidth, scoreBackgroundHeight);
	if (session.pyoSet) {
		// draw the legend
		std::string chanStr = "chan ";
		// get the number of digits of the number of channels
		int numDigits = 0;
		int timesTen = 1;
		while (timesTen <= session.outChannels) {
			timesTen *= 10;
			numDigits++;
		}
		float strWidth = labelFont->width(chanStr) + (oneCharacterWidth * numDigits);
		float strHeight = labelFont->height(chanStr);
		for (int i = 0; i < session.outChannels; i++) {
			// use the same colors we use for the piano roll
			cv().setColor(session.colorNameMap[session.instrumentColors[i%(int)session.instrumentColors.size()]]);
			float x = scoreXOffset+scoreBackgroundWidth-strWidth-10;
			float y = scoreYOffset+(strHeight*(i+1)) + ((strHeight/2)*(i > 0 ? 1 : 0));
			cv().line(x-oneCharacterWidth, y, x-oneCharacterWidth-10, y);
			labelFont->draw(chanStr + std::to_string(i+1), x, y+(strHeight/2));
		}
		float thickness = lineWidth * 2;
		cv().setLineWidth(thickness);
		// the waveforms, which update() makes, so there might be none yet (e.g. right after \score.show scope)
		// every channel one line thickness below the one before it, around the middle of all of them, so that channels that play the
		// same are lines that touch, and none hides another
		int numWaveforms = std::min(session.outChannels, (int)scopeWaveforms.size());
		for (int i = 0; i < numWaveforms; i++) {
			cv().setColor(session.colorNameMap[session.instrumentColors[i%(int)session.instrumentColors.size()]]);
			float offset = ((float)i - (float)(numWaveforms - 1) / 2.0f) * thickness;
			std::vector<std::pair<float, float>> waveform = scopeWaveforms[i];
			for (auto& point : waveform) point.second += offset;
			cv().polyline(waveform);
		}
		cv().setLineWidth(lineWidth);
	}
	// draw a line that separates the scope from the editor
	cv().setColor(atBrightness(foregroundColor, brightnessCoeff));
	if (scoreOrientation == 0) {
		float x = (scoreXOffset > 0 ? scoreXOffset : scoreBackgroundWidth);
		cv().line(x, 0, x, scoreBackgroundHeight);
	}
	else if (scoreOrientation == 1 && scoreYOffset == 0) {
		cv().line(0, scoreBackgroundHeight, scoreBackgroundWidth, scoreBackgroundHeight);
	}
}

// the beat visualization of the sequencer and polygon views is this much fainter than that of the score, on their dark background
static constexpr float SEQBEATVIZCOEFF = 0.35f;

//--------------------------------------------------------------
void Views::updateBeatVizDegrade()
{
	// the beat visualization dims after its ramp starts, by the elapsed time and the steps per millisecond, until it goes off
	// (the time stamp can be later than the clock of the score, e.g. after the score restarts, when nothing dims yet, and the
	// dimming is computed in floating point, so that a long time doesn't overflow an int)
	uint64_t beatNow = session.sequencer.scoreMillis();
	uint64_t rampStart = view.beatVizTimeStamp + view.beatVizRampStart;
	if (beatNow >= rampStart) {
		double brightnessDegrade = (double)(beatNow - rampStart) * view.beatVizStepsPerMs;
		view.beatVizDegrade = (brightnessDegrade > BEATVIZBRIGHTNESS ? -1 : BEATVIZBRIGHTNESS - (int)brightnessDegrade);
		if (view.beatVizDegrade < 0) {
			view.beatViz = false;
			view.beatVizDegrade = BEATVIZBRIGHTNESS;
		}
	}
}

//--------------------------------------------------------------
void Views::drawSequencer()
{
	// the step sequencer (\score.show sequencer): a row for every instrument, with a box for every step of \score.seqres in the bars shown
	// (or as many as the rhythm of an instrument with tuplets needs, see below), every note a circle in the color of its instrument
	// in the box of its onset, stretched over as many boxes as it lasts, and as opaque as its MIDI velocity (127 is opaque)
	// or an X in the box of its onset, which doesn't stretch, for an instrument with x noteheads (see \instname.xnote)
	// the lines of the boxes are drawn over the notes, and while the sequencer plays, a vertical line moves through the bar that plays
	// in horizontal view, the bars shown are those the score shows, \score.numbars of the loop that plays (see drawScore())
	// spread over the width, each as wide as its length, and in vertical view, the bar that plays
	cv().setLineWidth(lineWidth);
	// colors with alpha blend with what is under them (see canvas.h)
	cv().setColor(atBrightness(backgroundColor, brightnessCoeff));
	cv().rect(scoreXOffset, scoreYOffset, scoreBackgroundWidth, scoreBackgroundHeight);
	// a line that separates the sequencer from the editor, as with the scope (see drawScope())
	cv().setColor(atBrightness(foregroundColor, brightnessCoeff));
	if (scoreOrientation == 0) {
		float x = (scoreXOffset > 0 ? scoreXOffset : scoreBackgroundWidth);
		cv().line(x, 0, x, scoreBackgroundHeight);
	}
	else if (scoreOrientation == 1 && scoreYOffset == 0) {
		cv().line(0, scoreBackgroundHeight, scoreBackgroundWidth, scoreBackgroundHeight);
	}
	if (session.sharedData.instruments.empty()) return;
	auto loopIt = session.sharedData.loopData.find(session.sharedData.loopIndex);
	if (loopIt == session.sharedData.loopData.end() || loopIt->second.empty()) return;
	const std::vector<int>& loop = loopIt->second;
	int playingIndex = std::min((int)session.sharedData.thisBarIndex, (int)loop.size() - 1);
	// the bars shown, by their place in the loop: the group of \score.numbars the bar that plays is in, or fewer at the end of the loop
	int firstShown = playingIndex, numShown = 1;
	if (scoreOrientation > 0) {
		int perGroup = std::max(1, std::min(numBarsToDisplay, (int)loop.size()));
		firstShown = (playingIndex / perGroup) * perGroup;
		numShown = std::min(perGroup, (int)loop.size() - firstShown);
	}
	// the beats of every bar shown, from its meter and its \beatat (see barBeats() in tokens.h), each as wide as its steps of \score.seqres
	// (e.g. four in a beat of a quarter with 16ths) in every row, in units of the minimum duration, and the steps of the bar
	int stepLength = std::max(1, MINDUR / std::max(1, session.seqResolution));
	struct Beat {
		int start;
		int length;
		int steps;
	};
	std::vector<int> shownBars, barLengths, barSteps;
	std::vector<std::vector<Beat>> barBeatsShown;
	int totalSteps = 0;
	for (int k = 0; k < numShown; k++) {
		int bar = loop[firstShown + k];
		int length = (session.sharedData.numBeats.count(bar) ? session.sharedData.numBeats[bar] : MINDUR);
		int denominator = (session.sharedData.denominator.count(bar) ? std::max(1, session.sharedData.denominator[bar]) : 4);
		auto beatAt = session.sharedData.beatAtValues.find(bar);
		std::vector<int> values = (beatAt != session.sharedData.beatAtValues.end() && !beatAt->second.empty() ? beatAt->second : std::vector<int>{1});
		std::vector<Beat> beats;
		int steps = 0;
		for (int start = 0, v = 0; start < length; v++) {
			int beatLength = std::min(length - start, std::max(1, values[v % values.size()]) * (MINDUR / denominator));
			if (beatLength <= 0) break;
			int beatSteps = std::max(1, (int)std::lround((float)beatLength / (float)stepLength));
			beats.push_back({start, beatLength, beatSteps});
			steps += beatSteps;
			start += beatLength;
		}
		shownBars.push_back(bar);
		barLengths.push_back(length);
		barSteps.push_back(std::max(1, steps));
		barBeatsShown.push_back(beats);
		totalSteps += std::max(1, steps);
	}
	// the instruments in the order of the score
	std::vector<int> order;
	for (const auto& ordered : session.sharedData.instrumentIndexesOrdered) {
		if (session.sharedData.instruments.count(ordered.second)) order.push_back(ordered.second);
	}
	if (order.empty()) return;
	// the boxes are as large as they can be, after the names of the instruments, and they are centered vertically
	// every bar is as wide as its steps in square boxes, and a row with more boxes in a bar (tuplets) has narrower ones
	// with \score.show barcount or tempo, a line above the boxes for them
	float margin = 10;
	float headerHeight = 0;
	if (showBarCount || showTempo) headerHeight = std::max((float)barCountFont->height("0"), view.staffLinesDist * 3) + margin;
	float nameWidth = (float)view.longestInstNameWidth + (margin * 2);
	float square = std::min((scoreBackgroundWidth - nameWidth - margin) / (float)totalSteps,
			(scoreBackgroundHeight - (margin * 2) - headerHeight) / (float)order.size());
	if (square <= 0) return;
	float gridX = scoreXOffset + nameWidth;
	float gridHeight = square * (float)order.size();
	float gridY = scoreYOffset + headerHeight + ((scoreBackgroundHeight - headerHeight - gridHeight) / 2.0f);
	// where every bar starts
	std::vector<float> barX;
	float x = gridX;
	for (int k = 0; k < numShown; k++) {
		barX.push_back(x);
		x += square * (float)barSteps[k];
	}
	float gridEnd = x;
	int playingShown = playingIndex - firstShown;
	Color foreground = atBrightness(foregroundColor, brightnessCoeff);
	// the beat visualization (\score.show beat), under the notes: over the bar that plays, a little wider and taller than it
	// or over the beat that plays, a numerator's part of the bar, as in the score (see drawScore())
	if (view.beatAnimate && view.beatViz && playingShown >= 0 && playingShown < numShown) {
		float barWidth = square * (float)barSteps[playingShown];
		float bleed = std::min(margin, square * 0.3f);
		int bar = shownBars[playingShown];
		int numerator = (session.sharedData.numerator.count(bar) ? std::max(1, session.sharedData.numerator[bar]) : 4);
		// fainter than in the score, as it is on the dark background of the sequencer
		cv().setColor(rgba(beatColor.r*brightnessCoeff, beatColor.g*brightnessCoeff, beatColor.b*brightnessCoeff, view.beatVizCosTab[view.beatVizDegrade] * BEATVIZCOEFF * SEQBEATVIZCOEFF));
		if (view.beatVizType == 1) {
			cv().rect(barX[playingShown] - bleed, gridY - bleed, barWidth + (bleed * 2), gridHeight + (bleed * 2));
		}
		else if (view.beatVizType == 2 && session.sharedData.beatCounter >= 0) {
			float beatWidth = barWidth / (float)numerator;
			cv().rect(barX[playingShown] + (beatWidth * (float)session.sharedData.beatCounter), gridY - bleed, beatWidth, gridHeight + (bleed * 2));
		}
		updateBeatVizDegrade();
	}
	// the tempo above the first bar shown and every bar whose tempo changes, as in the score, with the tempo mark of the first instrument
	// and the bar count at the right end, as in the score: the place of the bar that plays in its loop, and the bars played
	if (showTempo) {
		ScoreView& display = session.sharedData.instruments.begin()->second.displayAs<ScoreView>();
		std::pair<int, int> prevTempo = std::make_pair(-1, -1);
		cv().setColor(foreground);
		for (int k = 0; k < numShown; k++) {
			int bar = shownBars[k];
			std::pair<int, int> tempo = std::make_pair(session.sharedData.tempoBaseForScore[bar], session.sharedData.BPMTempi[bar]);
			if (tempo != prevTempo) display.drawTempoMark(bar, barX[k], gridY - margin);
			prevTempo = tempo;
		}
	}
	if (showBarCount) {
		cv().setColor(foreground);
		std::string barCountStr = "(" + std::to_string(session.sharedData.thisBarIndex+1) + "/" + std::to_string(loop.size()) + ") " + std::to_string(session.sharedData.barCounter);
		barCountFont->draw(barCountStr, gridEnd - barCountFont->width(barCountStr), gridY - margin);
	}
	// a note, from its start to its end in units of the minimum duration, with its velocity
	// and the indexes of its notes in the bar (more than one if notes are tied to it), to highlight it while one of them plays
	struct SeqNote {
		int start;
		int end;
		int velocity;
		int firstIndex;
		int lastIndex;
	};
	// a circle stretched from one center to another (a capsule), as one shape, so that a transparent one is as transparent everywhere
	auto capsule = [&](float x1, float x2, float centerY, float radius) {
		// the control points of a quarter of a circle as a cubic Bézier curve
		const float k = 0.5523f * radius;
		cv().beginShape();
		cv().vertex(x1, centerY - radius);
		cv().vertex(x2, centerY - radius);
		cv().bezierVertex(x2 + k, centerY - radius, x2 + radius, centerY - k, x2 + radius, centerY);
		cv().bezierVertex(x2 + radius, centerY + k, x2 + k, centerY + radius, x2, centerY + radius);
		cv().vertex(x1, centerY + radius);
		cv().bezierVertex(x1 - k, centerY + radius, x1 - radius, centerY + k, x1 - radius, centerY);
		cv().bezierVertex(x1 - radius, centerY - k, x1 - k, centerY - radius, x1, centerY - radius);
		cv().endShape(true);
	};
	for (size_t row = 0; row < order.size(); row++) {
		Instrument& inst = session.sharedData.instruments[order[row]];
		float y = gridY + (square * (float)row);
		cv().setColor(foreground);
		instFont->draw(inst.getName(), scoreXOffset + margin, y + ((square + instFont->height("A")) / 2.0f));
		Color color = atBrightness(inst.getColor(), brightnessCoeff);
		float centerY = y + (square / 2.0f);
		ScoreView& display = inst.displayAs<ScoreView>();
		for (int k = 0; k < numShown; k++) {
			int bar = shownBars[k];
			// the notes, where a note tied from the note before it is part of that note, and none for a muted instrument, as it doesn't play
			std::vector<SeqNote> seqNotes;
			std::vector<int> onsets;
			if (!inst.isMuted() && inst.durs.count(bar)) {
				const std::vector<int>& durs = inst.durs[bar];
				const std::vector<std::vector<float>>& notes = inst.notes[bar];
				const std::vector<int>& ties = inst.tieIndexes[bar];
				const std::vector<int>& velocities = inst.midiVels[bar];
				int onset = 0;
				for (size_t i = 0; i < durs.size(); i++) {
					bool isRest = (i >= notes.size() || notes[i].empty() || notes[i][0] < 0);
					bool tiedFromPrev = (i > 0 && i - 1 < ties.size() && ties[i-1] > -1);
					if (!isRest) {
						if (tiedFromPrev && !seqNotes.empty() && seqNotes.back().end == onset) {
							seqNotes.back().end = onset + durs[i];
							seqNotes.back().lastIndex = (int)i;
						}
						else {
							seqNotes.push_back({onset, onset + durs[i], (i < velocities.size() ? velocities[i] : 127), (int)i, (int)i});
						}
					}
					onsets.push_back(onset);
					onset += durs[i];
				}
			}
			// the boxes of the row in the bar, beat by beat: the steps of \score.seqres of the beat, or if its onsets aren't at them (tuplets)
			// the fewest boxes that have every onset of the beat at the start of a box (e.g. 3 for a triplet of 8ths in a beat of a quarter)
			// spread over the width of the beat, which is the same in every row
			// the durations of tuplets are rounded to whole units of the minimum duration (e.g. 21 22 21), so an onset may be one unit off
			struct Box {
				float x0;
				float x1;
				float start;
				float end;
			};
			std::vector<Box> boxes;
			float beatX = barX[k];
			for (const Beat& beat : barBeatsShown[k]) {
				std::vector<int> beatOnsets;
				for (int onset : onsets) {
					if (onset >= beat.start && onset < beat.start + beat.length) beatOnsets.push_back(onset - beat.start);
				}
				auto fits = [&](int count) {
					for (int onset : beatOnsets) {
						float place = (float)onset * (float)count / (float)beat.length;
						if (std::fabs(place - std::round(place)) * (float)beat.length / (float)count > 1.01f) return false;
					}
					return true;
				};
				int count = beat.steps;
				if (!fits(count)) {
					for (int candidate = 1; candidate <= beat.steps * 12; candidate++) {
						if (fits(candidate)) {
							count = candidate;
							break;
						}
					}
				}
				float beatWidth = square * (float)beat.steps;
				for (int box = 0; box < count; box++) {
					boxes.push_back({beatX + (beatWidth * (float)box / (float)count), beatX + (beatWidth * (float)(box + 1) / (float)count),
							(float)beat.start + ((float)beat.length * (float)box / (float)count), (float)beat.start + ((float)beat.length * (float)(box + 1) / (float)count)});
				}
				beatX += beatWidth;
			}
			if (boxes.empty()) continue;
			// the box a note starts in (the one whose start is nearest its onset), and the one it ends in (whose end is nearest its end)
			auto boxStarting = [&](int place) {
				size_t best = 0;
				for (size_t b = 1; b < boxes.size(); b++) {
					if (std::fabs(boxes[b].start - (float)place) < std::fabs(boxes[best].start - (float)place)) best = b;
				}
				return best;
			};
			auto boxEnding = [&](int place) {
				size_t best = 0;
				for (size_t b = 1; b < boxes.size(); b++) {
					if (std::fabs(boxes[b].end - (float)place) < std::fabs(boxes[best].end - (float)place)) best = b;
				}
				return best;
			};
			// the note that plays is highlighted as in the score: with \score.animation on, while the sequencer plays the bar
			// in the color of the active notes
			int activeNote = ((playing() && display.isAnimated() && firstShown + k == playingIndex) ? display.activeNote() : -1);
			cv().setFill(true);
			for (const SeqNote& note : seqNotes) {
				size_t first = boxStarting(note.start);
				size_t last = std::max(first, boxEnding(note.end));
				// the 256 values of transparency over the 128 values of MIDI velocity, so 127 is opaque
				int alpha = std::clamp((int)std::lround((float)note.velocity * 255.0f / 127.0f), 0, 255);
				cv().setColor(rgba(color.r, color.g, color.b, alpha));
				if (activeNote >= note.firstIndex && activeNote <= note.lastIndex) cv().setColor(opaqueAtBrightness(display.activeNotesColor(), brightnessCoeff));
				float spanStart = boxes[first].x0;
				float spanWidth = boxes[last].x1 - spanStart;
				float firstWidth = boxes[first].x1 - boxes[first].x0;
				float lastWidth = boxes[last].x1 - boxes[last].x0;
				if (inst.xNoteheads) {
					// an X in the box of the onset, which doesn't stretch over the boxes the note lasts
					float firstCenter = spanStart + (firstWidth / 2.0f);
					float half = std::min(firstWidth, square) * 0.3f;
					cv().setLineWidth(std::max(2.0f, square * 0.08f));
					cv().line(firstCenter - half, centerY - half, firstCenter + half, centerY + half);
					cv().line(firstCenter - half, centerY + half, firstCenter + half, centerY - half);
					cv().setLineWidth(lineWidth);
				}
				else {
					// a circle in the box of the onset, stretched to the box of the end, inside the boxes the note covers, with a margin
					// and as large as their width allows (so that a note over a few narrow boxes is as large as in other rows)
					float pad = std::min(square, spanWidth) * 0.12f;
					float radius = std::min(square * 0.38f, (spanWidth / 2.0f) - pad);
					// from the center of the box of the onset to the center of the box of the end (one circle for a note of one box)
					// and within the boxes the note covers, where they are narrower than the circle
					float x1 = std::max(spanStart + (firstWidth / 2.0f), spanStart + pad + radius);
					float x2 = std::max(x1, std::min(spanStart + spanWidth - (lastWidth / 2.0f), spanStart + spanWidth - pad - radius));
					capsule(x1, x2, centerY, radius);
				}
			}
			// the boxes of the row in the bar, over the notes
			cv().setFill(false);
			cv().setColor(foreground);
			for (const Box& box : boxes) cv().rect(box.x0, y, box.x1 - box.x0, square);
			cv().setFill(true);
		}
	}
	// the bars are separated by thicker lines, over all the rows
	if (numShown > 1) {
		cv().setColor(foreground);
		cv().setLineWidth(std::max(2.0f, (float)lineWidth) * 2);
		for (int k = 1; k < numShown; k++) cv().line(barX[k], gridY, barX[k], gridY + gridHeight);
		cv().setLineWidth(lineWidth);
	}
	// while the sequencer plays, a vertical line where it plays in the bar that plays, over all the rows
	int bar = loop[playingIndex];
	if (playing() && playingShown >= 0 && playingShown < numShown && session.sharedData.tempoMs.count(bar) && session.sharedData.numerator.count(bar)) {
		float barMs = (float)(session.sharedData.tempoMs[bar] * session.sharedData.numerator[bar]);
		if (barMs > 0) {
			float progress = std::clamp((float)(session.sequencer.scoreMillis() - view.pianoRollTimeStamp) / barMs, 0.0f, 1.0f);
			float lineX = barX[playingShown] + (square * (float)barSteps[playingShown] * progress);
			cv().setColor(atBrightness(Colors::red, brightnessCoeff));
			cv().setLineWidth(std::max(2.0f, (float)lineWidth));
			cv().line(lineX, gridY, lineX, gridY + gridHeight);
			cv().setLineWidth(lineWidth);
		}
	}
}

//--------------------------------------------------------------
void Views::noteSounding(int instNdx, int bar, int noteNdx, bool sounding)
{
	// called by the sequencer thread when a note starts (sounding is true) or stops, as for the editor (see Workspace::storeActiveEditorElement())
	std::lock_guard<std::mutex> lock(soundingMutex);
	if (sounding) {
		soundingNotes[instNdx] = std::make_pair(bar, noteNdx);
	}
	else {
		auto it = soundingNotes.find(instNdx);
		if (it != soundingNotes.end() && it->second == std::make_pair(bar, noteNdx)) soundingNotes.erase(it);
	}
}

//--------------------------------------------------------------
void Views::nothingSounding(int instNdx)
{
	std::lock_guard<std::mutex> lock(soundingMutex);
	soundingNotes.erase(instNdx);
}

//--------------------------------------------------------------
void Views::drawPolygon()
{
	// the polygon view (\score.show polygon), a polygon notation of rhythm: a circle for every bar shown, divided into equal parts
	// the fewest that every onset of the bar outside tuplets falls on (e.g. 8 for 8ths in 4/4, and at least one for every beat)
	// with a small circle at every part, starting at the top, clockwise; the onsets inside tuplets are where they fall between the parts
	// (e.g. a triplet of 8ths at the thirds of a beat) with smaller circles, and for every instrument a semi-transparent polygon
	// in the color of the instrument (as in the piano roll and the sequencer view), whose vertices are the onsets of its notes
	// the small circle of an onset is filled in the color of the instrument, as opaque as its MIDI velocity (127 is opaque)
	// and in the color of the active notes while it plays, with \score.animation on (see drawSequencer()), when the polygon of the instrument
	// is also less transparent, from the note on to the note off of its note, as the editor highlights it (see \editor.animation)
	// in horizontal view, the bars shown are those the score shows, \score.numbars of the loop that plays (see drawScore())
	// side by side, and in vertical view, the bar that plays
	cv().setLineWidth(lineWidth);
	cv().setFill(true);
	cv().setColor(atBrightness(Colors::black, brightnessCoeff));
	cv().rect(scoreXOffset, scoreYOffset, scoreBackgroundWidth, scoreBackgroundHeight);
	// a line that separates the view from the editor, as with the scope (see drawScope())
	Color white = atBrightness(Colors::white, brightnessCoeff);
	cv().setColor(white);
	if (scoreOrientation == 0) {
		float x = (scoreXOffset > 0 ? scoreXOffset : scoreBackgroundWidth);
		cv().line(x, 0, x, scoreBackgroundHeight);
	}
	else if (scoreOrientation == 1 && scoreYOffset == 0) {
		cv().line(0, scoreBackgroundHeight, scoreBackgroundWidth, scoreBackgroundHeight);
	}
	if (session.sharedData.instruments.empty()) return;
	auto loopIt = session.sharedData.loopData.find(session.sharedData.loopIndex);
	if (loopIt == session.sharedData.loopData.end() || loopIt->second.empty()) return;
	const std::vector<int>& loop = loopIt->second;
	int playingIndex = std::min((int)session.sharedData.thisBarIndex, (int)loop.size() - 1);
	// the bars shown, by their place in the loop, as in the sequencer view
	int firstShown = playingIndex, numShown = 1;
	if (scoreOrientation > 0) {
		int perGroup = std::max(1, std::min(numBarsToDisplay, (int)loop.size()));
		firstShown = (playingIndex / perGroup) * perGroup;
		numShown = std::min(perGroup, (int)loop.size() - firstShown);
	}
	// the instruments in the order of the score
	std::vector<int> order;
	for (const auto& ordered : session.sharedData.instrumentIndexesOrdered) {
		if (session.sharedData.instruments.count(ordered.second)) order.push_back(ordered.second);
	}
	if (order.empty()) return;
	// the names of the instruments in their colors, in a line at the top, as the legend of the polygons
	float margin = 10;
	// in the font of the bar count, which changes size with the score (see changeScoreSize())
	float legendHeight = (float)barCountFont->height("A") + (margin * 2);
	float nameX = scoreXOffset + margin;
	for (int instIndex : order) {
		Instrument& inst = session.sharedData.instruments[instIndex];
		cv().setColor(atBrightness(inst.getColor(), brightnessCoeff));
		barCountFont->draw(inst.getName(), nameX, scoreYOffset + margin + (float)barCountFont->height("A"));
		nameX += (float)barCountFont->width(inst.getName()) + (margin * 2);
	}
	// every bar in a cell of the same width, with its circle as large as the cell allows, and room for the small circles
	float cellWidth = scoreBackgroundWidth / (float)numShown;
	// with \score.show tempo, room above the circles for the tempo marks
	float tempoHeight = (showTempo ? (view.staffLinesDist * 3) + margin : 0);
	float cellHeight = scoreBackgroundHeight - legendHeight - tempoHeight;
	float radius = (std::min(cellWidth, cellHeight) / 2.0f) * 0.8f;
	if (radius <= 0) return;
	float centerY = scoreYOffset + legendHeight + tempoHeight + (cellHeight / 2.0f);
	// with \score.show barcount, the bar count at the right end of the line of the legend, as in the score: the place of the bar that plays
	// in its loop, and the bars played
	if (showBarCount) {
		cv().setColor(white);
		std::string barCountStr = "(" + std::to_string(session.sharedData.thisBarIndex+1) + "/" + std::to_string(loop.size()) + ") " + std::to_string(session.sharedData.barCounter);
		barCountFont->draw(barCountStr, scoreXOffset + scoreBackgroundWidth - barCountFont->width(barCountStr) - margin, scoreYOffset + margin + (float)barCountFont->height("A"));
	}
	std::pair<int, int> prevTempo = std::make_pair(-1, -1);
	// the notes that sound, from their note on to their note off (see noteSounding()), while the sequencer plays
	std::map<int, std::pair<int, int>> sounding;
	{
		std::lock_guard<std::mutex> lock(soundingMutex);
		if (!playing()) soundingNotes.clear();
		sounding = soundingNotes;
	}
	// an onset of a note of an instrument, with its velocity and the indexes of its notes in the bar (more than one if notes are tied to it)
	// whether it is inside a tuplet, after its first note, and its part of the circle (see below)
	struct Onset {
		int place;
		int velocity;
		int firstIndex;
		int lastIndex;
		bool inTuplet = false;
		bool onPart = true;
		float part = 0;
	};
	for (int k = 0; k < numShown; k++) {
		int bar = loop[firstShown + k];
		bool playingBar = (firstShown + k == playingIndex);
		float centerX = scoreXOffset + (cellWidth * ((float)k + 0.5f));
		int length = (session.sharedData.numBeats.count(bar) ? std::max(1, session.sharedData.numBeats[bar]) : MINDUR);
		int numerator = (session.sharedData.numerator.count(bar) ? std::max(1, session.sharedData.numerator[bar]) : 4);
		// the onsets of every instrument, where a note tied from the note before it is part of that note, and none for a muted instrument
		std::vector<std::vector<Onset>> onsets(order.size());
		for (size_t row = 0; row < order.size(); row++) {
			Instrument& inst = session.sharedData.instruments[order[row]];
			if (inst.isMuted() || !inst.durs.count(bar)) continue;
			const std::vector<int>& durs = inst.durs[bar];
			const std::vector<std::vector<float>>& notes = inst.notes[bar];
			const std::vector<int>& ties = inst.tieIndexes[bar];
			const std::vector<int>& velocities = inst.midiVels[bar];
			// the notes inside a tuplet after its first one (which starts where the tuplet starts), by the ranges of the notes of the tuplets
			std::vector<bool> inTuplet(durs.size(), false);
			auto tuplets = inst.scoreTupletStartStop.find(bar);
			if (tuplets != inst.scoreTupletStartStop.end()) {
				for (const auto& tuplet : tuplets->second) {
					for (unsigned i = tuplet.second.first + 1; i <= tuplet.second.second && i < durs.size(); i++) inTuplet[i] = true;
				}
			}
			int place = 0;
			for (size_t i = 0; i < durs.size(); i++) {
				bool isRest = (i >= notes.size() || notes[i].empty() || notes[i][0] < 0);
				bool tiedFromPrev = (i > 0 && i - 1 < ties.size() && ties[i-1] > -1);
				if (!isRest) {
					if (tiedFromPrev && !onsets[row].empty()) onsets[row].back().lastIndex = (int)i;
					else onsets[row].push_back({place, (i < velocities.size() ? velocities[i] : 127), (int)i, (int)i, inTuplet[i]});
				}
				place += durs[i];
			}
		}
		// the parts of the circle: the fewest, a multiple of the beats of the meter, that have every onset outside tuplets at one of them
		// the durations of tuplets are rounded to whole units of the minimum duration (e.g. 21 22 21), so an onset after a tuplet may be one unit off
		auto onPart = [&](int place, int count) {
			float part = (float)place * (float)count / (float)length;
			return std::fabs(part - std::round(part)) * (float)length / (float)count <= 1.01f;
		};
		auto fits = [&](int count) {
			for (const std::vector<Onset>& instOnsets : onsets) {
				for (const Onset& onset : instOnsets) {
					if (!onset.inTuplet && !onPart(onset.place, count)) return false;
				}
			}
			return true;
		};
		int numParts = numerator;
		while (numParts < 192 && !fits(numParts)) numParts += numerator;
		// an onset at a part has the small circle of the part, and an onset inside a tuplet that isn't at one is where it falls between them
		for (std::vector<Onset>& instOnsets : onsets) {
			for (Onset& onset : instOnsets) {
				float exact = (float)onset.place * (float)numParts / (float)length;
				onset.onPart = (!onset.inTuplet || onPart(onset.place, numParts));
				onset.part = (onset.onPart ? (float)((int)std::lround(exact) % numParts) : exact);
			}
		}
		// the place of a part on the circle, from the top, clockwise
		auto partPoint = [&](float part) {
			float angle = ((part / (float)numParts) * 2.0f * (float)M_PI) - ((float)M_PI / 2.0f);
			return std::make_pair(centerX + (radius * std::cos(angle)), centerY + (radius * std::sin(angle)));
		};
		// the tempo above the circle of the first bar shown and of every bar whose tempo changes, as in the score
		// with the tempo mark of the first instrument, left of the top of the circle
		if (showTempo) {
			std::pair<int, int> tempo = std::make_pair(session.sharedData.tempoBaseForScore[bar], session.sharedData.BPMTempi[bar]);
			if (tempo != prevTempo) {
				cv().setColor(white);
				session.sharedData.instruments.begin()->second.displayAs<ScoreView>().drawTempoMark(bar, centerX - radius, centerY - radius - (radius * 0.1f) - margin);
			}
			prevTempo = tempo;
		}
		// the beat visualization (\score.show beat), under the polygons: inside the circle of the bar that plays
		// or the sector of the beat that plays, a numerator's part of the circle, as in the score (see drawScore())
		if (playingBar && view.beatAnimate && view.beatViz) {
			cv().setFill(true);
			cv().setColor(rgba(beatColor.r*brightnessCoeff, beatColor.g*brightnessCoeff, beatColor.b*brightnessCoeff, view.beatVizCosTab[view.beatVizDegrade] * BEATVIZCOEFF * SEQBEATVIZCOEFF));
			if (view.beatVizType == 1) {
				cv().circle(centerX, centerY, radius);
			}
			else if (view.beatVizType == 2 && session.sharedData.beatCounter >= 0) {
				float partsPerBeat = (float)numParts / (float)numerator;
				float startPart = partsPerBeat * (float)session.sharedData.beatCounter;
				cv().beginShape();
				cv().vertex(centerX, centerY);
				// the arc of the sector in steps, so that it is round
				const int steps = 24;
				for (int step = 0; step <= steps; step++) {
					std::pair<float, float> point = partPoint(startPart + (partsPerBeat * (float)step / (float)steps));
					cv().vertex(point.first, point.second);
				}
				cv().endShape(true);
			}
			updateBeatVizDegrade();
		}
		// the circle of the bar
		cv().setFill(false);
		cv().setColor(white);
		cv().setLineWidth(std::max(2.0f, (float)lineWidth));
		cv().circle(centerX, centerY, radius);
		// the polygon of every instrument, semi-transparent, with its outline in its color, or a line between two onsets
		for (size_t row = 0; row < order.size(); row++) {
			std::vector<float> parts;
			for (const Onset& onset : onsets[row]) {
				bool found = false;
				for (float part : parts) if (std::fabs(part - onset.part) < 0.01f) found = true;
				if (!found) parts.push_back(onset.part);
			}
			if (parts.size() < 2) continue;
			Instrument& inst = session.sharedData.instruments[order[row]];
			Color color = atBrightness(inst.getColor(), brightnessCoeff);
			// less transparent while a note of the instrument in this bar sounds, with \score.animation on
			auto soundingNote = sounding.find(order[row]);
			bool highlighted = (playingBar && inst.displayAs<ScoreView>().isAnimated() && soundingNote != sounding.end() && soundingNote->second.first == bar);
			if (parts.size() > 2) {
				cv().setFill(true);
				cv().setColor(rgba(color.r, color.g, color.b, highlighted ? 120 : 90));
				cv().beginShape();
				for (float part : parts) {
					std::pair<float, float> point = partPoint(part);
					cv().vertex(point.first, point.second);
				}
				cv().endShape(true);
			}
			// and its outline thicker, also of a line between two onsets
			cv().setFill(false);
			cv().setColor(color);
			cv().setLineWidth(std::max(2.0f, (float)lineWidth) * (highlighted ? 1.5f : 1.0f));
			cv().beginShape();
			for (float part : parts) {
				std::pair<float, float> point = partPoint(part);
				cv().vertex(point.first, point.second);
			}
			cv().endShape(parts.size() > 2);
		}
		cv().setLineWidth(lineWidth);
		// the small circles, as large as the parts allow, a little larger at the beats
		float spacing = 2.0f * (float)M_PI * radius / (float)numParts;
		float dotRadius = std::min(radius * 0.05f, spacing * 0.3f);
		int partsPerBeat = std::max(1, numParts / numerator);
		// the instruments with an onset at every part, which fill its small circle in rings, from the outside in, one for every instrument
		// and those with an onset inside a tuplet between the parts, by its place in the bar
		std::vector<std::vector<std::pair<size_t, const Onset*>>> atPart(numParts);
		std::map<int, std::vector<std::pair<size_t, const Onset*>>> betweenParts;
		for (size_t row = 0; row < order.size(); row++) {
			for (const Onset& onset : onsets[row]) {
				if (onset.onPart) atPart[(int)onset.part].push_back({row, &onset});
				else betweenParts[onset.place].push_back({row, &onset});
			}
		}
		// a small circle at a point of the circle, filled with the onsets at it
		auto drawDot = [&](float part, float dot, const std::vector<std::pair<size_t, const Onset*>>& here) {
			std::pair<float, float> point = partPoint(part);
			// black inside, so that the polygons don't show through the small circles
			cv().setFill(true);
			cv().setColor(atBrightness(Colors::black, brightnessCoeff));
			cv().circle(point.first, point.second, dot);
			for (size_t n = 0; n < here.size(); n++) {
				size_t row = here[n].first;
				const Onset& onset = *here[n].second;
				Instrument& inst = session.sharedData.instruments[order[row]];
				ScoreView& display = inst.displayAs<ScoreView>();
				int activeNote = ((playing() && playingBar && display.isAnimated()) ? display.activeNote() : -1);
				Color color = atBrightness(inst.getColor(), brightnessCoeff);
				// the 256 values of transparency over the 128 values of MIDI velocity, so 127 is opaque
				int alpha = std::clamp((int)std::lround((float)onset.velocity * 255.0f / 127.0f), 0, 255);
				if (activeNote >= onset.firstIndex && activeNote <= onset.lastIndex) cv().setColor(opaqueAtBrightness(display.activeNotesColor(), brightnessCoeff));
				else cv().setColor(rgba(color.r, color.g, color.b, alpha));
				cv().circle(point.first, point.second, dot * (float)(here.size() - n) / (float)here.size());
			}
			cv().setFill(false);
			cv().setColor(white);
			cv().circle(point.first, point.second, dot);
		};
		for (int part = 0; part < numParts; part++) drawDot((float)part, (part % partsPerBeat == 0 ? dotRadius * 1.25f : dotRadius), atPart[part]);
		// the onsets inside tuplets between the parts, with smaller circles
		for (const auto& between : betweenParts) drawDot(between.second.front().second->part, dotRadius * 0.7f, between.second);
		cv().setFill(true);
		// while the sequencer plays, a red hand from the center of the circle of the bar that plays to where it plays
		if (playingBar && playing() && session.sharedData.tempoMs.count(bar)) {
			float barMs = (float)(session.sharedData.tempoMs[bar] * numerator);
			if (barMs > 0) {
				float progress = std::clamp((float)(session.sequencer.scoreMillis() - view.pianoRollTimeStamp) / barMs, 0.0f, 1.0f);
				std::pair<float, float> point = partPoint(progress * (float)numParts);
				cv().setColor(atBrightness(Colors::red, brightnessCoeff));
				cv().setLineWidth(std::max(2.0f, (float)lineWidth));
				cv().line(centerX, centerY, point.first, point.second);
				cv().setLineWidth(lineWidth);
			}
		}
	}
}

//--------------------------------------------------------------
void Views::setScoreCoords()
{
	scoreXStartPnt = view.longestInstNameWidth + (view.blankSpace * 1.5);
	float staffLength = scoreBackgroundWidth - view.blankSpace - scoreXStartPnt;
	if (scoreOrientation > 0) staffLength /= std::min(2, numBarsToDisplay);
	view.notesXStartPnt = 0;
	notesLength = staffLength - (view.staffLinesDist * NOTESXOFFSETCOEF);
	for (auto it = session.sharedData.instruments.begin(); it != session.sharedData.instruments.end(); ++it) {
		it->second.displayAs<ScoreView>().setStaffCoords(staffLength, view.staffLinesDist);
		it->second.displayAs<ScoreView>().setNoteCoords(notesLength, view.staffLinesDist, view.scoreFontSize);
	}
	// get the note width from the first instrument, as they all have the same size
	if (session.sharedData.instruments.size() > 0) {
		view.noteWidth = session.sharedData.instruments[0].displayAs<ScoreView>().getNoteWidth();
		view.noteHeight = session.sharedData.instruments[0].displayAs<ScoreView>().getNoteHeight();
	}
}

//--------------------------------------------------------------
void Views::setScoreSizes()
{
	// for a 35 font size the staff lines distance is 10
	view.longestInstNameWidth = 0;
	for (auto it = session.sharedData.instruments.begin(); it != session.sharedData.instruments.end(); ++it) {
		it->second.displayAs<ScoreView>().setNotesFontSize(view.scoreFontSize, view.staffLinesDist);
		size_t nameWidth = instFont->width(it->second.getName());
		instNameWidths[it->first] = nameWidth;
		if ((int)nameWidth > view.longestInstNameWidth) {
			view.longestInstNameWidth = nameWidth;
		}
	}
	scoreXStartPnt = view.longestInstNameWidth + (view.blankSpace * 1.5);
	setScoreCoords();
	if (session.sharedData.barsIndexes.size() > 0) {
		for (auto it = session.sharedData.barsIndexes.begin(); it != session.sharedData.barsIndexes.end(); ++it) {
			for (auto it2 = session.sharedData.instruments.begin(); it2 != session.sharedData.instruments.end(); ++it2) {
				it2->second.setMeter(it->second, session.sharedData.numerator[it->second],
						session.sharedData.denominator[it->second], session.sharedData.numBeats[it->second]);
				it2->second.displayAs<ScoreView>().setNotePositions(it->second);
			}
			applyMergeLayout(it->second);
		}
	}
}

//--------------------------------------------------------------
void Views::calculateStaffPositions(int bar, bool windowChanged)
{
	// the staves are drawn one below the other, each one (allStaffDiffs + staffLinesDist * 2) pixels below the previous one
	// (see draw()), so allStaffDiffs determines the gap between them
	// the Y coordinates of the notes of each bar are relative to the top line of its staff
	// with minimum Y coordinates (stems, beams, notes above the staff, etc.) of 0 or less
	// and maximum Y coordinates (notes below the staff, dynamics, etc.) of (staffLinesDist * 4) or more
	// two neighbouring staves don't overlap if the upper one doesn't reach down further than the lower one reaches up
	// so the gap is set by (max Y of the upper staff - min Y of the lower staff), not by the height of each staff
	// all the bars are checked, and not only the given one, as several bars are displayed side by side
	// and the spacing must be enough for all of them, without changing every time a bar is displayed
	// the arguments are kept for compatibility, as the calculation is the same for a new bar or a window change
	(void)bar;
	(void)windowChanged;
	// instruments merged into the staff of another one (see \merge) have no staff of their own
	// so only the staves are counted, and each staff reaches as far as all its voices
	size_t numInsts = 0;
	for (auto it = session.sharedData.instruments.begin(); it != session.sharedData.instruments.end(); ++it) {
		if (session.mergeHostOf(it->first) == it->first) numInsts++;
	}
	if (numInsts == 0) return;
	float requiredDiff = 0;
	// how far the first staff reaches up, and how far the last one reaches down, in any bar
	float firstMinPosition = 0;
	float lastMaxPosition = view.staffLinesDist * 4;
	for (auto barIt = session.sharedData.barsIndexes.begin(); barIt != session.sharedData.barsIndexes.end(); ++barIt) {
		int barNdx = barIt->second;
		float prevMaxPosition = 0;
		bool firstInst = true;
		for (auto it = session.sharedData.instruments.begin(); it != session.sharedData.instruments.end(); ++it) {
			if (session.mergeHostOf(it->first) != it->first) continue;
			float maxPosition = it->second.displayAs<ScoreView>().getMaxYPos(barNdx);
			float minPosition = it->second.displayAs<ScoreView>().getMinYPos(barNdx);
			for (auto voiceIt = session.sharedData.instruments.begin(); voiceIt != session.sharedData.instruments.end(); ++voiceIt) {
				if (voiceIt->first == it->first || session.mergeHostOf(voiceIt->first) != it->first) continue;
				maxPosition = std::max(maxPosition, voiceIt->second.displayAs<ScoreView>().getMaxYPos(barNdx));
				minPosition = std::min(minPosition, voiceIt->second.displayAs<ScoreView>().getMinYPos(barNdx));
			}
			if (firstInst) {
				firstMinPosition = std::min(firstMinPosition, minPosition);
				// with one staff only, there are no neighbours, so we keep the height of the staff
				if (numInsts == 1) requiredDiff = std::max(requiredDiff, maxPosition - minPosition);
			}
			else {
				requiredDiff = std::max(requiredDiff, prevMaxPosition - minPosition);
			}
			prevMaxPosition = maxPosition;
			firstInst = false;
		}
		lastMaxPosition = std::max(lastMaxPosition, prevMaxPosition);
	}
	// the clefs reach about two staff spaces above the top line and below the bottom line of the staff
	// so the first and last staves include them, and the gap between two staves must be large enough
	// for the clefs of neighbouring staves not to touch, even when the bars are empty
	firstMinPosition = std::min(firstMinPosition, -(view.staffLinesDist * 2));
	lastMaxPosition = std::max(lastMaxPosition, view.staffLinesDist * 6);
	// the staves must not overlap each other, even if the score doesn't fit
	// the gap between two staves is (allStaffDiffs - staffLinesDist * 2), so this leaves four staff spaces between them
	float minDiff = view.staffLinesDist * 6;
	requiredDiff = std::max(requiredDiff, minDiff);
	// the score is displayed in the whole height (vertical view), or in the upper half (horizontal view)
	// and without panes (see Views()), in the whole window, in either view
	float fullHeight = (workspace ? areaBottom() - cursorHeight : areaBottom());
	// in horizontal view, the height of the score background depends on the pane configuration
	// (see swapScorePosition()), so we use that, if the score is currently displayed horizontally
	float horizontalHeight = (workspace ? fullHeight / 2 : fullHeight);
	if (workspace && scoreOrientation == 1 && scoreBackgroundHeight > 0) horizontalHeight = std::min(horizontalHeight, scoreBackgroundHeight);
	// the staves keep the distance they need, so that what sticks out of one (e.g. its dynamics) doesn't reach the next one
	// and a score that is higher than its place is drawn lower to fit it, keeping its width (see drawScore()), which only scales the drawing
	// so the notes are laid out as before, once per bar, and not again when the score is drawn smaller
	view.allStaffDiffs = std::max(minDiff, requiredDiff);
	float staffDistance = view.allStaffDiffs + (view.staffLinesDist * 2);
	float totalHeight = (staffDistance * (float)(numInsts - 1)) + (lastMaxPosition - firstMinPosition);
	// index 0 is for the vertical view, 1 for the horizontal view (upper half of the window), 2 is the same as 0
	for (int i = 0; i < 2; i++) {
		float height = (i == 0 ? fullHeight : horizontalHeight);
		// with the bars that come in a row below the bars that play (scoreBelow), each row has half of the score
		if (i == 1 && scoreBelow) {
			height /= 2;
			scoreRowHeight = height;
		}
		if (totalHeight < height) {
			// center the score, with whatever sticks out above the first staff included
			view.scoreScales[i] = 1;
			view.yStartPnts[i] = ((height - totalHeight) / 2.0) - firstMinPosition;
		}
		else {
			// a score higher than its place is drawn lower, with 10 pixels above and below it, down to a smallest scale of its height
			// below which it would be too squashed to read, and from where it is cut at the bottom, 10 pixels below the top
			float margin = 10;
			float scale = (height - (margin * 2)) / totalHeight;
			if (scale >= minScoreScale) {
				view.scoreScales[i] = scale;
				view.yStartPnts[i] = (margin / scale) - firstMinPosition;
			}
			else {
				view.scoreScales[i] = minScoreScale;
				view.yStartPnts[i] = (margin / minScoreScale) - firstMinPosition;
			}
		}
	}
	view.scoreScales[2] = view.scoreScales[0];
	view.yStartPnts[2] = view.yStartPnts[0];
}

//--------------------------------------------------------------
void Views::swapScorePosition(int orientation)
{
	for (auto it = session.sharedData.instruments.begin(); it != session.sharedData.instruments.end(); ++it) {
		it->second.displayAs<ScoreView>().setScoreOrientation(orientation);
	}
	// use a boolean to determine whether before exiting the function we will calculate coords for the score
	bool setCoords = scoreOrientation != orientation ? true : false;
	// update the scoreOrientation variable before anything else because it is used in setPaneCoords()
	// which in turn is called when viewing the score in horizontal view, before calculating the score's size and coords
	scoreOrientation = orientation;
	// without panes, the score fills the window, in any orientation
	if (workspace == nullptr) {
		scoreXOffset = 0;
		scoreYOffset = 0;
		scoreBackgroundWidth = view.screenWidth;
		scoreBackgroundHeight = areaBottom();
		view.pianoRollKeysWidth = scoreBackgroundWidth / KEYSWIDTHCOEFF;
		view.pianoRollKeysHeight = scoreBackgroundHeight / view.pianoRollLength;
		if (setCoords) {
			setScoreSizes();
			calculateStaffPositions(session.getLastBarIndex(), true);
		}
		return;
	}
	std::map<int, Editor>& editors = workspace->editors;
	std::map<int, int>& numPanes = workspace->numPanes;
	int paneSplitOrientation = workspace->paneSplitOrientation;
	switch (orientation) {
		case 0:
			scoreYOffset = 0;
			// if we have one pane only or two panes in horizontal split
			scoreBackgroundWidth = view.screenWidth / 2;
			if ((numPanes.size() == 1 && numPanes[0] == 1) || (paneSplitOrientation == 0 && (numPanes.size() == 2 && (numPanes[0] == 1 && numPanes[1] == 1)))) {
				// we set the space between the top of the window the beginning of the traceback as the height of the score
				// in this pane configuration we don't mind which pane index we'll use, so the first is the safest
				// we add one to the number of editor lines to include the pane separating line
				scoreBackgroundHeight = areaBottom();
			}
			else {
				scoreBackgroundHeight = areaBottom() - cursorHeight;
			}
			view.pianoRollKeysWidth = scoreBackgroundWidth / KEYSWIDTHCOEFF;
			view.pianoRollKeysHeight = scoreBackgroundHeight / view.pianoRollLength;
			if (scoreXOffset == 0) scoreXOffset = view.screenWidth / 2;
			else scoreXOffset = 0;
			// check if the editor is split in panes and change the active pane accordingly
			if (paneSplitOrientation == 1 && numPanes.size() == 2) {
				if (scoreXOffset == 0 && session.whichPane < numPanes[0]) {
					workspace->setActivePane(numPanes[0]);
				}
				else if (scoreXOffset > 0 && session.whichPane >= numPanes[0]) {
					workspace->setActivePane(0);
				}
			}
			// if we have one pane only or two panes spit horizontally, swap its position with the score
			else if (paneSplitOrientation == 0 && numPanes.size() < 3 &&
					(numPanes.size() == 1 || (numPanes[0] == 1 && numPanes[1] == 1))) {
				if (scoreXOffset == 0) {
					editors[0].setFrameXOffset(view.screenWidth / 2);
					if (numPanes.size() > 1) editors[1].setFrameXOffset(view.screenWidth / 2);
				}
				else {
					editors[0].setFrameXOffset(0);
					if (numPanes.size() > 1) editors[1].setFrameXOffset(0);
				}
			}
			// if we change from horizontal to vertical view, set the coordinates of the panes
			// and with any other layout of the panes, the panes it covers in part get the part it doesn't cover (see Workspace::fitPanesToScore())
			// which changes when the score moves to the other side
			if (setCoords || (!(paneSplitOrientation == 1 && numPanes.size() == 2) && !(paneSplitOrientation == 0 && numPanes.size() < 3 &&
						(numPanes.size() == 1 || (numPanes[0] == 1 && numPanes[1] == 1))))) {
				workspace->layout();
			}
			break;
		case 1:
			scoreXOffset = 0;
			scoreBackgroundWidth = view.screenWidth;
			// if we have one pane only or two panes in vertical split
			if ((numPanes.size() == 1 && numPanes[0] == 1) || (paneSplitOrientation == 1 && (numPanes.size() == 2 && (numPanes[0] == 1 && numPanes[1] == 1)))) {
				// we first calculate the panes coordinates because in case we have one pane only
				// or two panes split vertically, we want to reduce their number of lines
				// so the horizontal score can nicely fit in the window without obscuring the panes
				workspace->layout();
				// then we set the space between the end of the pane(s) and the beginning of the traceback as the height of the score
				// in this pane configuration we don't mind which pane index we'll use, so the first is the safest
				// getMaxNumLines() returns the number of lines minus 1 for the pane separator
				// but in this case we need this additional line for the score height so we add it
				int numLines = editors[0].getMaxNumLines() + 1;
				scoreBackgroundHeight = areaBottom() - (numLines * cursorHeight);
				if (scoreYOffset == 0) {
					scoreYOffset = numLines * cursorHeight;
				}
				else {
					scoreYOffset = 0;
					editors[0].setFrameYOffset(scoreBackgroundHeight);
					if (editors.size() > 1) editors[1].setFrameYOffset(scoreBackgroundHeight);
				}
			}
			// with horizontal split and two rows
			else if (paneSplitOrientation == 0 && numPanes.size() == 2) {
				// get the number of lines of the first column in the last row
				int paneNdx = 0;
				// first determine the index of the pane we need to get the correct Y coordinates from
				// with a 0 pane split orientation, we use the last row
				auto lastRowPane = std::prev(numPanes.end());
				// to get the correct pane index though, we need to accumulate all panes up to that point
				for (std::map<int, int>::iterator it = numPanes.begin(); it != lastRowPane; ++it) {
					paneNdx += it->second;
				}
				scoreBackgroundHeight = editors[paneNdx].getMaxNumLines() * cursorHeight;
				if (scoreYOffset == 0) scoreYOffset = editors[paneNdx].getFrameYOffset();
				else scoreYOffset = 0;
				// if we change from horizontal to vertical view, set the coordinates of the panes
				if (setCoords) workspace->layout();
				// the score covers one row of panes, so the active pane is one of the other row
				if (scoreYOffset == 0 && session.whichPane < numPanes[0]) {
					workspace->setActivePane(numPanes[0]);
				}
				else if (scoreYOffset > 0 && session.whichPane >= numPanes[0]) {
					workspace->setActivePane(0);
				}
			}
			else {
				scoreBackgroundHeight = (areaBottom() / 2) - cursorHeight;
				// in horizontal view of the score, the height of the score background is rounded half the editor lines
				// this is because the number of lines of an editor is always odd, so that the line with the file name
				// and pane index is also included, which makes the total number of lines even
				// when we view the score horizontally, the background should match an exact number of lines
				// and since the number of total lines is odd, we make this background one less
				// e.g. for 37 lines, the score background will be 18 lines, not 19, or 18.5
				// but when viewed on the lower side, it should touch the white line of the editor
				// hence the scoreYOffset is not the same as the scoreBackgroundHeith
				// as is the case with scoreXOffset and scoreBarckgroundWidth, in the case above
				if (scoreYOffset == 0) scoreYOffset = (areaBottom() / 2);
				else scoreYOffset = 0;
				// the panes the score covers in part get the part it doesn't cover (see Workspace::fitPanesToScore())
				workspace->layout();
			}
			view.pianoRollKeysWidth = scoreBackgroundWidth / view.pianoRollLength;
			view.pianoRollKeysHeight = scoreBackgroundHeight / KEYSWIDTHCOEFF;
			break;
		case 2:
			scoreXOffset = 0;
			scoreYOffset = 0;
			scoreBackgroundWidth = view.screenWidth;
			scoreBackgroundHeight = areaBottom() - cursorHeight;
			view.pianoRollKeysWidth = scoreBackgroundWidth / KEYSWIDTHCOEFF;
			view.pianoRollKeysHeight = scoreBackgroundHeight / view.pianoRollLength;
		default:
			break;
	}
	if (setCoords) {
		// the length of the staves changes with the orientation, so the notes must be positioned again
		// and the available height changes too, so the distance between the staves must be calculated again
		setScoreSizes();
		calculateStaffPositions(session.getLastBarIndex(), true);
	}
}

//--------------------------------------------------------------
void Views::setNotePositions(int barIndex)
{
	for (auto it = session.sharedData.instruments.begin(); it != session.sharedData.instruments.end(); ++it) {
		if (!it->second.getCopied(barIndex)) it->second.displayAs<ScoreView>().setNotePositions(barIndex);
	}
	applyMergeLayout(barIndex);
}

//--------------------------------------------------------------
void Views::setNotePositions(int barIndex, int numBars)
{
	for (auto it = session.sharedData.instruments.begin(); it != session.sharedData.instruments.end(); ++it) {
		if (!it->second.getCopied(barIndex)) it->second.displayAs<ScoreView>().setNotePositions(barIndex, numBars);
	}
	for (int i = 0; i < numBars; i++) applyMergeLayout(barIndex + i);
}

//--------------------------------------------------------------
void Views::setScoreNotes(int barIndex)
{
	for (auto it = session.sharedData.instruments.begin(); it != session.sharedData.instruments.end(); ++it) {
		it->second.displayAs<ScoreView>().setScoreNotes(it->second, barIndex, session.sharedData.numerator[barIndex],
								 session.sharedData.denominator[barIndex], session.sharedData.numBeats[barIndex],
								 session.sharedData.BPMTempi[barIndex], session.sharedData.tempoBaseForScore[barIndex],
								 session.sharedData.BPMDisplayHasDot[barIndex], session.sharedData.BPMMultiplier[barIndex]);
	}
}

//--------------------------------------------------------------
void Views::applyMergeLayout(int bar)
{
	// the notes of the voices of a staff are placed by their time, so notes that sound together have the same X coordinate
	// when their note heads would collide, one of them moves to the right, as in LilyPond by default:
	// - a voice with stems up moves when its note heads are a unison or a second away from those of a voice with stems down
	//   except for a unison of the same note head and dots, where the two note heads are drawn as one
	// - a third (and further) voice with the same stem direction as a voice before it moves when they sound together
	//   (voices 3 and 4 by one note head, 5 and 6 by two, etc.), so that their stems and beams don't run into each other
	//   voices with stems up move to the right, and voices with stems down to the left
	const float sameTime = 0.5;
	for (const auto& group : session.mergeGroups) {
		if (group.size() < 2) continue;
		std::vector<std::vector<Notes::NoteColumn>> columns;
		std::vector<int> dirs;
		for (int inst : group) {
			auto it = session.sharedData.instruments.find(inst);
			if (it == session.sharedData.instruments.end()) return;
			columns.push_back(it->second.displayAs<ScoreView>().getNoteColumns(bar));
			dirs.push_back(it->second.displayAs<ScoreView>().getForcedStemDir());
		}
		float noteWidth = session.sharedData.instruments[group.front()].displayAs<ScoreView>().getScoreNoteWidth();
		float halfStaffDist = view.staffLinesDist / 2.0f;
		// the column of a voice that starts at the X coordinate, or -1
		auto columnAt = [&](size_t voice, float x) {
			for (size_t k = 0; k < columns[voice].size(); k++) {
				if (!columns[voice][k].rest && std::abs(columns[voice][k].x - x) < sameTime) return (int)k;
			}
			return -1;
		};
		for (size_t v = 0; v < group.size(); v++) {
			for (size_t i = 0; i < columns[v].size(); i++) {
				const Notes::NoteColumn& column = columns[v][i];
				if (column.rest) continue;
				float shift = 0;
				if (v >= 2) {
					for (size_t u = 0; u < v; u++) {
						if (dirs[u] == dirs[v] && columnAt(u, column.x) >= 0) shift = noteWidth * (float)(v / 2) * (float)dirs[v];
					}
				}
				if (dirs[v] == 1) {
					for (size_t u = 0; u < group.size(); u++) {
						if (dirs[u] != -1) continue;
						int k = columnAt(u, column.x);
						if (k < 0) continue;
						const Notes::NoteColumn& other = columns[u][k];
						float closest = FLT_MAX;
						for (float y1 : column.headsY) {
							for (float y2 : other.headsY) closest = std::min(closest, std::abs(y1 - y2));
						}
						if (closest > halfStaffDist + sameTime) continue;
						bool sharedHead = (column.headsY.size() == 1 && other.headsY.size() == 1 && closest < sameTime &&
								column.headType == other.headType && column.dots == other.dots);
						if (!sharedHead && shift < noteWidth) shift = noteWidth;
					}
				}
				if (shift != 0) session.sharedData.instruments[group[v]].displayAs<ScoreView>().shiftNoteColumn(bar, (int)i, shift);
			}
		}
	}
}

//--------------------------------------------------------------
// \score.show with an argument (commands[1]), without the orientation of the view (see scoreViewCommand()), returns an error or ""
std::string Views::showScoreMode(const std::vector<std::string>& commands)
{
	// \score.show pianoroll takes the lowest and highest keys too (e.g. \score.show pianoroll c1 a5)
	bool pianoRollRange = (commands[1].compare("pianoroll") == 0 && commands.size() == 4);
	if (commands.size() > 2 && !pianoRollRange) {
		if (commands[1].compare("pianoroll") == 0) {
			return "\"pianoroll\" takes no arguments, or the lowest and the highest keys (e.g. c1 a5), and the orientation, \"vert\" or \"horz\"";
		}
		return "method \"show\" takes up to one argument, and the orientation of the view, \"vert\" or \"horz\"";
	}
	if (commands[1].compare("pianoroll") == 0) {
		int lowest = 21, highest = 108;
		if (pianoRollRange) {
			lowest = noteNameToMidi(commands[2]);
			highest = noteNameToMidi(commands[3]);
			if (lowest < 0) return commands[2] + ": not a note name with an octave (e.g. c1 or a5)";
			if (highest < 0) return commands[3] + ": not a note name with an octave (e.g. c1 or a5)";
			if (highest <= lowest) return "the highest key of the piano roll must be higher than its lowest key";
		}
		setPianoRollRange(lowest, highest);
	}
	if (commands[1].compare("barcount") == 0) {
		showBarCount = true;
	}
	else if (commands[1].compare("tempo") == 0) {
		showTempo = true;
	}
	else if (commands[1].compare("beat") == 0) {
		if (playing()) {
			view.beatAnimate = true;
		}
		else {
			view.setBeatAnimation = true;
		}
	}
	else if (commands[1].compare("notes") == 0) {
		setShowScore(0);
	}
	else if (commands[1].compare("pianoroll") == 0) {
		setShowScore(1);
	}
	else if (commands[1].compare("scope") == 0) {
		setShowScore(2);
	}
	else if (commands[1].compare("seq") == 0 || commands[1].compare("sequencer") == 0) {
		setShowScore(3);
	}
	else if (commands[1].compare("polygon") == 0) {
		setShowScore(4);
	}
	else {
		return "unknown argument to method \"show\"";
	}
	return "";
}

//--------------------------------------------------------------
// the methods of \score that concern only what is shown (see FrontendHost::scoreViewCommand()), with their arguments evaluated by the parser
std::string Views::scoreViewCommand(const std::vector<std::string>& commands)
{
	if (commands[0].compare("colors") == 0) {
		int rgbVal = 0;
		int itemCounter = 0;
		int colorCounter = 0;
		for (size_t i = 1; i < commands.size(); i++) {
			if (session.isNumber(commands[i])) {
				rgbVal = stoi(commands[i]);
				if (rgbVal < 0 || rgbVal > 255) {
					return "RGB values must be between 0 and 255";
				}
				switch (itemCounter) {
					case 0:
						switch (colorCounter) {
							case 0:
								scoreBackgroundColor.r = rgbVal;
								break;
							case 1:
								scoreBackgroundColor.g = rgbVal;
								break;
							case 2:
								scoreBackgroundColor.b = rgbVal;
								break;
							default:
								break;
						}
						break;
					case 1:
						for (auto it = session.sharedData.instruments.begin(); it != session.sharedData.instruments.end(); ++it) {
							it->second.displayAs<ScoreView>().setStaffColor(colorCounter, rgbVal);
							it->second.displayAs<ScoreView>().setNotesColor(colorCounter, rgbVal);
						}
						break;
					case 2:
						for (auto it = session.sharedData.instruments.begin(); it != session.sharedData.instruments.end(); ++it) {
							it->second.displayAs<ScoreView>().setActiveNotesColor(colorCounter, rgbVal);
						}
						break;
					case 3:
						switch (colorCounter) {
							case 0:
								beatColor.r = rgbVal;
								break;
							case 1:
								beatColor.g = rgbVal;
								break;
							case 2:
								beatColor.b = rgbVal;
								break;
							default:
								break;
						}
						break;
					default:
						break;
				}
				colorCounter++;
				if (colorCounter >= 3) {
					colorCounter = 0;
					itemCounter++;
				}
			}
			else {
				if (commands[i].compare("invert") == 0) {
					scoreBackgroundColor.r = 255 - scoreBackgroundColor.r;
					scoreBackgroundColor.g = 255 - scoreBackgroundColor.g;
					scoreBackgroundColor.b = 255 - scoreBackgroundColor.b;
					beatColor.r = 255 - beatColor.r;
					beatColor.g = 255 - beatColor.g;
					beatColor.b = 255 - beatColor.b;
					for (auto it = session.sharedData.instruments.begin(); it != session.sharedData.instruments.end(); ++it) {
						it->second.displayAs<ScoreView>().invertColor();
					}
				}
				else if (commands[i].compare("reset") == 0){
					scoreBackgroundColor = Colors::white;
					beatColor = Colors::paleGreen;
					for (auto it = session.sharedData.instruments.begin(); it != session.sharedData.instruments.end(); ++it) {
						it->second.displayAs<ScoreView>().setStaffColor(Colors::black);
						it->second.displayAs<ScoreView>().setNotesColor(Colors::black);
						it->second.displayAs<ScoreView>().setActiveNotesColor(Colors::red);
					}
				}
				else {
					Color color;
					if (session.colorNameMap.find(commands[i]) != session.colorNameMap.end()) {
						color = session.colorNameMap[commands[i]];
						switch (itemCounter) {
							case 0:
								scoreBackgroundColor = color;
								break;
							case 1:
								for (auto it = session.sharedData.instruments.begin(); it != session.sharedData.instruments.end(); ++it) {
									it->second.displayAs<ScoreView>().setStaffColor(color);
									it->second.displayAs<ScoreView>().setNotesColor(color);
								}
								break;
							case 2:
								for (auto it = session.sharedData.instruments.begin(); it != session.sharedData.instruments.end(); ++it) {
									it->second.displayAs<ScoreView>().setActiveNotesColor(color);
								}
								break;
							case 3:
								beatColor = color;
								break;
							default:
								break;
						}
						itemCounter++;
					}
					else {
						return commands[i] + ": unknown color";
					}
				}
			}
		}
	}

	else if (commands[0].compare("show") == 0 && commands.size() > 1) {
		// the arguments, in any order: one view of the score (notes, pianoroll, scope, seq or sequencer, polygon), with the orientation
		// it is shown in, vert or horz, as \score.view sets it, and what is shown over it, barcount, tempo, and beat
		// e.g. \score.show notes barcount tempo, \score.show seq horz, or \score.show pianoroll c1 a5 vert beat
		// they are all checked before any of them is applied, so a wrong one changes nothing
		static const std::set<std::string> scoreModes = {"notes", "pianoroll", "scope", "seq", "sequencer", "polygon"};
		static const std::set<std::string> overlays = {"barcount", "tempo", "beat"};
		auto isKeyword = [&](const std::string& arg) {
			return scoreModes.count(arg) || overlays.count(arg) || arg == "vert" || arg == "horz";
		};
		// the view with its arguments (the lowest and the highest keys of the piano roll), as showScoreMode() takes them
		std::vector<std::string> modeArgs;
		std::vector<std::string> shownOver;
		int orientation = -1;
		for (size_t i = 1; i < commands.size(); i++) {
			const std::string& arg = commands[i];
			if (scoreModes.count(arg)) {
				if (!modeArgs.empty()) return "\"show\" takes one view of the score, not both " + modeArgs[1] + " and " + arg;
				modeArgs = {"show", arg};
				// the keys of the piano roll come right after it (e.g. pianoroll c1 a5)
				if (arg == "pianoroll" && i + 1 < commands.size() && !isKeyword(commands[i+1])) {
					if (i + 2 >= commands.size() || isKeyword(commands[i+2])) {
						return "\"pianoroll\" takes no arguments, or the lowest and the highest keys (e.g. c1 a5)";
					}
					modeArgs.push_back(commands[i+1]);
					modeArgs.push_back(commands[i+2]);
					i += 2;
				}
			}
			else if (arg == "vert" || arg == "horz") {
				if (orientation >= 0) return "\"show\" takes one orientation, \"vert\" or \"horz\"";
				orientation = (arg == "vert" ? 0 : 1);
			}
			else if (overlays.count(arg)) {
				shownOver.push_back(arg);
			}
			else {
				return arg + ": unknown argument to method \"show\"";
			}
		}
		if (orientation >= 0 && modeArgs.empty()) {
			return "the orientation, \"vert\" or \"horz\", goes with a view of the score (notes, pianoroll, scope, seq, or polygon)";
		}
		// the view first, as it can still give an error (e.g. a key of the piano roll that is not a note name)
		if (!modeArgs.empty()) {
			std::string error = showScoreMode(modeArgs);
			if (!error.empty()) return error;
		}
		for (const std::string& over : shownOver) showScoreMode({"show", over});
		// in the orientation given, if it is shown in the other one (in the same orientation the score stays where it is)
		if (orientation >= 0 && orientation != scoreOrientation) swapScorePosition(orientation);
	}

	else if (commands[0].compare("show") == 0) {
		setShowScore(0);
	}

	else if (commands[0].compare("hide") == 0) {
		// barcount, tempo, and beat, in any order (e.g. \score.hide barcount tempo), checked before any of them is hidden
		for (size_t i = 1; i < commands.size(); i++) {
			if (commands[i] != "barcount" && commands[i] != "tempo" && commands[i] != "beat") {
				return commands[i] + ": unknown argument to method \"hide\", which takes barcount, tempo, and beat";
			}
		}
		bool hideAll = (commands.size() == 1);
		for (size_t i = 1; i < commands.size(); i++) {
			if (commands[i] == "barcount") showBarCount = false;
			else if (commands[i] == "tempo") showTempo = false;
		}
		// without arguments, everything is hidden, also what is shown over the score, so each of them is shown again with \score.show
		if (hideAll || std::find(commands.begin() + 1, commands.end(), "beat") != commands.end()) {
			view.beatAnimate = false;
			view.setBeatAnimation = false;
		}
		if (hideAll) {
			showBarCount = false;
			showTempo = false;
			setShowScore(-1);
		}
	}

	else if (commands[0].compare("view") == 0) {
		if (commands.size() != 2 || (commands[1] != "vert" && commands[1] != "horz")) {
			return "\\score.view takes one argument, \"vert\" or \"horz\"";
		}
		swapScorePosition(commands[1] == "vert" ? 0 : 1);
	}

	else if (commands[0].compare("beattype") == 0) {
		if (commands.size() < 2) {
			return "\"beattype\" takes a 1 or a 2 as an argument";
		}
		if (!session.isNumber(commands[1])) {
			return "\"beattype\" takes a 1 or a 2 as an argument";
		}
		int beattype = stoi(commands[1]);
		if (beattype < 1 || beattype > 2) {
			return "unknown beat vizualization type";
		}
		view.beatVizType = beattype;
	}

	else if (commands[0].compare("movex") == 0) {
		if (commands.size() < 2) {
			return "\"movex\" takes a number as an argument";
		}
		if (!session.isNumber(commands[1])) return "\"movex\" takes a number as an argument";
		int numPixels = stoi(commands[1]);
		for (auto it = session.sharedData.instruments.begin(); it != session.sharedData.instruments.end(); ++it) {
			it->second.displayAs<ScoreView>().moveScoreX(numPixels);
		}
	}

	else if (commands[0].compare("movey") == 0) {
		if (commands.size() < 2) {
			return "\"movey\" takes a number as an argument";
		}
		if (!session.isNumber(commands[1])) return "\"movey\" takes a number as an argument";
		int numPixels = stoi(commands[1]);
		for (auto it = session.sharedData.instruments.begin(); it != session.sharedData.instruments.end(); ++it) {
			it->second.displayAs<ScoreView>().moveScoreY(numPixels);
		}
	}

	else if (commands[0].compare("recenter") == 0) {
		if (commands.size() > 1) {
			return "\"recenter\" takes no arguments";
		}
		for (auto it = session.sharedData.instruments.begin(); it != session.sharedData.instruments.end(); ++it) {
			it->second.displayAs<ScoreView>().recenterScore();
		}
	}

	else if (commands[0].compare("numbars") == 0) {
		if (commands.size() < 2) {
			return "\"numbars\" takes a number as an argument";
		}
		if (!session.isNumber(commands[1])) return "\"numbars\" takes a number as an argument";
		int numBarsLocal = stoi(commands[1]);
		if (numBarsLocal < 1) {
			return "number of bars to display must be 1 or greater";
		}
		numBarsToDisplay = numBarsLocal;
		for (auto it = session.sharedData.instruments.begin(); it != session.sharedData.instruments.end(); ++it) {
			it->second.displayAs<ScoreView>().setNumBarsToDisplay(numBarsToDisplay);
		}
		// the length of the staves depends on the number of bars displayed, so set it and the note positions again
		setScoreSizes();
	}

	else if (commands[0].compare("update") == 0) {
		if (commands.size() != 2) {
			return "\"update\" takes one argument, \"onlast\" or \"immediately\"";
		}
		if (commands[1].compare("onlast") == 0) {
			scoreChangeOnLastBar = true;
		}
		else if (commands[1].compare("immediately") == 0) {
			scoreChangeOnLastBar = false;
		}
		else {
			return commands[1] + ": unknown argument to \"update\", must be onlast or immediately";
		}
	}

	return "";
}

//--------------------------------------------------------------
void Views::setShowScore(int ndx)
{
	if (ndx >= 0) {
		showScore = true;
		scoreType = ndx;
		if (ndx == 0) view.showNotes = true;
		else view.showNotes = false;
	}
	else {
		showScore = false;
		view.showNotes = false;
	}
	// the oscilloscope gets the output of the audio thread only while it is shown (see onAudioOut() and update())
	showScope = (ndx == 2);

	//switch (ndx) {
	//	case 0:
	//		sharedData.showNotes = true;
	//		showPianoRoll = false;
	//		showScope = false;
	//		showScore = true;
	//		break;
	//	case 1:
	//		sharedData.showNotes = false;
	//		showPianoRoll = true;
	//		showScope = false;
	//		showScore = true;
	//		break;
	//	case 2:
	//		sharedData.showNotes = false;
	//		showPianoRoll = false;
	//		showScope = true;
	//		showScore = true;
	//		break;
	//	default:
	//		sharedData.showNotes = false;
	//		showPianoRoll = false;
	//		showScope = false;
	//		showScore = false;
	//		break;
	//}
	if (workspace) {
		workspace->layout();
		workspace->editors[session.whichPane].setMaxCharactersPerString();
	}
}

//--------------------------------------------------------------
void Views::moveScoreWithTraceback(float prevTracebackYCoord)
{
	// move the score by as much as the traceback has grown or shrunk since its previous size
	// and not by the whole difference from the base of the traceback, which would accumulate every time
	// the number of lines changes, and would eventually push the score out of the window
	// a score shown at the top of the window in horizontal view is not reached by the traceback
	// so it is not moved, as moving it would push its upper part out of the window
	if (scoreOrientation == 1 && scoreYOffset <= 0) return;
	scoreYOffset += (belowTop() - prevTracebackYCoord);
}

void Views::resetScoreYOffset()
{
	// reset the Y offset for the score through swapScorePosition() which deals with it
	// set the existing orientation value and reset the Y coord if it's smaller than 0
	// so that they don't change
	if (scoreYOffset < 0) scoreYOffset = 0;
	// call swapScorePosition() twice to reset the score position without actually swapping its position
	// swapScorePosition() also makes the pane on the other side of the score active (e.g. with two panes side by side)
	// which the two calls can leave on the first pane, so the active pane is kept as it was (e.g. when Esc resets the traceback area)
	int activePane = session.whichPane;
	swapScorePosition(scoreOrientation);
	swapScorePosition(scoreOrientation);
	if (workspace && session.whichPane != activePane && workspace->editors.find(activePane) != workspace->editors.end()) workspace->setActivePane(activePane);
}

//--------------------------------------------------------------
void Views::setPianoRollRange(int lowestKey, int highestKey)
{
	auto isBlack = [](int note) { int pc = note % 12; return pc == 1 || pc == 3 || pc == 6 || pc == 8 || pc == 10; };
	view.pianoRollLowestKey = std::max(0, lowestKey);
	view.pianoRollHighestKey = std::min(127, highestKey);
	int numWhiteKeys = 0;
	for (int note = view.pianoRollLowestKey; note <= view.pianoRollHighestKey; note++) {
		if (!isBlack(note)) numWhiteKeys++;
	}
	view.pianoRollNumWhiteKeys = std::max(1, numWhiteKeys);
	// the keyboard goes from the start of its lowest key to the end of its highest key
	// a white key takes the whole width of a white key, and a black key the width of its lane (see pianoRollLane())
	// so a keyboard can start or end with a black key (e.g. c1 cis4), without the white key next to it
	view.pianoRollOrigin = 0;
	std::pair<float, float> lowest = pianoRollLane(view.pianoRollLowestKey);
	std::pair<float, float> highest = pianoRollLane(view.pianoRollHighestKey);
	static const int whiteIndex[12] = {0, 0, 1, 1, 2, 3, 3, 4, 4, 5, 5, 6};
	auto whiteStart = [&](int note) { return (float)((note / 12) * 7 + whiteIndex[note % 12]); };
	float start = (isBlack(view.pianoRollLowestKey) ? lowest.first : whiteStart(view.pianoRollLowestKey));
	float end = (isBlack(view.pianoRollHighestKey) ? highest.first + highest.second : whiteStart(view.pianoRollHighestKey) + 1);
	view.pianoRollOrigin = start;
	view.pianoRollLength = std::max(1.0f, end - start);
	// the keys fill the length of the keyboard, which is the height of the score in vertical view, and its width in horizontal view
	if (scoreOrientation == 0) view.pianoRollKeysHeight = scoreBackgroundHeight / view.pianoRollLength;
	else view.pianoRollKeysWidth = scoreBackgroundWidth / view.pianoRollLength;
}

//--------------------------------------------------------------
std::pair<float, float> Views::pianoRollLane(int note)
{
	// the start of every pitch class in an octave and the width of its lane, in widths of white keys
	// C to E are three white keys with five lanes, F to B four white keys with seven lanes
	auto laneInOctave = [](int pc) {
		if (pc <= 4) return std::make_pair(pc * 0.6f, 0.6f);
		return std::make_pair(3.0f + ((pc - 5) * (4.0f / 7.0f)), 4.0f / 7.0f);
	};
	// relative to the start of the keyboard (see setPianoRollRange())
	std::pair<float, float> lane = laneInOctave(note % 12);
	return std::make_pair((float)((note / 12) * 7) + lane.first - view.pianoRollOrigin, lane.second);
}

//--------------------------------------------------------------
int Views::noteNameToMidi(const std::string& name)
{
	static const std::map<char, int> pitchClasses = {{'c', 0}, {'d', 2}, {'e', 4}, {'f', 5}, {'g', 7}, {'a', 9}, {'b', 11}};
	if (name.empty() || pitchClasses.find(std::tolower(name[0])) == pitchClasses.end()) return -1;
	int pitch = pitchClasses.at(std::tolower(name[0]));
	size_t ndx = 1;
	// sharps and flats, as in LiveLily (e.g. fis, bes)
	while (ndx + 1 < name.size() && (name.compare(ndx, 2, "is") == 0 || name.compare(ndx, 2, "es") == 0)) {
		pitch += (name[ndx] == 'i' ? 1 : -1);
		ndx += 2;
	}
	std::string octave = name.substr(ndx);
	if (!session.isNumber(octave)) return -1;
	// the octaves are numbered as in scientific pitch notation, where c4 is the middle C (MIDI 60)
	int midi = (std::stoi(octave) + 1) * 12 + pitch;
	return (midi >= 0 && midi <= 127 ? midi : -1);
}

//--------------------------------------------------------------
void Views::sendBeatVizInfo(int bar)
{
	// calculate the time stamp regardless of whether we're showing the beat
	// or not in the editor, in case we have connected score parts
	// in the time of the score, so the pulse fades with the beat at the rate the score plays at
	view.beatVizTimeStamp = session.sequencer.scoreMillis();
	view.beatVizStepsPerMs = (float)BEATVIZBRIGHTNESS / ((float)session.sharedData.tempoMs[bar] / 4.0);
	view.beatVizRampStart = session.sharedData.tempoMs[bar] / 4;
	if (view.beatAnimate) {
		view.beatViz = true;
	}
	// notify all score parts of the time stamp and the beat visualization counter
	OscMessage m;
	m.setAddress("/beatinfo");
	m.addFloatArg(view.beatVizStepsPerMs);
	m.addIntArg((int)view.beatVizRampStart);
	session.sendToParts(m, false);
	m.clear();
	m.setAddress("/beat");
	m.addIntArg(session.sharedData.beatCounter);
	session.sendToParts(m, false);
	m.clear();
}

//--------------------------------------------------------------
void Views::instrumentCreated(int instNdx)
{
	Instrument& inst = session.sharedData.instruments[instNdx];
	// what is drawn of the instrument (its staff and its notes)
	inst.attachDisplay(std::make_shared<ScoreView>());
	// the width of its name, for the space of the names left of the score
	int thisInstNameWidth = instFont->width(inst.getName());
	instNameWidths[instNdx] = thisInstNameWidth;
	if (thisInstNameWidth > view.longestInstNameWidth) {
		view.longestInstNameWidth = thisInstNameWidth;
	}
	inst.displayAs<ScoreView>().setNotesFontSize(view.scoreFontSize, view.staffLinesDist);
	// a new instrument must be displayed like the existing ones, in case the score is not in its default state
	inst.displayAs<ScoreView>().setScoreOrientation(scoreOrientation);
	inst.displayAs<ScoreView>().setNumBarsToDisplay(numBarsToDisplay);
	setScoreCoords();
}

//--------------------------------------------------------------
void Views::instrumentRemoved(int instNdx)
{
	// the widths of the names, for the space of the names left of the score
	instNameWidths.clear();
	view.longestInstNameWidth = 0;
	for (auto& inst : session.sharedData.instruments) {
		int width = instFont->width(inst.second.getName());
		instNameWidths[inst.first] = width;
		view.longestInstNameWidth = std::max(view.longestInstNameWidth, width);
	}
	// the note highlights and the lines connected to the bars of the instruments
	if (workspace) workspace->instrumentRemoved(instNdx);
	setScoreCoords();
}

//--------------------------------------------------------------
void Views::layoutInstrumentBar(int instNdx, int bar)
{
	SharedData& data = session.sharedData;
	Instrument& inst = data.instruments[instNdx];
	inst.displayAs<ScoreView>().setScoreNotes(inst, bar, data.numerator[bar], data.denominator[bar], data.numBeats[bar],
			data.BPMTempi[bar], data.tempoBaseForScore[bar], data.BPMDisplayHasDot[bar], data.BPMMultiplier[bar]);
	inst.displayAs<ScoreView>().setNotePositions(bar);
}

//--------------------------------------------------------------
bool Views::isScoreVisible()
{
	return showScore;
}

//--------------------------------------------------------------
WorkspaceHost::ScorePlacement Views::scorePlacement()
{
	// at the start of the window: on the left when beside the panes (orientation 0), at the top when above or below them (1)
	bool atStart = (scoreOrientation == 0 ? scoreXOffset == 0 : scoreYOffset == 0);
	return {isScoreVisible(), scoreOrientation, atStart, scoreXOffset, scoreYOffset, scoreBackgroundWidth, scoreBackgroundHeight};
}

//--------------------------------------------------------------
// with two columns of panes and the score shown vertically (or two rows and the score shown horizontally)
// the score covers the panes of one column (or row), so when one of them becomes active, the score moves to the other side
void Views::revealActivePane()
{
	if (!showScore || workspace == nullptr) return;
	std::map<int, int>& numPanes = workspace->numPanes;
	int paneSplitOrientation = workspace->paneSplitOrientation;
	if (scoreOrientation == 0 && paneSplitOrientation == 1 && numPanes.size() == 2) {
		if ((scoreXOffset == 0 && session.whichPane < numPanes[0]) || (scoreXOffset > 0 && session.whichPane >= numPanes[0])) {
			swapScorePosition(0);
		}
	}
	if (scoreOrientation == 1 && paneSplitOrientation == 0 && numPanes.size() == 2) {
		if ((scoreYOffset == 0 && session.whichPane < numPanes[0]) || (scoreYOffset > 0 && session.whichPane >= numPanes[0])) {
			swapScorePosition(1);
		}
	}
}

//--------------------------------------------------------------
void Views::changeScoreSize(int delta)
{
	view.staffLinesDist += delta;
	if (view.staffLinesDist < 4) view.staffLinesDist = 4;
	view.scoreFontSize = (int)(35.0 * view.staffLinesDist / 10.0);
	instFontSize = instrumentNameFontSize(view.scoreFontSize);
	instFont = cv().loadFont("fonts/LiberationSerif-Regular.ttf", instFontSize);
	// as large as the font of the editor (18) at the default size of the score
	barCountFont = cv().loadFont("fonts/DroidSansMono.ttf", std::max(6, (int)std::lround(view.scoreFontSize * 18.0 / 35.0)));
	setScoreSizes();
	// the distance between the staves, and the scale a score higher than its place is drawn at, follow the new size
	calculateStaffPositions(session.getLastBarIndex(), true);
}

//--------------------------------------------------------------
int Views::scoreBesidePanesWidth()
{
	// with the score shown beside the panes (vertical view), the panes have the half of the window it doesn't take
	if (isScoreVisible() && scoreOrientation == 0) return view.middleOfScreenX;
	return -1;
}

//--------------------------------------------------------------
bool Views::scoreShown()
{
	return view.showNotes;
}

//--------------------------------------------------------------
void Views::sequencerStarted(float beatStepsPerMs, uint64_t beatRampStart)
{
	// a beat visualization turned on while the sequencer was idle starts with it
	if ((view.showNotes || scoreType == 3 || scoreType == 4) && view.setBeatAnimation) {
		view.beatViz = true;
		view.beatAnimate = true;
		view.setBeatAnimation = false;
	}
	view.beatVizStepsPerMs = beatStepsPerMs;
	view.beatVizRampStart = beatRampStart;
}

//--------------------------------------------------------------
void Views::beat(uint64_t timeStamp, float stepsPerMs, uint64_t rampStart)
{
	view.beatVizTimeStamp = timeStamp;
	view.beatVizStepsPerMs = stepsPerMs;
	view.beatVizRampStart = rampStart;
	if (view.beatAnimate) view.beatViz = true;
}

//--------------------------------------------------------------
void Views::barStarted(uint64_t timeStamp)
{
	view.pianoRollTimeStamp = timeStamp;
}

//--------------------------------------------------------------
void Views::loopChanged()
{
	// a single bar takes the first of its two places in horizontal view, or the other one when it follows a single bar while the sequencer plays
	// so that a performer sees the change (see singleBarSlots())
	if (session.sharedData.loopData[session.sharedData.loopIndex].size() == 1) {
		std::pair<int, int> slots = singleBarSlots();
		// where it was shown before it started, after a loop of more bars (see drawScore())
		if (view.comingSingleSlot >= 0 && (view.comingSingleSlot == slots.first || view.comingSingleSlot == slots.second)) {
			view.singleBarSlot = view.comingSingleSlot;
		}
		else if (view.prevLoopSingle && playing()) view.singleBarSlot = (currentSingleBarSlot() == slots.first ? slots.second : slots.first);
		else view.singleBarSlot = slots.first;
		view.prevLoopSingle = true;
	}
	else {
		view.prevLoopSingle = false;
	}
	view.comingSingleSlot = -1;
}

//--------------------------------------------------------------
std::pair<int, int> Views::singleBarSlots() const
{
	// with two bars shown, the first and the second place, with more, the second and the third, which leaves room on the left
	// for a loop of more bars to be shown before it starts
	if (numBarsToDisplay <= 1) return {0, 0};
	if (numBarsToDisplay == 2) return {0, 1};
	return {1, 2};
}

//--------------------------------------------------------------
int Views::currentSingleBarSlot() const
{
	std::pair<int, int> slots = singleBarSlots();
	// the number of bars shown may have changed since the place was set
	if (view.singleBarSlot == slots.first || view.singleBarSlot == slots.second) return view.singleBarSlot;
	return slots.first;
}

//--------------------------------------------------------------
bool Views::playing() const
{
	return session.sequencer.isThreadRunning() || externallyPlaying;
}
