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
bool SoundFontPlayer::makeSynth()
{
	// a group for every destination: every pair of neighbouring channels of the output, and every channel alone (see groupOf())
	int wanted = groupsFor(outputChannels);
	fluid_settings_t* fluidSettings = (fluid_settings_t*)settings;
	fluid_settings_setint(fluidSettings, "synth.audio-groups", wanted);
	fluid_settings_setint(fluidSettings, "synth.audio-channels", wanted);
	// every group with its own reverb and chorus (a FluidSynth older than 2.2 has one for all, which plays from center)
	fluid_settings_setint(fluidSettings, "synth.effects-groups", wanted);
	if (synthRate > 0) fluid_settings_setnum(fluidSettings, "synth.sample-rate", (double)synthRate);
	fluid_settings_setnum(fluidSettings, "synth.gain", gain);
	synth = new_fluid_synth(fluidSettings);
	if (!synth) return false;
	fluid_synth_t* fluidSynth = (fluid_synth_t*)synth;
	double rate = 0;
	fluid_settings_getnum(fluidSettings, "synth.sample-rate", &rate);
	synthRate = (int)rate;
	groups = std::max(1, fluid_synth_count_audio_groups(fluidSynth));
	groupBuffers.assign((size_t)groups * 2, std::vector<float>(maxFrames, 0.0f));
	dryPointers.clear();
	for (std::vector<float>& buffer : groupBuffers) dryPointers.push_back(buffer.data());
	// the reverb and the chorus of each effects group (left and right of each) are added to the dry outputs of its group
	// as the channels of an effects group are those of the audio group with the same number
	int effectsGroups = std::max(1, fluid_synth_count_effects_groups(fluidSynth));
	int effectsChannels = std::max(1, fluid_synth_count_effects_channels(fluidSynth));
	effectPointers.clear();
	for (int fx = 0; fx < effectsGroups; fx++) {
		int group = (fx < groups ? fx : 0);
		for (int unit = 0; unit < effectsChannels; unit++) {
			effectPointers.push_back(dryPointers[group * 2]);
			effectPointers.push_back(dryPointers[group * 2 + 1]);
		}
	}
	return true;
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
	synthRate = (outputRate > 0 ? outputRate : sampleRate);
	if (!makeSynth()) {
		delete_fluid_settings((fluid_settings_t*)settings);
		settings = nullptr;
		return "could not start the SoundFont synthesizer";
	}
	ready = true;
	return "";
}

//--------------------------------------------------------------
int SoundFontPlayer::groupsFor(int outputs)
{
	// a pair for every channel but the last, and every channel alone, or the only channel of a mono output
	int outs = std::max(1, outputs);
	return (outs == 1 ? 1 : (outs - 1) + outs);
}

//--------------------------------------------------------------
int SoundFontPlayer::groupOf(int destination)
{
	// the pairs first, from the pair of the first two channels (group 0), and then the channels alone
	// a destination the output doesn't have plays from the first two channels
	int outs = std::max(1, outputChannels);
	if (outs == 1 || groups != groupsFor(outs)) return 0;
	if (destination <= 0) {
		int first = (destination == 0 ? 1 : -destination);
		return (first + 1 <= outs ? first - 1 : 0);
	}
	return (destination <= outs ? (outs - 1) + (destination - 1) : 0);
}

//--------------------------------------------------------------
int SoundFontPlayer::takeChannel(int destination)
{
	// FluidSynth plays a channel to the group of its number modulo the number of groups
	int group = groupOf(destination);
	for (int c = group; c < numChannels; c += std::max(1, groups)) {
		if (!channelTaken[c]) {
			channelTaken[c] = true;
			return c;
		}
	}
	return -1;
}

//--------------------------------------------------------------
int SoundFontPlayer::channel(int handle)
{
	if (handle < 0 || handle >= numChannels) return -1;
	if (channelOf[handle] >= 0) return channelOf[handle];
	// a voice without a channel of its own plays on the channel of its instrument
	auto owner = voiceOwners.find(handle);
	return (owner != voiceOwners.end() ? channelOf[owner->second] : -1);
}

//--------------------------------------------------------------
bool SoundFontPlayer::selectProgram(int channel, const ChannelProgram& program)
{
	// with synthMutex locked by the caller
	if (fluid_synth_program_select((fluid_synth_t*)synth, channel, program.soundFontId, program.bank, program.preset) == FLUID_FAILED) {
		return false;
	}
	// LiveLily sends glissandi and quarter tones as pitch bends over the bend range of the instrument, 12 semitones up and down by default
	// (see \instname.bendrange), but SoundFonts bend 2 semitones by default
	fluid_synth_pitch_wheel_sens((fluid_synth_t*)synth, channel, program.bendRange);
	// the level of the instrument, on every channel it gets (see setLevel())
	if (program.level >= 0) fluid_synth_cc((fluid_synth_t*)synth, channel, 7, program.level);
	// and its pan (see setPan()), center if it has none
	fluid_synth_cc((fluid_synth_t*)synth, channel, 10, program.pan >= 0 ? program.pan : 64);
	return true;
}

