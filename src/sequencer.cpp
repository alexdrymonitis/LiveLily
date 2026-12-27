#include <string>
#include <map>
#include <vector>
#include <cmath> // to add abs()
#include <utility> // to add pair and make_pair
#include <algorithm>
#include "sequencer.h"
#include "clock.h"
#include <sstream>
#include <iomanip>
#include <climits>
#include "utils.h" // SharedData
// the sequencer calls the session that holds it (e.g. callBoundFunction(), sendToParts())
// and uses its #defines (e.g. GLISSGRAIN, HOST, OFSENDPORT)
#include "session.h"

/**************************************************************/
/******************* Sequencer class **************************/
//--------------------------------------------------------------
void Sequencer::setup(SharedData *sData)
{
	sharedData = sData;
	runSequencer = false;
	updateSequencer = false;
	sequencerUpdated = false;
	sequencerRunning = false;
	sequencerStart = false;
	finish = false;
	finished = false;
	mustStop = false;
	mustStopCalled = false;
	sendMidiClock = false;
	muteChecked = false;
	firstIter = false;
	onNextStartMidiByte = 0xFA; // Start MIDI byte
	tickCounter = 0;
	beatCounter = 0;
	sendBeatVizInfoCounter = 0;
	thisBarIndex = 0;
	countdown = false;
	countdownCounter = 0;
	midiTuneVal = 440;
	tempBar = -1;
	oscSender->setup(HOST, OFSENDPORT);
}

//--------------------------------------------------------------
Sequencer::~Sequencer()
{
	waitForThread();
}

//--------------------------------------------------------------
void Sequencer::startThread()
{
	std::unique_lock<std::mutex> lock(threadMutex);
	if (threadRunning || !threadDone) return;
	// the thread of the previous playback has ended (threadDone), so joining it doesn't wait
	if (thread.joinable()) thread.join();
	threadDone = false;
	threadRunning = true;
	thread = std::thread(&Sequencer::runThread, this);
}

//--------------------------------------------------------------
void Sequencer::stopThread()
{
	threadRunning = false;
}

//--------------------------------------------------------------
bool Sequencer::isThreadRunning() const
{
	return threadRunning;
}

//--------------------------------------------------------------
bool Sequencer::isCurrentThread() const
{
	return std::this_thread::get_id() == thread.get_id();
}

//--------------------------------------------------------------
void Sequencer::waitForThread()
{
	stopThread();
	if (isCurrentThread()) return;
	std::unique_lock<std::mutex> lock(threadMutex);
	threadEnded.wait(lock, [this]() { return threadDone; });
	if (thread.joinable()) thread.join();
}

//--------------------------------------------------------------
void Sequencer::runThread()
{
	nextTick = std::chrono::steady_clock::now();
	threadedFunction();
	std::unique_lock<std::mutex> lock(threadMutex);
	threadRunning = false;
	threadDone = true;
	threadEnded.notify_all();
}

//--------------------------------------------------------------
void Sequencer::waitNextTick()
{
	std::this_thread::sleep_until(nextTick);
	nextTick += tickPeriod;
	auto now = std::chrono::steady_clock::now();
	if (nextTick < now) nextTick = now + tickPeriod;
}

//--------------------------------------------------------------
void Sequencer::swapBars()
{
	std::lock_guard<std::recursive_mutex> instrumentsLock(sharedData->instrumentsMutex);
	std::lock_guard<std::mutex> lock(sharedData->barSwapsMutex);
	for (SharedData::BarSwap& swap : sharedData->barSwaps) {
		if (!swap.ready || swap.done) continue;
		sharedData->copyBar(swap.from, swap.to);
		std::lock_guard<std::mutex> performanceLock(sharedData->performanceMutex);
		swap.playedBefore = sharedData->performance.size();
		swap.done = true;
	}
}

//--------------------------------------------------------------
void Sequencer::checkMute()
{
	// check if an instrument needs to be muted at the beginning
	for (auto instMapIt = sharedData->instruments.begin(); instMapIt != sharedData->instruments.end(); ++instMapIt) {
		if (instMapIt->second.isToBeMuted()) {
			if (!instMapIt->second.isMuted()) {
				instMapIt->second.setMute(true);
			}
		}
		else if (instMapIt->second.isToBeUnmuted()) {
			if (instMapIt->second.isMuted()) {
				instMapIt->second.setMute(false);
			}
		}
	}
	muteChecked = true;
}

//--------------------------------------------------------------
// a MIDI instrument plays on its channel (voice 0), but the notes of a chord with a glissando play on a channel each (voices from 1)
// so that each can bend on its own, as in MPE, with the channels after the channel of the instrument (with SoundFonts, channels of their own)
int Sequencer::midiVoiceChannel(Instrument& inst, int voice)
{
	if (inst.getSoundFontChannel() >= 0) return sharedData->soundFonts.voiceChannel(inst.getSoundFontChannel(), voice);
	// MIDI channels go from 1 to 16
	return ((inst.getMidiChan() - 1 + voice) % 16) + 1;
}

//--------------------------------------------------------------
void Sequencer::resetBendRanges()
{
	// the MIDI channels are set to the bend range of their instrument again before their next bend (see midiPitchBend())
	std::lock_guard<std::mutex> lock(bendRangeMutex);
	bendRangeSent.clear();
}

//--------------------------------------------------------------
std::vector<int> Sequencer::chordVoices(Instrument& inst, int bar, int noteNdx)
{
	// the voice of every note of a chord of a MIDI instrument whose notes bend differently, by their bends (e.g. the semitones and the
	// quarter tones of a cluster with \cluster.microtones on), the notes that don't bend on the channel of the instrument (voice 0),
	// and the others on a channel for each bend, from voice 1; empty for a chord whose notes bend the same, or with a glissando
	std::vector<int> voices;
	if (!inst.isMidi() || !inst.notes.count(bar) || noteNdx >= (int)inst.notes.at(bar).size() || !inst.midiNotes.count(bar)) return voices;
	if (inst.glissandi.count(bar) && noteNdx < (int)inst.glissandi.at(bar).size() && inst.glissandi.at(bar).at(noteNdx) == 1) return voices;
	const std::vector<float>& notes = inst.notes.at(bar).at(noteNdx);
	const std::vector<int>& midiNotes = inst.midiNotes.at(bar).at(noteNdx);
	if (notes.size() < 2 || midiNotes.size() != notes.size()) return voices;
	std::vector<float> bends;
	for (size_t i = 0; i < notes.size(); i++) {
		float bend = notes[i] - (float)midiNotes[i];
		auto found = std::find(bends.begin(), bends.end(), bend);
		if (found == bends.end()) bends.push_back(bend);
	}
	if (bends.size() < 2) return voices;
	// no bend first, so that it is voice 0
	std::stable_partition(bends.begin(), bends.end(), [](float b) { return b == 0.0f; });
	if (bends[0] != 0.0f) bends.insert(bends.begin(), 0.0f);
	for (size_t i = 0; i < notes.size(); i++) {
		float bend = notes[i] - (float)midiNotes[i];
		voices.push_back((int)(std::find(bends.begin(), bends.end(), bend) - bends.begin()));
	}
	return voices;
}

//--------------------------------------------------------------
void Sequencer::sendChordBends(Instrument& inst, int bar, int noteNdx)
{
	// the bend of every channel of a chord whose notes bend differently (see chordVoices()), over 12 semitones up and down
	std::vector<int> voices = chordVoices(inst, bar, noteNdx);
	const std::vector<float>& notes = inst.notes.at(bar).at(noteNdx);
	const std::vector<int>& midiNotes = inst.midiNotes.at(bar).at(noteNdx);
	std::vector<bool> sent;
	for (size_t i = 0; i < voices.size(); i++) {
		if ((size_t)voices[i] < sent.size() && sent[voices[i]]) continue;
		if ((size_t)voices[i] >= sent.size()) sent.resize(voices[i] + 1, false);
		sent[voices[i]] = true;
		int value = (int)std::lround(std::clamp((notes[i] - (float)midiNotes[i]) * 8192.0f / (float)inst.bendRange, -8192.0f, 8191.0f));
		if (voices[i] == 0) {
			if (value == inst.lastPitchBendSent) continue;
			inst.lastPitchBendSent = value;
		}
		midiPitchBend(inst, value, voices[i]);
	}
}

//--------------------------------------------------------------
void Sequencer::midiNoteOn(Instrument& inst, int note, int velocity, int voice)
{
	inst.midiNoteVoices.insert({note, voice});
	// a rhythmic instrument plays the note set with \instname.note, if it has one
	int sent = (inst.isRhythm() && inst.rhythmNote >= 0 ? inst.rhythmNote : note);
	inst.midiSentNotes[note] = sent;
	note = sent;
	inst.numMidiVoices = std::max(inst.numMidiVoices, voice + 1);
	int channel = midiVoiceChannel(inst, voice);
	if (logged(midiText(inst, "note on", channel, note, velocity))) return;
	if (inst.getSoundFontChannel() >= 0) sharedData->soundFonts.noteOn(channel, note, velocity);
	else midi->noteOn(inst.getMidiPort(), channel, note, velocity);
}

//--------------------------------------------------------------
void Sequencer::midiNoteOff(Instrument& inst, int note)
{
	// the note off goes to the channel the note was played on
	int voice = 0;
	auto it = inst.midiNoteVoices.find(note);
	if (it != inst.midiNoteVoices.end()) {
		voice = it->second;
		inst.midiNoteVoices.erase(it);
	}
	// the note that was sent for it (see midiNoteOn())
	auto sentIt = inst.midiSentNotes.find(note);
	if (sentIt != inst.midiSentNotes.end()) {
		note = sentIt->second;
		inst.midiSentNotes.erase(sentIt);
	}
	int channel = midiVoiceChannel(inst, voice);
	if (logged(midiText(inst, "note off", channel, note))) return;
	if (inst.getSoundFontChannel() >= 0) sharedData->soundFonts.noteOff(channel, note);
	else midi->noteOff(inst.getMidiPort(), channel, note, 0);
}

//--------------------------------------------------------------
void Sequencer::midiPitchBend(Instrument& inst, int value, int voice)
{
	int channel = midiVoiceChannel(inst, voice);
	// a MIDI channel bends over the bend range of its instrument, 12 semitones up and down by default (see \instname.bendrange), as its
	// bends are made for (see sendGlissando()), which it is set to
	// before its first bend of a playback, with the pitch bend sensitivity (RPN 0), as a synthesizer bends over 2 semitones by default
	// (SoundFonts are set to it when their programs are selected, see SoundFontPlayer::selectProgram())
	bool setRange = false;
	if (inst.getSoundFontChannel() < 0) {
		// the sequencer thread bends, and the main thread too when it silences an instrument (see silenceInstrument())
		std::lock_guard<std::mutex> lock(bendRangeMutex);
		setRange = bendRangeSent.insert({inst.getMidiPort(), channel}).second;
	}
	if (setRange) {
		const int rpn[][2] = {{101, 0}, {100, 0}, {6, inst.bendRange}, {38, 0}, {101, 127}, {100, 127}};
		for (const auto& cc : rpn) {
			if (logged(midiText(inst, "control change " + std::to_string(cc[0]), channel, cc[1]))) continue;
			midi->controlChange(inst.getMidiPort(), channel, cc[0], cc[1]);
		}
	}
	if (logged(midiText(inst, "pitch bend", channel, value))) return;
	if (inst.getSoundFontChannel() >= 0) sharedData->soundFonts.pitchBend(channel, value);
	else midi->pitchBend(inst.getMidiPort(), channel, value);
}

//--------------------------------------------------------------
bool Sequencer::sharesMidiChannel(Instrument& inst, int channel)
{
	for (auto& other : sharedData->instruments) {
		Instrument& o = other.second;
		if (&o == &inst || !o.isMidi() || o.getSoundFontChannel() >= 0 || o.getMidiPort() != inst.getMidiPort()) continue;
		for (int voice = 0; voice < std::max(1, o.numMidiVoices); voice++) {
			if (midiVoiceChannel(o, voice) == channel) return true;
		}
	}
	return false;
}

//--------------------------------------------------------------
void Sequencer::midiAllSoundOff(Instrument& inst)
{
	// the sound stops on the channels of all voices of the instrument, which bend back to no bend
	for (int voice = 0; voice < inst.numMidiVoices; voice++) {
		int channel = midiVoiceChannel(inst, voice);
		// not on a MIDI channel another instrument plays on too (e.g. a hi-hat, a snare, and a kick on one drum machine)
		// whose sound it would stop, so this one stops with the note offs of its notes only (see silenceInstrument())
		bool shared = (inst.getSoundFontChannel() < 0 && sharesMidiChannel(inst, channel));
		if (shared || logged(midiText(inst, "all sound off", channel, 0))) {}
		else if (inst.getSoundFontChannel() >= 0) {
			sharedData->soundFonts.allSoundOff(channel);
		}
		else {
			// all sound off is control change 120 with value 0
			midi->controlChange(inst.getMidiPort(), channel, 120, 0);
		}
		if (voice > 0) midiPitchBend(inst, 0, voice);
	}
	inst.midiNoteVoices.clear();
	inst.midiSentNotes.clear();
	inst.lastPitchBendSent = INT_MIN;
}

//--------------------------------------------------------------
void Sequencer::silenceInstrument(Instrument& inst)
{
	inst.setGlissandoStart(false);
	inst.dynamicsRampActive = false;
	inst.accentDropActive = false;
	stopTrill(inst);
	if (inst.isMidi()) {
		for (auto& note : inst.midiNoteVoices) {
			int channel = midiVoiceChannel(inst, note.second);
			auto sentIt = inst.midiSentNotes.find(note.first);
			int sent = (sentIt != inst.midiSentNotes.end() ? sentIt->second : note.first);
			if (logged(midiText(inst, "note off", channel, sent))) continue;
			if (inst.getSoundFontChannel() >= 0) sharedData->soundFonts.noteOff(channel, sent);
			else midi->noteOff(inst.getMidiPort(), channel, sent, 0);
		}
		midiAllSoundOff(inst);
	}
	// an instrument that plays with Python (a stack of Pyo, or \instname.sendto python) is silenced as its notes end, with setAmp(0)
	else if (inst.sendToPython()) {
		execPyo(inst.getName() + ".setAmp(0)");
	}
	else {
		OscMessage m;
		m.setAddress("/" + inst.getName() + "/dynamics");
		m.addIntArg(0);
		sendOsc(m);
	}
}

//--------------------------------------------------------------
void Sequencer::setSendMidiClock(bool sendMidiClockState)
{
	sendMidiClock = sendMidiClockState;
}

//--------------------------------------------------------------
void Sequencer::sendAllNotesOff()
{
	for (std::map<int, Instrument>::iterator it = sharedData->instruments.begin(); it != sharedData->instruments.end(); ++it) {
		// an instrument with a delay plays another bar than the score, so its notes that are on are stopped from the notes it has played
		if (it->second.getDelayTime() > 0) {
			silenceInstrument(it->second);
			continue;
		}
		if (it->second.isMidi()) {
			// send the note off message for all current notes that are on
			// the notes of the last step the sequencer played, if it has played (tempBar is -1 before it starts, e.g. when quitting)
			auto barIt = it->second.midiNotes.find(tempBar);
			if (barIt != it->second.midiNotes.end() && it->second.tempBarDataCounter >= 0 && it->second.tempBarDataCounter < (int)barIt->second.size()) {
				for (int note : barIt->second[it->second.tempBarDataCounter]) {
					midiNoteOff(it->second, note);
				}
			}
			// safety message for all notes off
			midiAllSoundOff(it->second);
		}
		// an instrument that plays with Python is silenced as its notes end (e.g. a note that sounds when the sequencer stops at once)
		else if (it->second.sendToPython()) {
			execPyo(it->second.getName() + ".setAmp(0)");
		}
		else {
			OscMessage m;
			m.setAddress("/" + it->second.getName() + "/dynamics");
			m.addIntArg(0);
			sendOsc(m);
			m.clear();
		}
	}
}

