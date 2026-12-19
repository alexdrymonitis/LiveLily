#include "recorder.h"

#include <chrono>
#include <cstring>
#include <filesystem>

//--------------------------------------------------------------
AudioRecorder::~AudioRecorder()
{
	stop();
}

//--------------------------------------------------------------
std::string AudioRecorder::arm(const std::string& path)
{
	if (recording.load()) return "a recording is going on, it ends when the sequencer stops (\\score.stop)";
	std::filesystem::path p(path);
	std::filesystem::path folder = p.parent_path();
	if (!folder.empty() && !std::filesystem::is_directory(folder)) return folder.string() + ": no such folder";
	armedPath = path;
	return "";
}

//--------------------------------------------------------------
std::string AudioRecorder::start(int rate, int numChannels)
{
	if (armedPath.empty() || recording.load()) return "";
	if (rate <= 0 || numChannels <= 0) return "the audio output isn't running, so there is nothing to record";
	file = std::fopen(armedPath.c_str(), "wb");
	if (file == nullptr) return armedPath + ": the file can't be written";
	recordingPath = armedPath;
	armedPath.clear();
	sampleRate = rate;
	channels = numChannels;
	samplesWritten = 0;
	dropped = 0;
	// four seconds of the output
	ring.assign((size_t)rate * numChannels * 4, 0.0f);
	writePos = 0;
	readPos = 0;
	// the header, whose sizes are written when the recording stops (see stop())
	writeHeader(0);
	writing = true;
	writer = std::thread(&AudioRecorder::writeLoop, this);
	recording = true;
	return "";
}

//--------------------------------------------------------------
void AudioRecorder::push(const float* samples, int numFrames, int numChannels)
{
	if (!recording.load(std::memory_order_acquire) || numChannels != channels) return;
	size_t count = (size_t)numFrames * numChannels;
	size_t size = ring.size();
	size_t w = writePos.load(std::memory_order_relaxed);
	size_t r = readPos.load(std::memory_order_acquire);
	// one place is left empty, so that a full ring is told apart from an empty one
	size_t free = (r + size - w - 1) % size;
	if (count > free) {
		dropped += count;
		return;
	}
	for (size_t i = 0; i < count; i++) ring[(w + i) % size] = samples[i];
	writePos.store((w + count) % size, std::memory_order_release);
}

//--------------------------------------------------------------
void AudioRecorder::writeLoop()
{
	std::vector<float> chunk;
	auto drain = [&]() {
		size_t size = ring.size();
		size_t r = readPos.load(std::memory_order_relaxed);
		size_t w = writePos.load(std::memory_order_acquire);
		size_t count = (w + size - r) % size;
		if (count == 0) return;
		chunk.resize(count);
		for (size_t i = 0; i < count; i++) chunk[i] = ring[(r + i) % size];
		readPos.store((r + count) % size, std::memory_order_release);
		std::fwrite(chunk.data(), sizeof(float), count, file);
		samplesWritten += count;
	};
	while (writing.load()) {
		drain();
		std::this_thread::sleep_for(std::chrono::milliseconds(20));
	}
	// what the audio thread gave before the recording stopped
	drain();
}

//--------------------------------------------------------------
void AudioRecorder::writeHeader(uint32_t dataBytes)
{
	// a WAV file of 32-bit floats (WAVE_FORMAT_IEEE_FLOAT), with the fact chunk that formats other than PCM have
	auto u32 = [&](uint32_t v) { std::fwrite(&v, 4, 1, file); };
	auto u16 = [&](uint16_t v) { std::fwrite(&v, 2, 1, file); };
	std::fseek(file, 0, SEEK_SET);
	std::fwrite("RIFF", 1, 4, file);
	u32(4 + (8 + 18) + (8 + 4) + (8 + dataBytes));
	std::fwrite("WAVE", 1, 4, file);
	std::fwrite("fmt ", 1, 4, file);
	u32(18);
	u16(3);
	u16((uint16_t)channels);
	u32((uint32_t)sampleRate);
	u32((uint32_t)sampleRate * channels * 4);
	u16((uint16_t)(channels * 4));
	u16(32);
	u16(0);
	std::fwrite("fact", 1, 4, file);
	u32(4);
	u32(channels > 0 ? dataBytes / (4 * channels) : 0);
	std::fwrite("data", 1, 4, file);
	u32(dataBytes);
}

//--------------------------------------------------------------
std::string AudioRecorder::stop()
{
	if (!recording.load()) return "";
	recording = false;
	writing = false;
	if (writer.joinable()) writer.join();
	uint64_t bytes = samplesWritten * 4;
	// a WAV file holds up to 4 GB
	writeHeader((uint32_t)std::min<uint64_t>(bytes, 0xFFFFFFFFull - 64));
	std::fclose(file);
	file = nullptr;
	std::string path = recordingPath;
	recordingPath.clear();
	return path;
}