//--------------------------------------------------------------
bool SoundFontPlayer::placeInstrument(int handle)
{
	auto program = programs.find(handle);
	if (program == programs.end()) return true;
	// the notes that sound on its channels are released, as its notes are sent to the new ones from now
	std::vector<int> handles = {handle};
	auto voices = voiceHandles.find(handle);
	if (voices != voiceHandles.end()) handles.insert(handles.end(), voices->second.begin(), voices->second.end());
	for (int h : handles) {
		if (channelOf[h] >= 0) {
			fluid_synth_all_notes_off((fluid_synth_t*)synth, channelOf[h]);
			channelTaken[channelOf[h]] = false;
			channelOf[h] = -1;
		}
	}
	auto destination = destinations.find(handle);
	int to = (destination != destinations.end() ? destination->second : 0);
	int c = takeChannel(to);
	if (c < 0) return false;
	channelOf[handle] = c;
	selectProgram(c, program->second);
	// a voice without a free channel plays on the channel of its instrument (see channel())
	for (size_t v = 1; v < handles.size(); v++) {
		int voiceChannel = takeChannel(to);
		if (voiceChannel < 0) continue;
		channelOf[handles[v]] = voiceChannel;
		selectProgram(voiceChannel, program->second);
	}
	return true;
}

//--------------------------------------------------------------
void SoundFontPlayer::setOutputs(int sampleRate, int numOutputChannels)
{
	std::lock_guard<std::mutex> channels(channelMutex);
	if (numOutputChannels > 0) outputChannels = numOutputChannels;
	if (sampleRate > 0) outputRate = sampleRate;
	if (!synth) return;
	int wantedGroups = groupsFor(outputChannels);
	if ((outputRate <= 0 || outputRate == synthRate) && wantedGroups == groups) return;
	// the audio thread plays silence from now (see render()), and the synthesizer is made again
	ready = false;
	std::lock_guard<std::mutex> lock(synthMutex);
	delete_fluid_synth((fluid_synth_t*)synth);
	synth = nullptr;
	if (outputRate > 0) synthRate = outputRate;
	if (!makeSynth()) return;
	// its SoundFonts, loaded in the order they were (their ids change), and the instruments, each in the group of its destination
	std::map<int, std::string> pathsById;
	for (const auto& loaded : soundFontIds) pathsById[loaded.second] = loaded.first;
	std::map<int, int> newIds;
	for (const auto& loaded : pathsById) {
		int id = fluid_synth_sfload((fluid_synth_t*)synth, loaded.second.c_str(), 0);
		newIds[loaded.first] = id;
		soundFontIds[loaded.second] = id;
	}
	std::fill(channelOf.begin(), channelOf.end(), -1);
	std::fill(channelTaken.begin(), channelTaken.end(), false);
	for (auto& program : programs) {
		program.second.soundFontId = newIds[program.second.soundFontId];
		placeInstrument(program.first);
	}
	ready = true;
}

//--------------------------------------------------------------
void SoundFontPlayer::render(float* out, int numFrames, int numOutputChannels)
{
	if (!ready || numOutputChannels < 1) return;
	// a note or a SoundFont being loaded holds the synthesizer for a moment, which is waited for
	// but while it is made again (see setOutputs(), which sets ready to false), this buffer is silent, so that the audio thread doesn't wait
	std::unique_lock<std::mutex> lock(synthMutex, std::try_to_lock);
	if (!lock.owns_lock()) {
		if (!ready) return;
		lock.lock();
		if (!ready) return;
	}
	fluid_synth_t* fluidSynth = (fluid_synth_t*)synth;
	const float equalPower = 0.70710678f;
	for (int done = 0; done < numFrames; done += maxFrames) {
		int frames = std::min(maxFrames, numFrames - done);
		// FluidSynth adds to the buffers, so they start silent
		for (std::vector<float>& buffer : groupBuffers) std::fill(buffer.begin(), buffer.begin() + frames, 0.0f);
		fluid_synth_process(fluidSynth, frames, (int)effectPointers.size(), effectPointers.data(), (int)dryPointers.size(), dryPointers.data());
		float* first = out + (size_t)done * numOutputChannels;
		// the groups of the pairs of neighbouring channels, and then of the channels alone (see groupOf())
		int pairs = (groups == groupsFor(numOutputChannels) && numOutputChannels >= 2 ? numOutputChannels - 1 : 0);
		for (int group = 0; group < groups; group++) {
			const float* left = dryPointers[group * 2];
			const float* right = dryPointers[group * 2 + 1];
			// a pair plays the left and right of its group from its two channels, as the synthesizer makes them, and a channel alone
			// plays them together, at equal power; a mono output plays them together, and a destination the output doesn't have
			// (e.g. after it has fewer channels) plays from the first two channels
			float* frame = first;
			if (numOutputChannels < 2) {
				for (int i = 0; i < frames; i++, frame += numOutputChannels) frame[0] += 0.5f * (left[i] + right[i]);
			}
			else if (group < pairs || pairs == 0) {
				int channel = (group < pairs ? group : 0);
				for (int i = 0; i < frames; i++, frame += numOutputChannels) {
					frame[channel] += left[i];
					frame[channel + 1] += right[i];
				}
			}
			else {
				int outputChannel = group - pairs;
				for (int i = 0; i < frames; i++, frame += numOutputChannels) frame[outputChannel] += equalPower * (left[i] + right[i]);
			}
		}
	}
}

