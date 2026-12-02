#include <algorithm>
#include <fluidsynth.h>
#include "soundfont.h"

/********************* SoundFontPlayer class *********************/
//--------------------------------------------------------------
SoundFontPlayer::~SoundFontPlayer()
{
	// the audio output of LiveLily, which renders the synthesizer, is closed before this (see Session::audioStream)
	ready = false;
	if (synth) delete_fluid_synth((fluid_synth_t*)synth);
	if (settings) delete_fluid_settings((fluid_settings_t*)settings);
}

//--------------------------------------------------------------
std::string SoundFontPlayer::start(int sampleRate)
{
	if (synth) return "";
	settings = new_fluid_settings();
	if (!settings) return "could not start the SoundFont synthesizer";
	// enough channels for many instruments, every instrument gets its own (the number must be a multiple of 16)
	fluid_settings_setint((fluid_settings_t*)settings, "synth.midi-channels", numChannels);
	// the sample rate of the audio output of LiveLily, which renders the synthesizer (see render()), as it runs, if it is known
	if (outputRate > 0) sampleRate = outputRate;
	if (sampleRate > 0) fluid_settings_setnum((fluid_settings_t*)settings, "synth.sample-rate", (double)sampleRate);
	synth = new_fluid_synth((fluid_settings_t*)settings);
	if (!synth) {
		delete_fluid_settings((fluid_settings_t*)settings);
		settings = nullptr;
		return "could not start the SoundFont synthesizer";
	}
	double rate = 0;
	fluid_settings_getnum((fluid_settings_t*)settings, "synth.sample-rate", &rate);
	synthRate = (int)rate;
	left.assign(maxFrames, 0.0f);
	right.assign(maxFrames, 0.0f);
	ready = true;
	return "";
}

//--------------------------------------------------------------
void SoundFontPlayer::render(float* out, int numFrames, int numChannels)
{
	if (!ready || numChannels < 1) return;
	// a note or a SoundFont being loaded holds the synthesizer for a moment, which is waited for
	// but while it is made again (see setSampleRate(), which sets ready to false), this buffer is silent, so that the audio thread doesn't wait
	std::unique_lock<std::mutex> lock(synthMutex, std::try_to_lock);
	if (!lock.owns_lock()) {
		if (!ready) return;
		lock.lock();
		if (!ready) return;
	}
	fluid_synth_t* fluidSynth = (fluid_synth_t*)synth;
	for (int done = 0; done < numFrames; done += maxFrames) {
		int frames = std::min(maxFrames, numFrames - done);
		fluid_synth_write_float(fluidSynth, frames, left.data(), 0, 1, right.data(), 0, 1);
		float* frame = out + (size_t)done * numChannels;
		for (int i = 0; i < frames; i++, frame += numChannels) {
			if (numChannels >= 2) {
				frame[0] += left[i];
				frame[1] += right[i];
			}
			else {
				frame[0] += 0.5f * (left[i] + right[i]);
			}
		}
	}
}

//--------------------------------------------------------------
void SoundFontPlayer::setSampleRate(int sampleRate)
{
	if (sampleRate <= 0) return;
	std::lock_guard<std::mutex> channels(channelMutex);
	outputRate = sampleRate;
	if (!synth || sampleRate == synthRate) return;
	// the audio thread plays silence from now (see render()), and the synthesizer is made again at the new rate
	ready = false;
	std::lock_guard<std::mutex> lock(synthMutex);
	delete_fluid_synth((fluid_synth_t*)synth);
	fluid_settings_setnum((fluid_settings_t*)settings, "synth.sample-rate", (double)sampleRate);
	synth = new_fluid_synth((fluid_settings_t*)settings);
	if (!synth) return;
	synthRate = sampleRate;
	// its SoundFonts, loaded in the order they were (their ids change), and the programs of the channels of the instruments and their voices
	std::map<int, std::string> pathsById;
	for (const auto& loaded : soundFontIds) pathsById[loaded.second] = loaded.first;
	std::map<int, int> newIds;
	for (const auto& loaded : pathsById) {
		int id = fluid_synth_sfload((fluid_synth_t*)synth, loaded.second.c_str(), 0);
		newIds[loaded.first] = id;
		soundFontIds[loaded.second] = id;
	}
	for (auto& program : channelPrograms) {
		program.second.soundFontId = newIds[program.second.soundFontId];
		selectProgram(program.first, program.second);
		auto voicesIt = voiceChannels.find(program.first);
		if (voicesIt != voiceChannels.end()) {
			for (int voice : voicesIt->second) selectProgram(voice, program.second);
		}
	}
	ready = true;
}

