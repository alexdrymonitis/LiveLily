#ifndef SCORE_CLOCK_H
#define SCORE_CLOCK_H

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <mutex>

// the time of the score, which the sequencer plays by, in microseconds
// it moves with the real time (Clock::micros()) at a rate: at 1 it is the real time, at 0.5 the score plays at half its speed
// and it can be moved forward, so that a performer the score follows can set where it is and how fast it goes (see \score.follow)
// the sequencer measures beats and notes as differences of this time, and takes the time a step is late off the next one
// so a step that comes late doesn't make the score lag, at any rate, as with the real time
// the rate is set from another thread than the one of the sequencer, so the clock is locked
class ScoreClock
{
	public:
		// the score time starts at the real time given, at a rate
		void reset(uint64_t realUs, double newRate = 1.0) {
			std::lock_guard<std::mutex> lock(mutex);
			realBase = (int64_t)realUs;
			scoreBase = (int64_t)realUs;
			rate = clampRate(newRate);
		}
		// the score time is the one given at the real time given, at a rate (e.g. when a performer starts the score, see \score.follow)
		void resetTo(uint64_t realUs, uint64_t scoreUs, double newRate = 1.0) {
			std::lock_guard<std::mutex> lock(mutex);
			realBase = (int64_t)realUs;
			scoreBase = (int64_t)scoreUs;
			rate = clampRate(newRate);
		}
		// the score time at the real time given
		uint64_t now(uint64_t realUs) {
			std::lock_guard<std::mutex> lock(mutex);
			return (uint64_t)scoreAt((int64_t)realUs);
		}
		// the real time at which the score time is (or was) the one given, at the rate it has now, e.g. for the click of a beat
		uint64_t toReal(uint64_t scoreUs) {
			std::lock_guard<std::mutex> lock(mutex);
			int64_t sinceBase = (int64_t)scoreUs - scoreBase;
			if (rate == 1.0) return (uint64_t)(realBase + sinceBase);
			return (uint64_t)(realBase + (int64_t)std::llround((double)sinceBase / rate));
		}
		// a new rate from the real time given on, from where the score is then, so the score time doesn't jump
		void setRate(double newRate, uint64_t realUs) {
			std::lock_guard<std::mutex> lock(mutex);
			rebase((int64_t)realUs);
			rate = clampRate(newRate);
		}
		double getRate() {
			std::lock_guard<std::mutex> lock(mutex);
			return rate;
		}
		// moves the score forward by some time, from the real time given (it doesn't move back, as what has played can't be taken back)
		void moveForward(uint64_t us, uint64_t realUs) {
			std::lock_guard<std::mutex> lock(mutex);
			rebase((int64_t)realUs);
			scoreBase += (int64_t)us;
		}
	private:
		// the slowest and the fastest rates, so the score neither stops nor runs away, and toReal() doesn't divide by 0
		static double clampRate(double r) { return std::clamp(r, 0.01, 100.0); }
		// at a rate of 1 the score time is the real time moved by whole microseconds, without rounding
		int64_t scoreAt(int64_t realUs) const {
			int64_t sinceBase = realUs - realBase;
			if (rate == 1.0) return scoreBase + sinceBase;
			return scoreBase + (int64_t)std::llround((double)sinceBase * rate);
		}
		// the score time and the real time of now become the base, from which the time goes on at the rate
		void rebase(int64_t realUs) {
			scoreBase = scoreAt(realUs);
			realBase = realUs;
		}
		std::mutex mutex;
		int64_t realBase = 0;
		int64_t scoreBase = 0;
		double rate = 1.0;
};

#endif
