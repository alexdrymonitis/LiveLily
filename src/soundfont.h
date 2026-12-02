#ifndef SOUNDFONT_H
#define SOUNDFONT_H

#include <atomic>
#include <map>
#include <mutex>
#include <string>
#include <vector>

// plays SoundFonts (.sf2) with FluidSynth, for instruments that load one with \instname.sndfont /path/to/soundfont
// there is one synthesizer for all instruments, and every instrument gets its own channel on it, with the preset it chose
// from its SoundFont, so instruments can use different SoundFonts and presets
// the synthesizer plays through the audio output of LiveLily, together with pyo and the click track (see render() and App::onAudioOut())
// so that it plays through the device of LiveLily, and \score.volume sets its volume too
// a SoundFont that more than one instrument uses is loaded once
// the sequencer sends the notes of these instruments here, instead of to a MIDI port (see Sequencer::midiNoteOn())
class SoundFontPlayer
{
	public:
		~SoundFontPlayer();
		// loads a SoundFont (unless it is already loaded) and selects a preset of it on a channel of the synthesizer
		// channel is the channel of the instrument, -1 for an instrument that doesn't have one yet, in which case it gets one
		// sampleRate is the sample rate of the audio output, which the synthesizer is made with, the first time
		// returns an error, or an empty string
		std::string assign(const std::string& path, int bank, int preset, int& channel, int sampleRate);
		// adds the sound of the synthesizer to an interleaved output (to its first two channels, or to its only one), from the audio thread
		void render(float* out, int numFrames, int numChannels);
		// the sample rate of the audio output, from the main thread, whenever it opens: the synthesizer renders at it
		// and is made again if it changes (with its SoundFonts and the presets of its channels), as FluidSynth can't change it otherwise
		void setSampleRate(int sampleRate);
		// MIDI messages, with channels of the synthesizer (from 0), keys and velocities from 0 to 127
		void noteOn(int channel, int key, int velocity);
		void noteOff(int channel, int key);
		// pitch bend from -8192 to 8191, with 0 for no bend, and a range of 12 semitones up and down
		void pitchBend(int channel, int value);
		void allSoundOff(int channel);
		void controlChange(int channel, int controller, int value);
		// the channel of a voice of an instrument, for the notes of chords with glissandi, which bend separately (see Sequencer::startGlissando())
		// voice 0 is the channel of the instrument, and every other voice gets a channel of its own (the first time it is used)
		// with the same SoundFont and preset as the instrument
		int voiceChannel(int channel, int voice);
	private:
		// starts the synthesizer, the first time a SoundFont is loaded
		std::string start(int sampleRate);
		// FluidSynth objects (fluid_settings_t and fluid_synth_t)
		// stored as void pointers so that this header doesn't need fluidsynth.h
		void* settings = nullptr;
		void* synth = nullptr;
		// whether the synthesizer is made, which the audio thread checks before it renders it (see render())
		std::atomic<bool> ready{false};
		// the sample rate the synthesizer renders at, and the one of the audio output, if it is known before the synthesizer is made
		int synthRate = 0;
		int outputRate = 0;
		// the synthesizer is used from the main thread (loading SoundFonts), the sequencer thread (notes), and the audio thread (render())
		// and is made again with another sample rate on the main thread (see setSampleRate()), during which the audio thread plays silence
		std::mutex synthMutex;
		// the left and right channels the synthesizer renders to, made with the synthesizer, so that the audio thread doesn't allocate
		// (a longer buffer is rendered in parts)
		static constexpr int maxFrames = 4096;
		std::vector<float> left, right;
		// the id of every loaded SoundFont, by its path
		std::map<std::string, int> soundFontIds;
		// the SoundFont, bank, and preset of every channel of an instrument, so that its voices can select them too
		struct ChannelProgram {
			int soundFontId;
			int bank;
			int preset;
		};
		std::map<int, ChannelProgram> channelPrograms;
		// the channels of the voices of every channel of an instrument (from voice 1)
		std::map<int, std::vector<int>> voiceChannels;
		// channels are given out from the main thread (assign()) and the sequencer thread (voiceChannel())
		std::mutex channelMutex;
		// selects a program on a channel, with the pitch bend range of LiveLily, with synthMutex locked
		bool selectProgram(int channel, const ChannelProgram& program);
		int nextChannel = 0;
		static const int numChannels = 256;
};

#endif