//--------------------------------------------------------------
void Sequencer::start()
{
	// a stop that was asked for before (see stop()) doesn't stop this playback
	mustStop = false;
	runSequencer = true;
	sequencerRunning = false;
	// the pitch bend range of the MIDI channels is set again before their first bend (see midiPitchBend()), e.g. of a synthesizer
	// that was restarted
	{
		std::lock_guard<std::mutex> lock(bendRangeMutex);
		bendRangeSent.clear();
	}
	startThread();
}

//--------------------------------------------------------------
void Sequencer::stop()
{
	// the sequencer stops at the end of the bar it plays, so there is nothing to stop when it doesn't play
	// (otherwise the next \score.play would stop at once)
	if (isThreadRunning()) {
		mustStop = true;
		// the parts stop at the end of the bar too, and their clocks don't click the first beat of the next one (see LiveLily-part)
		OscMessage m;
		m.setAddress("/stop");
		session->sendToParts(m, false);
	}
}

//--------------------------------------------------------------
void Sequencer::stopNow()
{
	sendAllNotesOff();
	// a bar or loop that is monitored stops with the performance, and a request that waits for a bar is dropped
	stopMonitor();
	monitor.waiting = false;
	delayedVisuals.clear();
	stopThread();
	if (sendMidiClock) sendMidiByte(0xFC); // Stop MIDI byte
	if (!mustStopCalled) onNextStartMidiByte = 0xFB; // Continue MIDI byte
	else mustStopCalled = false;
	runSequencer = sequencerRunning = false;
	beatCounter = 0;
	sendSequencerStateToParts(false);
}

//--------------------------------------------------------------
void Sequencer::update()
{
	updateSequencer = true;
	sequencerUpdated = false;
}

//--------------------------------------------------------------
bool Sequencer::isUpdated()
{
	return sequencerUpdated;
}

//--------------------------------------------------------------
void Sequencer::setSequencerRunning(bool seqRun)
{
	sequencerRunning = seqRun;
}

//--------------------------------------------------------------
void Sequencer::setFinish(bool finishState)
{
	finish = finishState;
	if (finish) sendFinishToParts(finishState);
}

//--------------------------------------------------------------
void Sequencer::setCountdown(int num)
{
	countdown = true;
	countdownCounter = num;
}

//--------------------------------------------------------------
void Sequencer::setMidiTune(float tuneVal)
{
	midiTuneVal = tuneVal;
}

//--------------------------------------------------------------
void Sequencer::sendBeatVizInfo(int bar)
{
	// calculate the time stamp regardless of whether we're showing the beat
	// or not in the editor, in case we have connected score parts
	uint64_t timeStamp = scoreMillis();
	// the click track clicks on the same beats, an octave higher on the first beat of a bar (the beats of a countdown are not accented)
	// with the time of the beat (tickCounter, the start of the beat without the delay of this thread), so the click is sample-accurate
	if (sharedData->clickTrack.isOn() && logged(sharedData->beatCounter == 0 ? "click first beat" : "click")) {}
	// (tickCounter is in the time of the score, and the click takes the real time)
	else sharedData->clickTrack.trigger(sharedData->beatCounter == 0, scoreClock.toReal(tickCounter));
	float stepsPerMs = (float)BEATVIZBRIGHTNESS / ((float)sharedData->tempoMs[bar] / 4.0);
	uint64_t rampStart = sharedData->tempoMs[bar] / 4;
	frontend->beat(timeStamp, stepsPerMs, rampStart);
	// notify all score parts of the time stamp and the beat visualization counter
	OscMessage m;
	m.setAddress("/beatinfo");
	m.addFloatArg(stepsPerMs);
	m.addIntArg((int)rampStart);
	session->sendToParts(m, false);
	m.clear();
	m.setAddress("/beat");
	m.addIntArg(sharedData->beatCounter);
	session->sendToParts(m, false);
	m.clear();
}

//--------------------------------------------------------------
float Sequencer::midiToFreq(float midiNote)
{
	return pow(2.0, ((midiNote - 69.0) / 12.0)) * midiTuneVal;
}

//--------------------------------------------------------------
float Sequencer::mapVal(float inVal, float fromLow, float fromHigh, float toLow, float toHigh)
{
	return ((inVal - fromLow) * ((toHigh - toLow) / (fromHigh - fromLow))) + toLow;
}

//--------------------------------------------------------------
int Sequencer::nextBar(int bar)
{
	// an instrument with a delay plays ahead of the score, from its own position in the loops
	if (aheadLoopIndex >= 0) {
		int loopNdx = aheadLoopIndex, barNdx = aheadBarIndex;
		advancePosition(loopNdx, barNdx);
		auto loopIt = sharedData->loopData.find(loopNdx);
		if (loopIt != sharedData->loopData.end() && barNdx < (int)loopIt->second.size()) return loopIt->second[barNdx];
	}
	const std::vector<int>& loop = sharedData->loopData.at(sharedData->loopIndex);
	if (loop.empty()) return bar;
	size_t pos = sharedData->thisBarIndex;
	// the position of the bar in the loop, in case it is not the one playing
	if (pos >= loop.size() || loop[pos] != bar) {
		auto it = std::find(loop.begin(), loop.end(), bar);
		if (it == loop.end()) return loop.front();
		pos = it - loop.begin();
	}
	if (pos + 1 < loop.size()) return loop[pos+1];
	// at the end of the loop, another loop that has been called starts
	if (updateSequencer && !sharedData->loopData.at(sharedData->tempLoopIndex).empty()) return sharedData->loopData.at(sharedData->tempLoopIndex).front();
	return loop.front();
}

//--------------------------------------------------------------
bool Sequencer::tiedAcrossBars(Instrument& inst, int fromBar, int toBar)
{
	return tieAcrossBars(inst, fromBar, toBar) == 1;
}

//--------------------------------------------------------------
bool Sequencer::noteTiedToNext(Instrument& inst, int bar, int noteNdx)
{
	if (noteNdx < (int)inst.notes[bar].size() - 1) return inst.isNoteTied(bar, noteNdx);
	return tiedAcrossBars(inst, bar, nextBar(bar));
}

//--------------------------------------------------------------
std::pair<float, int> Sequencer::noteDynamics(Instrument& inst, int bar)
{
	return noteDynamicsAt(inst, bar, inst.getBarDataCounter());
}

//--------------------------------------------------------------
std::pair<float, int> Sequencer::openRampEnd(Instrument& inst, int bar, int start)
{
	int next = nextBar(bar);
	float startDynamic = inst.dynamics[bar][start];
	int startVel = inst.midiVels[bar][start];
	float targetDynamic = startDynamic;
	int targetVel = startVel;
	if (!inst.dynamics[next].empty() && !inst.midiVels[next].empty()) {
		targetDynamic = inst.dynamics[next].front();
		targetVel = inst.midiVels[next].front();
	}
	auto rampIt = inst.openDynamicsRamp.find(bar);
	int dir = (rampIt != inst.openDynamicsRamp.end() && rampIt->second.second == 1 ? 1 : -1);
	// if the next bar doesn't start with a dynamic in the direction of the ramp (e.g. a bar that plays alone, with a crescendo from its first dynamic)
	// the ramp goes one dynamic further, as a ramp without an end dynamic does inside a bar
	if ((targetVel - startVel) * dir <= 0) {
		targetVel = startVel + (MIDIVELSTEP * dir);
		targetDynamic = startDynamic + (((float)MIDIVELSTEP / 127.0f) * dir);
	}
	return std::make_pair(std::clamp(targetDynamic, 0.0f, 1.0f), std::clamp(targetVel, 0, 127));
}

//--------------------------------------------------------------
std::pair<float, int> Sequencer::noteDynamicsAt(Instrument& inst, int bar, int noteNdx)
{
	if (noteNdx < 0 || noteNdx >= (int)inst.dynamics[bar].size() || noteNdx >= (int)inst.midiVels[bar].size()) {
		return std::make_pair(inst.getDynamic(bar), inst.getMidiVel(bar));
	}
	float dynamic = inst.dynamics[bar][noteNdx];
	int midiVel = inst.midiVels[bar][noteNdx];
	auto rampIt = inst.openDynamicsRamp.find(bar);
	if (rampIt == inst.openDynamicsRamp.end() || rampIt->second.first < 0) return std::make_pair(dynamic, midiVel);
	int start = rampIt->second.first;
	int last = (int)inst.dynamics[bar].size() - 1;
	if (noteNdx < start || start > last) return std::make_pair(dynamic, midiVel);
	// the notes of a ramp left open at the end of the bar go from its start to the dynamic of the first note of the next bar
	// which the ramp reaches at that note, so its last note is one step before it
	float startDynamic = inst.dynamics[bar][start];
	int startVel = inst.midiVels[bar][start];
	std::pair<float, int> target = openRampEnd(inst, bar, start);
	float progress = (float)(noteNdx - start) / (float)(last - start + 1);
	dynamic = std::clamp(startDynamic + ((target.first - startDynamic) * progress), 0.0f, 1.0f);
	midiVel = std::clamp((int)std::lround(startVel + ((target.second - startVel) * progress)), 0, 127);
	return std::make_pair(dynamic, midiVel);
}

//--------------------------------------------------------------
bool Sequencer::dynamicsRampTarget(Instrument& inst, int bar, int noteNdx, std::pair<float, int>& target)
{
	int last = (int)inst.dynamics[bar].size() - 1;
	if (noteNdx < 0 || noteNdx > last) return false;
	// a ramp left open at the end of the bar goes on to the first note of the next bar
	auto rampIt = inst.openDynamicsRamp.find(bar);
	if (rampIt != inst.openDynamicsRamp.end() && rampIt->second.first > -1 && noteNdx >= rampIt->second.first) {
		if (noteNdx < last) target = noteDynamicsAt(inst, bar, noteNdx + 1);
		else target = openRampEnd(inst, bar, rampIt->second.first);
		return true;
	}
	// a ramp inside the bar goes from its start to its end, as the score shows it (see Notes::drawDynamics())
	const std::vector<int>& starts = inst.scoreDynamicsRampStart[bar];
	const std::vector<int>& ends = inst.scoreDynamicsRampEnd[bar];
	for (int i = 0; i <= noteNdx && i < (int)starts.size(); i++) {
		if (starts[i] < 0) continue;
		int end = -1;
		for (int j = i + 1; j < (int)ends.size(); j++) {
			if (ends[j] > -1) {
				end = j;
				break;
			}
		}
		if (end > -1 && noteNdx < end) {
			target = noteDynamicsAt(inst, bar, noteNdx + 1);
			return true;
		}
	}
	return false;
}

//--------------------------------------------------------------
void Sequencer::midiExpression(Instrument& inst, int value)
{
	value = std::clamp(value, 0, 127);
	for (int voice = 0; voice < inst.numMidiVoices; voice++) {
		int channel = midiVoiceChannel(inst, voice);
		if (logged(midiText(inst, "control change 11", channel, value))) continue;
		if (inst.getSoundFontChannel() >= 0) sharedData->soundFonts.controlChange(channel, 11, value);
		else midi->controlChange(inst.getMidiPort(), channel, 11, value);
	}
	inst.lastExpressionSent = value;
}

//--------------------------------------------------------------
void Sequencer::sendDynamic(Instrument& inst, std::pair<float, int> dynamic)
{
	if (inst.isMidi()) {
		// the level of the note is its velocity scaled by the expression controller
		midiExpression(inst, (int)std::lround(127.0 * (double)dynamic.second / (double)std::max(1, inst.dynamicsRampVel)));
	}
	else if (inst.sendToPython()) {
#ifdef USEPYO
		std::string pyoStr = inst.getName() + ".setAmp(" + std::to_string(dynamic.first) + ")";
		execPyo(pyoStr);
#endif
	}
	else {
		OscMessage m;
		m.setAddress(setSeqOscAddress(inst.getName(), "/dynamics", false));
		if (inst.sendMIDI()) m.addIntArg(dynamic.second);
		else m.addFloatArg(dynamic.first);
		sendOsc(m);
	}
}

//--------------------------------------------------------------
int Sequencer::startDynamicsRamp(Instrument& inst, int bar, std::pair<float, int> from, std::pair<float, int> to)
{
	inst.dynamicsRampActive = true;
	inst.dynamicsRampFrom = from;
	inst.dynamicsRampTo = to;
	// the ramp lasts the whole duration of the note
	inst.dynamicsRampDurMs = std::max((int64_t)1, (int64_t)((double)inst.durs[bar][inst.getBarDataCounter()] * sharedData->tempo[bar]));
	inst.dynamicsRampStartMs = inst.dynamicsRampLastMs = scoreMillis();
	if (inst.isMidi()) {
		// the note starts with the velocity of the louder end of the ramp, and the expression controller sets the level of its start
		inst.dynamicsRampVel = std::max(1, std::max(from.second, to.second));
		sendDynamic(inst, from);
		return inst.dynamicsRampVel;
	}
	return from.second;
}

//--------------------------------------------------------------
bool Sequencer::hasArticulation(Instrument& inst, int bar, int noteNdx, int articulation)
{
	auto it = inst.articulations.find(bar);
	if (it == inst.articulations.end() || noteNdx < 0 || noteNdx >= (int)it->second.size()) return false;
	return std::find(it->second[noteNdx].begin(), it->second[noteNdx].end(), articulation) != it->second[noteNdx].end();
}

//--------------------------------------------------------------
std::pair<int, int> Sequencer::articulationLevels(Instrument& inst, int bar, int noteNdx, int velocity)
{
	// the velocity of the attack of a note, and of its body, with its articulations (1 marcato, 3 tenuto, 5 accent, 7 portato)
	// an accent is a dynamic louder (16), and a marcato two (32), and they drop back to the dynamic of the note after the attack
	// (at the top, e.g. at \fff, the attack can't be louder, so the body is softer instead, by as much)
	// a tenuto and a portato are a little louder (8 and 4), for all their duration
	int boost = 0;
	bool drops = false;
	if (hasArticulation(inst, bar, noteNdx, 1)) {
		boost = 32;
		drops = true;
	}
	else if (hasArticulation(inst, bar, noteNdx, 5)) {
		boost = 16;
		drops = true;
	}
	else if (hasArticulation(inst, bar, noteNdx, 3)) boost = 8;
	else if (hasArticulation(inst, bar, noteNdx, 7)) boost = 4;
	if (boost == 0 || velocity <= 0) return std::make_pair(velocity, velocity);
	int attack = std::min(127, velocity + boost);
	int body = (drops ? std::max(1, std::min(velocity, attack - boost)) : attack);
	return std::make_pair(attack, body);
}

//--------------------------------------------------------------
void Sequencer::startAccentDrop(Instrument& inst, float from, float to)
{
	// the expression of a MIDI note (127 is its velocity), or the amplitude of a note of Python, drops from its attack to its body
	// in a short time after the attack (see runArticulations())
	inst.accentDropActive = true;
	inst.accentDropFrom = from;
	inst.accentDropTo = to;
	inst.accentDropStartMs = inst.accentDropLastMs = scoreMillis();
}

//--------------------------------------------------------------
int64_t Sequencer::noteSoundMs(Instrument& inst, int bar, int noteNdx)
{
	// how long a note sounds, its duration at the tempo of its bar, shortened by its articulation (e.g. a staccato)
	int articulation = (inst.articulations.count(bar) && noteNdx < (int)inst.articulations[bar].size() && !inst.articulations[bar][noteNdx].empty() ?
			inst.articulations[bar][noteNdx][0] : 0);
	if (articulation < 0 || articulation > 7) articulation = 0;
	return (int64_t)((double)inst.durs[bar][noteNdx] * sharedData->tempo[bar] * inst.durPercentages[articulation]);
}