//--------------------------------------------------------------
std::string SoundFontPlayer::assign(const std::string& path, int bank, int preset, int& channel, int sampleRate)
{
	std::string error;
	{
		std::lock_guard<std::mutex> lock(synthMutex);
		error = start(sampleRate);
	}
	if (!error.empty()) return error;
	int soundFontId;
	auto it = soundFontIds.find(path);
	if (it != soundFontIds.end()) {
		soundFontId = it->second;
	}
	else {
		if (!fluid_is_soundfont(path.c_str())) return path + " is not a SoundFont file, or it doesn't exist";
		// the last argument is 0, as the presets are selected below, per channel
		std::lock_guard<std::mutex> lock(synthMutex);
		soundFontId = fluid_synth_sfload((fluid_synth_t*)synth, path.c_str(), 0);
		if (soundFontId == FLUID_FAILED) return "could not load SoundFont " + path;
		soundFontIds[path] = soundFontId;
	}
	std::lock_guard<std::mutex> lock(channelMutex);
	if (channel < 0) {
		if (nextChannel >= numChannels) return "no more channels for SoundFonts, the maximum is " + std::to_string(numChannels) + " instruments";
		channel = nextChannel++;
	}
	ChannelProgram program = {soundFontId, bank, preset};
	// channelMutex is locked before synthMutex, here and in setSampleRate() and voiceChannel(), so that they never wait for each other
	std::lock_guard<std::mutex> synthLock(synthMutex);
	if (!selectProgram(channel, program)) {
		return "SoundFont " + path + " has no preset " + std::to_string(preset) + " in bank " + std::to_string(bank);
	}
	channelPrograms[channel] = program;
	// the voices of the instrument play the new preset too
	auto voicesIt = voiceChannels.find(channel);
	if (voicesIt != voiceChannels.end()) {
		for (int voice : voicesIt->second) selectProgram(voice, program);
	}
	return "";
}

//--------------------------------------------------------------
bool SoundFontPlayer::selectProgram(int channel, const ChannelProgram& program)
{
	// with synthMutex locked by the caller
	if (fluid_synth_program_select((fluid_synth_t*)synth, channel, program.soundFontId, program.bank, program.preset) == FLUID_FAILED) {
		return false;
	}
	// LiveLily sends glissandi and quarter tones as pitch bends over 12 semitones up and down, but SoundFonts bend 2 semitones by default
	fluid_synth_pitch_wheel_sens((fluid_synth_t*)synth, channel, 12);
	return true;
}

//--------------------------------------------------------------
int SoundFontPlayer::voiceChannel(int channel, int voice)
{
	if (voice <= 0 || !synth) return channel;
	std::lock_guard<std::mutex> lock(channelMutex);
	auto programIt = channelPrograms.find(channel);
	if (programIt == channelPrograms.end()) return channel;
	std::vector<int>& voices = voiceChannels[channel];
	while ((int)voices.size() < voice) {
		// without free channels, the voice plays on the channel of the instrument
		if (nextChannel >= numChannels) return channel;
		int newChannel = nextChannel++;
		{
			std::lock_guard<std::mutex> synthLock(synthMutex);
			selectProgram(newChannel, programIt->second);
		}
		voices.push_back(newChannel);
	}
	return voices[voice-1];
}

//--------------------------------------------------------------
void SoundFontPlayer::noteOn(int channel, int key, int velocity)
{
	// the sequencer thread plays notes while the main thread loads SoundFonts and the audio thread renders, one at a time (see synthMutex)
	if (channel < 0 || key < 0 || key > 127) return;
	std::lock_guard<std::mutex> lock(synthMutex);
	if (!synth) return;
	fluid_synth_noteon((fluid_synth_t*)synth, channel, key, std::max(0, std::min(127, velocity)));
}

//--------------------------------------------------------------
void SoundFontPlayer::noteOff(int channel, int key)
{
	if (channel < 0 || key < 0 || key > 127) return;
	std::lock_guard<std::mutex> lock(synthMutex);
	if (!synth) return;
	fluid_synth_noteoff((fluid_synth_t*)synth, channel, key);
}

//--------------------------------------------------------------
void SoundFontPlayer::pitchBend(int channel, int value)
{
	if (channel < 0) return;
	std::lock_guard<std::mutex> lock(synthMutex);
	if (!synth) return;
	// FluidSynth takes the pitch bend from 0 to 16383, with 8192 for no bend
	fluid_synth_pitch_bend((fluid_synth_t*)synth, channel, std::max(0, std::min(16383, value + 8192)));
}

//--------------------------------------------------------------
void SoundFontPlayer::controlChange(int channel, int controller, int value)
{
	if (channel < 0) return;
	std::lock_guard<std::mutex> lock(synthMutex);
	if (!synth) return;
	fluid_synth_cc((fluid_synth_t*)synth, channel, controller, std::max(0, std::min(127, value)));
}

//--------------------------------------------------------------
void SoundFontPlayer::allSoundOff(int channel)
{
	if (channel < 0) return;
	std::lock_guard<std::mutex> lock(synthMutex);
	if (!synth) return;
	fluid_synth_all_sounds_off((fluid_synth_t*)synth, channel);
}
