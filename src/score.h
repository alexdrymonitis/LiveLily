#ifndef SCORE_H
#define SCORE_H

#include "canvas.h"
#include "smufl.h"
#include "color.h"
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#define EXTRALINECOEFF 0.7
#define BEAMDISTCOEFF 0.75
#define MINDUR 256

class Staff
{
	public:
		Staff();
		void setID(int id);
		void setGroup(int id);
		void setClef(int bar, int clefIdx);
		int getClef(int bar);
		void setRhythm(bool isRhythm);
		void setSize(int fontSize, float staffLinesDist);
		void setMeter(int bar, int numer, int denom);
		std::pair<int, int> getMeter(int bar);
		void setTempo(int bar, int BPMTempo, int beatAtValue, bool hasDot);
		void drawTempoMark(int bar, float x, float y);
		void setOrientation(int orientation);
		void setNumBarsToDisplay(int numBars);
		float getXCoef();
		float getXStartOffset();
		void setCoords(float xLen, float dist);
		float getXLength();
		float getClefXOffset();
		float getMeterXOffset();
		void moveScoreX(int numPixels);
		void moveScoreY(int numPixels);
		void recenterScore();
		// the signs of the loop (its repeat signs, or the end of the score) are those of the bar that plays (isLoopStart, isLoopEnd, isScoreEnd)
		// unless the place of the bar in the loop is given (barOfLoop, of loopLength bars), as in horizontal view, which shows more bars:
		// then the first bar of the loop has the repeat sign of its start, and its last bar that of its end, or the end of the score
		// (and a place past the end of the loop, barOfLoop == loopLength, has neither)
		void drawStaff(int loopIndex, float xStartPnt, float yStartPnt, float yOffset, bool drawClef,
				bool drawMeter, bool drawLoopStartEnd, bool drawTempo, int barOfLoop = -1, int loopLength = 0);
		// a staff before any bar is defined (see Views::drawEmptyStaves()): its lines, its clef (the percussion clef of a rhythm staff
		// and otherwise the G clef, which a bar starts with), and the common time signature (4/4, which a bar starts with), without notes
		void drawEmptyStaff(float xStartPnt, float yStartPnt, float yOffset);
		void drawLoopStart(int loopIndex, float xStart, float yStartPnt, float yOffset, bool afterClef, bool afterMeter);
		void drawLoopEnd(int loopIndex, float xEnd, float yStartPnt, float yOffset);
		void drawScoreEnd(int loopIndex, float xEnd, float yStartPnt, float yOffset);
		// whether the end of the score is drawn at the end of the bar, at its place in its loop (see drawStaff())
		bool showsScoreEnd(int barOfLoop, int loopLength) const;
		// the end of the score between two staves of a group, from y1 to y2, along the line that connects them (see Views::drawScore())
		void drawScoreEndJoint(float xEnd, float y1, float y2);
		void drawThickLine(float x1, float y1, float x2, float y2, float width);
		bool isLoopStart;
		bool isLoopEnd;
		bool isScoreEnd;
		Color staffColor;
	private:
		int objID;
		int groupID;
		float xLength;
		float xCoef; // multiplied by X coordinates, based on how many bars are displayed in horizontal view
		float yAnchor[2];
		float yAnchorRecenter[2];
		float yDist;
		float clefLength;
		float meterLength;
		int scoreOrientation;
		std::map<int, int> numerator;
		std::map<int, int> denominator;
		std::map<int, int> BPMTempi;
		std::map<int, int> tempoBase;
		// half note, quarter note, eighth note, sixteenth note, thirty-second note, sixty-fourth note
		// the notes of the tempo, from the whole note to the 64th
		std::string BPMDisplayNotes[7] = {Smufl::metNoteWhole, Smufl::metNoteHalfUp, Smufl::metNoteQuarterUp, Smufl::metNote8thUp,
			Smufl::metNote16thUp, Smufl::metNote32ndUp, Smufl::metNote64thUp};
		std::map<int, bool> BPMDisplayDots;
		std::map<int, int> meterIndex;
		int lineWidth;
		float staffDist;
		float noteWidth;
		float xStartOffset;
		float yStartOffset;
		// G, F, C clefs
		// treble, bass, and alto clefs
		std::string clefSyms[3] = {Smufl::gClef, Smufl::fClef, Smufl::cClef};
		// common time and cut time
		std::string meterSyms[2] = {Smufl::timeSigCommon, Smufl::timeSigCutCommon};
		std::map<int, int> clefIndex;
		int fontSize;
		bool rhythm; // for rhythmic instruments
		std::shared_ptr<Font> notationFont = noFont();
		std::shared_ptr<Font> BPMDisplayFont = noFont();
};