//--------------------------------------------------------------
void Sequencer::startTrill(Instrument& inst, int bar, int noteNdx, int velocity)
{
	// a trill alternates the notes of a note (or chord) with their trill notes, at the speed of \trill.speed, starting and ending
	// on the notes, until the note ends (see runArticulations())
	// the trill note is the next note name up, natural, or a semitone or a whole tone up, or a note (see \trill.to)
	// and a rhythmic instrument plays its note again (a roll)
	static const int naturalSemitones[7] = {0, 2, 4, 5, 7, 9, 11};
	if (inst.notes.find(bar) == inst.notes.end() || noteNdx >= (int)inst.notes[bar].size()) return;
	const std::vector<float>& notes = inst.notes[bar][noteNdx];
	const std::vector<int>& midiNotes = inst.midiNotes[bar][noteNdx];
	if (notes.empty() || notes[0] < 0) return;
	float top = *std::max_element(notes.begin(), notes.end());
	inst.trillMain = midiNotes;
	inst.trillUpper.clear();
	inst.trillMainFreqs.clear();
	inst.trillUpperFreqs.clear();
	for (size_t j = 0; j < notes.size(); j++) {
		float interval = 0;
		if (!inst.isRhythm()) {
			if (sharedData->trillTo == 1) interval = 1;
			else if (sharedData->trillTo == 2) interval = 2;
			else if (sharedData->trillTo == 3) interval = sharedData->trillToNote - top;
			else {
				// the next note name up, natural, from the note as it is written (with its transposition and ottava)
				const std::vector<std::vector<int>>& letters = inst.scoreNotes[bar];
				const std::vector<std::vector<int>>& octaves = inst.scoreOctaves[bar];
				if (noteNdx < (int)letters.size() && j < letters[noteNdx].size() && noteNdx < (int)octaves.size() && j < octaves[noteNdx].size()) {
					int letter = std::max(0, std::min(6, letters[noteNdx][j]));
					int ottava = (inst.scoreOttavas.count(bar) && noteNdx < (int)inst.scoreOttavas[bar].size() ? inst.scoreOttavas[bar][noteNdx] : 0);
					float written = notes[j] + inst.getTransposition() - 12.0f * ottava;
					int nextLetter = (letter + 1) % 7;
					float upper = 48 + 12 * (octaves[noteNdx][j] + (letter == 6 ? 1 : 0)) + naturalSemitones[nextLetter];
					interval = upper - written;
				}
				else {
					interval = 1;
				}
				// a trill note that is not above the note (e.g. eis to f) is a semitone up
				if (interval < 0.5f) interval = 1;
			}
			// a trill to the note itself plays it again
			if (interval == 0) interval = 1;
		}
		int main = (j < midiNotes.size() ? midiNotes[j] : (int)notes[j]);
		inst.trillUpper.push_back(main + (int)std::lround(interval));
		inst.trillMainFreqs.push_back(midiToFreq(notes[j]));
		inst.trillUpperFreqs.push_back(midiToFreq(notes[j] + interval));
	}
	// the trill goes by the time of the score, so its speed follows the tempo of a performer the score follows
	int64_t now = scoreMillis();
	int64_t soundMs = noteSoundMs(inst, bar, noteNdx);
	inst.trillStepMs = std::max((int64_t)10, (int64_t)std::lround(1000.0 / std::max(1.0f, sharedData->trillSpeed)));
	inst.trillNextMs = now + inst.trillStepMs;
	inst.trillEndMs = now + soundMs;
	inst.trillVel = std::max(1, std::min(127, velocity));
	inst.trillUp = false;
	inst.trillActive = true;
}

//--------------------------------------------------------------
void Sequencer::stopTrill(Instrument& inst)
{
	// the trill notes that play stop (the notes of the note are stopped by the note off of the note)
	if (!inst.trillActive) return;
	inst.trillActive = false;
	if (inst.trillUp && inst.isMidi()) {
		for (int note : inst.trillUpper) midiNoteOff(inst, note);
	}
	inst.trillUp = false;
}

//--------------------------------------------------------------
void Sequencer::runArticulations(Instrument& inst)
{
	int64_t now = scoreMillis();
	// the drop of an accent, in 80ms after its attack, in steps of GLISSGRAIN
	if (inst.accentDropActive && now - inst.accentDropLastMs >= GLISSGRAIN) {
		inst.accentDropLastMs = now;
		const float dropMs = 80;
		float progress = std::clamp((float)(now - inst.accentDropStartMs) / dropMs, 0.0f, 1.0f);
		float value = inst.accentDropFrom + ((inst.accentDropTo - inst.accentDropFrom) * progress);
		if (inst.isMidi()) {
			midiExpression(inst, (int)std::lround(value));
		}
		else if (inst.sendToPython()) {
#ifdef USEPYO
			execPyo(inst.getName() + ".setAmp(" + std::to_string(value) + ")");
#endif
		}
		if (progress >= 1) inst.accentDropActive = false;
	}
	// a trill goes to its trill notes and back, at its speed, and only up if it has the time to come back before the note ends
	// and to end on the note for a whole step
	if (!inst.trillActive || now < inst.trillNextMs) return;
	inst.trillNextMs += inst.trillStepMs;
	bool up = !inst.trillUp;
	if (up && now + (2 * inst.trillStepMs) > inst.trillEndMs) return;
	if (inst.isMidi()) {
		const std::vector<int>& from = (up ? inst.trillMain : inst.trillUpper);
		const std::vector<int>& to = (up ? inst.trillUpper : inst.trillMain);
		for (int note : from) midiNoteOff(inst, note);
		for (int note : to) midiNoteOn(inst, note, inst.trillVel, 0);
	}
	else if (inst.sendToPython()) {
#ifdef USEPYO
		if (inst.isRhythm()) {
			execPyo(inst.getName() + ".play()");
		}
		else {
			const std::vector<float>& freqs = (up ? inst.trillUpperFreqs : inst.trillMainFreqs);
			std::string list;
			for (size_t f = 0; f < freqs.size(); f++) list += (f > 0 ? "," : "") + std::to_string(freqs[f]);
			execPyo(inst.getName() + ".setFreq(" + (freqs.size() > 1 ? "[" + list + "]" : list) + ")");
		}
#endif
	}
	inst.trillUp = up;
}

//--------------------------------------------------------------
void Sequencer::runDynamicsRamp(Instrument& inst)
{
	if (!inst.dynamicsRampActive) return;
	int64_t timeStamp = scoreMillis();
	if (timeStamp - inst.dynamicsRampLastMs < GLISSGRAIN) return;
	inst.dynamicsRampLastMs = timeStamp;
	float progress = std::clamp((float)(timeStamp - inst.dynamicsRampStartMs) / (float)inst.dynamicsRampDurMs, 0.0f, 1.0f);
	float dynamic = inst.dynamicsRampFrom.first + ((inst.dynamicsRampTo.first - inst.dynamicsRampFrom.first) * progress);
	int midiVel = (int)std::lround(inst.dynamicsRampFrom.second + ((inst.dynamicsRampTo.second - inst.dynamicsRampFrom.second) * progress));
	sendDynamic(inst, std::make_pair(dynamic, midiVel));
	if (progress >= 1) inst.dynamicsRampActive = false;
}

//--------------------------------------------------------------
// starts a glissando from the current note (or chord) to the next one
// every start note gets its own glissando to an end note (see glissandoPairs() in utils.h)
// MIDI and SoundFont instruments play it with pitch bends, with the notes of a chord on separate channels (see midiVoiceChannel())
// this is called before the notes of the glissando start, so their voices are set here
void Sequencer::startGlissando(Instrument& inst, int bar, int barDataCounter)
{
	inst.setGlissandoStart(false);
	inst.glissStart.clear();
	inst.glissEnd.clear();
	inst.glissMidiNotes.clear();
	inst.glissVoices.clear();
	if (inst.notes.find(bar) == inst.notes.end() || barDataCounter >= (int)inst.notes.at(bar).size()) return;
	// the next note is in this bar, or it is the first note of the next bar of the loop
	int nextNote = barDataCounter + 1;
	int nextBarNdx = bar;
	if (nextNote >= (int)inst.notes.at(bar).size()) {
		// a glissando on the last note goes to the first note of the next bar (the same bar if it plays alone)
		nextNote = 0;
		nextBarNdx = nextBar(bar);
	}
	if (inst.notes.find(nextBarNdx) == inst.notes.end() || inst.notes.at(nextBarNdx).empty()) return;
	const std::vector<float>& startNotes = inst.notes.at(bar).at(barDataCounter);
	const std::vector<float>& endNotes = inst.notes.at(nextBarNdx).at(nextNote);
	// no glissando to a rest
	if (startNotes.empty() || endNotes.empty() || startNotes[0] < 0 || endNotes[0] < 0) return;
	std::vector<int> pairs = glissandoPairs(startNotes, endNotes);
	if (pairs.empty() || pairs[0] < 0) return;
	for (size_t i = 0; i < startNotes.size(); i++) {
		inst.glissStart.push_back(startNotes[i]);
		inst.glissEnd.push_back(endNotes[pairs[i]]);
		inst.glissVoices.push_back(startNotes.size() > 1 ? (int)i : 0);
		const std::vector<int>& midiNotes = inst.midiNotes.at(bar).at(barDataCounter);
		inst.glissMidiNotes.push_back(i < midiNotes.size() ? midiNotes[i] : (int)std::round(startNotes[i]));
	}
	inst.glissDurMs = std::max((int64_t)1, (int64_t)inst.glissDursMs.at(bar).at(barDataCounter));
	inst.glissTimeDiff = GLISSGRAIN;
	inst.glissCounter = 0;
	inst.glissStartTimeStamp = inst.glissTimeStamp = scoreMillis();
	inst.setGlissandoStart(true);
	if (inst.isMidi()) {
		// the bends of the start, before the notes start
		sendGlissando(inst, 0);
		// the quarter tone of the first note is part of the bend above, so it is not sent again before the notes start (see update())
		inst.lastPitchBendSent = (int)std::lround(std::clamp((inst.glissStart[0] - inst.glissMidiNotes[0]) * 8192.0f / (float)inst.bendRange, -8192.0f, 8191.0f));
	}
}

//--------------------------------------------------------------
void Sequencer::sendGlissando(Instrument& inst, float progress)
{
	if (inst.isMidi()) {
		for (size_t i = 0; i < inst.glissStart.size(); i++) {
			float pitch = inst.glissStart[i] + ((inst.glissEnd[i] - inst.glissStart[i]) * progress);
			// the bend is relative to the MIDI note that is played, and it can't go further than 12 semitones
			float range = (float)inst.bendRange;
			float bend = std::clamp(pitch - (float)inst.glissMidiNotes[i], -range, range);
			midiPitchBend(inst, (int)std::lround(std::clamp(bend * 8192.0f / range, -8192.0f, 8191.0f)), inst.glissVoices[i]);
		}
		return;
	}
	OscMessage m;
	std::string s = "";
	m.setAddress("/" + inst.getName() + "/note");
	if (inst.sendToPython() && inst.glissStart.size() > 1) s += "[";
	for (size_t i = 0; i < inst.glissStart.size(); i++) {
		float midiNote = inst.glissStart[i] + ((inst.glissEnd[i] - inst.glissStart[i]) * progress);
		if (inst.sendToPython()) {
#ifdef USEPYO
			if (i > 0) s += ",";
			s += std::to_string(midiToFreq(midiNote));
#endif
		}
		else {
			if (inst.sendMIDI()) m.addFloatArg(midiNote);
			else m.addFloatArg(midiToFreq(midiNote));
		}
	}
	if (inst.sendToPython()) {
#ifdef USEPYO
		if (s[0] == '[') s += "]";
		std::string pyoStr = inst.getName() + ".setFreq(" + s + ")";
		execPyo(pyoStr);
#endif
	}
	else {
		sendOsc(m);
	}
}

//--------------------------------------------------------------
void Sequencer::runGlissando(Instrument& inst)
{
	// here we run a glissando that has been started by the function above, every GLISSGRAIN ms
	// its pitches depend on the time since it started, so they reach the end notes at the end of its duration
	if (!inst.getGlissandoStart()) return;
	// the time of the score, so a glissando lasts its note also when the score follows a performer at another tempo
	int64_t timeStamp = scoreMillis();
	if (inst.glissCounter > 0 && timeStamp - inst.glissTimeStamp < inst.glissTimeDiff) return;
	float progress = std::clamp((float)(timeStamp - inst.glissStartTimeStamp) / (float)inst.glissDurMs, 0.0f, 1.0f);
	sendGlissando(inst, progress);
	if (inst.isMidi()) {
		// the next note sends its pitch bend for quarter tones again (see update())
		inst.lastPitchBendSent = INT_MIN;
	}
	inst.glissCounter++;
	inst.glissTimeStamp = timeStamp;
	if (progress >= 1) inst.setGlissandoStart(false);
}

//--------------------------------------------------------------
void Sequencer::sendToParts(OscMessage m, bool delay)
{
	for (auto it = sharedData->grouppedOSCClients.begin(); it != sharedData->grouppedOSCClients.end(); ++it) {
		if (logged("osc part " + sharedData->instruments[*it].getName() + " " + oscText(m))) continue;
		if (sharedData->instruments[*it].hasDelay() && delay) {
			std::pair<OscMessage, unsigned long> p = std::make_pair(m, Clock::millis());
			sharedData->instruments[*it].oscFifo.push_back(p);
		}
		else {
			sharedData->instruments[*it].scorePartSender->send(m);
		}
	}
}

//--------------------------------------------------------------
void Sequencer::sendSequencerStateToParts(bool state)
{
	OscMessage m;
	m.setAddress("/seq");
	m.addBoolArg(state);
	sendToParts(m, false);
	m.clear();
}

//--------------------------------------------------------------
void Sequencer::sendLoopIndexToParts()
{
	OscMessage m;
	m.setAddress("/loopndx");
	m.addIntArg(sharedData->loopIndex);
	sendToParts(m, false);
	m.clear();
}

//--------------------------------------------------------------
void Sequencer::sendStopCountdownToParts()
{
	OscMessage m;
	m.setAddress("/nocountdown");
	m.addIntArg(1); // dummy arg
	sendToParts(m, true);
	m.clear();
}

//--------------------------------------------------------------
void Sequencer::sendCountdownToParts(int countdown)
{
	OscMessage m;
	m.setAddress("/countdown");
	m.addIntArg(countdown);
	sendToParts(m, true);
	m.clear();
}

//--------------------------------------------------------------
void Sequencer::sendFinishToParts(bool finishState)
{
	OscMessage m;
	m.setAddress("/finish");
	m.addBoolArg(finishState);
	sendToParts(m, true);
	m.clear();
}

//--------------------------------------------------------------
std::string Sequencer::setSeqOscAddress(std::string instName, std::string s, bool checking)
{
	std::string address = "/" + instName;
	if (checking) address += "/checking";
	address += s;
	return address;
}

