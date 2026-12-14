#ifndef MIDI_H
#define MIDI_H

#include <atomic>
#include <cstdint>
#include <mutex>
#include <memory>
#include <string>
#include <vector>

// the MIDI output and input of LiveLily, which the platform implements (see platform/alsa_midi.cpp on Linux, and platform/juce_midi.cpp)
// ports are numbered as in the list of portNames(), and a message to a port that is not open is ignored
// channels go from 1 to 16
class MidiOutput
{
	public:
		virtual ~MidiOutput() = default;
		// the names of the MIDI out ports of the system
		virtual std::vector<std::string> portNames() = 0;
		virtual bool open(int port) = 0;
		virtual bool isOpen(int port) = 0;
		virtual void closeAll() = 0;
		virtual void noteOn(int port, int channel, int note, int velocity) = 0;
		virtual void noteOff(int port, int channel, int note, int velocity) = 0;
		// from -8192 to 8191, with 0 for no bend
		virtual void pitchBend(int port, int channel, int value) = 0;
		virtual void programChange(int port, int channel, int program) = 0;
		virtual void controlChange(int port, int channel, int control, int value) = 0;
		// a single byte, e.g. of the MIDI clock
		virtual void sendByte(int port, unsigned char byte) = 0;
};

// a message that came in to an input port, with the time it came in (Clock::micros()), e.g. a note on: 0x90 | channel - 1, note, velocity
struct MidiInMessage
{
	int port = 0;
	uint64_t timeUs = 0;
	unsigned char status = 0;
	unsigned char data1 = 0;
	unsigned char data2 = 0;
};

// the MIDI input of LiveLily, which the platform implements, as the output: the messages are kept, with the times they came in
// until they are taken (e.g. by the score follower, see \score.follow), and a port that is not open gets nothing
class MidiInput
{
	public:
		virtual ~MidiInput() = default;
		// the names of the MIDI in ports of the system
		virtual std::vector<std::string> portNames() = 0;
		virtual bool open(int port) = 0;
		virtual bool isOpen(int port) = 0;
		virtual void closeAll() = 0;
		// the messages that came in since the last call, in the order they came in (called from another thread than the one they come in)
		virtual std::vector<MidiInMessage> take() = 0;
		// a message that comes in as if from a port, for test mode (see test_midi.cpp), which the ports of the system ignore
		virtual void inject(const MidiInMessage&) {}
};

// the messages that came in, which the thread of a port adds and another thread takes (see MidiInput::take())
class MidiInQueue
{
	public:
		void push(const MidiInMessage& message)
		{
			std::lock_guard<std::mutex> lock(mutex);
			messages.push_back(message);
			pending = true;
		}
		std::vector<MidiInMessage> take()
		{
			std::vector<MidiInMessage> taken;
			// the sequencer takes them at every step, so nothing is locked while nothing has come in
			if (!pending) return taken;
			std::lock_guard<std::mutex> lock(mutex);
			taken.swap(messages);
			pending = false;
			return taken;
		}
	private:
		std::mutex mutex;
		std::vector<MidiInMessage> messages;
		std::atomic<bool> pending{false};
};

// the platform makes them (see platform/)
std::unique_ptr<MidiOutput> makeMidiOutput();
std::unique_ptr<MidiInput> makeMidiInput();

// the MIDI output of test mode (see test_midi.cpp): two made-up ports, which open but get nothing
// so that what a test file does with MIDI ports is the same on every machine, whatever ports it has
std::unique_ptr<MidiOutput> makeTestMidiOutput();
// and its MIDI input, with the same two ports, which gets only the messages injected into it
std::unique_ptr<MidiInput> makeTestMidiInput();

#endif
