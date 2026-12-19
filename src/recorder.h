#pragma once

#include <atomic>
#include <cstdio>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

// \score.record "file.wav": records all that reaches the speakers (see App::onAudioOut()), from \score.play until the sequencer stops
// (\score.stop or \score.stopnow), to a WAV file of 32-bit floats
// arm() sets the file of the next playback, start() opens it when the playback starts, and stop() closes it when it ends, after which
// it is armed again only by another arm() (see Session::updateRecording())
// the audio thread gives its samples to push(), which never waits: they go to a ring buffer, which a thread of the recorder writes
// to the file, so that writing to the disk never holds up the audio
class AudioRecorder
{
	public:
		~AudioRecorder();
		// the file of the next playback, or an error
		std::string arm(const std::string& path);
		bool isArmed() const { return !armedPath.empty(); }
		const std::string& armedFile() const { return armedPath; }
		// opens the armed file and starts writing, at the sample rate and with the channels of the output, or an error
		std::string start(int sampleRate, int channels);
		bool isRecording() const { return recording.load(); }
		// writes what is left in the ring buffer, completes the header of the file, and closes it; the file it wrote, or an empty string
		std::string stop();
		// from the audio thread: the samples of a block of the output, interleaved (frames of all the channels)
		void push(const float* samples, int numFrames, int numChannels);

	private:
		void writeLoop();
		void writeHeader(uint32_t dataBytes);
		std::string armedPath;
		std::string recordingPath;
		FILE* file = nullptr;
		int sampleRate = 0;
		int channels = 0;
		uint64_t samplesWritten = 0;
		std::atomic<bool> recording{false};
		std::atomic<bool> writing{false};
		std::thread writer;
		// a ring buffer of samples, written by the audio thread and read by the writer, of a few seconds of the output
		std::vector<float> ring;
		std::atomic<size_t> writePos{0};
		std::atomic<size_t> readPos{0};
		// samples the audio thread couldn't give, if the writer fell behind (which would leave a gap in the file)
		std::atomic<uint64_t> dropped{0};
};