//--------------------------------------------------------------
void Sequencer::fireNote(std::map<int, Instrument>::iterator instMapIt, int bar, uint64_t timeStamp, bool checking)
{
	// an instrument added while the sequencer plays waits for the start of the next bar (see below, where the bar data counters are reset)
	if (!instMapIt->second.timeSynced) return;
	if (instMapIt->second.hasNotesInBar(bar)) {
		if (instMapIt->second.mustFireStep(timeStamp, bar, sharedData->tempo[bar])) {
			// the bar played before this one, also when the sequencer has switched to another loop
			int prevBarNdx = (int)sharedData->thisBarIndex - 1 < 0 ? (int)sharedData->loopData[sharedData->loopIndex].size() - 1 : (int)sharedData->thisBarIndex - 1;
			int prevBar = (previousBar >= 0 ? previousBar : sharedData->loopData[sharedData->loopIndex][prevBarNdx]);
			// the first note of a bar is tied to the last note of the previous bar only if they are the same notes (see tiedAcrossBars())
			bool tiedFromPrevBar = (previousBar >= 0 && !sequencerStart && tiedAcrossBars(instMapIt->second, previousBar, bar));
			// a slur at the end of the previous bar goes on to the first note of this bar
			bool slurredFromPrevBar = (previousBar >= 0 && !sequencerStart && !tiedFromPrevBar &&
					!instMapIt->second.isSlurred[previousBar].empty() && instMapIt->second.isSlurred[previousBar].back());
			// the dynamic of this note (see noteDynamics())
			std::pair<float, int> dynamics = noteDynamics(instMapIt->second, bar);
			// if we have a note, not a rest, and the current instrument is not muted
			if (instMapIt->second.hasNotesInStep(bar) && !mutedForSound(instMapIt->second)) {
				// first determine if we must skip sending notes that have 100% note on duration and are the same as the previous one
				std::vector<bool> isNoteSame(instMapIt->second.midiNotes[bar][instMapIt->second.barDataCounter].size(), false);
				// do the same for previous notes, as in case of different notes, we must also send note off messages for previous notes
				int prevNoteNdx;
				int barLocal;
				// have to check for same notes and rests
				if (instMapIt->second.barDataCounter > 0) {
					barLocal = bar;
					prevNoteNdx = instMapIt->second.barDataCounter - 1;
				}
				else {
					barLocal = prevBar;
					prevNoteNdx = (int)instMapIt->second.midiNotes[prevBar].size() - 1;
				}
				std::vector<bool> isNoteSamePrevious(instMapIt->second.midiNotes[barLocal][prevNoteNdx].size(), false);
				int sameNoteNdx = 0;
				if (instMapIt->second.getDurPercentage(bar) == 100) {
					// store booleans for the current notes
					for (auto it = instMapIt->second.midiNotes[bar][instMapIt->second.barDataCounter].begin(); it != instMapIt->second.midiNotes[bar][instMapIt->second.barDataCounter].end(); ++it) {
						for (auto it2 = instMapIt->second.midiNotes[barLocal][prevNoteNdx].begin(); it2 != instMapIt->second.midiNotes[barLocal][prevNoteNdx].end(); ++it2) {
							if (*it == *it2) {
								isNoteSame[sameNoteNdx] = true;
								break;
							}
						}
						sameNoteNdx++;
					}
					// then do the same for the previous notes
					sameNoteNdx = 0;
					for (auto it = instMapIt->second.midiNotes[barLocal][prevNoteNdx].begin(); it != instMapIt->second.midiNotes[barLocal][prevNoteNdx].end(); ++it) {
						for (auto it2 = instMapIt->second.midiNotes[bar][instMapIt->second.barDataCounter].begin(); it2 != instMapIt->second.midiNotes[bar][instMapIt->second.barDataCounter].end(); ++it2) {
							if (*it == *it2) {
								isNoteSamePrevious[sameNoteNdx] = true;
								break;
							}
						}
						sameNoteNdx++;
					}
				}
				// a previous note slurred to this one ends after this one starts (see below), so the keys they share keep sounding
				// from the previous note, without a note on, and without the note off of the slur (which would stop the note that has
				// just started, as it is the same key on the same channel, e.g. a slurred chord in a bar that plays again)
				// they end with the note off of this note, when it ends
				bool slurredFromPrevNote = (instMapIt->second.getBarDataCounter() > 0 ?
						(instMapIt->second.isNoteSlurred(bar, instMapIt->second.getBarDataCounter()-1) &&
						 !instMapIt->second.isNoteTied(bar, instMapIt->second.getBarDataCounter()-1)) : slurredFromPrevBar);
				const std::vector<int>& thisNotes = instMapIt->second.midiNotes[bar][instMapIt->second.barDataCounter];
				const std::vector<int>& prevNotes = instMapIt->second.midiNotes[barLocal][prevNoteNdx];
				std::vector<bool> heldFromPrev(thisNotes.size(), false), heldPrev(prevNotes.size(), false);
				if (slurredFromPrevNote) {
					for (size_t a = 0; a < thisNotes.size(); a++) {
						for (size_t b = 0; b < prevNotes.size(); b++) {
							if (thisNotes[a] == prevNotes[b]) heldFromPrev[a] = heldPrev[b] = true;
						}
					}
				}
				if (!instMapIt->second.isMidi()) { // send OSC message
					// if the toggle is on and the note is not slurred or tied, send a note off
					if (instMapIt->second.getSeqToggle()) {
						if (!instMapIt->second.isNoteSlurred(bar, instMapIt->second.getBarDataCounter()) && \
								!noteTiedToNext(instMapIt->second, bar, instMapIt->second.getBarDataCounter())) {
							if (instMapIt->second.sendToPython()) {
#ifdef USEPYO
								std::string pyoStr = instMapIt->second.getName();
								if (!instMapIt->second.isRhythm()) {
									pyoStr += ".setAmp(0)";
									execPyo(pyoStr);
								}
#endif
							}
							else {
								OscMessage m;
								m.setAddress(setSeqOscAddress(instMapIt->second.getName(), "/dynamics", checking));
								m.addIntArg(0);
								sendOsc(m);
								m.clear();
							}
							visualEditorElement(instMapIt, bar, instMapIt->second.getBarDataCounter(), false);
						}
					}
					else {
						// a glissando that is still running stops when the next note starts, so that its last pitch doesn't bend the new note
						// (its last step can come at the same time as the next note, after it)
						instMapIt->second.setGlissandoStart(false);
						// the same for a crescendo or diminuendo during the previous note, and for its articulation (an accent's drop, or a trill)
						instMapIt->second.dynamicsRampActive = false;
						instMapIt->second.accentDropActive = false;
						stopTrill(instMapIt->second);
						bool sendData;
						if (instMapIt->second.getBarDataCounter() > 0) {
							if (!instMapIt->second.isNoteTied(bar, instMapIt->second.getBarDataCounter()-1)) {
								sendData = true;
							}
							else {
								sendData = false;
							}
						}
						else {
							sendData = !tiedFromPrevBar;
						}
						if (instMapIt->second.glissandi.at(bar).at(instMapIt->second.getBarDataCounter()) == 1) {
							startGlissando(instMapIt->second, bar, instMapIt->second.getBarDataCounter());
						}
						if (sendData) {
							OscMessage m;
							m.setAddress(setSeqOscAddress(instMapIt->second.getName(), "/articulation", checking));
							for (auto it = instMapIt->second.articulations[bar][instMapIt->second.getBarDataCounter()].begin(); it != instMapIt->second.articulations[bar][instMapIt->second.getBarDataCounter()].end(); ++it) {
								m.addStringArg(sharedData->articulSyms[*it]);
							}
							sendOsc(m);
							m.clear();
							if (instMapIt->second.hasText(bar)) {
								m.setAddress(setSeqOscAddress(instMapIt->second.getName(), "/text", checking));
								m.addStringArg(instMapIt->second.getText(bar));
								sendOsc(m);
								m.clear();
							}
							if (!instMapIt->second.sendToPython()) {
								m.setAddress(setSeqOscAddress(instMapIt->second.getName(), "/note", checking));
							}
							int i = 0;
							std::string s = "";
							if (instMapIt->second.sendToPython() && instMapIt->second.notes[bar][instMapIt->second.getBarDataCounter()].size() > 1) {
								s += "[";
							}
							for (auto it = instMapIt->second.notes[bar][instMapIt->second.getBarDataCounter()].begin(); it != instMapIt->second.notes[bar][instMapIt->second.getBarDataCounter()].end(); ++it) {
								if (instMapIt->second.sendToPython()) {
									if (i > 0) s += ",";
									s += std::to_string(midiToFreq(*it));
								}
								else {
									// a rhythmic instrument sends the note set with \instname.note, if it has one
									float note = (instMapIt->second.isRhythm() && instMapIt->second.rhythmNote >= 0 ? (float)instMapIt->second.rhythmNote : *it);
									if (instMapIt->second.sendMIDI()) m.addFloatArg(note);
									else m.addFloatArg(midiToFreq(note));
								}
								i++;
							}
							if (instMapIt->second.sendToPython()) {
#ifdef USEPYO
								if (i > 1) s += "]";
								if (!instMapIt->second.isRhythm()) {
									std::string pyoStr = instMapIt->second.getName() + ".setFreq(" + s + ")";
									execPyo(pyoStr);
								}
#endif
							}
							else {
								sendOsc(m);
								m.clear();
							}
							if (instMapIt->second.sendToPython()) {
#ifdef USEPYO
								// the articulations of the note set its amplitude as they set the velocity of a MIDI note (see above)
								// and an accent drops from its attack to the level of the note (a note in a crescendo or diminuendo
								// has its amplitude from them, see startDynamicsRamp())
								std::pair<float, int> rampCheck;
								float amp = dynamics.first;
								if (!dynamicsRampTarget(instMapIt->second, bar, instMapIt->second.getBarDataCounter(), rampCheck)) {
									std::pair<int, int> levels = articulationLevels(instMapIt->second, bar, instMapIt->second.getBarDataCounter(), dynamics.second);
									if (dynamics.second > 0 && (levels.first != dynamics.second || levels.second != dynamics.second)) {
										float attack = dynamics.first * (float)levels.first / (float)dynamics.second;
										float body = dynamics.first * (float)levels.second / (float)dynamics.second;
										amp = std::min(1.0f, attack);
										if (body < attack) startAccentDrop(instMapIt->second, amp, std::min(1.0f, body));
									}
								}
								std::string pyoStr = instMapIt->second.getName();
								pyoStr += (".setAmp(" + std::to_string(amp) + ")");
								execPyo(pyoStr);
								// the envelopes its attributes follow start with the note, and last as long as it sounds (see \env)
								if (instMapIt->second.pyoEnvelopes) {
									double seconds = (double)noteSoundMs(instMapIt->second, bar, instMapIt->second.getBarDataCounter()) / 1000.0;
									execPyo(instMapIt->second.getName() + ".triggerEnvs(" + std::to_string(std::max(0.001, seconds)) + ")");
								}
								if (hasArticulation(instMapIt->second, bar, instMapIt->second.getBarDataCounter(), 2)) {
									startTrill(instMapIt->second, bar, instMapIt->second.getBarDataCounter(), dynamics.second);
								}
								if (instMapIt->second.isRhythm()) {
									pyoStr.clear();
									pyoStr = instMapIt->second.getName() + ".play()";
									execPyo(pyoStr);
								}
#endif
							}
							else {
								m.setAddress(setSeqOscAddress(instMapIt->second.getName(), "/dynamics", checking));
								if (instMapIt->second.sendMIDI()) m.addIntArg(dynamics.second);
								else m.addFloatArg(dynamics.first);
								sendOsc(m);
								m.clear();
							}
							// a note in a crescendo or diminuendo changes its dynamic during its duration
							std::pair<float, int> rampTarget;
							if (dynamicsRampTarget(instMapIt->second, bar, instMapIt->second.getBarDataCounter(), rampTarget)) {
								startDynamicsRamp(instMapIt->second, bar, dynamics, rampTarget);
							}
							visualEditorElement(instMapIt, bar, instMapIt->second.getBarDataCounter(), true);
						}
						else {
							// a note tied from the previous note is not played again, but its token is highlighted in the editor
							// in place of the token of the previous note (e.g. 4 in c'4~ 4)
							visualEditorElement(instMapIt, bar, instMapIt->second.getBarDataCounter(), true);
						}
						// if the previous note was slurred, but not tied, deactivate the editor element
						if (instMapIt->second.getBarDataCounter() > 0) {
							if (instMapIt->second.isNoteSlurred(bar, instMapIt->second.getBarDataCounter()-1) && \
									!instMapIt->second.isNoteTied(bar, instMapIt->second.getBarDataCounter()-1)) {
								visualEditorElement(instMapIt, bar, instMapIt->second.getBarDataCounter()-1, false);
							}
						}
						else if (slurredFromPrevBar) {
							visualEditorElement(instMapIt, prevBar, (int)instMapIt->second.notes[prevBar].size()-1, false);
						}
					}
				}
				// sending MIDI
				else {
					if (instMapIt->second.getSeqToggle()) {
						if (!instMapIt->second.isNoteSlurred(bar, instMapIt->second.getBarDataCounter()) && \
								!noteTiedToNext(instMapIt->second, bar, instMapIt->second.getBarDataCounter())) {
							// a trill ends with the note, with the note off of its trill notes, if they play (see startTrill())
							stopTrill(instMapIt->second);
							sameNoteNdx = 0;
							for (auto it = instMapIt->second.midiNotes[bar][instMapIt->second.getBarDataCounter()].begin(); it != instMapIt->second.midiNotes[bar][instMapIt->second.getBarDataCounter()].end(); ++it) {
								if (!isNoteSame[sameNoteNdx++]) {
									midiNoteOff(instMapIt->second, *it);
								}
							}
							visualEditorElement(instMapIt, bar, instMapIt->second.getBarDataCounter(), false);
						}
					}
					else {
						// a glissando that is still running stops when the next note starts, so that its last pitch doesn't bend the new note
						// (its last step can come at the same time as the next note, after it)
						instMapIt->second.setGlissandoStart(false);
						// the same for a crescendo or diminuendo during the previous note, and for its articulation (an accent's drop, or a trill)
						instMapIt->second.dynamicsRampActive = false;
						instMapIt->second.accentDropActive = false;
						stopTrill(instMapIt->second);
						bool sendData;
						if (instMapIt->second.getBarDataCounter() > 0) {
							if (!instMapIt->second.isNoteTied(bar, instMapIt->second.getBarDataCounter()-1)) {
								sendData = true;
							}
							else {
								sendData = false;
							}
						}
						else {
							sendData = !tiedFromPrevBar;
						}
						if (instMapIt->second.glissandi.at(bar).at(instMapIt->second.getBarDataCounter()) == 1) {
							startGlissando(instMapIt->second, bar, instMapIt->second.getBarDataCounter());
						}
						if (sendData) {
							//std::cout << "bar: " << bar << ", barLocal: " << barLocal << ", prevNoteNdx: " << prevNoteNdx << std::endl;
							//midiOuts[midiPortsMap[instMapIt->second.getMidiPort()]].sendPitchBend(instMapIt->second.getMidiChan(), instMapIt->second.getPitchBendVal(bar));
							// check here if we have 100% duration and a different previous note
							// in this case, we must send a note off message for this previous note
							// together with the note on messsage for the current note
							if (!sequencerStart && instMapIt->second.getDurPercentage(bar) == 100) {
								sameNoteNdx = 0;
								for (auto it = instMapIt->second.midiNotes[barLocal][prevNoteNdx].begin(); it != instMapIt->second.midiNotes[barLocal][prevNoteNdx].end(); ++it) {
									if (!isNoteSamePrevious[sameNoteNdx++]) {
										midiNoteOff(instMapIt->second, *it);
									}
								}
							}
							// quarter tones are played with a pitch bend, sent when it changes, before the note on messages
							// a note with a glissando has its bends from startGlissando(), which include its quarter tones
							// and a chord whose notes bend differently (e.g. a cluster with quarter tones) plays each bend on a channel of its own
							std::vector<int> chordVoicesOfNotes = chordVoices(instMapIt->second, bar, instMapIt->second.getBarDataCounter());
							if (!chordVoicesOfNotes.empty()) {
								sendChordBends(instMapIt->second, bar, instMapIt->second.getBarDataCounter());
							}
							else if (instMapIt->second.isMidi() && instMapIt->second.glissandi.at(bar).at(instMapIt->second.getBarDataCounter()) != 1) {
								// the bend of a quarter tone is stored for a range of 12 semitones (see parseMelodicLine()), and sent for the range of the instrument
								int pitchBend = (int)std::lround((double)instMapIt->second.getPitchBendVal(bar) * 12.0 / instMapIt->second.bendRange);
								if (pitchBend != instMapIt->second.lastPitchBendSent) {
									midiPitchBend(instMapIt->second, pitchBend);
									instMapIt->second.lastPitchBendSent = pitchBend;
								}
							}
							// a note in a crescendo or diminuendo starts with the velocity of the louder end of the ramp
							// and the expression controller changes its level during its duration (see startDynamicsRamp())
							// other notes play with full expression
							int noteVel = dynamics.second;
							std::pair<float, int> rampTarget;
							if (dynamicsRampTarget(instMapIt->second, bar, instMapIt->second.getBarDataCounter(), rampTarget)) {
								noteVel = startDynamicsRamp(instMapIt->second, bar, dynamics, rampTarget);
							}
							else {
								if (instMapIt->second.lastExpressionSent != 127) midiExpression(instMapIt->second, 127);
								// the articulations of the note: an accent or a marcato starts louder and drops to the level of the note
								// with the expression controller, and a tenuto or a portato is a little louder (a note in a crescendo
								// or a diminuendo has its level from them, see startDynamicsRamp())
								std::pair<int, int> levels = articulationLevels(instMapIt->second, bar, instMapIt->second.getBarDataCounter(), noteVel);
								noteVel = levels.first;
								if (levels.second < levels.first) {
									startAccentDrop(instMapIt->second, 127, (float)std::lround(127.0 * levels.second / std::max(1, levels.first)));
								}
							}
							// then send the note on messages
							// the notes of a chord with a glissando play on a channel each, so each bends on its own (see startGlissando())
							bool chordGlissando = instMapIt->second.glissandi.at(bar).at(instMapIt->second.getBarDataCounter()) == 1 &&
								instMapIt->second.midiNotes[bar][instMapIt->second.barDataCounter].size() > 1;
							sameNoteNdx = 0;
							for (auto it = instMapIt->second.midiNotes[bar][instMapIt->second.barDataCounter].begin(); it != instMapIt->second.midiNotes[bar][instMapIt->second.barDataCounter].end(); ++it) {
								int voice = (chordGlissando ? sameNoteNdx : (sameNoteNdx < (int)chordVoicesOfNotes.size() ? chordVoicesOfNotes[sameNoteNdx] : 0));
								bool held = heldFromPrev[sameNoteNdx];
								if ((!isNoteSame[sameNoteNdx++] && !held) || sequencerStart) {
									midiNoteOn(instMapIt->second, *it, noteVel, voice);
								}
							}
							if (hasArticulation(instMapIt->second, bar, instMapIt->second.getBarDataCounter(), 2)) {
								startTrill(instMapIt->second, bar, instMapIt->second.getBarDataCounter(), dynamics.second);
							}
							visualEditorElement(instMapIt, bar, instMapIt->second.getBarDataCounter(), true);
						}
						else {
							// a note tied from the previous note is not played again, but its token is highlighted in the editor
							// in place of the token of the previous note (e.g. 4 in c'4~ 4)
							visualEditorElement(instMapIt, bar, instMapIt->second.getBarDataCounter(), true);
						}
						// if the previous note was slurred, but not tied, send the note off message after the note on of the new note
						if (instMapIt->second.getBarDataCounter() > 0) {
							if (instMapIt->second.isNoteSlurred(bar, instMapIt->second.getBarDataCounter()-1) && \
									!instMapIt->second.isNoteTied(bar, instMapIt->second.getBarDataCounter()-1)) {
								sameNoteNdx = 0;
								for (auto it = instMapIt->second.midiNotes[bar][instMapIt->second.getBarDataCounter()-1].begin(); it != instMapIt->second.midiNotes[bar][instMapIt->second.getBarDataCounter()-1].end(); ++it) {
									bool held = (sameNoteNdx < (int)heldPrev.size() && heldPrev[sameNoteNdx]);
									if (!isNoteSamePrevious[sameNoteNdx++] && !held) {
										midiNoteOff(instMapIt->second, *it);
									}
								}
								visualEditorElement(instMapIt, bar, instMapIt->second.getBarDataCounter()-1, false);
							}
						}
						// the same for a slur at the end of the previous bar
						else if (slurredFromPrevBar) {
							sameNoteNdx = 0;
							for (auto it = instMapIt->second.midiNotes[prevBar].back().begin(); it != instMapIt->second.midiNotes[prevBar].back().end(); ++it) {
								bool held = (sameNoteNdx < (int)heldPrev.size() && heldPrev[sameNoteNdx]);
								if (!isNoteSamePrevious[sameNoteNdx++] && !held) {
									midiNoteOff(instMapIt->second, *it);
								}
							}
							visualEditorElement(instMapIt, prevBar, (int)instMapIt->second.notes[prevBar].size()-1, false);
						}
					}
				}
			}
			else {
				// a glissando that is still running stops at a rest too, and so does the articulation of the note before it
				instMapIt->second.setGlissandoStart(false);
				instMapIt->second.dynamicsRampActive = false;
				instMapIt->second.accentDropActive = false;
				stopTrill(instMapIt->second);
				// a rest is highlighted in the editor for its whole duration, if it is written as a rest (see Workspace::getActiveEditorNoteSpans())
				// so it is set when it starts, and the next note or rest replaces it
				// this branch is also called for the notes of a muted instrument, which are not highlighted, and stop the highlight of a rest
				// a muted instrument highlights nothing, also not its rests
				if (!instMapIt->second.getSeqToggle()) {
					if (!instMapIt->second.hasNotesInStep(bar) && !mutedForSound(instMapIt->second)) {
						visualEditorRest(instMapIt, bar, instMapIt->second.getBarDataCounter());
					}
					else {
						visualEditorClear(instMapIt);
					}
				}
				if (!instMapIt->second.isMidi()) {
					// in case of a rest, send a 0 dynamic to make sure the instMapInstrument will stop
					OscMessage m;
					m.setAddress(setSeqOscAddress(instMapIt->second.getName(), "/dynamics", checking));
					m.addIntArg(0);
					sendOsc(m);
					m.clear();
				}
				else {
					// send all sound off with CC #120 with value 0
					midiAllSoundOff(instMapIt->second);
				}
			}
			if (sharedData->animate && !instMapIt->second.getSeqToggle()) {
				visualActiveNote(instMapIt);
			}
			// the functions bound to the instrument, at the start of a step (with its note on, not its note off)
			// the steps of a binding are the notes of the instrument (see Function::setBind()), so rests and notes tied from the note
			// before don't count, and a function is called only at a step that starts a note
			if (!instMapIt->second.getSeqToggle() && !twinPass) {
				int step = instMapIt->second.getBarDataCounter();
				Instrument& inst = instMapIt->second;
				auto startsNoteAt = [&](int i) {
					return (i < (int)inst.midiNotes[bar].size() && !inst.midiNotes[bar][i].empty() && inst.midiNotes[bar][i][0] >= 0 &&
							!(i > 0 && inst.isNoteTied(bar, i - 1)));
				};
				bool startsNote = startsNoteAt(step);
				// the number of the note in the bar, and the notes of the bar
				int noteNdx = 0, numNotes = 0;
				for (int i = 0; i < (int)inst.midiNotes[bar].size(); i++) {
					if (!startsNoteAt(i)) continue;
					if (i < step) noteNdx++;
					numNotes++;
				}
				// collect the names of the functions to call while holding the lock
				// and call them after releasing it, as calling a function locks it again
				std::vector<std::string> funcsToCall;
				{
					std::lock_guard<std::mutex> lock(sharedData->functionsMutex);
					for (auto func = sharedData->functions.begin(); func != sharedData->functions.end(); ++func) {
						if (func->second.getBoundInst() == instMapIt->first) {
							// at the start of a bar, the calling step goes on from the bar that ended (see Function::resetCallingStep())
							if (step == 0) func->second.resetCallingStep();
							func->second.setBarSteps(numNotes);
							if (startsNote && func->second.getCallingStep() == noteNdx) {
								func->second.addStepIncrement();
								funcsToCall.push_back(func->second.getName());
							}
						}
					}
				}
				for (const std::string& funcName : funcsToCall) {
					visualBoundFunction(instMapIt, funcName);
				}
			}
			// toggleSeqToggle() takes care to increment the barDataCounter of the class
			// but before doing that, store the current data counter to a temp var
			// this is used for sending all notes off, which is nessary for a suddent stop of the sequencer
			// or for stopping the sequencer when the notes duration is set to 100%
			instMapIt->second.storeTempBarDataCounter();
			instMapIt->second.toggleSeqToggle(bar);
		}
	}
}

