// the notes played into the audio input, for \score.follow (see note_detector.h)
#include "note_detector.h"
#include <algorithm>
#include <chrono>
#include <cmath>

namespace {

// the level a sound must have to be a note, the rise of the level that is an onset, and the drop below it that is silence (in dB)
constexpr double noteLevelDb = -45.0;
constexpr double onsetRiseDb = 6.0;
constexpr double silenceBelowDb = 6.0;
// the shortest time between two onsets, so that a rough attack doesn't make two notes
constexpr uint64_t minOnsetGapUs = 60000;
// how long an onset waits for its pitch, after which the note has no pitch (e.g. a drum)
constexpr uint64_t maxPitchWaitUs = 120000;
// the threshold of YIN, below which a lag is a period of the sound
constexpr double yinThreshold = 0.15;
// how many times a changed pitch must be found in a row, while a sound goes on, to be a new note (a legato note)
constexpr int pitchChangeRepeats = 3;

double midiToHz(double midi) { return 440.0 * std::pow(2.0, (midi - 69.0) / 12.0); }
double hzToMidi(double hz) { return 69.0 + 12.0 * std::log2(hz / 440.0); }

}

//--------------------------------------------------------------
void NoteDetector::configure(double sr, int lowestNote, int highestNote)
{
	sampleRate = std::max(8000.0, sr);
	// a hop of about 5 milliseconds
	hopSize = (size_t)std::max(64.0, std::round(sampleRate * 0.00533));
	// the range of the notes, with a whole tone more on both sides, for instruments slightly out of tune
	double lowHz = midiToHz(std::max(0, lowestNote) - 2);
	double highHz = midiToHz(std::min(127, highestNote) + 2);
	maxLag = std::clamp((size_t)std::ceil(sampleRate / lowHz), (size_t)32, (size_t)4096);
	minLag = std::clamp((size_t)std::floor(sampleRate / highHz), (size_t)2, maxLag - 1);
	history.assign(maxLag * 2, 0.0f);
	differences.assign(maxLag + 1, 0.0);
	hop.clear();
	recentDb.assign(3, -120.0);
	state = State::silent;
	hasOnset = false;
	currentNote = -1;
	changeNote = -1;
	changeCount = 0;
	hopCounter = 0;
	lastCandidate = -1;
}

//--------------------------------------------------------------
void NoteDetector::process(const float* samples, size_t numSamples, uint64_t timeUs, std::vector<DetectedNote>& found)
{
	for (size_t i = 0; i < numSamples; i++) {
		if (hop.empty()) hopStartUs = timeUs + (uint64_t)((double)i * 1000000.0 / sampleRate);
		hop.push_back(samples[i]);
		if (hop.size() < hopSize) continue;
		// the hop goes into the history of the last samples, which YIN looks at
		history.erase(history.begin(), history.begin() + (long)hopSize);
		history.insert(history.end(), hop.begin(), hop.end());
		processHop(hopStartUs, found);
		hop.clear();
	}
}

//--------------------------------------------------------------
void NoteDetector::processHop(uint64_t hopTimeUs, std::vector<DetectedNote>& found)
{
	double sum = 0;
	for (float s : hop) sum += (double)s * s;
	double db = 10.0 * std::log10(sum / (double)hop.size() + 1e-12);
	double before = 0;
	for (double d : recentDb) before += d;
	before /= (double)recentDb.size();
	recentDb.erase(recentDb.begin());
	recentDb.push_back(db);
	hopCounter++;
	// an onset: the level rises over the level of a note, and well over the last hops (not right after another onset)
	if (db > noteLevelDb && db - before > onsetRiseDb && (!hasOnset || hopTimeUs - lastOnsetUs > minOnsetGapUs)) {
		state = State::attack;
		onsetUs = lastOnsetUs = hopTimeUs;
		hasOnset = true;
		// the onset right away, and the note once its pitch is found (see below)
		found.push_back({-1, onsetUs, true});
		attackHops = 0;
		lastCandidate = -1;
		changeCount = 0;
		return;
	}
	if (db < noteLevelDb - silenceBelowDb) {
		state = State::silent;
		currentNote = -1;
		changeCount = 0;
		return;
	}
	if (state == State::attack) {
		// the note is found once its pitch is the same in two hops in a row, at the time of its onset
		attackHops++;
		double pitch = pitchOfLastSamples();
		if (pitch >= 0 && lastCandidate >= 0 && std::abs(pitch - lastCandidate) < 0.5) {
			currentNote = (int)std::lround((pitch + lastCandidate) / 2.0);
			found.push_back({currentNote, onsetUs});
			state = State::sounding;
			return;
		}
		lastCandidate = pitch;
		if (hopTimeUs - onsetUs > maxPitchWaitUs) {
			// a sound without a clear pitch
			currentNote = -1;
			found.push_back({-1, onsetUs});
			state = State::sounding;
		}
		return;
	}
	// while a sound goes on, a pitch that changes and stays for a few hops is a new note, at the time it changed
	// (every other hop, which is often enough, and halves the work)
	if (state == State::sounding && hopCounter % 2 == 0) {
		double pitch = pitchOfLastSamples();
		if (pitch < 0) return;
		int note = (int)std::lround(pitch);
		if (note == currentNote || std::abs(pitch - (double)currentNote) < 0.6) {
			changeCount = 0;
			return;
		}
		if (note == changeNote && changeCount > 0) changeCount++;
		else {
			changeNote = note;
			changeCount = 1;
			changeUs = hopTimeUs;
		}
		if (changeCount >= pitchChangeRepeats) {
			currentNote = changeNote;
			found.push_back({currentNote, changeUs});
			changeCount = 0;
		}
	}
}

