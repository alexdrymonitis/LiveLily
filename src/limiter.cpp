#include "limiter.h"
#include <algorithm>
#include <cmath>

//--------------------------------------------------------------
void Limiter::setup(int numChannels, int sampleRate)
{
	channels = numChannels;
	rate = sampleRate;
	lookahead = std::max(1, (int)std::lround(lookaheadSeconds * sampleRate));
	window = lookahead + 1;
	delay.assign((size_t)lookahead * channels, 0.0f);
	delayPos = 0;
	minValues.assign(window, 1.0f);
	minTimes.assign(window, 0);
	minHead = minCount = 0;
	time = 0;
	held.assign(window, 1.0f);
	heldPos = 0;
	heldSum = window;
	gain = 1.0f;
	releaseCoef = (float)(1.0 - std::exp(-1.0 / (releaseSeconds * sampleRate)));
}

//--------------------------------------------------------------
void Limiter::process(float* buffer, int numFrames, int numChannels, int sampleRate)
{
	if (numChannels <= 0 || sampleRate <= 0) return;
	if (numChannels != channels || sampleRate != rate) setup(numChannels, sampleRate);
	float* frame = buffer;
	for (int i = 0; i < numFrames; i++, frame += channels, time++) {
		// the gain this frame needs, from its loudest channel
		float peak = 0.0f;
		for (int c = 0; c < channels; c++) peak = std::max(peak, std::fabs(frame[c]));
		// (a sample that isn't a number is silenced, so that it doesn't stay in the gain)
		float needed = (std::isfinite(peak) ? (peak > ceiling ? ceiling / peak : 1.0f) : 0.0f);
		// the lowest gain over the window: the gains older than the window are left (first, so that the ring has room for this one)
		while (minCount > 0 && minTimes[minHead] <= time - window) {
			minHead = (minHead + 1) % window;
			minCount--;
		}
		// and the gains that a lower one came after can't be the lowest anymore
		while (minCount > 0 && minValues[(minHead + minCount - 1) % window] >= needed) minCount--;
		minValues[(minHead + minCount) % window] = needed;
		minTimes[(minHead + minCount) % window] = time;
		minCount++;
		float lowest = minValues[minHead];
		// averaged over the window, which goes down to it smoothly, and reaches the gain of a peak when the peak comes out of the delay
		heldSum += (double)lowest - held[heldPos];
		held[heldPos] = lowest;
		heldPos = (heldPos + 1) % window;
		// (the sum is computed again once in every window, so that its rounding errors don't add up)
		if (heldPos == 0) {
			heldSum = 0;
			for (float h : held) heldSum += h;
		}
		float target = (float)(heldSum / window);
		// the gain goes down with it at once (it is smooth already), and comes back up over the release
		if (target < gain) gain = target;
		else gain += (target - gain) * releaseCoef;
		// the sample of the lookahead before comes out of the delay, with the gain, and this one goes in
		float* delayed = delay.data() + (size_t)delayPos * channels;
		for (int c = 0; c < channels; c++) {
			float in = (std::isfinite(frame[c]) ? frame[c] : 0.0f);
			frame[c] = delayed[c] * gain;
			delayed[c] = in;
		}
		delayPos = (delayPos + 1) % lookahead;
	}
}
