#pragma once

#include <map>
#include <string>
#include <vector>

// a bar or loop to monitor (see Session::monitorBarLoop()), which the sequencer takes at its next bar (see Sequencer::runMonitor()):
// the index of the bar or loop, the indexes of the instruments that play it, how many times it plays, or stop, which stops what
// is monitored, and where the twins of the instruments play: the handles of the SoundFonts by instrument, and the MIDI port
struct MonitorRequest {
	int loop = -1;
	std::vector<int> instruments;
	int times = 1;
	bool stop = false;
	std::map<int, int> soundFontTwins;
	// the names of the copies of the Pyo stacks, by instrument (see _livelily_stack_twin_())
	std::map<int, std::string> pyoTwins;
	// the instruments monitored with a sound of their own (see \monitor.setup), whose twins play only the sound above
	std::vector<int> setups;
	// and those whose stacks have envelopes, which every note starts (see \env)
	std::vector<int> envelopes;
	int midiPort = -1;
};