//--------------------------------------------------------------
void Sequencer::callStepFunctions(int bar, uint64_t timeStamp)
{
	if (sharedData->beatCounter < 0 || !sharedData->tempoMs.count(bar) || !sharedData->denominator.count(bar)) return;
	double beatUs = sharedData->tempoMs[bar] * 1000.0;
	if (beatUs <= 0) return;
	// where the sequencer is in the bar, in whole notes: the beats before the one it is in, and how far into it
	double fraction = std::clamp((double)((int64_t)timeStamp - (int64_t)tickCounter) / beatUs, 0.0, 0.999999);
	double position = ((double)sharedData->beatCounter + fraction) / (double)std::max(1, sharedData->denominator[bar]);
	int step = (int)std::floor((position * (double)std::max(1, sharedData->seqResolution)) + 1e-9);
	if (step <= lastStepInBar) return;
	// the names of the functions are collected while holding the lock, and they are called after it is released (see fireNote())
	std::vector<std::string> funcsToCall;
	{
		std::lock_guard<std::mutex> lock(sharedData->functionsMutex);
		for (auto func = sharedData->functions.begin(); func != sharedData->functions.end(); ++func) {
			// binding to the number of instruments + 4, binds a function to the steps of \score.seqres
			if (func->second.getBoundInst() == (int)sharedData->instruments.size() + 4) funcsToCall.push_back(func->second.getName());
		}
	}
	if (funcsToCall.empty()) {
		lastStepInBar = step;
		sharedData->seqStep = lastStepInBar + 1;
		return;
	}
	while (lastStepInBar < step) {
		lastStepInBar++;
		// the step of the bar, from 1 (\score.seqstep), which starts again at every bar
		sharedData->seqStep = lastStepInBar + 1;
		// every step counts for startat and every (see Function::countEvent())
		std::vector<std::string> funcsOfStep;
		{
			std::lock_guard<std::mutex> lock(sharedData->functionsMutex);
			for (auto func = sharedData->functions.begin(); func != sharedData->functions.end(); ++func) {
				if (func->second.getBoundInst() == (int)sharedData->instruments.size() + 4 && func->second.countEvent()) funcsOfStep.push_back(func->second.getName());
			}
		}
		for (const std::string& funcName : funcsOfStep) callBoundFunction(funcName);
	}
}

//--------------------------------------------------------------
void Sequencer::clearDelayedVisuals()
{
	delayedVisuals.clear();
}

//--------------------------------------------------------------
void Sequencer::runDelayedVisuals(int64_t now)
{
	while (!delayedVisuals.empty() && delayedVisuals.begin()->first <= now) {
		std::function<void()> fn = delayedVisuals.begin()->second;
		delayedVisuals.erase(delayedVisuals.begin());
		fn();
	}
}

//--------------------------------------------------------------
void Sequencer::visual(Instrument& inst, std::function<void()> fn)
{
	// the twins of monitored instruments show nothing (see runMonitor())
	if (twinPass) return;
	if (aheadPass && inst.getDelayTime() > 0) delayedVisuals.emplace((int64_t)Clock::micros() + inst.getDelayTime(), fn);
	else fn();
}

//--------------------------------------------------------------
void Sequencer::visualEditorElement(std::map<int, Instrument>::iterator instMapIt, int bar, int ndx, bool active)
{
	int instNdx = instMapIt->first;
	visual(instMapIt->second, [this, instNdx, bar, ndx, active]() { frontend->notePlaying(instNdx, bar, ndx, active); });
}

//--------------------------------------------------------------
void Sequencer::visualEditorRest(std::map<int, Instrument>::iterator instMapIt, int bar, int ndx)
{
	int instNdx = instMapIt->first;
	visual(instMapIt->second, [this, instNdx, bar, ndx]() { frontend->restPlaying(instNdx, bar, ndx); });
}

//--------------------------------------------------------------
void Sequencer::visualEditorClear(std::map<int, Instrument>::iterator instMapIt)
{
	int instNdx = instMapIt->first;
	visual(instMapIt->second, [this, instNdx]() { frontend->nothingPlaying(instNdx); });
}

//--------------------------------------------------------------
void Sequencer::visualActiveNote(std::map<int, Instrument>::iterator instMapIt)
{
	int instNdx = instMapIt->first;
	int ndx = instMapIt->second.getBarDataCounter();
	SharedData *sData = sharedData;
	visual(instMapIt->second, [sData, instNdx, ndx]() {
		auto it = sData->instruments.find(instNdx);
		if (it != sData->instruments.end()) it->second.setActiveNote(ndx);
	});
}

//--------------------------------------------------------------
void Sequencer::visualBoundFunction(std::map<int, Instrument>::iterator instMapIt, std::string funcName)
{
	visual(instMapIt->second, [this, funcName]() { callBoundFunction(funcName); });
}

//--------------------------------------------------------------
bool Sequencer::mutedForSound(Instrument& inst)
{
	// the instrument the score follows is played by the performer, not by LiveLily
	int followed = followInst;
	if (followed >= 0) {
		auto it = sharedData->instruments.find(followed);
		if (it != sharedData->instruments.end() && &it->second == &inst) return true;
	}
	if (inst.soundMuteState >= 0) return inst.soundMuteState == 1;
	return inst.isMuted();
}

//--------------------------------------------------------------
int64_t Sequencer::barDurUs(int bar)
{
	if (sharedData->numBeats.find(bar) == sharedData->numBeats.end() || sharedData->tempo.find(bar) == sharedData->tempo.end()) return 0;
	return (int64_t)((double)sharedData->numBeats[bar] * sharedData->tempo[bar] * 1000.0);
}

//--------------------------------------------------------------
void Sequencer::advancePosition(int& loopNdx, int& barNdx)
{
	auto loopIt = sharedData->loopData.find(loopNdx);
	if (loopIt != sharedData->loopData.end() && barNdx + 1 < (int)loopIt->second.size()) {
		barNdx++;
		return;
	}
	// at the end of the loop, another loop that has been called starts, as in threadedFunction()
	if (updateSequencer && !sharedData->loopData[sharedData->tempLoopIndex].empty()) loopNdx = sharedData->tempLoopIndex;
	barNdx = 0;
}

//--------------------------------------------------------------
void Sequencer::syncDelayedInstrument(std::map<int, Instrument>::iterator instMapIt, int loopNdx, int barNdx, int64_t scoreBarStart, int64_t now, bool onlyIfChanged)
{
	Instrument& inst = instMapIt->second;
	// in the time of the score, as now and the start of the bar are (see scoreDelay())
	int64_t delay = scoreDelay(inst);
	// the instrument plays now what the score plays after its delay
	// so we find the bar of the score at that time, from the bar of the score and the time it starts
	int64_t barStart = scoreBarStart;
	int64_t target = now + delay;
	for (int i = 0; i < 10000; i++) {
		auto loopIt = sharedData->loopData.find(loopNdx);
		if (loopIt == sharedData->loopData.end() || barNdx >= (int)loopIt->second.size()) return;
		int64_t dur = barDurUs(loopIt->second[barNdx]);
		if (dur <= 0 || barStart + dur > target) break;
		barStart += dur;
		advancePosition(loopNdx, barNdx);
	}
	if (onlyIfChanged && inst.soundSynced && inst.soundLoopIndex == loopNdx && inst.soundBarIndex == barNdx) return;
	// notes that sound from another bar are stopped
	if (inst.soundSynced) silenceInstrument(inst);
	int bar = sharedData->loopData[loopNdx][barNdx];
	// the instrument starts this bar its delay before the score does
	int64_t realBarStart = barStart - delay;
	// and plays from its first step that hasn't started yet
	int step = 0;
	int64_t stepStart = 0;
	if (now > realBarStart && sharedData->tempo.find(bar) != sharedData->tempo.end()) {
		int numSteps = (inst.durs.find(bar) != inst.durs.end() ? (int)inst.durs[bar].size() : 0);
		while (step < numSteps && realBarStart + inst.stepStartUs(bar, step, sharedData->tempo[bar]) < now) step++;
		stepStart = inst.stepStartUs(bar, step, sharedData->tempo[bar]);
	}
	inst.soundLoopIndex = loopNdx;
	inst.soundBarIndex = barNdx;
	inst.soundBar = bar;
	inst.soundBarStart = realBarStart;
	inst.soundPrevBar = -1;
	inst.soundFirstStep = true;
	inst.setSeqStep(step, realBarStart + stepStart);
	inst.setGlissandoStart(false);
	inst.dynamicsRampActive = false;
	inst.soundSynced = true;
}

