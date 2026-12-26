#ifndef SEQUENCER_H
#define SEQUENCER_H

#include "osc.h"
#include "midi.h"
#include "frontend.h"
#include "monitor.h"
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <map>
#include <memory>
#include <thread>
#include <vector>
#include <string>
#include <functional>
#include <set>
#include <mutex>
#include "instrument.h"
#include "score_clock.h"
#include "clock.h"
#include "score_follower.h"
#include "note_detector.h"

// SharedData is defined in utils.h
// the sequencer only holds a pointer to it, so a declaration is enough here
// and sequencer.cpp includes utils.h for the full definition
struct SharedData;
// the session that holds the sequencer (see session.h), which it calls (e.g. for the functions bound to instruments)
class Session;

class Sequencer
{
	public:
		~Sequencer();
		// the thread of the sequencer, which ticks every 100 microseconds while it plays (see threadedFunction())
		// with the methods of openFrameworks' ofThread that LiveLily used: a thread that has been started runs until it stops itself
		// or stopThread() is called, after which it ends at its next tick, and it can be started again once it has ended
		void startThread();
		void stopThread();
		bool isThreadRunning() const;
		// stops the thread and waits until it has ended (not from the thread itself)
		void waitForThread();
		bool isCurrentThread() const;
		void setup(SharedData *sData);
		void setSendMidiClock(bool sendMidiClockState);
		void start();
		void stop();
		void stopNow();
		void update();
		bool isUpdated();
		void setSequencerRunning(bool seqRun);
		void setFinish(bool finishState);
		void setCountdown(int num);
		// whether a countdown is set (see \score.beatsin)
		bool hasCountdown() const { return countdown; }
		void setMidiTune(float tuneVal);

		// the MIDI output (see midi.h), which the app sets before the sequencer plays
		void setMidiOutput(MidiOutput* output) { midi = output; }
		// the user interface (see frontend.h), which the app sets before the sequencer plays
		void setFrontend(FrontendHost* host) { frontend = host; }
		void setSession(Session* s) { session = s; }
		// the MIDI out ports of the system, as \listmidiports listed them last, which \openmidiport and \instname.midiport check
		std::vector<std::string> midiOutPorts;
		// the ports opened with \openmidiport, which get the MIDI messages that don't belong to an instrument (the MIDI clock)
		// unlike the ports opened only by an instrument (with \instname.midiport), which get only the messages of their instruments
		void addGenericMidiPort(int port);
		bool isGenericMidiPort(int port);
		bool hasGenericMidiPorts();

