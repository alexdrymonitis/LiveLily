#ifndef SCORE_FOLLOWER_H
#define SCORE_FOLLOWER_H

#include <algorithm>
#include <cstdint>
#include <vector>

// follows a performer through the notes of an instrument (see \score.follow), loosely: the score clock (see ScoreClock) runs at the
// tempo of the performer, and every note played that matches a note of the score sets where the score is, and how fast it goes
// it knows only the notes it expects and the notes played, with their times, so the same follower takes MIDI and audio input
class ScoreFollower
{
	public:
		// a note the performer is expected to start, at a time of the score, with its pitches (MIDI notes, all of a chord)
		// a note of a rhythm staff has no pitches, and any note played matches it
		struct Expected
		{
			int64_t scoreUs = 0;
			std::vector<int> pitches;
		};
		// what the score clock should do after a note played: move forward (when the performer is ahead), play at a rate
		// and, when the performer is behind, play slower until the score reaches a time, and then at another rate (see notePlayed())
		struct Correction
		{
			bool matched = false;
			int64_t moveForwardUs = 0;
			double rate = 1.0;
			int64_t restoreAtScoreUs = -1;
			double restoreRate = 1.0;
		};

		// whether a note an octave above or below a note expected matches it (for the audio input, whose pitch can be an octave off)
		void setOctaveTolerance(bool tolerant) { octaveTolerant = tolerant; }
		// a new performance, at the tempo of the score (a rate of 1)
		void start()
		{
			expected.clear();
			next = 0;
			hasLast = false;
			tempoRate = 1.0;
		}
		// the notes expected from now on (of the bar that starts, and of the bar after it, in case the performer is early)
		// in the time of the score, with the length of a beat, over which a performer who is behind is caught up with
		// the notes that have been matched already (e.g. those of the next bar, matched before this bar started) are not expected again
		void setExpected(const std::vector<Expected>& notes, int64_t beatUs)
		{
			expected = notes;
			beatLength = std::max<int64_t>(1, beatUs);
			next = 0;
			if (hasLast) {
				while (next < expected.size() && expected[next].scoreUs <= lastScore) next++;
			}
		}
		// a note the performer has played, with the time of the score and the real time it was played at
		// a note that matches one of the next notes expected (the one expected next, or one after it, when notes have been missed)
		// sets the tempo, from the notes matched before it, and the position: if the performer is ahead, the score moves forward to the note
		// and if behind, the score plays slower until the next note (or for a beat, if the next note is further), so that it is there with the performer
		Correction notePlayed(int pitch, int64_t scoreUs, int64_t realUs)
		{
			Correction correction;
			correction.rate = tempoRate;
			size_t found = expected.size();
			for (size_t k = next; k < expected.size() && k < next + lookAhead; k++) {
				if (matches(expected[k].pitches, pitch)) {
					found = k;
					break;
				}
			}
			// a wrong note, or one that isn't in the score (e.g. a note of a chord played after its first note), changes nothing
			if (found == expected.size()) return correction;
			correction.matched = true;
			int64_t noteScore = expected[found].scoreUs;
			// the tempo of the performer, from the time between this note and the note matched before it, in the score and in real time
			// smoothed, so that one note played a little early or late doesn't change the tempo much
			if (hasLast && noteScore > lastScore && realUs > lastReal) {
				double played = (double)(noteScore - lastScore) / (double)(realUs - lastReal);
				tempoRate = std::clamp(tempoRate + smoothing * (played - tempoRate), minRate, maxRate);
			}
			hasLast = true;
			lastScore = noteScore;
			lastReal = realUs;
			next = found + 1;
			correction.rate = tempoRate;
			int64_t ahead = noteScore - scoreUs;
			if (ahead > 0) {
				// the performer is ahead: the score moves forward to the note they play
				correction.moveForwardUs = ahead;
				return correction;
			}
			// the performer is behind (or on time): the score is further than the note they play, so it plays slower, to be at the next note
			// (or a beat after this note, if the next note is further) when they are, and then at their tempo
			int64_t behind = -ahead;
			if (behind == 0) return correction;
			int64_t span = beatLength;
			if (next < expected.size()) span = std::min(span, expected[next].scoreUs - noteScore);
			if (span <= 0) return correction;
			if (behind >= span) {
				// so far behind that the score has already passed where it should wait: it nearly stops, until the next note played
				correction.rate = tempoRate * minCatchUp;
				return correction;
			}
			correction.rate = tempoRate * std::max(minCatchUp, (double)(span - behind) / (double)span);
			correction.restoreAtScoreUs = noteScore + span;
			correction.restoreRate = tempoRate;
			return correction;
		}
		double getTempoRate() const { return tempoRate; }
		// the time of the note expected next, or -1 if none is expected
		int64_t nextExpectedTime() const { return next < expected.size() ? expected[next].scoreUs : -1; }

	private:
		// a note played (or -1, a sound without a pitch) is a note expected, which a rhythm staff (without pitches) has for any sound
		bool matches(const std::vector<int>& pitches, int pitch) const
		{
			if (pitches.empty()) return true;
			if (pitch < 0) return false;
			for (int p : pitches) {
				if (p == pitch || (octaveTolerant && (p == pitch + 12 || p == pitch - 12))) return true;
			}
			return false;
		}
		bool octaveTolerant = false;
		// how many of the notes expected are looked at, so a few missed notes don't lose the performer
		static constexpr size_t lookAhead = 4;
		// how much a note played changes the tempo, from 0 (not at all) to 1 (the tempo of the last two notes only)
		static constexpr double smoothing = 0.5;
		static constexpr double minRate = 0.25;
		static constexpr double maxRate = 4.0;
		// the slowest the score plays to wait for a performer who is behind, as a part of their tempo
		static constexpr double minCatchUp = 0.05;
		std::vector<Expected> expected;
		size_t next = 0;
		int64_t beatLength = 500000;
		bool hasLast = false;
		int64_t lastScore = 0;
		int64_t lastReal = 0;
		double tempoRate = 1.0;
};

#endif