//--------------------------------------------------------------
void Sequencer::playDelayedInstrument(std::map<int, Instrument>::iterator instMapIt, int64_t now)
{
	Instrument& inst = instMapIt->second;
	if (!inst.soundSynced || now < inst.soundBarStart) return;
	// the instrument moves on to its next bar by itself, before the score
	int64_t dur = barDurUs(inst.soundBar);
	while (dur > 0 && now >= inst.soundBarStart + dur) {
		// but not after the last bar, when the sequencer stops at the end of the bar, or finishes at the end of the loop
		auto loopIt = sharedData->loopData.find(inst.soundLoopIndex);
		if (mustStop || finished || loopIt == sharedData->loopData.end()) return;
		if (finish && inst.soundBarIndex >= (int)loopIt->second.size() - 1) return;
		int prevBar = inst.soundBar;
		advancePosition(inst.soundLoopIndex, inst.soundBarIndex);
		loopIt = sharedData->loopData.find(inst.soundLoopIndex);
		if (loopIt == sharedData->loopData.end() || inst.soundBarIndex >= (int)loopIt->second.size()) return;
		inst.soundBar = loopIt->second[inst.soundBarIndex];
		inst.soundBarStart += dur;
		inst.soundPrevBar = prevBar;
		inst.setSeqStep(0, inst.soundBarStart);
		// \mute and \unmute apply at the start of the next bar, which this instrument plays before the score
		// the score shows it at the start of its bar (see checkMute())
		if (inst.isToBeMuted()) inst.soundMuteState = 1;
		else if (inst.isToBeUnmuted()) inst.soundMuteState = 0;
		dur = barDurUs(inst.soundBar);
	}
	// the functions that play the notes use the bar of the instrument, and its own position for the bar that comes next
	int savedPreviousBar = previousBar;
	bool savedSequencerStart = sequencerStart;
	previousBar = inst.soundPrevBar;
	sequencerStart = inst.soundFirstStep;
	aheadPass = true;
	aheadLoopIndex = inst.soundLoopIndex;
	aheadBarIndex = inst.soundBarIndex;
	int stepBefore = inst.barDataCounter;
	int toggleBefore = inst.getSeqToggle();
	runGlissando(inst);
	runDynamicsRamp(inst);
	runArticulations(inst);
	fireNote(instMapIt, inst.soundBar, (uint64_t)now, false);
	if (inst.barDataCounter != stepBefore || inst.getSeqToggle() != toggleBefore) inst.soundFirstStep = false;
	aheadPass = false;
	aheadLoopIndex = -1;
	previousBar = savedPreviousBar;
	sequencerStart = savedSequencerStart;
}

//--------------------------------------------------------------
void Sequencer::takeMonitorRequests()
{
	std::vector<MonitorRequest> requests;
	{
		std::lock_guard<std::mutex> lock(sharedData->monitorMutex);
		requests.swap(sharedData->monitorRequests);
		sharedData->monitorPending = false;
	}
	for (MonitorRequest& request : requests) {
		if (request.stop) {
			stopMonitor();
			monitor.waiting = false;
			continue;
		}
		// the last request starts at the next bar, and replaces what is monitored then
		monitor.request = std::move(request);
		monitor.waiting = true;
	}
}

//--------------------------------------------------------------
void Sequencer::monitorBarLine(int64_t barStart)
{
	if (monitor.waiting) {
		auto loopIt = sharedData->loopData.find(monitor.request.loop);
		if (loopIt == sharedData->loopData.end() || loopIt->second.empty()) {
			monitor.waiting = false;
		}
		else {
			// a loop with as many bars as the loop that plays starts with it, and anything else at the next bar
			size_t playing = sharedData->loopData[sharedData->loopIndex].size();
			if (loopIt->second.size() != playing || sharedData->thisBarIndex == 0) {
				stopMonitor();
				monitor.waiting = false;
				monitor.bars = loopIt->second;
				monitor.barNdx = 0;
				monitor.timesLeft = std::max(1, monitor.request.times);
				// the twins are copies of their instruments as they are now, which play to the monitor
				for (int index : monitor.request.instruments) {
					auto instIt = sharedData->instruments.find(index);
					if (instIt == sharedData->instruments.end()) continue;
					Instrument twin = instIt->second;
					// a copy that tells the display of its instrument nothing
					twin.display.reset();
					// its SoundFont, and the copy of its stack, which the code of the sequencer sends to by its name
					auto soundFont = monitor.request.soundFontTwins.find(index);
					auto pyo = monitor.request.pyoTwins.find(index);
					if (soundFont != monitor.request.soundFontTwins.end()) twin.setSoundFontChannel(soundFont->second);
					if (pyo != monitor.request.pyoTwins.end()) twin.setName(pyo->second);
					// a sound of its own for the monitor plays in place of the sound of the instrument, a SoundFont or a stack
					// (a SoundFont that goes through a stack plays on its own twin, and the tone generators of the stack on another, which
					// plays the notes to Pyo, as the SoundFont, the first stage of the stack, takes no notes from Pyo)
					if (std::find(monitor.request.setups.begin(), monitor.request.setups.end(), index) != monitor.request.setups.end()) {
						bool soundFontSetup = (soundFont != monitor.request.soundFontTwins.end());
						bool pyoSetup = (pyo != monitor.request.pyoTwins.end());
						bool hasEnvelopes = (std::find(monitor.request.envelopes.begin(), monitor.request.envelopes.end(), index) != monitor.request.envelopes.end());
						if (soundFontSetup && pyoSetup) {
							Instrument generators = twin;
							generators.setMidi(false);
							generators.setSoundFontChannel(-1);
							generators.setSendToPython(true);
							// the envelopes of the stack, which every note starts, if it has any (see \env)
							generators.pyoEnvelopes = hasEnvelopes;
							monitor.twins.emplace(-1 - index, std::move(generators));
						}
						twin.setMidi(soundFontSetup);
						if (soundFontSetup) twin.setSendMIDI(true);
						else {
							twin.setSoundFontChannel(-1);
							twin.pyoEnvelopes = hasEnvelopes;
						}
						twin.setSendToPython(!soundFontSetup);
					}
					if (soundFont == monitor.request.soundFontTwins.end() && pyo == monitor.request.pyoTwins.end()) {
						if (twin.isMidi()) twin.setMidiPort(monitor.request.midiPort);
						else continue;
					}
					twin.setDelay(0);
					twin.setMute(false);
					twin.setToMute(false);
					twin.setToUnmute(false);
					twin.soundSynced = false;
					twin.dynamicsRampActive = false;
					twin.setGlissandoStart(false);
					monitor.twins.emplace(index, std::move(twin));
				}
				if (monitor.twins.empty()) return;
				monitor.playing = true;
				if (session) session->monitoring = true;
				startMonitorBar(barStart, -1);
				return;
			}
		}
	}
	if (!monitor.playing) return;
	// a bar that hasn't finished is cut, and its notes stop
	bool cut = false;
	for (auto& twin : monitor.twins) {
		Instrument& inst = twin.second;
		auto notes = inst.notes.find(monitor.bar);
		if (notes != inst.notes.end() && (inst.getBarDataCounter() < (int)notes->second.size())) cut = true;
	}
	int prevBar = monitor.bar;
	monitor.barNdx++;
	if (monitor.barNdx >= (int)monitor.bars.size()) {
		monitor.barNdx = 0;
		if (--monitor.timesLeft <= 0) {
			stopMonitor();
			return;
		}
	}
	if (cut) {
		twinPass = true;
		for (auto& twin : monitor.twins) silenceInstrument(twin.second);
		twinPass = false;
	}
	startMonitorBar(barStart, cut ? -1 : prevBar);
}

//--------------------------------------------------------------
void Sequencer::startMonitorBar(int64_t barStart, int prevBar)
{
	monitor.bar = monitor.bars[monitor.barNdx];
	monitor.prevBar = prevBar;
	monitor.firstStep = (prevBar < 0);
	monitor.barStart = barStart;
	for (auto& twin : monitor.twins) {
		twin.second.setSeqStep(0, barStart);
		twin.second.setGlissandoStart(false);
		twin.second.dynamicsRampActive = false;
	}
}

//--------------------------------------------------------------
void Sequencer::runMonitor(int64_t now)
{
	if (!monitor.playing || now < monitor.barStart) return;
	// the functions that play the notes use the bar before, and the position in the loop monitored for the bar that comes next
	int savedPreviousBar = previousBar;
	bool savedSequencerStart = sequencerStart;
	previousBar = monitor.prevBar;
	sequencerStart = monitor.firstStep;
	twinPass = true;
	aheadLoopIndex = monitor.request.loop;
	aheadBarIndex = monitor.barNdx;
	bool stepped = false;
	for (auto it = monitor.twins.begin(); it != monitor.twins.end(); ++it) {
		Instrument& inst = it->second;
		int stepBefore = inst.getBarDataCounter();
		int toggleBefore = inst.getSeqToggle();
		runGlissando(inst);
		runDynamicsRamp(inst);
		runArticulations(inst);
		fireNote(it, monitor.bar, (uint64_t)now, true);
		if (inst.getBarDataCounter() != stepBefore || inst.getSeqToggle() != toggleBefore) stepped = true;
	}
	if (stepped) monitor.firstStep = false;
	twinPass = false;
	aheadLoopIndex = -1;
	previousBar = savedPreviousBar;
	sequencerStart = savedSequencerStart;
}

//--------------------------------------------------------------
void Sequencer::stopMonitor()
{
	if (monitor.playing) {
		twinPass = true;
		for (auto& twin : monitor.twins) silenceInstrument(twin.second);
		twinPass = false;
	}
	monitor.twins.clear();
	monitor.playing = false;
	if (session) session->monitoring = false;
}

//--------------------------------------------------------------
void Sequencer::threadedFunction()
{
	while (isThreadRunning()) {
		waitNextTick();
		if (!step()) return;
	}
}