class Notes
{
	public:
		Notes();
		void setID(int id);
		float getDist(int bar);
		void setRhythm(bool isRhythm);
		void setFontSize(int fontSize, float staffLinesDist);
		void setNumBarsToDisplay(int numBars);
		void setXCoef(float coef);
		void setCoords(float xLen, float staffLinesDist, int fontSize);
		void setLength(int bar, int numBeats);
		void setNumBeats(int bar, int numBeats);
		float getMaxYPos(int bar);
		float getMinYPos(int bar);
		float getMinVsAnchor(int bar);
		float getNoteWidth();
		float getNoteHeight();
		void setClef(int bar, int clefIdx);
		void setOrientation(int orientation);
		// x noteheads for all the notes of the instrument (see \instname.xnote), apart from harmonics, which have diamond noteheads
		void setXNoteheads(bool x) { xNoteheads = x; }
		void setAnimation(bool anim);
		void setActiveNote(int note);
		// whether the notes that play are highlighted (see \score.animation), the note that plays, and the color it is highlighted in
		// for the views that highlight the same notes (see Views::drawSequencer())
		bool isAnimated() const { return animate; }
		int activeNote() const { return whichNote; }
		Color activeColor() const { return activeNotesColor; }
		void setMute(bool muteState);
		// instruments merged to one staff (see \merge) are voices, as in LilyPond: odd voices have their stems up and even voices down
		// voice is from 1, and with numVoices 1 the stems are placed as usual
		void setVoice(int voice, int numVoices);
		int getVoice() { return voiceNum; }
		int getForcedStemDir() { return forcedStemDir; }
		// the notes (and chords and rests) of a bar, for laying out the voices of a staff (see Views::applyMergeLayout())
		struct NoteColumn {
			float x;                 // the X coordinate of the column, which is the same for the notes of all voices that start together
			bool rest;
			std::vector<float> headsY; // the Y coordinates of its note heads
			int headType;            // 1 for whole, 2 for half, 4 for filled note heads
			unsigned dots;
		};
		std::vector<NoteColumn> getColumns(int bar);
		// moves the notes of a column on the X axis, so that the note heads of voices don't collide
		void shiftColumn(int bar, int noteNdx, float dx);
		void setMeter(int bar, int numer, int denom, int numBeats);
		void setAccidentalsOffsetCoef(float coef);
		void setNotes(int bar,
				std::vector<std::vector<int>> notes,
				std::vector<std::vector<int>> accidentals,
				std::vector<std::vector<int>> naturalsNotWritten,
				std::vector<std::vector<int>> octaves,
				std::vector<int> ottavas,
				std::vector<int> durs,
				std::vector<int> dotNdxs,
				std::vector<unsigned> dotsCntr,
				std::vector<int> gliss,
				std::vector<std::vector<int>> harmonics,
				std::vector<std::vector<int>>articul,
				std::vector<int> dyns,
				std::vector<int> dynIdx,
				std::vector<int> dynRampStart,
				std::vector<int> dynRampEnd,
				std::vector<int> dynRampDir,
				std::vector<std::pair<int, int>> slurIndexes,
				std::vector<int> tieNdxs,
				bool isWholeBarSlurred,
				std::map<int, std::pair<int, int>> tupletRatios,
				std::map<int, std::pair<unsigned, unsigned>> tupletStartStop,
				std::vector<std::string> texts,
				std::vector<std::vector<int>> textIndexes,
				int BPMMult);
		void changeNotesBasedOnClef(int bar);
		void correctDynamics(int bar, std::vector<int> dyns);
		void setNotePositions(int bar);
		float getXLength();
		void storeTupletCoords(int bar);
		void storeArticulationsCoords(int bar);
		void storeSlurCoords(int bar);
		void storeOttavaCoords(int bar);
		void storeTextCoords(int bar);
		void storeDynamicsCoords(int bar);
		// sets the base and edge notes of a chord and the X coords of its notes, for a stem direction
		void layoutChordNotes(int bar, int i, float x, int stemDir);
		// the lowest point of a note, including the lower half of its note heads, its accidentals, and its tie
		float lowestPointOfNote(int bar, int noteNdx, bool includeTie);
		void storeMinMaxY(int bar);
		void deleteBar(int bar);
		void insertNaturalSigns(int bar, int loopNdx, std::vector<int> *v);
		std::pair<int, int> isBarLinked(int bar);
		void moveScoreX(int numPixels);
		void moveScoreY(int numPixels);
		void recenterScore();
		// nextBar is the bar that is played after this one (the same bar if it plays alone), or -1 if it is not known
		// glissandi, ties, slurs, and crescendi or diminuendi at the end of the bar go towards its first notes
		void drawNotes(int bar, int loopNdx, std::vector<int> *v, float xStartPnt, float yStartPnt,
				float yOffset, bool animation, float xCoef, int nextBar = -1);
		// whether a crescendo or diminuendo is left open at the end of a bar, so it is drawn to the end of the bar
		void setDynamicsRampOpenAtEnd(int bar, bool open);
		void drawThickLine(float x1, float y1, float x2, float y2);
		int drawRest(int bar, int restDur, float x, float yStartPnt, Color color, float yOffset);
		// the notes that are clusters (see \cluster), which are drawn as LilyPond draws them (see drawClusters())
		void setClusters(int bar, const std::vector<bool>& isCluster);
		// the beams written with square brackets, as the first and the last note of each, which take the place of the beams by
		// the beats that share notes with them (see setNotePositions())
		void setManualBeams(int bar, const std::vector<std::pair<int, int>>& beams);
		// the groups of notes the score beams in a bar, as their first and last notes, once the bar is laid out (for the tests)
		std::vector<std::vector<int>> beamGroups(int bar) const
		{
			auto groups = beamsIndexes.find(bar);
			return (groups != beamsIndexes.end() ? groups->second : std::vector<std::vector<int>>());
		}
		std::map<int, std::vector<std::pair<int, int>>> manualBeams;
		bool isClusterNote(int bar, unsigned noteNdx);
		void drawClusters(int bar, float xStartPnt, float yStartPnt, float yOffset, float xCoef, bool animation);
		std::map<int, std::vector<bool>> clusters;
		void drawAccidentals(int bar, float xStartPnt, float yStartPnt, float yOffset, float xCoef);
		// whether an accidental index (see accSyms) is drawn (not -1 for no accidental, or 9 for an accidental that is not repeated)
		bool isDrawnAccidental(int ndx);
		// the symbol of the font that has the size of an accidental, the flat for quarter tone flats and the sharp for quarter tone sharps
		const std::string& accidentalSizeSym(int ndx);
		// draws an accidental with its baseline at y, ending at the same point as its symbol from the font would end, drawn at x
		void drawAccidental(int ndx, float x, float y);
		// how far left of the center of its notehead an accidental starts
		float accidentalOffset(int ndx);
		float accidentalWidth(int ndx);
		void drawGlissandi(int bar, float xStartPnt, float yStartPnt, float yOffset, float xCoef, int nextBar);
		void drawTuplets(int bar, float xStartPnt, float yStartPnt, float yOffset, float xCoef);
		void drawArticulations(int bar, float xStartPnt, float yStartPnt, float yOffset, float xCoef);
		void drawOttavas(int bar, float xStartPnt, float yStartPnt, float yOffset, float xCoef);
		void drawOttavaLine(int bar, unsigned startNdx, unsigned endNdx, float xStartPnt, float yStartPnt, float yOffset, float xCoef);
		void drawText(int bar, float xStartPnt, float yStartPnt, float yOffset, float xCoef);
		void drawSlurs(int bar, int loopNdx, float xStartPnt, float yStartPnt, float yOffset, float xCoef, int nextBar);
		void drawTies(int thisBar, int loopNdx, float xStartPnt, float yStartPnt, float yOffset, float xCoef);
		void drawTie(int thisBar, unsigned i, unsigned j, float xStartPnt, float yStartPnt, float yOffset, float xCoef, int stemDirCoef);
		void drawDynamics(int bar, float xStartPnt, float yStartPnt, float yOffset, float xCoef);
		void printVector(std::vector<int> v);
		void printVector(std::vector<std::string> v);
		void printVector(std::vector<float> v);
		bool mute;
		int voiceNum = 1;
		int forcedStemDir = 0; // 1 up, -1 down, 0 set by the position of the notes
		Color notesColor;
		Color activeNotesColor;
	private:
		int objID;
		bool rhythm;
		std::vector<int> allBars;
		std::map<int, std::vector<std::vector<int>>> allNotes;
		std::map<int, std::vector<int>> actualDurs;
		std::map<int, std::vector<int>> hasStem;
		// base and edge indexes of Y coords for chords
		// base is the bottom note with a stem up and edge is the top one
		// and vice verse with a stem down
		std::map<int, std::vector<int>> allChordsBaseIndexes;
		std::map<int, std::vector<int>> allChordsEdgeIndexes;
		std::map<int, std::vector<std::vector<int>>> allAccidentals;
		std::map<int, std::vector<std::vector<int>>> naturalSignsNotWritten;
		std::map<int, std::vector<std::vector<int>>> allOctaves;
		std::map<int, std::vector<int>> allOttavas;
		std::map<int, std::vector<int>> allGlissandi;
		// the notes of every bar that are harmonics, every note of every chord, drawn with diamond noteheads (1), or not (0)
		std::map<int, std::vector<std::vector<int>>> allHarmonics;
		std::map<int, std::vector<std::vector<int>>> allArticulations;
		//std::map<int, std::vector<int>> slurBeginnings;
		//std::map<int, std::vector<int>> slurEndings;
		std::map<int, std::vector<std::pair<int, int>>> slurIndexes;
		std::map<int, std::vector<float>> slurStartX;
		std::map<int, std::vector<float>> slurStopX;
		std::map<int, std::vector<float>> slurStartY;
		std::map<int, std::vector<float>> slurStopY;
		std::map<int, std::vector<float>> slurMiddleX1;
		std::map<int, std::vector<float>> slurMiddleY1;
		std::map<int, std::vector<float>> slurMiddleX2;
		std::map<int, std::vector<float>> slurMiddleY2;
		std::map<int, std::vector<std::pair<int, int>>> slurLinks;
		// a slur that starts or ends with a chord, inside a bar, is a curve for every note of its first chord (or its first note)
		// each to a note of its last chord (see storeChordSlurs()): its start, its two control points, and its end, relative to the staff
		struct SlurCurve {
			float x0, y0, x1, y1, x2, y2, x3, y3;
		};
		std::map<int, std::vector<SlurCurve>> chordSlurCurves;
		// the slurs of a bar that are drawn as such curves, instead of one curve around the notes
		std::map<int, std::vector<bool>> isChordSlur;
		void storeChordSlurs(int bar);
		std::map<int, std::vector<int>> tieIndexes;
		// how far a tie starts from the center of the note head, and ends from the center of the next note head
		float tieXOffset();
		// how far from the center of the note head a tie starts on the Y axis
		float tieYOffset();
		// how far from the center of the note head a slur starts and ends on the Y axis, when it is on the side of the note head
		// which is a bit further than a tie, as in LilyPond, so that a tie and a slur on the same note don't collide
		float slurYOffset();
		std::map<int, bool> isWholeSlurred;
		// the std::map below is queried when creating loops, to determine whether a bar can be included in a loop
		// if a bar is linked to another bar due to slurs, glissandi, or (de)crescendi spanning over more than one bar
		// then it will not be able to include this bar in a loop
		std::map<int, std::pair<int, int>> isLinked;
		std::map<int, std::map<int, std::pair<int, int>>> tupRatios;
		std::map<int, std::map<int, std::pair<unsigned, unsigned>>> tupStartStop;
		std::map<int, std::map<int, std::vector<float>>> tupXCoords;
		std::map<int, std::map<int, std::vector<float>>> tupYCoords;
		std::map<int, std::map<int, int>> tupDirs;
		std::map<int, std::vector<int>> stemDirections;
		std::map<int, std::vector<int>> grouppedStemDirs;
		std::map<int, std::vector<int>> grouppedStemDirsCoeff;
		std::map<int, std::vector<int>> durations;
		std::map<int, std::vector<int>> dotIndexes;
		std::map<int, std::vector<unsigned>> dotsCounter;
		std::map<int, std::vector<int>> dynamics;
		std::map<int, std::vector<int>> dynamicsIndexes;
		std::map<int, std::vector<int>> dynamicsRampStart;
		std::map<int, std::vector<int>> dynamicsRampEnd;
		std::map<int, std::vector<std::vector<int>>> numExtraLines;
		std::map<int, std::vector<std::vector<int>>> extraLinesYPos;
		std::map<int, std::vector<std::vector<int>>> extraLinesDir;
		std::map<int, std::vector<std::vector<int>>> hasExtraLines;
		std::map<int, std::vector<int>> numNotesWithBeams;
		std::map<int, std::vector<std::vector<int>>> beamsIndexes;
		std::map<int, std::vector<int>> numTails;
		std::map<int, std::vector<int>> isNoteGroupped;
		std::map<int, std::vector<int>> hasRests;
		std::map<int, std::vector<int>> maxNumLines;
		std::map<int, std::vector<float>> startPnts;
		std::map<int, std::vector<std::vector<float>>> allNoteCoordsX;
		std::map<int, std::vector<std::vector<bool>>> allNoteShiftX;
		std::map<int, std::vector<float>> allNoteCoordsXOffset;
		std::map<int, std::vector<float>> allChordsChangeXCoef;
		std::map<int, std::vector<std::vector<float>>> allNoteHeadCoordsY;
		std::map<int, std::vector<float>> noteXCoords; // the X coord of each note (or chord) before its notes are shifted
		std::map<int, std::vector<float>> allNoteStemCoordsY;
		// two std::vectors to hold the maximum and minimum Y coordinates of each (group of) note(s)
		std::map<int, std::vector<float>> allNotesMaxYPos;
		std::map<int, std::vector<float>> allNotesMinYPos;
		// a std::vector to hold number of octaves offset, in case a note is drawn to high or too low
		std::map<int, std::vector<int>> numOctavesOffset;
		std::map<int, std::vector<float>> allOttavasYCoords;
		std::map<int, std::vector<int>> allOttavasChangedAt;
		std::map<int, std::vector<std::string>> allTexts;
		std::map<int, std::vector<std::vector<int>>> allTextsIndexes;
		std::map<int, std::vector<float>> allTextsXCoords;
		std::map<int, std::vector<std::vector<float>>> allTextsYCoords;
		std::map<int, std::vector<int>> numBeams;
		std::map<int, std::vector<std::vector<float>>> beamYCoords1;
		std::map<int, std::vector<std::vector<float>>> beamYCoords2;
		std::map<int, std::vector<float>> dynsXCoords;
		std::map<int, std::vector<float>> dynsYCoords;
		std::map<int, std::vector<float>> dynsRampStartXCoords;
		std::map<int, std::vector<float>> dynsRampStartYCoords;
		std::map<int, std::vector<float>> dynsRampEndXCoords;
		std::map<int, std::vector<float>> dynsRampEndYCoords;
		std::map<int, std::vector<int>> dynamicsRampDir;
		std::map<int, std::vector<float>> articulXPos;
		std::map<int, std::vector<std::vector<float>>> articulYPos;
		std::map<int, float> maxYCoord;
		std::map<int, float> minYCoord;
		std::map<int, int> BPMMultiplier;
		float xCoef; // multiplied by X coordinates, based on how many bars are displayed in horizontal view
		float xStartOffset;
		float yStartOffset;
		// a std::map of xOffsets so that these can be queried for other bars than the one currently drawn
		// this is useful when drawing items that span over more than one bar, like slurs etc.
		std::map<int, float> xOffsets;
		float yStartPntRecenter[2];
		float xLength;
		std::map<int, bool> dynamicsRampOpenAtEnd;
		int scoreOrientation;
		std::map<int, float> distBetweenBeats;
		std::map<int, bool> tacet;
		std::shared_ptr<Font> notationFont = noFont();
		std::shared_ptr<Font> textFont = noFont();
		// whole note, half note (without stem), filled note, tail for upward stem, tail for downward stem
		std::string notesSyms[5] = {Smufl::noteheadWhole, Smufl::noteheadHalf, Smufl::noteheadBlack, Smufl::flag8thUp, Smufl::flag8thDown};
		// the noteheads of an instrument with x noteheads (see setXNoteheads()), and of harmonics (see \harmonic), whole, half, and black
		std::string xNoteheadSyms[3] = {Smufl::noteheadXWhole, Smufl::noteheadXHalf, Smufl::noteheadXBlack};
		std::string diamondNoteheadSyms[3] = {Smufl::noteheadDiamondWhole, Smufl::noteheadDiamondHalf, Smufl::noteheadDiamondBlack};
		bool xNoteheads = false;
		// double flat, 1.5 flat, flat, half flat, natural, half sharp, sharp, 1.5 sharp, double sharp
		// with the quarter tones of Stein and Zimmermann
		// index 9 is for a note whose accidental is not drawn, as an earlier note in the bar has the same accidental
		std::string accSyms[9] = {Smufl::accidentalDoubleFlat, Smufl::accidentalThreeQuarterTonesFlatZimmermann, Smufl::accidentalFlat,
			Smufl::accidentalQuarterToneFlatStein, Smufl::accidentalNatural, Smufl::accidentalQuarterToneSharpStein, Smufl::accidentalSharp,
			Smufl::accidentalThreeQuarterTonesSharpStein, Smufl::accidentalDoubleSharp};
		// whole, quarter, eighth, 16th, 32nd, and 64th (the half rest is restHalf, see drawRest())
		std::string restsSyms[6] = {Smufl::restWhole, Smufl::restQuarter, Smufl::rest8th, Smufl::rest16th, Smufl::rest32nd, Smufl::rest64th};
		// ppp, pp, p, mp, mf, f, ff, fff
		std::string dynSyms[8] = {Smufl::dynamicPPP, Smufl::dynamicPP, Smufl::dynamicPiano, Smufl::dynamicMP, Smufl::dynamicMF,
			Smufl::dynamicForte, Smufl::dynamicFF, Smufl::dynamicFFF};
		// the glyph of an articulation (1 marcato, 2 trill, 3 tenuto, 4 staccatissimo, 5 accent, 6 staccato, 7 portando)
		// above or below the note (the trill is always above, see storeArticulationsCoords())
		static const std::string& articulationGlyph(int articulation, bool below);
		std::string octaveSyms[3] = {"", Smufl::ottava, Smufl::quindicesima};
		int baseDurations[7] = {4, 8, 16, 32, 64, 128, 256};
		// arrays to hold the widths and heights of std::strings
		// since these can be called from a threaded class and calling stringWidth() won't work
		float dynSymsWidths[8];
		float dynSymsHeights[8];
		float restsSymsWidths[6];
		float restsSymsHeights[6];
		float noteWidth;
		float noteHeight;
		float middleOfStaff;
		float stemHeight;
		int beamIndexCounter;
		int beamIndexCounter2;
		int lineWidth; // the width of the lines of the app (see Canvas::lineWidth), to give the correct offset to stems and connecting lines
		int beamsLineWidth;
		float staffDist;
		int fontSize;
		std::map<int, int> clefIndex;
		float restYOffset;
		float halfStaffDist;
		float accidentalsOffsetCoef;
		std::map<int, int> denominator;
		std::map<int, int> numerator;
		std::map<int, int> beats;
		bool animate;
		int whichNote;
};

#endif