		// stops the sound of an instrument, before it is removed (see Session::removeInstrument())
		void silenceInstrument(Instrument& inst);
		// whether another MIDI instrument plays on the port of an instrument and on one of its channels, whose sound all sound off would stop
		bool sharesMidiChannel(Instrument& inst, int channel);
		// drops the highlights of instruments with a delay that haven't been shown yet (e.g. before an instrument is removed)
		void clearDelayedVisuals();
		// test mode: plays from the current state on a simulated clock (see clock.h), without sending anything, and returns what it would
		// have sent (MIDI, OSC, pyo code, clicks, bound functions), one line per message with its time in milliseconds from the start
		// it plays the loop that plays twice, after the longest delay of the instruments and the countdown, and at most one minute
		// rateChanges are the rates of the score clock from times of the dry run on, in milliseconds of the real time (see ScoreClock)
		// e.g. {{0, 0.5}} plays the score at half its speed, and {{0, 1.0}, {2000, 1.5}} plays it faster from two seconds on
		// midiIn are the messages played into the MIDI in ports during the dry run, at their times in milliseconds of the real time
		// and onStep is called before every step, with the microseconds since the start (e.g. to play the audio input, see test_run.cpp)
		std::vector<std::string> dryRun(const std::vector<std::pair<int64_t, double>>& rateChanges = {},
				const std::vector<std::pair<int64_t, MidiInMessage>>& midiIn = {},
				const std::function<void(int64_t)>& onStep = nullptr);
		// the time of the score, which the beats and the notes are measured with, and which a performer can set (see \score.follow)
		ScoreClock scoreClock;
		// the time of the score in milliseconds, which what is timed in milliseconds goes by (glissandi, crescendi and diminuendi in notes
		// trills, accents, the piano roll, and the beat), so that it follows the rate of the score
		uint64_t scoreMillis() { return scoreClock.now(Clock::micros()) / 1000; }
		// sets the rate of the score clock, and tells the parts (/scorerate), whose clocks predict the beats at it (see LiveLily-part)
		void setScoreRate(double rate, uint64_t realUs);
		// the speed the score plays at by itself (\score.speed), as a rate of its tempo, e.g. 0.8 for 80% of the tempo written
		// at once if the sequencer plays and doesn't follow a performer, from \score.play if it doesn't play, and from \score.unfollow if it follows one
		void setSpeed(double newSpeed);
		double getSpeed() const { return speed; }
		// the delay of an instrument (see \instname.delay) in the time of the score, at the rate it plays at
		// (the delay is a real time, e.g. of the sound of a part, so at half the speed it is half of it in the time of the score)
		int64_t scoreDelay(Instrument& inst) { return (int64_t)std::llround((double)inst.getDelayTime() * scoreClock.getRate()); }
		// the score follows the performer of an instrument (its index, -1 for none), from the notes played into the MIDI in ports
		// on a channel (1 to 16, or 0 for any), after the countdown (see \score.beatsin), and LiveLily doesn't play that instrument
		// \score.unfollow sets -1, and the score plays at its own tempo again
		// with audio, the notes are those found in a channel of the audio input (see AudioNoteInput), and the channel is not used here
		void follow(int instNdx, int midiChannel, bool audio = false);
		int followedInstrument() const { return followInst; }
	private:
		MidiOutput* midi = nullptr;
		FrontendHost* frontend = nullptr;
		Session* session = nullptr;
		// the ports opened with \openmidiport (see addGenericMidiPort()), set by the parser and read by the sequencer thread
		std::set<int> genericMidiPorts;
		std::mutex genericMidiPortsMutex;
		// the messages of a dry run (see dryRun()), null when the sequencer plays for real
		std::vector<std::string>* dryRunLog = nullptr;
		uint64_t dryRunStart = 0;
		// in a dry run, writes a message to the log, with its time, and returns true, so that the caller doesn't send it
		bool logged(const std::string& message);
		// every message the sequencer sends goes through these, which log it instead in a dry run
		void sendOsc(OscMessage& m);
		void execPyo(const std::string& code);
		void sendMidiByte(int byte);
		void callBoundFunction(const std::string& funcName);
		std::string oscText(OscMessage& m);
		std::string midiText(Instrument& inst, const std::string& kind, int channel, int a, int b = -1);
		// one tick of the sequencer (every 100 microseconds, see threadedFunction()), which returns false when the sequencer has stopped itself
		bool step();
		/* instruments with a delay (\inst.delay), which play ahead of the score by their delay
		   the score, and the instruments without a delay, start after the longest delay, when \score.play is called
		   and the instrument with the longest delay starts first
		   a delayed instrument moves on to its next bar by itself, before the score does
		   and at the start of every bar of the score the sequencer checks that it is in the bar it should be in (see syncDelayedInstrument())
		   its highlights in the score and the editor, and the functions bound to it, are shown when its notes sound, after its delay */
		// the time the score starts, after the longest delay
		int64_t scoreStartTime = 0;
		// true while the sequencer plays an instrument with a delay (see playDelayedInstrument())
		bool aheadPass = false;
		// the position in the loops of the instrument played ahead, which nextBar() uses, -1 otherwise
		int aheadLoopIndex = -1;
		int aheadBarIndex = 0;
		/* monitoring (see Session::monitorBarLoop()): a bar or loop plays through the channels of the monitor, while the performance
		   plays on, by twins of its instruments, copies that play to a SoundFont of their own or to the MIDI port of the monitor
		   it starts at the next bar of the performance, or at the start of the loop that plays, when the loop monitored has as many bars
		   every bar it plays starts with a bar of the performance, which cuts it if it is longer, or waits for it if it is shorter
		   and it stops after it has played the times it was asked for, or with stop, or when the performance stops
		   the twins show nothing and call no functions, and are not muted */
		struct Monitor {
			// a request waits for the bar it starts at, and a monitor plays
			bool waiting = false;
			bool playing = false;
			MonitorRequest request;
			// the bars it plays (from the loop when it starts), the position in them, how many times are left
			std::vector<int> bars;
			int barNdx = 0;
			int timesLeft = 0;
			// the bar that plays, the bar before it if it went on to this one, and when it started
			int bar = -1;
			int prevBar = -1;
			bool firstStep = true;
			int64_t barStart = 0;
			// the twins, by the indexes of their instruments
			std::map<int, Instrument> twins;
		};
		Monitor monitor;
		// true while the sequencer plays the twins (see runMonitor())
		bool twinPass = false;
		// takes the requests of the session (see MonitorRequest), at every step, where stop stops at once
		void takeMonitorRequests();
		// at the start of a bar of the performance: starts a monitor that waits, or moves on to its next bar
		void monitorBarLine(int64_t barStart);
		void startMonitorBar(int64_t barStart, int prevBar);
		// plays the twins, at every step
		void runMonitor(int64_t now);
		void stopMonitor();
		// the highlights and function calls of instruments with a delay, with the time to show or call them
		std::multimap<int64_t, std::function<void()>> delayedVisuals;
		void runDelayedVisuals(int64_t now);
		// shows a highlight or calls a function now, or after the delay of the instrument, if it is played ahead
		void visual(Instrument& inst, std::function<void()> fn);
		void visualEditorElement(std::map<int, Instrument>::iterator instMapIt, int bar, int ndx, bool active);
		void visualEditorRest(std::map<int, Instrument>::iterator instMapIt, int bar, int ndx);
		void visualEditorClear(std::map<int, Instrument>::iterator instMapIt);
		void visualActiveNote(std::map<int, Instrument>::iterator instMapIt);
		void visualBoundFunction(std::map<int, Instrument>::iterator instMapIt, std::string funcName);
		// whether an instrument is muted, for its sound (see Instrument::soundMuteState)
		bool mutedForSound(Instrument& inst);
		// the duration of a bar in microseconds
		int64_t barDurUs(int bar);
		// moves a position in the loops to the next bar, as the sequencer plays them (with a loop that has been called, at the end of the loop)
		void advancePosition(int& loopNdx, int& barNdx);
		// sets the position of an instrument with a delay from the position of the score, with the score time of the start of its bar
		// if onlyIfChanged is true, it does so only if the instrument is not in the bar it should be in
		void syncDelayedInstrument(std::map<int, Instrument>::iterator instMapIt, int loopNdx, int barNdx, int64_t scoreBarStart, int64_t now, bool onlyIfChanged);
		void playDelayedInstrument(std::map<int, Instrument>::iterator instMapIt, int64_t now);
		int setBarIndex(bool increment);
		void checkMute();
		// copies the next versions of bars that are ready to their bars (see SharedData::BarSwap), which the app finishes
		void swapBars();
		void sendAllNotesOff();
		// the MIDI messages of an instrument, which go to its SoundFont if it has loaded one, or else to its MIDI port
		void midiNoteOn(Instrument& inst, int note, int velocity, int voice = 0);
		void midiNoteOff(Instrument& inst, int note);
		void midiPitchBend(Instrument& inst, int value, int voice = 0);
		void midiAllSoundOff(Instrument& inst);
		void sendBeatVizInfo(int bar);
		float midiToFreq(float midiNote);
		float mapVal(float inVal, float fromLow, float fromHigh, float toLow, float toHigh);
		void startGlissando(Instrument& inst, int bar, int barDataCounter);
		void runGlissando(Instrument& inst);
		// sends the pitches of a glissando at a point from 0 (its start) to 1 (its end)
		void sendGlissando(Instrument& inst, float progress);
		// the MIDI channel of a voice of an instrument (see midiNoteOn())
		int midiVoiceChannel(Instrument& inst, int voice);
		// the bar that is played after a bar, and before it, as the sequencer plays them (in a loop, or when switching to another loop)
		// a bar that plays alone is played after itself
		int nextBar(int bar);
		int previousBar = -1; // -1 when the sequencer starts
		// a tie at the end of a bar connects its last note to the first note of the next bar, only if these are the same notes
		bool tiedAcrossBars(Instrument& inst, int fromBar, int toBar);
		// whether a note is tied to the note after it, which for the last note of a bar is the first note of the next bar
		bool noteTiedToNext(Instrument& inst, int bar, int noteNdx);
		// the dynamic and MIDI velocity of the current note, which in a crescendo or diminuendo left open at the end of the bar
		// go towards the dynamic of the first note of the next bar
		std::pair<float, int> noteDynamics(Instrument& inst, int bar);
		// the same for any note of a bar
		std::pair<float, int> noteDynamicsAt(Instrument& inst, int bar, int noteNdx);
		// the dynamic a crescendo or diminuendo left open at the end of a bar (starting at note start) reaches at the first note of the next bar
		std::pair<float, int> openRampEnd(Instrument& inst, int bar, int start);
		// whether a note is in a crescendo or diminuendo, and the dynamic it goes to during its duration (that of the next note)
		bool dynamicsRampTarget(Instrument& inst, int bar, int noteNdx, std::pair<float, int>& target);
		// starts a crescendo or diminuendo during the current note, from its dynamic to the target, which runDynamicsRamp() plays
		// for MIDI instruments, it returns the velocity of the note, and sends the expression controller it starts with
		int startDynamicsRamp(Instrument& inst, int bar, std::pair<float, int> from, std::pair<float, int> to);
		void runDynamicsRamp(Instrument& inst);
		// the articulations of a note: the velocity of its attack and the level of its body (see articulationLevels()), the drop of
		// an accent from its attack to its body, after the attack, and a trill, which alternates the notes with their trill notes
		std::pair<int, int> articulationLevels(Instrument& inst, int bar, int noteNdx, int velocity);
		bool hasArticulation(Instrument& inst, int bar, int noteNdx, int articulation);
		void startAccentDrop(Instrument& inst, float from, float to);
		void startTrill(Instrument& inst, int bar, int noteNdx, int velocity);
		// the voices of the notes of a chord whose notes bend differently, by their bends (e.g. a cluster with quarter tones), and their bends
		std::vector<int> chordVoices(Instrument& inst, int bar, int noteNdx);
		void sendChordBends(Instrument& inst, int bar, int noteNdx);
		// how long a note sounds, in milliseconds, its duration at the tempo of its bar shortened by its articulation
		int64_t noteSoundMs(Instrument& inst, int bar, int noteNdx);
		// the MIDI ports and channels whose pitch bend range has been set in this playback (see midiPitchBend())
		std::set<std::pair<int, int>> bendRangeSent;
	public:
		// when the bend range of an instrument changes (see \instname.bendrange)
		void resetBendRanges();
	private:
		std::mutex bendRangeMutex;
		void stopTrill(Instrument& inst);
		void runArticulations(Instrument& inst);
		// sends the dynamic of an instrument during a crescendo or diminuendo
		void sendDynamic(Instrument& inst, std::pair<float, int> dynamic);
		// sends the expression controller (CC 11) to all channels of a MIDI instrument
		void midiExpression(Instrument& inst, int value);
		void sendToParts(OscMessage m, bool delay);
		void sendSequencerStateToParts(bool state);
		void sendLoopIndexToParts();
		void sendStopCountdownToParts();
		void sendCountdownToParts(int coundown);
		void sendFinishToParts(bool finishState);
		std::string setSeqOscAddress(std::string instName, std::string s, bool checking);
		void fireNote(std::map<int, Instrument>::iterator instMapIt, int bar, uint64_t timeStamp, bool checking);
		// the steps of \score.seqres: the step of the bar the sequencer is at, from the beat it is in and how far into it
		// and the functions bound to step are called at every step it has passed since it was called last, with the step of the bar
		// from 1 in sharedData->seqStep (see \score.seqstep), so they are called on time also when the steps are shorter than a tick of the thread
		void callStepFunctions(int bar, uint64_t timeStamp);
		// the last step of the bar the functions bound to step were called at, -1 at the start of a bar
		int lastStepInBar = -1;
		void threadedFunction();