//--------------------------------------------------------------
bool Sequencer::step()
{
	{
		// instruments are not added or removed while the sequencer goes through them in this step (see Session::removeInstrument())
		std::lock_guard<std::recursive_mutex> instrumentsLock(sharedData->instrumentsMutex);
		if (runSequencer && !sequencerRunning) {
			// playback starts where it stopped, in the loop that plays, unless that loop has changed since (e.g. cleared with \insts.clear
			// or defined again with fewer bars), in which case it starts from the first bar of the loop, or doesn't start without a loop
			auto loopIt = sharedData->loopData.find(sharedData->loopIndex);
			if (loopIt == sharedData->loopData.end() || loopIt->second.empty()) {
				// the thread ends, so that the next \score.play starts it again (see App::update())
				runSequencer = false;
				stopThread();
				return false;
			}
			if (sharedData->thisBarIndex >= loopIt->second.size()) sharedData->thisBarIndex = 0;
			int bar = loopIt->second[sharedData->thisBarIndex];
			// a new performance starts (see \score.export)
			{
				std::lock_guard<std::mutex> lock(sharedData->performanceMutex);
				sharedData->performance.clear();
			}
			// in here we calculate the number of beats on a microsecond basis
			numBeats = sharedData->numBeats[bar] * sharedData->tempo[bar];
			if (frontend->scoreShown()) {
				if (sharedData->setAnimation) {
					for (auto instMapIt = sharedData->instruments.begin(); instMapIt != sharedData->instruments.end(); ++instMapIt) {
						instMapIt->second.setAnimation(true);
					}
					sharedData->animate = true;
					sharedData->setAnimation = false;
				}
			}
			// calculate the following two in case we connect to a score part
			float beatStepsPerMs = (float)BEATVIZBRIGHTNESS / ((float)sharedData->tempoMs[bar] / 4.0);
			uint64_t beatRampStart = sharedData->tempoMs[bar] / 4;
			frontend->sequencerStarted(beatStepsPerMs, beatRampStart);
			sharedData->beatAtValCounter = 0;
			sendFinishToParts(false);
			OscMessage m;
			m.setAddress("/beatinfo");
			m.addFloatArg(beatStepsPerMs);
			m.addIntArg(beatRampStart);
			sendToParts(m, true);
			m.clear();
			sequencerRunning = true;
			sequencerStart = true;
			runSequencer = false;
			if (sendMidiClock) sendMidiByte(onNextStartMidiByte);
			firstIter = true;
			endOfBar = false;
			barsStarted = false;
			// no step has been played yet (see callStepFunctions())
			sharedData->seqStep = 0;
			lastStepInBar = -1;
			sendBeatVizInfoCounter = 0;
			for (auto instMapIt = sharedData->instruments.begin(); instMapIt != sharedData->instruments.end(); ++instMapIt) {
				instMapIt->second.initSeqToggle();
				instMapIt->second.setFirstIter(true);
			}
			thisBarIndex = sharedData->thisBarIndex;
			sendSequencerStateToParts(true);
			// the score starts after the longest delay of the instruments, and each instrument with a delay starts its delay before the score
			// so the instrument with the longest delay starts now
			int64_t now = (int64_t)Clock::micros();
			// the time of the score starts at the real time (see ScoreClock), so the score time and the real time are the same at a rate of 1
			scoreClock.reset((uint64_t)now, startRate > 0 ? startRate : (followInst >= 0 ? 1.0 : speed.load()));
			// the parts play at the rate of the score from the start
			sentRate = -1;
			sendScoreRate();
			// a performer the score follows starts at the tempo of the score, and what was played before the start is not followed
			follower.start();
			followRestoreAt = -1;
			takeFollowInput((uint64_t)now, false);
			// in the time of the score, which starts at the real time (the delays are real times, see scoreDelay())
			int64_t maxDelay = 0;
			for (auto instMapIt = sharedData->instruments.begin(); instMapIt != sharedData->instruments.end(); ++instMapIt) {
				maxDelay = std::max(maxDelay, scoreDelay(instMapIt->second));
			}
			scoreStartTime = now + maxDelay;
			delayedVisuals.clear();
			// with a countdown, the first bar starts after the beats of the countdown
			int64_t firstBarStart = scoreStartTime + (countdown ? (int64_t)countdownCounter * sharedData->tempoMs[bar] * 1000 : 0);
			// a performer the score follows can start the first bar a little before its first beat, so its notes are expected already
			// without a countdown, the score waits for them to play (\score.play doesn't start the score if their instrument starts with a rest)
			// and with a countdown, it starts at once, with the countdown
			waitingForPerformer = false;
			performerStart = -1;
			if (followInst >= 0) {
				followBar(bar, (uint64_t)firstBarStart);
				waitingForPerformer = (!countdown && follower.nextExpectedTime() == firstBarStart);
				firstBarScoreStart = firstBarStart;
			}
			for (auto instMapIt = sharedData->instruments.begin(); instMapIt != sharedData->instruments.end(); ++instMapIt) {
				instMapIt->second.soundSynced = false;
				instMapIt->second.soundMuteState = -1;
				if (instMapIt->second.getDelayTime() > 0) {
					syncDelayedInstrument(instMapIt, sharedData->loopIndex, sharedData->thisBarIndex, firstBarStart, now, false);
				}
			}
		}

		if (sequencerRunning) {
			// the beats and the notes are measured in the time of the score, which moves at the rate of the score clock
			// and as every step takes the time it is late off the next one (see tickCounter below, and Instrument::mustFireStep())
			// the score doesn't lag at any rate
			uint64_t realNow = Clock::micros();
			// the score waits for the performer to play the first note (see the start of the sequencer above)
			if (waitingForPerformer && !startWithPerformer(realNow)) return true;
			// the notes the performer has played, which move the score clock, when the score follows them (after the countdown)
			takeFollowInput(realNow, followInst >= 0 && !countdown && (int64_t)scoreClock.now(realNow) >= scoreStartTime);
			uint64_t timeStamp = scoreClock.now(realNow);
			// the highlights of instruments with a delay are shown after their delay, when their notes sound
			// (instruments with a delay play in the real time)
			runDelayedVisuals((int64_t)realNow);
			// before the score starts, only the instruments with a delay play (see the start of the sequencer above)
			if ((int64_t)timeStamp < scoreStartTime) {
				for (auto instMapIt = sharedData->instruments.begin(); instMapIt != sharedData->instruments.end(); ++instMapIt) {
					if (instMapIt->second.getDelayTime() > 0) playDelayedInstrument(instMapIt, (int64_t)timeStamp);
				}
				return true;
			}
			int bar = sharedData->loopData[sharedData->loopIndex][sharedData->thisBarIndex];
			// check if we're at the beginning of the loop
			if (sharedData->thisBarIndex == 0) {
				if (!finished) {
					// notify scores that this is the first bar of a loop
					// if the first instItrument has been notified, then all instItruments will
					// so we don't bother to check every instItrument explicitly
					// this information concerns the score
					auto instMapIt = sharedData->instruments.begin();
					if (!instMapIt->second.isLoopStart()) {
						for (instMapIt = sharedData->instruments.begin(); instMapIt != sharedData->instruments.end(); ++instMapIt) {
							instMapIt->second.setLoopStart(true);
						}
					}
				}
			}
			else {
				// if the last instItrument has its isLoopStart boolean to true
				// set all instItruments booleans to false
				instMapRevIt = sharedData->instruments.rbegin();
				if (instMapRevIt->second.isLoopStart()) {
					for (auto instMapIt = sharedData->instruments.begin(); instMapIt != sharedData->instruments.end(); ++instMapIt) {
						instMapIt->second.setLoopStart(false);
					}
				}
			}
			// check if we're at the end of the loop
			if (sharedData->thisBarIndex == sharedData->loopData[sharedData->loopIndex].size()-1) {
				// first check if we're finishing (finish is false from the last beat of the bar on, and finished is true, see below)
				// so that the repeat signs don't show again over the end of the score in the last beat
				if (finish || finished) {
					// falsify both isLoopStart and isLoopEnd for all staffs first
					// and notify all staffs of the finale
					for (auto instMapIt = sharedData->instruments.begin(); instMapIt != sharedData->instruments.end(); ++instMapIt) {
						instMapIt->second.setLoopStart(false);
						instMapIt->second.setLoopEnd(false);
						instMapIt->second.setScoreEnd(true);
					}
				}
				else {
					// notify scores that this is the last bar of a loop
					auto instMapIt = sharedData->instruments.begin();
					if (!instMapIt->second.isLoopEnd()) {
						for (instMapIt = sharedData->instruments.begin(); instMapIt != sharedData->instruments.end(); ++instMapIt) {
							instMapIt->second.setLoopEnd(true);
						}
					}
				}
			}
			else {
				instMapRevIt = sharedData->instruments.rbegin();
				if (instMapRevIt->second.isLoopEnd()) {
					for (auto instMapIt = sharedData->instruments.begin(); instMapIt != sharedData->instruments.end(); ++instMapIt) {
						instMapIt->second.setLoopEnd(false);
					}
				}
			}
			// get the start of each beat
			int diff = (int)(timeStamp - tickCounter);
			int compareVal = sharedData->tempoMs[bar] * 1000; // in microseconds
			if (diff >= compareVal || firstIter) {
				if (finished) {
					std::vector<std::string> funcsToCall;
					{
						std::lock_guard<std::mutex> lock(sharedData->functionsMutex);
						for (auto func = sharedData->functions.begin(); func != sharedData->functions.end(); ++func) {
							// binding a function to the number of instruments + 2, binds to the end
							if (func->second.getBoundInst() == (int)sharedData->instruments.size() + 2 && sharedData->beatCounter == 0) {
								funcsToCall.push_back(func->second.getName());
							}
						}
					}
					for (const std::string& funcName : funcsToCall) {
						callBoundFunction(funcName);
					}
					finished = false;
					// the end of the score is shown only until the score has finished, in the score and in the parts
					for (auto instMapIt = sharedData->instruments.begin(); instMapIt != sharedData->instruments.end(); ++instMapIt) {
						instMapIt->second.setScoreEnd(false);
					}
					sendFinishToParts(false);
					// a score that has finished plays from the first bar of its loop again (a score that has stopped goes on where it stopped)
					sharedData->thisBarIndex = 0;
					thisBarIndex = 0;
					// and nothing in it is highlighted, as when the score stops at the end of a bar (see mustStop)
					if (sharedData->animate) {
						for (auto instMapIt = sharedData->instruments.begin(); instMapIt != sharedData->instruments.end(); ++instMapIt) {
							instMapIt->second.setAnimation(false);
						}
						sharedData->animate = false;
						sharedData->setAnimation = true;
					}
					stopNow();
					return false;
				}
				// the first beat starts now, or, when a performer has started the score, where they started it (see startWithPerformer())
				// which is a little before now, so that the score is with them from its first beat
				if (firstIter) tickCounter = (performerStart >= 0 ? (uint64_t)performerStart : timeStamp);
				else tickCounter = timeStamp - (uint64_t)(diff - compareVal);
				// reset all instrument note durations at the start of each bar
				//for (auto it = sharedData->instruments.begin(); it != sharedData->instruments.end(); ++it) {
				//	it->second.resetNoteDur();
				//}
				if (endOfBar || firstIter) {
					// the bar that has just finished, so that ties and slurs at its end go on to the first notes of the next bar (see fireNote())
					previousBar = (firstIter ? -1 : bar);
					sharedData->thisBarIndex = thisBarIndex;
					bar = sharedData->loopData[sharedData->loopIndex][sharedData->thisBarIndex];
					// \mute, \unmute, and \solo apply at the start of the next bar (\mutenow, \unmutenow, and \solonow apply at once)
					// this was checked on every step of the first bar of the loop, which applied them at once in that bar
					checkMute();
					OscMessage m;
					m.setAddress("/thisloopndx");
					m.addIntArg(sharedData->thisBarIndex);
					sendToParts(m, true);
					m.clear();
					// sync the time stamp of each instrument to that of the sequencer when the latter starts
					if (firstIter) {
						for (auto it = sharedData->instruments.begin(); it != sharedData->instruments.end(); ++it) {
							// instruments with a delay have started already (see syncDelayedInstrument())
							if (it->second.getDelayTime() > 0) continue;
							it->second.setTimeStamp(tickCounter);
						}
					}
					if (updateSequencer && (sharedData->thisBarIndex == 0)) {
						// update the loop index first
						sharedData->loopIndex = sharedData->tempLoopIndex;
						// then update the bar index
						bar = sharedData->loopData[sharedData->loopIndex][sharedData->thisBarIndex];
						sendLoopIndexToParts();
						// zero noteDur for all instruments so the first step of a new loop fires immediately
						//for (auto it = sharedData->instruments.begin(); it != sharedData->instruments.end(); ++it) {
						//	it->second.zeroNoteDur();
						//}
						updateSequencer = false;
						sequencerUpdated = true;
						sharedData->barCounter = 0;
						frontend->loopChanged();
						// reset the counter for the beat durations
						sharedData->beatAtValCounter = 0;
					}
					// the bars defined again while they play are copied from their next versions now, between two bars, so that they
					// play them from the next time they start, the bar that starts now included (see SharedData::BarSwap)
					swapBars();
					// the bar is part of the performance, with the instruments that are silent in it (see \score.export)
					// (not the bars of the countdown, before the first bar)
					if (!countdown) {
						std::vector<int> silent;
						for (auto it = sharedData->instruments.begin(); it != sharedData->instruments.end(); ++it) {
							if (it->second.isMuted()) silent.push_back(it->first);
						}
						std::lock_guard<std::mutex> lock(sharedData->performanceMutex);
						sharedData->performance.push_back({bar, std::move(silent)});
					}
					// a performer the score follows is expected to play the notes of their instrument in this bar
					if (!countdown && followInst >= 0) followBar(bar, tickCounter);
					// a bar or loop that is monitored starts, or goes on to its next bar, with this bar
					if (!countdown) {
						if (sharedData->monitorPending) takeMonitorRequests();
						monitorBarLine((int64_t)tickCounter);
					}
					// instruments with a delay play ahead of the score, and must be in the bar the score plays after their delay
					// which they are not after calling a loop, or going to another bar of the loop, while they were already in their next bar
					// or when their delay has changed (see Instrument::setDelay())
					if (!countdown) {
						for (auto it = sharedData->instruments.begin(); it != sharedData->instruments.end(); ++it) {
							if (it->second.getDelayTime() > 0) {
								syncDelayedInstrument(it, sharedData->loopIndex, sharedData->thisBarIndex, (int64_t)tickCounter, (int64_t)timeStamp, true);
							}
						}
					}
					// after checking if we must update the indexes, increment them
					if (!countdown) {
						thisBarIndex++;
						if (thisBarIndex >= sharedData->loopData[sharedData->loopIndex].size()) {
							thisBarIndex = 0;
							// when we start a loop from its beginning, we must check if an instrument needs to be muted
							muteChecked = false;
						}
						// increment the bar counter which is used for displaying the score only
						sharedData->barCounter++;
						endOfBar = false;
						if (firstIter) sendStopCountdownToParts();
					}
				}
				firstIter = false;
				if (countdown) {
					sendCountdownToParts(countdownCounter);
					countdownCounter--;
					sharedData->beatCounter = -1;
					std::vector<std::string> funcsToCall;
					{
						std::lock_guard<std::mutex> lock(sharedData->functionsMutex);
						for (auto func = sharedData->functions.begin(); func != sharedData->functions.end(); ++func) {
							// binding to the number of instruments, binds a function to the pulse of the beat
							// (called at the events of startat and every, see Function::countEvent())
							if (func->second.getBoundInst() == (int)sharedData->instruments.size() && func->second.countEvent()) {
								funcsToCall.push_back(func->second.getName());
							}
						}
					}
					for (const std::string& funcName : funcsToCall) {
						callBoundFunction(funcName);
					}
					if (!(sharedData->beatCounter == 0 && mustStop)) sendBeatVizInfo(bar);
					endOfBar = true;
					if (countdownCounter == 0) {
						countdown = false;
						sendCountdownToParts(countdownCounter);
					}
				}
				else {
					barsStarted = true;
					sharedData->beatCounter = beatCounter;
					// a bar starts with its first step (see callStepFunctions())
					if (sharedData->beatCounter == 0) lastStepInBar = -1;
					beatCounter++;
					if (beatCounter >= sharedData->numerator[bar]) {
						beatCounter = 0;
					}
					// the beat visualization pulses on the beats set with \beatat (or \tempo), which can be longer than the beats of the meter
					// e.g. "\beatat 4. 4" in 5/8 gives the values 3 and 2, so it pulses on the first and the fourth eighth of the bar
					// every bar starts with a pulse and with its first value, regardless of how the previous bar ended
					if (sharedData->beatCounter == 0) {
						sendBeatVizInfoCounter = 0;
						sharedData->beatAtValCounter = 0;
					}
					if (sendBeatVizInfoCounter == 0) {
						if (!(sharedData->beatCounter == 0 && mustStop)) sendBeatVizInfo(bar);
					}
					if (sharedData->beatAtDifferentThanDivisor[bar] && !sharedData->beatAtValues[bar].empty()) {
						if (sharedData->beatAtValCounter >= sharedData->beatAtValues[bar].size()) {
							sharedData->beatAtValCounter = 0;
						}
						// the number of meter beats until the next pulse
						int beatLength = sharedData->beatAtValues[bar][sharedData->beatAtValCounter];
						if (beatLength < 1) beatLength = 1;
						sendBeatVizInfoCounter++;
						// move to the next value only once the current one has been counted in full, and not on every meter beat
						if (sendBeatVizInfoCounter >= beatLength) {
							sendBeatVizInfoCounter = 0;
							sharedData->beatAtValCounter++;
							if (sharedData->beatAtValCounter >= sharedData->beatAtValues[bar].size()) {
								sharedData->beatAtValCounter = 0;
							}
						}
					}
					std::vector<std::string> funcsToCall;
					{
						std::lock_guard<std::mutex> lock(sharedData->functionsMutex);
						for (auto func = sharedData->functions.begin(); func != sharedData->functions.end(); ++func) {
							// binding a function to the number of instruments + 1, binds to the start of each bar
							// (each is called at the events of startat and every, see Function::countEvent())
							if (func->second.getBoundInst() == (int)sharedData->instruments.size() + 1 && sharedData->beatCounter == 0) {
								if (func->second.countEvent()) funcsToCall.push_back(func->second.getName());
							}
							// binding to the number of instruments, binds a function to the pulse of the beat
							else if (func->second.getBoundInst() == (int)sharedData->instruments.size()) {
								if (func->second.countEvent()) funcsToCall.push_back(func->second.getName());
							}
							// binding to the number of instruments + 3, binds a function to the start of the loop
							else if (func->second.getBoundInst() == (int)sharedData->instruments.size() + 3 && \
									sharedData->thisBarIndex == 0 && sharedData->beatCounter == 0 && func->second.countEvent()) {
								funcsToCall.push_back(func->second.getName());
							}
						}
					}
					for (const std::string& funcName : funcsToCall) {
						callBoundFunction(funcName);
					}
				}
				sharedData->PPQNCounter = 0;
				// check if we're at the beginning of a bar so we must reset the barDataCounter of each instrument
				if (sharedData->beatCounter == 0) {
					for (auto it = sharedData->instruments.begin(); it != sharedData->instruments.end(); ++it) {
						// instruments with a delay move on to their next bar by themselves (see playDelayedInstrument())
						if (it->second.getDelayTime() > 0) continue;
						it->second.resetBarDataCounter();
						// an instrument added while the sequencer plays starts here, at the start of a bar, with the other instruments
						if (!it->second.timeSynced) it->second.setTimeStamp(timeStamp);
					}
					// we must also reset the time stamp of the piano roll
					frontend->barStarted(scoreMillis());
					if (mustStop) {
						if (sharedData->animate) {
							for (auto it = sharedData->instruments.begin(); it != sharedData->instruments.end(); ++it) {
								it->second.setAnimation(false);
							}
							sharedData->animate = false;
							sharedData->setAnimation = true;
						}
						onNextStartMidiByte = 0xFA; // Start MIDI command
						mustStop = false;
						mustStopCalled = true;
						stopNow();
						return false;
					}
				}
			}
			// the notes start with the first beat of the first bar, after the countdown (not between its last beat and the bar)
			// the requests to monitor a bar or loop, or to stop (see takeMonitorRequests())
			if (sharedData->monitorPending) takeMonitorRequests();
			if (!countdown && barsStarted) {
				// the functions bound to the steps of \score.seqres
				callStepFunctions(bar, timeStamp);
				// send MIDI clock, if set
				// need to calculate the number of steps
				// in the time of the score, so that the MIDI clock follows its rate
				uint64_t midiClockTimeStamp = timeStamp;
				if (sendMidiClock && \
						(midiClockTimeStamp - sharedData->PPQNTimeStamp) >= sharedData->PPQNPerUs[bar] && \
						sharedData->PPQNCounter < sharedData->PPQN) {
					sendMidiByte(0xF8);
					sharedData->PPQNCounter++;
					sharedData->PPQNTimeStamp = midiClockTimeStamp;
				}
				for (auto instMapIt = sharedData->instruments.begin(); instMapIt != sharedData->instruments.end(); ++instMapIt) {
					// instruments with a delay are played below
					if (instMapIt->second.getDelayTime() > 0) continue;
					if (instMapIt->second.getBarDataCounter() == 0) {
						if (instMapIt->second.mustUpdateTempo()) {
							instMapIt->second.setUpdateTempo(false);
						}
					}
					runGlissando(instMapIt->second); // this function determines whethere there are any active glissandi
					runDynamicsRamp(instMapIt->second); // the same for crescendi and diminuendi during notes
					runArticulations(instMapIt->second); // and for the drop of an accent and for trills (see startTrill())
					fireNote(instMapIt, bar, timeStamp, false); // last argument is for the twins of monitored instruments (see runMonitor())
				}
				// the twins of the instruments of a bar or loop that is monitored
				runMonitor((int64_t)timeStamp);
			}
			// check if we're at the end of the bar
			if (sharedData->beatCounter == sharedData->numerator[bar] - 1 && !endOfBar) {
				endOfBar = true;
				if (sharedData->thisBarIndex == sharedData->loopData[sharedData->loopIndex].size()-1 && finish) {
					// if we're finishing
					finish = false;
					finished = true;
					runSequencer = false;
					updateSequencer = false;
					sequencerUpdated = false;
					onNextStartMidiByte = 0xFA; // Start MIDI command
					//for (auto instMapIt = sharedData->instruments.begin(); instMapIt != sharedData->instruments.end(); ++instMapIt) {
					//	instMapIt->second.setAnimation(false);
					//}
					//sharedData->beatAnimate = false;
					//sharedData->animate = false;
					//sharedData->setAnimation = true;
				}
			}
			// update the boolean below so that it is true only for the very first iteration of the sequncer
			sequencerStart = false;
			// store a temporary variable with the current bar
			// this is used when sending note off messages on sequencer quit
			tempBar = bar;
			// the instruments with a delay, ahead of the score
			for (auto instMapIt = sharedData->instruments.begin(); instMapIt != sharedData->instruments.end(); ++instMapIt) {
				if (instMapIt->second.getDelayTime() > 0) playDelayedInstrument(instMapIt, (int64_t)scoreClock.now(Clock::micros()));
			}
		}
	}
	return true;
}

