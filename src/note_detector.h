#ifndef NOTE_DETECTOR_H
#define NOTE_DETECTOR_H

#include <atomic>
#include <cstdint>
#include <mutex>
#include <thread>
#include <vector>

// a note played into the audio input, with its pitch (a MIDI note, or -1 for a sound without a clear pitch, e.g. a drum)
// and the time it started (Clock::micros()), which is the time of its onset, not of when its pitch was found
// an onset is also reported on its own (onsetOnly), as soon as it is heard, before its pitch is found
// e.g. to start the score with the first sound of a performer (see \score.play), and the note follows it, with the same time
struct DetectedNote
{
	int pitch = -1;
	uint64_t timeUs = 0;
	bool onsetOnly = false;
};

// finds the notes played into one channel of the audio input, for \score.follow: monophonic, with YIN for the pitch
// a note starts where the level rises (an onset), or, while a sound goes on, where its pitch changes and stays (a legato note)
// the samples come block by block, each with the time of its first sample
class NoteDetector
{
	public:
		// the sample rate, and the range of the notes expected (MIDI notes), which the pitches are looked for in
		void configure(double sampleRate, int lowestNote, int highestNote);
		// samples of the channel, the first of which came in at timeUs, and the notes they start, added to found
		void process(const float* samples, size_t numSamples, uint64_t timeUs, std::vector<DetectedNote>& found);

	private:
		enum class State { silent, attack, sounding };
		// one hop of samples, which started at a time
		void processHop(uint64_t hopTimeUs, std::vector<DetectedNote>& found);
		// the pitch of the last samples, as a fractional MIDI note, or -1 if they have none
		double pitchOfLastSamples();

		double sampleRate = 48000;
		size_t hopSize = 256;
		// the lags of YIN, in samples, for the highest and the lowest pitches looked for, and the samples it looks at
		size_t minLag = 20;
		size_t maxLag = 1000;
		// the last samples (two times the longest lag), and the samples of the hop being collected
		std::vector<float> history;
		std::vector<float> hop;
		uint64_t hopStartUs = 0;
		std::vector<double> differences;
		State state = State::silent;
		// the levels of the last hops, in dB, to find a rise
		std::vector<double> recentDb;
		uint64_t onsetUs = 0;
		uint64_t lastOnsetUs = 0;
		bool hasOnset = false;
		int attackHops = 0;
		double lastCandidate = -1;
		int currentNote = -1;
		int changeNote = -1;
		int changeCount = 0;
		uint64_t changeUs = 0;
		int hopCounter = 0;
};

// the audio input that \score.follow listens to: the audio thread copies one channel into a ring, without locking
// and a thread of its own finds the notes in it (see NoteDetector), which the sequencer takes (see take())
// in test mode there is no thread, and the notes are found as the samples are pushed (see configure())
class AudioNoteInput
{
	public:
		~AudioNoteInput();
		// listens to a channel (from 1) at a sample rate, for notes in a range, with a thread of its own, or without one (in test mode)
		void configure(int channel, double sampleRate, int lowestNote, int highestNote, bool threaded);
		// stops listening
		void disable();
		bool listening() const { return channel > 0; }
		// interleaved samples of the audio input, which came in at timeUs, after their last sample (called from the audio thread)
		void push(const float* interleaved, int numFrames, int numChannels, uint64_t timeUs);
		// the notes found since the last call
		std::vector<DetectedNote> take();

	private:
		void run();
		void analyse();
		std::atomic<int> channel{0};
		NoteDetector detector;
		bool isThreaded = false;
		std::thread thread;
		std::atomic<bool> running{false};
		// the ring the audio thread writes to and the thread of the input reads from, with the number of samples written and read
		std::vector<float> ring = std::vector<float>(1 << 17);
		std::atomic<uint64_t> written{0};
		uint64_t read = 0;
		// the time of the first sample of the last block pushed, and its position in the ring, for the times of the samples read
		std::atomic<uint64_t> anchorSample{0};
		std::atomic<uint64_t> anchorUs{0};
		double rate = 48000;
		std::mutex foundMutex;
		std::vector<DetectedNote> found;
};

#endif
