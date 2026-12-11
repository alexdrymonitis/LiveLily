#ifndef LIMITER_H
#define LIMITER_H

#include <vector>

// the limiter of all that LiveLily plays: the stacks of the instruments and the objects of the Python panes (pyo), the SoundFonts
// and the click track, applied to the mix of them at the end of the audio output (see App::onAudioOut()), so that summed they
// don't go over the full scale of the outputs, before the overall volume (\score.volume)
//
// it looks ahead: the output is delayed by the lookahead (5 ms), and the gain is lowered before a peak arrives, so that no sample
// goes over the ceiling (-1 dB), and sounds under it pass untouched; it is linked, so a peak on one channel turns all of them down
// together, and the sound doesn't move to the other side; the gain comes back up over the release (100 ms)
//
// the gain a sample needs (the ceiling over its peak, across the channels) is held at its lowest over the lookahead, and averaged
// over it, so the gain goes down smoothly over the lookahead, and has reached what a peak needs when the peak comes out of the delay
class Limiter
{
	public:
		// limits an interleaved buffer in place, from the audio thread, which sets the limiter up when the sample rate or the number
		// of channels changes (its buffers are allocated only then)
		void process(float* buffer, int numFrames, int numChannels, int sampleRate);
		static constexpr float ceiling = 0.891f; // -1 dB
		static constexpr double lookaheadSeconds = 0.005;
		static constexpr double releaseSeconds = 0.1;
	private:
		void setup(int numChannels, int sampleRate);
		int channels = 0;
		int rate = 0;
		// the lookahead in samples, the delay of the output
		int lookahead = 0;
		// the window of the gains, one more than the lookahead (see process())
		int window = 0;
		// the delayed samples, interleaved, and the position in them
		std::vector<float> delay;
		int delayPos = 0;
		// the lowest gain over the window: a queue of the gains that can still be the lowest, in increasing order, with the sample
		// they belong to (a ring of the size of the window)
		std::vector<float> minValues;
		std::vector<long long> minTimes;
		int minHead = 0;
		int minCount = 0;
		long long time = 0;
		// the average of the lowest gains over the window, with their sum, and a ring of them
		std::vector<float> held;
		int heldPos = 0;
		double heldSum = 0;
		// the gain applied, which comes back up with the release
		float gain = 1.0f;
		float releaseCoef = 0.0f;
};

#endif