//--------------------------------------------------------------
std::vector<std::string> Sequencer::dryRun(const std::vector<std::pair<int64_t, double>>& rateChanges,
		const std::vector<std::pair<int64_t, MidiInMessage>>& midiIn, const std::function<void(int64_t)>& onStep)
{
	std::vector<std::string> log;
	if (isThreadRunning() || sharedData->instruments.empty()) return log;
	auto loopIt = sharedData->loopData.find(sharedData->loopIndex);
	if (loopIt == sharedData->loopData.end() || loopIt->second.empty()) return log;
	// how long it plays: the loop that plays twice, after the longest delay and the countdown, and at most one minute
	int64_t duration = 0;
	for (int bar : loopIt->second) duration += barDurUs(bar);
	duration *= 2;
	int64_t maxDelay = 0;
	for (auto& inst : sharedData->instruments) maxDelay = std::max(maxDelay, inst.second.getDelayTime());
	duration += maxDelay;
	if (countdown) duration += (int64_t)countdownCounter * sharedData->tempoMs[loopIt->second.front()] * 1000;
	duration = std::min(duration, (int64_t)60000000);
	Clock::simulate(true);
	dryRunLog = &log;
	dryRunStart = Clock::micros();
	// the rates of the score clock, by their times (see ScoreClock), where one at the start is the rate the score starts with
	std::vector<std::pair<int64_t, double>> rates = rateChanges;
	std::stable_sort(rates.begin(), rates.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
	size_t nextRate = 0;
	// without a rate at the start, the score starts at its speed, as when it plays (see the start of the sequencer in step())
	std::vector<std::pair<int64_t, MidiInMessage>> played = midiIn;
	std::stable_sort(played.begin(), played.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
	size_t nextPlayed = 0;
	startRate = -1;
	while (nextRate < rates.size() && rates[nextRate].first <= 0) startRate = rates[nextRate++].second;
	scoreClock.reset(dryRunStart, startRate > 0 ? startRate : (followInst >= 0 ? 1.0 : speed.load()));
	// as start() does
	mustStop = false;
	runSequencer = true;
	sequencerRunning = false;
	// the steps of the thread, every 100 microseconds of the simulated clock (see setup()), for the duration in the time of the score
	// and at most one minute of the real time
	while ((int64_t)(scoreClock.now(Clock::micros()) - dryRunStart) < duration && (int64_t)(Clock::micros() - dryRunStart) < 60000000) {
		while (nextRate < rates.size() && (int64_t)(Clock::micros() - dryRunStart) >= rates[nextRate].first * 1000) {
			setScoreRate(rates[nextRate++].second, Clock::micros());
		}
		// the messages played into the MIDI in ports, at their times (see MidiInput::inject())
		while (nextPlayed < played.size() && (int64_t)(Clock::micros() - dryRunStart) >= played[nextPlayed].first * 1000) {
			MidiInMessage message = played[nextPlayed++].second;
			message.timeUs = Clock::micros();
			if (session && session->midiIn) session->midiIn->inject(message);
		}
		if (onStep) onStep((int64_t)(Clock::micros() - dryRunStart));
		if (!step()) break;
		Clock::advance(100);
	}
	// the sequencer stops, with its notes off, as when it is stopped
	if (sequencerRunning) stopNow();
	dryRunLog = nullptr;
	startRate = -1;
	Clock::simulate(false);
	return log;
}

//--------------------------------------------------------------
void Sequencer::setScoreRate(double rate, uint64_t realUs)
{
	scoreClock.setRate(rate, realUs);
	sendScoreRate();
}

//--------------------------------------------------------------
void Sequencer::setSpeed(double newSpeed)
{
	speed = newSpeed;
	// a performer the score follows sets its rate, and the speed applies when it stops following them (see follow())
	if (followInst < 0 && sequencerRunning) setScoreRate(newSpeed, Clock::micros());
}

//--------------------------------------------------------------
void Sequencer::sendScoreRate()
{
	// only when it has changed (by more than a tenth of a percent), as a performer the score follows changes it with every note
	double rate = scoreClock.getRate();
	if (sentRate >= 0 && std::abs(rate - sentRate) < 0.001) return;
	sentRate = rate;
	OscMessage m;
	m.setAddress("/scorerate");
	m.addFloatArg((float)rate);
	sendToParts(m, false);
}

//--------------------------------------------------------------
void Sequencer::follow(int instNdx, int midiChannel, bool audio)
{
	followChannel = midiChannel;
	followAudio = audio;
	followInst = instNdx;
	// without following, the score plays at its own speed again (see setSpeed()), from where it is
	if (instNdx < 0) {
		followRestoreAt = -1;
		setScoreRate(speed, Clock::micros());
	}
}

//--------------------------------------------------------------
void Sequencer::followBar(int bar, uint64_t barStart)
{
	auto instIt = sharedData->instruments.find(followInst);
	if (instIt == sharedData->instruments.end()) return;
	Instrument& inst = instIt->second;
	std::vector<ScoreFollower::Expected> expected;
	// the onsets of the notes of a bar, from its start, without rests and the notes tied from the note before them
	auto addBar = [&](int barNdx, int64_t start, bool tiedFromBefore) {
		if (inst.durs.find(barNdx) == inst.durs.end() || sharedData->tempo.find(barNdx) == sharedData->tempo.end()) return;
		const std::vector<int>& durs = inst.durs[barNdx];
		int64_t onset = start;
		for (size_t k = 0; k < durs.size(); k++) {
			bool tied = (k == 0 ? tiedFromBefore : inst.isNoteTied(barNdx, (int)k - 1));
			bool rest = (k >= inst.notes[barNdx].size() || inst.notes[barNdx][k].empty() || inst.notes[barNdx][k][0] < 0);
			if (!tied && !rest) {
				ScoreFollower::Expected note;
				note.scoreUs = onset;
				// a rhythm staff has no pitches, and any note played is one of its notes
				if (!inst.isRhythm() && k < inst.midiNotes[barNdx].size()) note.pitches = inst.midiNotes[barNdx][k];
				expected.push_back(note);
			}
			onset += (int64_t)((double)durs[k] * sharedData->tempo[barNdx] * 1000.0);
		}
	};
	addBar(bar, (int64_t)barStart, false);
	// and the notes of the next bar, in case the performer is early
	int next = nextBar(bar);
	addBar(next, (int64_t)barStart + barDurUs(bar), tiedAcrossBars(inst, bar, next));
	follower.setExpected(expected, (int64_t)sharedData->tempoMs[bar] * 1000);
}

//--------------------------------------------------------------
std::vector<DetectedNote> Sequencer::takePlayed(bool listening)
{
	std::vector<DetectedNote> played;
	if (!session || !session->midiIn) return played;
	std::vector<MidiInMessage> messages = session->midiIn->take();
	std::vector<DetectedNote> detected = session->noteInput.take();
	if (!listening) return played;
	follower.setOctaveTolerance(followAudio);
	if (followAudio) return detected;
	int channel = followChannel;
	for (const MidiInMessage& m : messages) {
		// note ons (a note on with a velocity of 0 is a note off), on the channel followed
		if ((m.status & 0xF0) != 0x90 || m.data2 == 0) continue;
		if (channel > 0 && (m.status & 0x0F) != channel - 1) continue;
		played.push_back({m.data1, m.timeUs});
	}
	return played;
}

//--------------------------------------------------------------
bool Sequencer::startWithPerformer(uint64_t realNow)
{
	// following has been turned off while waiting, so the score starts now
	if (followInst < 0) {
		waitingForPerformer = false;
		scoreClock.resetTo(realNow, (uint64_t)firstBarScoreStart);
		return true;
	}
	std::vector<DetectedNote> played = takePlayed(true);
	if (played.empty()) return false;
	// the first note the performer plays starts the score: the score is at the start of the first bar at the time it was played
	// at its own tempo, which the next notes correct (and the note is the first note of the bar, if it is that note)
	// with the audio input, the onset of the note starts it, as soon as it is heard, and the note, once its pitch is found, is followed
	const DetectedNote& note = played.front();
	scoreClock.resetTo(note.timeUs, (uint64_t)firstBarScoreStart);
	waitingForPerformer = false;
	performerStart = firstBarScoreStart;
	if (note.onsetOnly) {
		logged("follow start with an onset");
		// the notes found in the same step as the onset (e.g. its own note) are followed as usual
		for (size_t i = 1; i < played.size(); i++) {
			if (!played[i].onsetOnly) follower.notePlayed(played[i].pitch, (int64_t)scoreClock.now(played[i].timeUs), (int64_t)played[i].timeUs);
		}
		return true;
	}
	follower.notePlayed(note.pitch, firstBarScoreStart, (int64_t)note.timeUs);
	logged("follow start with note " + std::to_string(note.pitch));
	return true;
}

//--------------------------------------------------------------
void Sequencer::takeFollowInput(uint64_t realNow, bool listening)
{
	std::vector<DetectedNote> played = takePlayed(listening);
	for (const DetectedNote& note : played) {
		// the onsets of the audio input start the score only (see startWithPerformer()), and the notes after them, with their pitches, are followed
		if (note.onsetOnly) continue;
		ScoreFollower::Correction c = follower.notePlayed(note.pitch, (int64_t)scoreClock.now(note.timeUs), (int64_t)note.timeUs);
		if (!c.matched) continue;
		logged("follow note " + std::to_string(note.pitch) + " rate " + std::to_string(c.rate).substr(0, 5)
				+ (c.moveForwardUs > 0 ? " forward " + std::to_string(c.moveForwardUs / 1000) + " ms" : ""));
		if (c.moveForwardUs > 0) scoreClock.moveForward((uint64_t)c.moveForwardUs, realNow);
		setScoreRate(c.rate, realNow);
		followRestoreAt = c.restoreAtScoreUs;
		followRestoreRate = c.restoreRate;
	}
	// a performer who was behind has been waited for, so the score plays at their tempo again
	if (followRestoreAt >= 0 && (int64_t)scoreClock.now(realNow) >= followRestoreAt) {
		setScoreRate(followRestoreRate, realNow);
		followRestoreAt = -1;
	}
}

//--------------------------------------------------------------
bool Sequencer::logged(const std::string& message)
{
	if (!dryRunLog) return false;
	std::ostringstream line;
	line << std::fixed << std::setprecision(1) << std::setw(9) << (double)(Clock::micros() - dryRunStart) / 1000.0 << " ms  " << (twinPass ? "monitor " : "") << message;
	dryRunLog->push_back(line.str());
	return true;
}

//--------------------------------------------------------------
void Sequencer::sendOsc(OscMessage& m)
{
	if (logged("osc " + oscText(m))) return;
	// the twins of monitored instruments play only their sound (see runMonitor())
	if (twinPass) return;
	oscSender->send(m);
}

//--------------------------------------------------------------
void Sequencer::execPyo(const std::string& code)
{
	if (logged("pyo " + code)) return;
#ifdef USEPYO
	// only once pyo runs (e.g. an instrument that sends to Python before \python, or a stack, has started it is silenced when the
	// sequencer stops, see silenceInstrument()), as Python can't run code before it is set up
	if (session == nullptr || !session->pyoSet) return;
	sharedData->pyo.exec(code.c_str());
#endif
}

//--------------------------------------------------------------
void Sequencer::sendMidiByte(int byte)
{
	std::ostringstream hex;
	hex << "midi byte 0x" << std::uppercase << std::hex << byte;
	if (logged(hex.str())) return;
	std::lock_guard<std::mutex> lock(genericMidiPortsMutex);
	for (int port : genericMidiPorts) midi->sendByte(port, (unsigned char)byte);
}

//--------------------------------------------------------------
void Sequencer::addGenericMidiPort(int port)
{
	std::lock_guard<std::mutex> lock(genericMidiPortsMutex);
	genericMidiPorts.insert(port);
}

//--------------------------------------------------------------
bool Sequencer::isGenericMidiPort(int port)
{
	std::lock_guard<std::mutex> lock(genericMidiPortsMutex);
	return genericMidiPorts.count(port) > 0;
}

//--------------------------------------------------------------
bool Sequencer::hasGenericMidiPorts()
{
	std::lock_guard<std::mutex> lock(genericMidiPortsMutex);
	return !genericMidiPorts.empty();
}

//--------------------------------------------------------------
void Sequencer::callBoundFunction(const std::string& funcName)
{
	// in a dry run the function is called too, as what it does (e.g. changing the loop) is part of the playback
	logged("function " + funcName);
	session->callBoundFunction(funcName);
}

//--------------------------------------------------------------
std::string Sequencer::oscText(OscMessage& m)
{
	std::ostringstream text;
	text << m.getAddress() << std::fixed << std::setprecision(4);
	for (size_t i = 0; i < m.getNumArgs(); i++) {
		switch (m.getArgType(i)) {
			case OscArgType::Int32: text << " " << m.getArgAsInt32(i); break;
			case OscArgType::Int64: text << " " << m.getArgAsInt64(i); break;
			case OscArgType::Float: text << " " << m.getArgAsFloat(i); break;
			case OscArgType::Double: text << " " << m.getArgAsDouble(i); break;
			case OscArgType::String: text << " \"" << m.getArgAsString(i) << "\""; break;
			case OscArgType::True: text << " true"; break;
			case OscArgType::False: text << " false"; break;
			default: text << " ?"; break;
		}
	}
	return text.str();
}

//--------------------------------------------------------------
std::string Sequencer::midiText(Instrument& inst, const std::string& kind, int channel, int a, int b)
{
	std::string text = "midi " + inst.getName() + (inst.getSoundFontChannel() >= 0 ? " soundfont " : " ") + kind + " ch " + std::to_string(channel) + " " + std::to_string(a);
	if (b >= 0) text += " " + std::to_string(b);
	return text;
}