		SharedData *sharedData;

		std::shared_ptr<OscSender> oscSender = makeOscSender();
		// the period of the ticks of the thread, and the time of its next tick
		static constexpr std::chrono::microseconds tickPeriod{100};
		std::chrono::steady_clock::time_point nextTick;
		// waits until the next tick, which comes one period after the previous one, or one period from now if the thread is late
		void waitNextTick();
		void runThread();
		std::thread thread;
		std::atomic<bool> threadRunning{false};
		bool threadDone = true;
		std::mutex threadMutex;
		std::condition_variable threadEnded;
		bool runSequencer{};
		bool sequencerRunning{};
		bool sequencerStart{};
		bool updateSequencer{};
		bool sequencerUpdated{};
		bool updateTempo{};
		bool finish{};
		bool mustStop{};
		bool mustStopCalled{};
		int onNextStartMidiByte{};
		// the start of the beat, in the time of the score (see scoreClock)
		uint64_t tickCounter{};
		// the rate the score clock starts with when the sequencer starts, which only a dry run sets (see dryRun()), or -1
		// for the speed of the score (see setSpeed()), or the tempo written, when it follows a performer
		double startRate = -1;
		std::atomic<double> speed{1.0};
		// the rate the parts were told last (see setScoreRate()), -1 to tell them again
		std::atomic<double> sentRate{-1};
		void sendScoreRate();
		// following a performer (see follow()): the instrument, the MIDI channel, and the follower, which only the sequencer's thread uses
		std::atomic<int> followInst{-1};
		std::atomic<int> followChannel{0};
		std::atomic<bool> followAudio{false};
		ScoreFollower follower;
		// a performer who is behind is waited for until the score reaches a time, and then the score plays at their tempo (see ScoreFollower)
		int64_t followRestoreAt = -1;
		double followRestoreRate = 1.0;
		// the notes of the followed instrument expected from the bar that starts, in the time of the score (see ScoreFollower::setExpected())
		void followBar(int bar, uint64_t barStart);
		// the notes played into the MIDI in ports since the last step, which correct the score clock when it follows a performer
		void takeFollowInput(uint64_t realNow, bool listening);
		// the notes played since the last step (into the MIDI in ports, or into the audio input), of the input followed
		// (the inputs are emptied also when not listening, so that what is played doesn't pile up)
		std::vector<DetectedNote> takePlayed(bool listening);
		// without a countdown, the score waits at its start for the performer (whose instrument starts the first bar with a note)
		// and starts when they play (see step())
		bool waitingForPerformer = false;
		int64_t firstBarScoreStart = 0;
		// the time of the score a performer started it at, which the first beat starts at, or -1 (see startWithPerformer())
		int64_t performerStart = -1;
		bool startWithPerformer(uint64_t realNow);
		int beatCounter{};
		int sendBeatVizInfoCounter{};
		unsigned thisBarIndex{};
		bool firstIter{};
		// whether the first bar has started, after the countdown, if there is one (the notes play only from then on)
		bool barsStarted{};
		bool endOfBar{};
		int numBeats{};
		bool finished{};
		bool sendMidiClock{};
		bool muteChecked{};
		int countdownCounter{};
		bool countdown{};
		float midiTuneVal{};
		int tempBar{};

		/* iterators for accessing data in Instrument objects */
		std::map<std::string, int>::iterator instNamesIt;
		//std::map<int, Instrument>::iterator instMapIt;

		/* and reverse iterators */
		std::map<std::string, int>::reverse_iterator instRevIt;
		std::map<int, Instrument>::reverse_iterator instMapRevIt;
};

#endif
