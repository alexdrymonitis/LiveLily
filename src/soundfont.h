#ifndef SOUNDFONT_H
#define SOUNDFONT_H

#include <atomic>
#include <map>
#include <mutex>
#include <string>
#include <vector>

// plays SoundFonts (.sf2) with FluidSynth, for instruments that load one with \instname.sndfont /path/to/soundfont
// there is one synthesizer for all instruments, and every instrument plays on its own channel of it, with the preset it chose
// from its SoundFont, so instruments can use different SoundFonts and presets
// a SoundFont that more than one instrument uses is loaded once
// the sequencer sends the notes of these instruments here, instead of to a MIDI port (see Sequencer::midiNoteOn())
// the synthesizer plays through the audio output of LiveLily, together with pyo and the click track (see render() and App::onAudioOut())
// so that it plays through the device of LiveLily, and \score.volume sets its volume too
//
// every instrument plays to a destination of the output (see \instname.pan): the first two channels (center, 0), or one channel
// (from 1, so left is 1 and right is 2), and the synthesizer renders every destination separately, as a group of its own
// (FluidSynth's audio groups, each with its own reverb and chorus), whose channels are those whose number divided by the number
// of groups leaves the destination (e.g. with 3 groups, channels 0, 3, 6... play to center, and 1, 4, 7... to the first channel)
// so the instruments and the sequencer know an instrument by a handle, which stays the same, and its channel of the synthesizer
// changes when its destination does
class SoundFontPlayer
{
	public:
		~SoundFontPlayer();
		// loads a SoundFont (unless it is already loaded) and selects a preset of it for an instrument
		// handle is the handle of the instrument, -1 for an instrument that doesn't have one yet, in which case it gets one
		// sampleRate is the sample rate of the audio output, which the synthesizer is made with, the first time
		// returns an error, or an empty string
		std::string assign(const std::string& path, int bank, int preset, int& handle, int sampleRate);
		// the destination of an instrument: 0 for the first two channels of the output (left and right), -a for the pair of channels
		// a and a + 1 (from 1), a for the channel a alone, or toStack + n for the slot n (from 0) of the SoundFonts that go through
		// stacks of Pyo (see \instname.stack), which are rendered into the input of Pyo, returns an error, or an empty string
		std::string setDestination(int handle, int destination);
		// an instrument that plays no SoundFont any more (see \instname.remove and \instname.clear): its notes stop, and its channels,
		// its voices, and its pan slot are free; its handle is not used again
		void release(int handle);
		// another handle that plays the program and level of handle, to destination (the twin of a monitored instrument, see
		// Session::monitorBarLoop()), made when twin is -1 and set again otherwise, or an error
		std::string twin(int handle, int& twin, int destination);
		// the slots of the SoundFonts that go through stacks of Pyo, a pair of inputs of the server of Pyo each (see Pyo::soundFontInputs)
		static constexpr int toStack = 100000;
		static constexpr int stackSlots = 8;
		// MIDI messages, with handles of instruments (or their voices), keys and velocities from 0 to 127
		void noteOn(int handle, int key, int velocity);
		void noteOff(int handle, int key);
		// pitch bend from -8192 to 8191, with 0 for no bend, and a range of 12 semitones up and down
		void pitchBend(int handle, int value);
		void allSoundOff(int handle);
		void controlChange(int handle, int controller, int value);
		// the gain of the synthesizer, for all SoundFonts, from 0 to 10 (FluidSynth's synth.gain, 0.2 by default, see \sndfont.gain)
		void setGain(double value);
		double getGain();
		// the level of an instrument (MIDI controller 7, the volume of its channel), from 0 to 127, which stays when it loads another
		// SoundFont or plays to another destination (see \instname.level), returns false if the instrument has no SoundFont
		bool setLevel(int handle, int level);
		// the position of an instrument between the two channels of its destination, from -1 (left) to 1 (right), which a ugen moves
		// (see \instname.pan), or NaN for none, when it plays in the stereo of its SoundFont: a position puts it in a pan slot, a group of its
		// own, which is mixed to one (see monoMix) and placed at equal power, moving smoothly over a buffer to a new
		// position; returns an error if all the slots are taken, or an empty string
		std::string setPosition(int handle, double position);
		static constexpr int toPan = 200000;
		// a SoundFont mixed to one, for a position or a stack: its left and right summed at 0.85, between 0.707, as loud as its own stereo
		// where left and right differ (as in many stereo samples), and 1, where they are the same (mono samples), about 1.5 dB from either
		static constexpr float monoMix = 0.85f;
		static constexpr int panSlots = 8;
		// the pitch bend range of the channel of an instrument and of its voices, in semitones up and down (see \instname.bendrange)
		bool setBendRange(int handle, int semitones);
		// the handle of a voice of an instrument, for the notes of chords with glissandi, which bend separately (see Sequencer::startGlissando())
		// voice 0 is the instrument, and every other voice gets a channel of its own (the first time it is used)
		// with the same SoundFont, preset, and destination as the instrument
		int voiceChannel(int handle, int voice);
		// adds the sound of the synthesizer to an interleaved output, every destination to its channels, from the audio thread
		// and the slots of the stacks (see toStack) to the input of the server of Pyo, if it is given, interleaved, from its input
		// pyoFirstInput, before Pyo processes it
		void render(float* out, int numFrames, int numChannels, double* pyoIn = nullptr, int pyoInChannels = 0, int pyoFirstInput = 0);
		// the sample rate and the number of channels of the audio output, from the main thread, whenever it opens
		// the synthesizer renders at that rate, with a group for every destination, and is made again if they change
		// (with its SoundFonts and the presets of the instruments), as FluidSynth can't change them otherwise
		void setOutputs(int sampleRate, int numChannels);
	private:
		// starts the synthesizer, the first time a SoundFont is loaded
		std::string start(int sampleRate);
		// makes the synthesizer with the settings, at the sample rate and with the groups of the outputs, with synthMutex locked
		bool makeSynth();
		// FluidSynth objects (fluid_settings_t and fluid_synth_t)
		// stored as void pointers so that this header doesn't need fluidsynth.h
		void* settings = nullptr;
		void* synth = nullptr;
		// whether the synthesizer is made, which the audio thread checks before it renders it (see render())
		std::atomic<bool> ready{false};
		// the sample rate the synthesizer renders at, and its groups (the destinations: center, and the channels of the output)
		// and the sample rate and the channels of the audio output, if they are known before the synthesizer is made
		int synthRate = 0;
		int groups = 0;
		int outputRate = 0;
		int outputChannels = 2;
		// the synthesizer is used from the main thread (loading SoundFonts), the sequencer thread (notes), and the audio thread (render())
		// and is made again on the main thread (see setOutputs()), during which the audio thread plays silence
		std::mutex synthMutex;
		// the dry outputs of the groups (left and right of each), which their reverb and chorus are added to, made with the synthesizer
		// so that the audio thread doesn't allocate (a longer buffer is rendered in parts)
		static constexpr int maxFrames = 1024;
		std::vector<std::vector<float>> groupBuffers;
		std::vector<float*> dryPointers, effectPointers;
		// the id of every loaded SoundFont, by its path
		std::map<std::string, int> soundFontIds;
		struct ChannelProgram {
			int soundFontId;
			int bank;
			int preset;
			// the level of the instrument (MIDI controller 7), FluidSynth's default if it has none
			int level = -1;
			// the pitch bend range of its channels, in semitones up and down (see setBendRange())
			int bendRange = 12;
		};
		// the gain of the synthesizer, which it is made with (see makeSynth())
		double gain = 0.2;
		// the SoundFont, bank, and preset of every instrument, by its handle
		std::map<int, ChannelProgram> programs;
		// the destination of every instrument, by its handle (center if it has none)
		std::map<int, int> destinations;
		// the handles of the voices of every instrument (from voice 1), and the instrument of every voice
		std::map<int, std::vector<int>> voiceHandles;
		std::map<int, int> voiceOwners;
		// the channel of the synthesizer of every handle, -1 for none, and which channels are taken
		static const int numChannels = 256;
		std::vector<int> channelOf = std::vector<int>(numChannels, -1);
		std::vector<bool> channelTaken = std::vector<bool>(numChannels, false);
		int nextHandle = 0;
		// handles and channels are given out from the main thread (assign(), setDestination()) and the sequencer thread (voiceChannel())
		// channelMutex is always locked before synthMutex, so that they never wait for each other
		std::mutex channelMutex;
		// the number of groups for a number of output channels: the pairs of neighbouring channels, and the channels alone
		static int groupsFor(int outputs);
		// all the groups: of the output channels, then the slots of the stacks, and then the pan slots
		static int allGroupsFor(int outputs) { return groupsFor(outputs) + stackSlots + panSlots; }
		// the pan slot of every instrument that has one (see setPosition()), which slots are taken, and for the audio thread, the destination
		// of every slot, its position, and the gains it has reached (with fresh for a slot whose gains start at its position)
		std::map<int, int> panSlotOf;
		std::vector<bool> panTaken = std::vector<bool>(panSlots, false);
		std::atomic<int> panOut[panSlots] = {};
		std::atomic<float> panPosition[panSlots] = {};
		std::atomic<bool> panFresh[panSlots] = {};
		float panLeft[panSlots] = {}, panRight[panSlots] = {};
		// the destination its channels are taken in: its pan slot, or its destination, with channelMutex locked
		int routedDestination(int handle);
		// a free channel of the group of a destination, or -1, and the channel of a handle (-1 for none), with synthMutex locked
		int takeChannel(int destination);
		int channel(int handle);
		// the group of a destination, center for a destination that the output doesn't have
		int groupOf(int destination);
		// selects a program on a channel, with the pitch bend range of LiveLily, with synthMutex locked
		bool selectProgram(int channel, const ChannelProgram& program);
		// gives the handles of an instrument and its voices channels of the group of its destination, with both mutexes locked
		// returns false if the group has no free channels
		bool placeInstrument(int handle);
};

#endif