//--------------------------------------------------------------
std::string SoundFontPlayer::assign(const std::string& path, int bank, int preset, int& handle, int sampleRate)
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
		// the last argument is 0, as the presets are selected per instrument
		std::lock_guard<std::mutex> lock(synthMutex);
		soundFontId = fluid_synth_sfload((fluid_synth_t*)synth, path.c_str(), 0);
		if (soundFontId == FLUID_FAILED) return "could not load SoundFont " + path;
		soundFontIds[path] = soundFontId;
	}
	std::lock_guard<std::mutex> channels(channelMutex);
	std::lock_guard<std::mutex> lock(synthMutex);
	fluid_sfont_t* soundFont = fluid_synth_get_sfont_by_id((fluid_synth_t*)synth, soundFontId);
	if (!soundFont || !fluid_sfont_get_preset(soundFont, bank, preset)) {
		return "SoundFont " + path + " has no preset " + std::to_string(preset) + " in bank " + std::to_string(bank);
	}
	if (handle < 0) {
		if (nextHandle >= numChannels) return "no more SoundFont instruments, the maximum is " + std::to_string(numChannels);
		handle = nextHandle++;
	}
	ChannelProgram program = {soundFontId, bank, preset};
	// an instrument that loads another SoundFont keeps its level
	auto previous = programs.find(handle);
	if (previous != programs.end()) program.level = previous->second.level;
	bool placed = (channelOf[handle] >= 0);
	programs[handle] = program;
	if (!placed) {
		if (!placeInstrument(handle)) return "no more channels for SoundFonts in this destination of the output";
		return "";
	}
	// an instrument that has its channels keeps them, and they play the new preset, its voices too
	selectProgram(channelOf[handle], program);
	auto voices = voiceHandles.find(handle);
	if (voices != voiceHandles.end()) {
		for (int voice : voices->second) {
			if (channelOf[voice] >= 0) selectProgram(channelOf[voice], program);
		}
	}
	return "";
}

//--------------------------------------------------------------
std::string SoundFontPlayer::setDestination(int handle, int destination)
{
	std::lock_guard<std::mutex> channels(channelMutex);
	if (handle < 0) return "";
	destinations[handle] = destination;
	if (!synth || programs.find(handle) == programs.end()) return "";
	std::lock_guard<std::mutex> lock(synthMutex);
	if (!placeInstrument(handle)) return "no more channels for SoundFonts in this destination of the output";
	return "";
}

//--------------------------------------------------------------
int SoundFontPlayer::voiceChannel(int handle, int voice)
{
	if (voice <= 0) return handle;
	std::lock_guard<std::mutex> channels(channelMutex);
	auto program = programs.find(handle);
	if (program == programs.end() || !synth) return handle;
	auto destination = destinations.find(handle);
	int to = (destination != destinations.end() ? destination->second : 0);
	std::vector<int>& voices = voiceHandles[handle];
	while ((int)voices.size() < voice) {
		// without free handles or channels, the voice plays on the channel of the instrument
		if (nextHandle >= numChannels) return handle;
		std::lock_guard<std::mutex> lock(synthMutex);
		int c = takeChannel(to);
		if (c < 0) return handle;
		int voiceHandle = nextHandle++;
		channelOf[voiceHandle] = c;
		voiceOwners[voiceHandle] = handle;
		selectProgram(c, program->second);
		voices.push_back(voiceHandle);
	}
	return voices[voice-1];
}

//--------------------------------------------------------------
void SoundFontPlayer::noteOn(int handle, int key, int velocity)
{
	// the sequencer thread plays notes while the main thread loads SoundFonts and the audio thread renders, one at a time (see synthMutex)
	if (key < 0 || key > 127) return;
	std::lock_guard<std::mutex> lock(synthMutex);
	int c = (synth ? channel(handle) : -1);
	if (c < 0) return;
	fluid_synth_noteon((fluid_synth_t*)synth, c, key, std::max(0, std::min(127, velocity)));
}

