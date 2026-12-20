// the MIDI output and input of test mode (see midi.h): the snapshots of the test files don't depend on the MIDI ports of the machine
// (e.g. \inst.midiport 3 is an error, and \openmidiport 1 opens a port, wherever the tests run)

#include "midi.h"
#include <set>

namespace {

class TestMidiOutput : public MidiOutput
{
	public:
		std::vector<std::string> portNames() override { return {"LiveLily test port 1", "LiveLily test port 2"}; }
		bool open(int port) override
		{
			if (port < 0 || port >= (int)portNames().size()) return false;
			opened.insert(port);
			return true;
		}
		bool isOpen(int port) override { return opened.count(port) > 0; }
		void closeAll() override { opened.clear(); }
		// nothing is sent, as the sequencer's dry run writes what it would send (see Sequencer::dryRun())
		void noteOn(int, int, int, int) override {}
		void noteOff(int, int, int, int) override {}
		void pitchBend(int, int, int) override {}
		void programChange(int, int, int) override {}
		void controlChange(int, int, int, int) override {}
		void sendByte(int, unsigned char) override {}
	private:
		std::set<int> opened;
};

// the MIDI input of test mode, with the same ports, which gets the messages a test file plays into it (see test_run.cpp)
class TestMidiInput : public MidiInput
{
	public:
		std::vector<std::string> portNames() override { return {"LiveLily test port 1", "LiveLily test port 2"}; }
		bool open(int port) override
		{
			if (port < 0 || port >= (int)portNames().size()) return false;
			opened.insert(port);
			return true;
		}
		bool isOpen(int port) override { return opened.count(port) > 0; }
		void closeAll() override { opened.clear(); }
		std::vector<MidiInMessage> take() override { return queue.take(); }
		// only to a port that is open, as with the ports of the system
		void inject(const MidiInMessage& message) override { if (isOpen(message.port)) queue.push(message); }
	private:
		std::set<int> opened;
		MidiInQueue queue;
};

}

std::unique_ptr<MidiOutput> makeTestMidiOutput()
{
	return std::make_unique<TestMidiOutput>();
}

std::unique_ptr<MidiInput> makeTestMidiInput()
{
	return std::make_unique<TestMidiInput>();
}