//--------------------------------------------------------------
double NoteDetector::pitchOfLastSamples()
{
	// YIN (de Cheveigné and Kawahara, 2002): the difference of the samples with themselves at every lag
	// normalised by its mean up to that lag, whose first dip under the threshold is the period
	const size_t window = maxLag;
	const float* x = history.data() + (history.size() - window - maxLag);
	differences[0] = 1.0;
	double running = 0;
	for (size_t lag = 1; lag <= maxLag; lag++) {
		double d = 0;
		for (size_t j = 0; j < window; j++) {
			double diff = (double)x[j] - (double)x[j + lag];
			d += diff * diff;
		}
		running += d;
		differences[lag] = (running > 0 ? d * (double)lag / running : 1.0);
	}
	size_t period = 0;
	for (size_t lag = minLag; lag <= maxLag; lag++) {
		if (differences[lag] < yinThreshold) {
			// the bottom of the dip
			while (lag + 1 <= maxLag && differences[lag + 1] < differences[lag]) lag++;
			period = lag;
			break;
		}
	}
	if (period == 0) return -1;
	// between the samples, with a parabola through the bottom of the dip and its neighbours
	double exact = (double)period;
	if (period > 1 && period < maxLag) {
		double a = differences[period - 1], b = differences[period], c = differences[period + 1];
		double denominator = a - 2.0 * b + c;
		if (denominator != 0) exact += 0.5 * (a - c) / denominator;
	}
	return hzToMidi(sampleRate / exact);
}

//--------------------------------------------------------------
AudioNoteInput::~AudioNoteInput()
{
	disable();
}

//--------------------------------------------------------------
void AudioNoteInput::configure(int ch, double sampleRate, int lowestNote, int highestNote, bool threaded)
{
	disable();
	rate = sampleRate;
	detector.configure(sampleRate, lowestNote, highestNote);
	isThreaded = threaded;
	read = written;
	{
		std::lock_guard<std::mutex> lock(foundMutex);
		found.clear();
	}
	if (threaded) {
		running = true;
		thread = std::thread([this]() { run(); });
	}
	channel = ch;
}

//--------------------------------------------------------------
void AudioNoteInput::disable()
{
	channel = 0;
	running = false;
	if (thread.joinable()) thread.join();
}

//--------------------------------------------------------------
void AudioNoteInput::push(const float* interleaved, int numFrames, int numChannels, uint64_t timeUs)
{
	int ch = channel;
	if (ch <= 0 || ch > numChannels || interleaved == nullptr) return;
	uint64_t position = written.load(std::memory_order_relaxed);
	for (int f = 0; f < numFrames; f++) ring[(position + (uint64_t)f) % ring.size()] = interleaved[(size_t)f * numChannels + (ch - 1)];
	// the block came in at timeUs, after its last sample, so its first sample came in a block earlier
	anchorSample.store(position, std::memory_order_relaxed);
	anchorUs.store(timeUs - (uint64_t)std::llround((double)numFrames * 1000000.0 / rate), std::memory_order_relaxed);
	written.store(position + (uint64_t)numFrames, std::memory_order_release);
	if (!isThreaded) analyse();
}

//--------------------------------------------------------------
std::vector<DetectedNote> AudioNoteInput::take()
{
	std::lock_guard<std::mutex> lock(foundMutex);
	std::vector<DetectedNote> taken;
	taken.swap(found);
	return taken;
}

//--------------------------------------------------------------
void AudioNoteInput::run()
{
	while (running) {
		analyse();
		std::this_thread::sleep_for(std::chrono::milliseconds(2));
	}
}

//--------------------------------------------------------------
void AudioNoteInput::analyse()
{
	uint64_t end = written.load(std::memory_order_acquire);
	// samples that the audio thread has overwritten before they were read are skipped
	if (end - read > ring.size()) read = end - ring.size();
	if (end == read) return;
	// the time of the first sample read, from the time of the last block pushed
	int64_t sinceAnchor = (int64_t)read - (int64_t)anchorSample.load(std::memory_order_relaxed);
	uint64_t timeUs = (uint64_t)((int64_t)anchorUs.load(std::memory_order_relaxed) + (int64_t)std::llround((double)sinceAnchor * 1000000.0 / rate));
	std::vector<float> samples;
	samples.reserve((size_t)(end - read));
	for (uint64_t i = read; i < end; i++) samples.push_back(ring[i % ring.size()]);
	read = end;
	std::vector<DetectedNote> notes;
	detector.process(samples.data(), samples.size(), timeUs, notes);
	if (notes.empty()) return;
	std::lock_guard<std::mutex> lock(foundMutex);
	found.insert(found.end(), notes.begin(), notes.end());
}