//--------------------------------------------------------------
void SoundFontPlayer::noteOff(int handle, int key)
{
	if (key < 0 || key > 127) return;
	std::lock_guard<std::mutex> lock(synthMutex);
	int c = (synth ? channel(handle) : -1);
	if (c < 0) return;
	fluid_synth_noteoff((fluid_synth_t*)synth, c, key);
}

//--------------------------------------------------------------
void SoundFontPlayer::pitchBend(int handle, int value)
{
	std::lock_guard<std::mutex> lock(synthMutex);
	int c = (synth ? channel(handle) : -1);
	if (c < 0) return;
	// FluidSynth takes the pitch bend from 0 to 16383, with 8192 for no bend
	fluid_synth_pitch_bend((fluid_synth_t*)synth, c, std::max(0, std::min(16383, value + 8192)));
}

//--------------------------------------------------------------
void SoundFontPlayer::controlChange(int handle, int controller, int value)
{
	std::lock_guard<std::mutex> lock(synthMutex);
	int c = (synth ? channel(handle) : -1);
	if (c < 0) return;
	fluid_synth_cc((fluid_synth_t*)synth, c, controller, std::max(0, std::min(127, value)));
}

//--------------------------------------------------------------
void SoundFontPlayer::setGain(double value)
{
	std::lock_guard<std::mutex> lock(synthMutex);
	gain = value;
	if (synth) fluid_synth_set_gain((fluid_synth_t*)synth, (float)gain);
}

//--------------------------------------------------------------
double SoundFontPlayer::getGain()
{
	std::lock_guard<std::mutex> lock(synthMutex);
	return gain;
}

//--------------------------------------------------------------
bool SoundFontPlayer::setLevel(int handle, int level)
{
	std::lock_guard<std::mutex> channels(channelMutex);
	std::lock_guard<std::mutex> lock(synthMutex);
	auto program = programs.find(handle);
	if (program == programs.end()) return false;
	program->second.level = std::max(0, std::min(127, level));
	if (!synth) return true;
	// on the channel of the instrument and of its voices
	std::vector<int> handles = {handle};
	auto voices = voiceHandles.find(handle);
	if (voices != voiceHandles.end()) handles.insert(handles.end(), voices->second.begin(), voices->second.end());
	for (int h : handles) {
		if (channelOf[h] >= 0) fluid_synth_cc((fluid_synth_t*)synth, channelOf[h], 7, program->second.level);
	}
	return true;
}

//--------------------------------------------------------------
bool SoundFontPlayer::setPan(int handle, int pan)
{
	std::lock_guard<std::mutex> channels(channelMutex);
	std::lock_guard<std::mutex> lock(synthMutex);
	auto program = programs.find(handle);
	if (program == programs.end()) return false;
	int value = (pan < 0 ? -1 : std::max(0, std::min(127, pan)));
	if (program->second.pan == value) return true;
	program->second.pan = value;
	if (!synth) return true;
	// on the channel of the instrument and of its voices, as its level (see setLevel())
	std::vector<int> handles = {handle};
	auto voices = voiceHandles.find(handle);
	if (voices != voiceHandles.end()) handles.insert(handles.end(), voices->second.begin(), voices->second.end());
	for (int h : handles) {
		if (channelOf[h] >= 0) fluid_synth_cc((fluid_synth_t*)synth, channelOf[h], 10, value >= 0 ? value : 64);
	}
	return true;
}

//--------------------------------------------------------------
bool SoundFontPlayer::setBendRange(int handle, int semitones)
{
	std::lock_guard<std::mutex> channels(channelMutex);
	std::lock_guard<std::mutex> lock(synthMutex);
	auto program = programs.find(handle);
	if (program == programs.end()) return false;
	program->second.bendRange = semitones;
	if (!synth) return true;
	// on the channel of the instrument and of its voices
	std::vector<int> handles = {handle};
	auto voices = voiceHandles.find(handle);
	if (voices != voiceHandles.end()) handles.insert(handles.end(), voices->second.begin(), voices->second.end());
	for (int h : handles) {
		if (channelOf[h] >= 0) fluid_synth_pitch_wheel_sens((fluid_synth_t*)synth, channelOf[h], semitones);
	}
	return true;
}

//--------------------------------------------------------------
void SoundFontPlayer::allSoundOff(int handle)
{
	std::lock_guard<std::mutex> lock(synthMutex);
	int c = (synth ? channel(handle) : -1);
	if (c < 0) return;
	fluid_synth_all_sounds_off((fluid_synth_t*)synth, c);
}
