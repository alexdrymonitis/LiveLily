#include "instrument.h"
#include <iostream>

//--------------------------------------------------------------
Instrument::Instrument()
{
	midiChan = 1;
	isMidiBool = false;
	staccatoDur = 0.5;
	staccatissimoDur = 0.25;
	tenutoDur = 0.9;
	// we're using the articulations map to index durPercetanges
	// which is a std::map<int, std::vector<int>>
	// index 0 is not articulation
	// index 1 is marcato
	// index 2 is trill
	// index 5 is accent
	// index 7 is portando
	// for these indexes we use the default duration
	durPercentages[0] = 0.75;
	durPercentages[1] = 0.75;
	durPercentages[2] = 0.75;
	durPercentages[3] = tenutoDur;
	durPercentages[4] = staccatissimoDur;
	durPercentages[5] = 0.75;
	durPercentages[6] = staccatoDur;
	// portato, between legato and staccato
	durPercentages[7] = 0.85;

	beatCounter = 0;
	barCounter = 0;
	barDataCounter = 0;
	tempBarDataCounter = 0;
	barDataCounterReset = false;
	seqToggle = 0;
	noteDur = 0;

	muteState = false;
	toMute = false;
	toUnmute = false;

	passed = false;
	firstIter = false;

	multiBarsDone = true;
	multiBarsStrBegin = 0;

	hasNewStepBool = false;
	newStep = 0;

	isRhythmBool = false;
	sendMIDIBool = false;
	sendToPythonBool = false;
	transposition = 0;

	startGliss = false;

	delayState = false;
	delayTime = 0;

	groupID = -1;
	midiPort = -1;

}

//--------------------------------------------------------------
void Instrument::setName(std::string name)
{
	Instrument::name = name;
}

//--------------------------------------------------------------
std::string Instrument::getName()
{
	return name;
}

//--------------------------------------------------------------
void Instrument::setID(int id)
{
	objID = id;
	if (display) display->setID(id);
}

//--------------------------------------------------------------
int Instrument::getID()
{
	return objID;
}

//--------------------------------------------------------------
void Instrument::setColor(Color color)
{
	Instrument::color = color;
}

//--------------------------------------------------------------
Color Instrument::getColor()
{
	return color;
}

//--------------------------------------------------------------
void Instrument::setGroup(int groupID)
{
	Instrument::groupID = groupID;
	if (display) display->setGroup(groupID);
}

//--------------------------------------------------------------
int Instrument::getGroup()
{
	return groupID;
}

//--------------------------------------------------------------
void Instrument::setRhythm(bool isRhythm)
{
	isRhythmBool = isRhythm;
	if (display) display->setRhythm(isRhythm);
	if (isRhythm) setClef(0, 3);
}

//--------------------------------------------------------------
bool Instrument::isRhythm()
{
	return isRhythmBool;
}

//--------------------------------------------------------------
void Instrument::setSendToPython(bool b)
{
	sendToPythonBool = b;
}

//--------------------------------------------------------------
bool Instrument::sendToPython()
{
	return sendToPythonBool;
}

//--------------------------------------------------------------
void Instrument::setDelay(int64_t dur)
{
	// the delay is given in microseconds
	delayTime = dur;
	delayState = (dur > 0);
	// the sequencer finds the position of the instrument again at the start of the next bar (see Sequencer::syncDelayedInstrument())
	soundSynced = false;
}

//--------------------------------------------------------------
void Instrument::setSeqStep(int step, int64_t stamp)
{
	barDataCounter = step;
	seqToggle = 0;
	noteDur = 0;
	timeStamp = (uint64_t)std::max((int64_t)0, stamp);
	timeSynced = true;
}

//--------------------------------------------------------------
int64_t Instrument::stepStartUs(int bar, int step, float tempo)
{
	int64_t start = 0;
	auto it = durs.find(bar);
	if (it == durs.end()) return 0;
	for (int i = 0; i < step && i < (int)it->second.size(); i++) {
		start += (int64_t)((double)it->second[i] * (tempo * 1000));
	}
	return start;
}

//--------------------------------------------------------------
void Instrument::setActiveNote(int ndx)
{
	if (display) display->setActiveNote(ndx);
}

//--------------------------------------------------------------
bool Instrument::hasDelay()
{
	return delayState;
}

//--------------------------------------------------------------
int64_t Instrument::getDelayTime()
{
	return delayTime;
}

//--------------------------------------------------------------
void Instrument::setSendMIDI(bool sendMIDI)
{
	sendMIDIBool = sendMIDI;
}

//--------------------------------------------------------------
bool Instrument::sendMIDI()
{
	return sendMIDIBool;
}

//--------------------------------------------------------------
void Instrument::setTransposition(int transpo)
{
	transposition = transpo;
}

//--------------------------------------------------------------
int Instrument::getTransposition()
{
	return transposition;
}

//--------------------------------------------------------------
void Instrument::setDefaultDur(float dur)
{
	durPercentages[0] = dur;
	durPercentages[1] = dur;
	durPercentages[2] = dur;
	durPercentages[5] = dur;
	durPercentages[7] = dur;
}

//--------------------------------------------------------------
void Instrument::setStaccatoDur(float dur)
{
	durPercentages[6] = dur;
}

//--------------------------------------------------------------
void Instrument::setStaccatissimoDur(float dur)
{
	durPercentages[4] = dur;
}

//--------------------------------------------------------------
void Instrument::setTenutoDur(float dur)
{
	durPercentages[3] = dur;
}

//--------------------------------------------------------------
int Instrument::setDuration(std::string subcommand, float dur)
{
	if (subcommand.compare("normal") == 0) {
		setDefaultDur(dur);
		return 0;
	}
	else if (subcommand.compare("staccato") == 0) {
		setStaccatoDur(dur);
		return 0;
	}
	else if (subcommand.compare("staccatissimo") == 0) {
		setStaccatissimoDur(dur);
		return 0;
	}
	else if (subcommand.compare("tenuto") == 0) {
		setTenutoDur(dur);
		return 0;
	}
	else if (subcommand.compare("portato") == 0) {
		durPercentages[7] = dur;
		return 0;
	}
	return 1;
}



//--------------------------------------------------------------
void Instrument::setPassed(bool passedBool)
{
	passed = passedBool;
}

//--------------------------------------------------------------
bool Instrument::hasPassed()
{
	return passed;
}

//--------------------------------------------------------------
void Instrument::setCopied(int barIndex, bool copyState)
{
	copyStates[barIndex] = copyState;
}

//--------------------------------------------------------------
bool Instrument::getCopied(int barIndex)
{
	return copyStates[barIndex];
}

//--------------------------------------------------------------
void Instrument::setCopyNdx(int barIndex, int barToCopy)
{
	copyNdxs[barIndex] = barToCopy;
}

//--------------------------------------------------------------
int Instrument::getCopyNdx(int barIndex)
{
	return copyNdxs[barIndex];
}

//--------------------------------------------------------------
bool Instrument::hasNewStep()
{
	return hasNewStepBool;
}


//--------------------------------------------------------------
void Instrument::setNewStep(bool stepState)
{
	hasNewStepBool = stepState;
}

//--------------------------------------------------------------
bool Instrument::getMultiBarsDone()
{
	return multiBarsDone;
}

//--------------------------------------------------------------
void Instrument::setMultiBarsDone(bool done)
{
	multiBarsDone = done;
}

//--------------------------------------------------------------
size_t Instrument::getMultiBarsStrBegin()
{
	return multiBarsStrBegin;
}

//--------------------------------------------------------------
void Instrument::setMultiBarsStrBegin(size_t pos)
{
	multiBarsStrBegin = pos;
}

//--------------------------------------------------------------
void Instrument::setClef(int bar, int clefIdx)
{
	clefs[bar] = clefIdx;
	if (display) display->setClef(bar, clefIdx);
}

//--------------------------------------------------------------
int Instrument::getClef(int bar)
{
	return clefs[bar];
}

//--------------------------------------------------------------
void Instrument::createEmptyMelody(int barIndex)
{
	notes[barIndex] = std::vector<std::vector<float>>(1, std::vector<float>(1, -1.0));
	midiNotes[barIndex] = std::vector<std::vector<int>>(1, std::vector<int>(1, -1));
	durs[barIndex] = std::vector<int>(1, MINDUR);
	dursWithoutSlurs[barIndex] = std::vector<int>(1, MINDUR);
	midiDursWithoutSlurs[barIndex] = std::vector<int>(1, MINDUR);
	pitchBendVals[barIndex] = std::vector<int>(1, 0);
	// default dynamics value so if we create a line after an empty one
	// we'll get the previous dynamic, which should be the default and not 0
	// this is half way between min dB (which is 82, equivalent to MIDI velocity 16)
	// and max dB (which is 100), which is 72
	// but converted to RMS (72 / 127, as the parser gives the notes of a line without dynamics, see mappedScoreDynamics)
	dynamics[barIndex] = std::vector<float>(1, 72.0f / 127.0f);
	midiVels[barIndex] = std::vector<int>(1, 72);
	dynamicsRamps[barIndex] = std::vector<float>(1, 0);
	glissandi[barIndex] = std::vector<int>(1, 0);
	midiGlissDurs[barIndex] = std::vector<int>(1, 0);
	midiDynamicsRampDurs[barIndex] = std::vector<int>(1, 0);
	articulations[barIndex] = std::vector<std::vector<int>>(1, std::vector<int>(1, 0));
	midiArticulationVals[barIndex] = std::vector<std::vector<int>>(1, std::vector<int>(1, 0));
	isSlurred[barIndex] = std::vector<bool>(1, false);
	text[barIndex] = std::vector<std::string>(1, "");
	textIndexes[barIndex] = std::vector<std::vector<int>>(1, std::vector<int>(1, 0));
	slurIndexes[barIndex] = std::vector<std::pair<int, int>>(1, std::make_pair(-1, -1));
	isWholeBarSlurred[barIndex] = false;
	tieIndexes[barIndex] = std::vector<int> (1, -1);
	scoreNotes[barIndex] = std::vector<std::vector<int>>(1, std::vector<int>(1, -1));
	scoreDurs[barIndex] = std::vector<int>(1, MINDUR);
	scoreDotIndexes[barIndex] = std::vector<int>(1, 0);
	scoreDotsCounter[barIndex] = std::vector<unsigned>(1, 0);
	scoreAccidentals[barIndex] = std::vector<std::vector<int>>(1, std::vector<int>(1, 4));
	scoreNaturalSignsNotWritten[barIndex] = std::vector<std::vector<int>>(1, std::vector<int>(1, 0));
	scoreOctaves[barIndex] = std::vector<std::vector<int>>(1, std::vector<int>(1, 0));
	scoreGlissandi[barIndex] = std::vector<int>(1, 0);
	scoreHarmonics[barIndex] = std::vector<std::vector<int>>(1, std::vector<int>(1, 0));
	scoreArticulations[barIndex] = std::vector<std::vector<int>>(1, std::vector<int>(1, 0));
	scoreDynamics[barIndex] = std::vector<int>(1, -1);
	scoreDynamicsIndexes[barIndex] = std::vector<int>(1, -1);
	scoreDynamicsRampStart[barIndex] = std::vector<int>(1, -1);
	scoreDynamicsRampEnd[barIndex] = std::vector<int>(1, -1);
	scoreDynamicsRampDir[barIndex] = std::vector<int>(1, -1);
	std::map<int, std::pair<int, int>> m1;
	scoreTupletRatios[barIndex] = m1;
	std::map<int, std::pair<unsigned, unsigned>> m2;
	scoreTupletStartStop[barIndex] = m2;
	scoreBeams[barIndex] = std::vector<std::pair<int, int>>();
	scoreTexts[barIndex] = std::vector<std::string>(1, "");
}

//--------------------------------------------------------------
void Instrument::deleteNotesBar(int bar)
{
	if (display) display->deleteBar(bar);
}

//--------------------------------------------------------------
void Instrument::setMeter(int bar, int numerator, int denominator, int numBeats)
{
	meters[bar] = {numerator, denominator, numBeats};
	if (display) display->setMeter(bar, numerator, denominator, numBeats);
}






//--------------------------------------------------------------
void Instrument::setAccidentalsOffsetCoef(float coef)
{
	accidentalsOffsetCoef = coef;
	accidentalsOffsetSet = true;
	if (display) display->setAccidentalsOffsetCoef(coef);
}














//--------------------------------------------------------------
void Instrument::setGlissandoStart(bool startGlissBool)
{
	startGliss = startGlissBool;
}

//--------------------------------------------------------------
bool Instrument::getGlissandoStart()
{
	return startGliss;
}











//--------------------------------------------------------------
void Instrument::setAnimation(bool animationState)
{
	animation = animationState;
	if (display) display->setAnimation(animationState);
}

//--------------------------------------------------------------
void Instrument::setLoopStart(bool loopStartState)
{
	loopStart = loopStartState;
	if (display) display->setLoopStart(loopStartState);
}

//--------------------------------------------------------------
void Instrument::setLoopEnd(bool loopEndState)
{
	loopEnd = loopEndState;
	if (display) display->setLoopEnd(loopEndState);
}

//--------------------------------------------------------------
void Instrument::setScoreEnd(bool scoreEndState)
{
	scoreEnd = scoreEndState;
	if (display) display->setScoreEnd(scoreEndState);
}

//--------------------------------------------------------------
bool Instrument::isLoopStart()
{
	return loopStart;
}

//--------------------------------------------------------------
bool Instrument::isLoopEnd()
{
	return loopEnd;
}

//--------------------------------------------------------------
void Instrument::initSeqToggle()
{
	seqToggle = 0;
}

//--------------------------------------------------------------
void Instrument::setFirstIter(bool iter)
{
	firstIter = iter;
}

//--------------------------------------------------------------
void Instrument::setToMute(bool mute)
{
	toMuteState = mute;
	// the last of \mute and \unmute before the start of the loop is the one that applies
	if (mute) toUnmuteState = false;
}

//--------------------------------------------------------------
bool Instrument::isToBeMuted()
{
	return toMuteState;
}

//--------------------------------------------------------------
void Instrument::setToUnmute(bool unmute)
{
	toUnmuteState = unmute;
	if (unmute) toMuteState = false;
}

//--------------------------------------------------------------
bool Instrument::isToBeUnmuted()
{
	return toUnmuteState;
}

//--------------------------------------------------------------
void Instrument::setMute(bool mute)
{
	muteState = mute;
	soundMuteState = -1;
	if (display) display->setMute(mute);
	toMuteState = false;
	toUnmuteState = false;
}

//--------------------------------------------------------------
bool Instrument::isMuted()
{
	return muteState;
}

//--------------------------------------------------------------
void Instrument::setMidi(bool isMidiBool)
{
	Instrument::isMidiBool = isMidiBool;
}

//--------------------------------------------------------------
bool Instrument::isMidi()
{
	return isMidiBool;
}

//--------------------------------------------------------------
void Instrument::setTimeStamp(uint64_t stamp)
{
	// an instrument that has never been synced starts from its first note, at this time
	if (!timeSynced) noteDur = 0;
	else if (noteDur > 0) noteDur -= (int64_t)(stamp - timeStamp);
	timeStamp = stamp;
	timeSynced = true;
}

//--------------------------------------------------------------
void Instrument::resetNoteDur()
{
	if (barDataCounter == 0) noteDur = 0;
}

//--------------------------------------------------------------
void Instrument::zeroNoteDur()
{
	noteDur = 0;
}

//--------------------------------------------------------------
bool Instrument::mustFireStep(uint64_t stamp, int bar, float tempo)
{
	if (barDataCounter >= (int)notes[bar].size()) {
		return false;
	}
	int64_t diff = (int64_t)((int64_t)stamp - (int64_t)timeStamp);
	if (diff >= noteDur) {
		if (noteDur == 0) {
			timeStamp = stamp;
		}
		else {
			timeStamp = stamp - (uint64_t)(diff - (noteDur));
		}
		setNoteDur(bar, tempo);
		return true;
	}
	return false;
}

//--------------------------------------------------------------
void Instrument::setNoteDur(int bar, float tempo)
{
	int64_t durMs = (int64_t)((double)durs[bar][barDataCounter] * (tempo * 1000));
	int64_t noteOn = (int64_t)((double)durMs * durPercentages[articulations[bar][barDataCounter][0]]);
	int64_t noteOff = (int64_t)((double)durMs * (1.0 - durPercentages[articulations[bar][barDataCounter][0]]));
	// we must make sure the sum of the note on and note off durations
	// equals the sum of the note duration of the score
	// this might not be the case because of floating point impressision
	int64_t remaining = durMs - (noteOn + noteOff);
	noteOn += remaining;
	switch (seqToggle) {
		case 0:
			noteDur = noteOn;
			break;
		case 1:
			noteDur = noteOff;
			break;
		default:
			break;
	}
}

int Instrument::getDurPercentage(int bar)
{
	int dataCounter = (barDataCounter < (int)articulations[bar].size() ? barDataCounter : (int)articulations[bar].size() - 1);
	return (int)(durPercentages[articulations[bar][dataCounter][0]] * 100.0);
}

//--------------------------------------------------------------
bool Instrument::isNoteSlurred(int bar, int dataCounter)
{
	// explicitly query with barDataCounter sent as an argument
	// so we can test if the previous note was slurred
	// which is useful when handling MIDI, where we send the note off
	// of the previous note after the note on of the current note is sent
	// in case the previous note is slurred
	// otherwise, instead of dataCounter we could just use barDataCounter here
	// without needing the second argument to this function
	return isSlurred[bar][dataCounter];
}

//--------------------------------------------------------------
bool Instrument::isNoteTied(int bar, int dataCounter)
{
	// explicitly query with barDataCounter sent as an argument
	// so we can test if the previous note was tied
	// which is useful when handling MIDI, where we send the note off
	// of the previous note after the note on of the current note is sent
	// in case the previous note is tied
	// otherwise, instead of dataCounter we could just use barDataCounter here
	// without needing the second argument to this function
	return (tieIndexes[bar][dataCounter] > -1 ? true : false);
}

//--------------------------------------------------------------
bool Instrument::isLastNoteTied(int bar)
{
	return (tieIndexes[bar].back() > -1 ? true : false);
}

//--------------------------------------------------------------
bool Instrument::mustUpdateTempo()
{
	return updateTempo;
}

//--------------------------------------------------------------
void Instrument::setUpdateTempo(bool tempoUpdate)
{
	updateTempo = tempoUpdate;
}

//--------------------------------------------------------------
bool Instrument::hasNotesInBar(int bar)
{
	return (midiNotes[bar].size() > 0 ? true : false);
}

//--------------------------------------------------------------
bool Instrument::hasNotesInStep(int bar)
{
	if (barDataCounter >= (int)midiNotes[bar].size()) return false;
	// a rest is stored as a -1, so a value from 0 and above is a note
	return (midiNotes[bar][barDataCounter][0] >= 0 ? true : false);
}

//--------------------------------------------------------------
void Instrument::setMidiPort(int port)
{
	midiPort = port;
}

//--------------------------------------------------------------
int Instrument::getMidiPort()
{
	return midiPort;
}

//--------------------------------------------------------------
void Instrument::setMidiChan(int chan)
{
	midiChan = chan;
}

//--------------------------------------------------------------
int Instrument::getMidiChan()
{
	return midiChan;
}

//--------------------------------------------------------------
void Instrument::setSoundFontChannel(int chan)
{
	soundFontChannel = chan;
}

//--------------------------------------------------------------
int Instrument::getSoundFontChannel()
{
	return soundFontChannel;
}

//--------------------------------------------------------------
void Instrument::setActiveNote()
{
	if (display) display->setActiveNote(barDataCounter);
}

//--------------------------------------------------------------
void Instrument::resetBarDataCounter()
{
	barDataCounter = 0;
	zeroNoteDur();
}

//--------------------------------------------------------------
int Instrument::getBarDataCounter()
{
	return barDataCounter;
}

//--------------------------------------------------------------
void Instrument::toggleSeqToggle(int bar)
{
	seqToggle++;
	// if we have a 100% duration for note on messages we increment the toggle twice
	// to immediately move on to the next note of message
	if (getDurPercentage(bar) == 100) seqToggle++;
	if (seqToggle > 1) {
		seqToggle = 0;
		barDataCounter++;
		hasNewStepBool = true;
	}
}

//--------------------------------------------------------------
int Instrument::getSeqToggle()
{
	return seqToggle;
}

//--------------------------------------------------------------
void Instrument::storeTempBarDataCounter()
{
	tempBarDataCounter = barDataCounter;
}

//--------------------------------------------------------------
bool Instrument::hasText(int bar)
{
	return ((int)text[bar].size() > barDataCounter ? true : false);
}

//--------------------------------------------------------------
std::string Instrument::getText(int bar)
{
	return text[bar][barDataCounter];
}

//--------------------------------------------------------------
int Instrument::getPitchBendVal(int bar)
{
	auto it = pitchBendVals.find(bar);
	if (it == pitchBendVals.end() || barDataCounter < 0 || barDataCounter >= (int)it->second.size()) return 0;
	return it->second[barDataCounter];
}

//--------------------------------------------------------------
//int Instrument::getProgramChangeVal(int bar)
//{
//	return midiArticulationVals[bar][barDataCounter];
//}

//--------------------------------------------------------------
int Instrument::getMidiVel(int bar)
{
	return midiVels[bar][barDataCounter];
}

//--------------------------------------------------------------
//int Instrument::getArticulationIndex(int bar)
//{
//	return articulations[bar][barDataCounter];
//}

//--------------------------------------------------------------
float Instrument::getDynamic(int bar)
{
	return dynamics[bar][barDataCounter];
}








void Instrument::printVector(std::vector<int> v)
{
	for (int elem : v) {
		std::cout << elem << " ";
	}
	std::cout << std::endl;
}

//--------------------------------------------------------------
void Instrument::printVector(std::vector<std::string> v)
{
	for (std::string elem : v) {
		std::cout << elem << " ";
	}
	std::cout << std::endl;
}

//--------------------------------------------------------------
void Instrument::printVector(std::vector<float> v)
{
	for (float elem : v) {
		std::cout << elem << " ";
	}
	std::cout << std::endl;
}

//--------------------------------------------------------------
void Instrument::attachDisplay(std::shared_ptr<InstrumentDisplay> newDisplay)
{
	display = newDisplay;
	if (!display) return;
	// the display gets what the instrument has been told so far, as if it had been there from the start
	display->setID(objID);
	display->setGroup(groupID);
	display->setRhythm(isRhythmBool);
	for (const auto& clef : clefs) display->setClef(clef.first, clef.second);
	for (const auto& meter : meters) display->setMeter(meter.first, meter.second[0], meter.second[1], meter.second[2]);
	if (accidentalsOffsetSet) display->setAccidentalsOffsetCoef(accidentalsOffsetCoef);
	display->setAnimation(animation);
	display->setLoopStart(loopStart);
	display->setLoopEnd(loopEnd);
	display->setScoreEnd(scoreEnd);
	display->setMute(muteState);
	if (voiceSet) display->setVoice(voice, numVoices);
}

//--------------------------------------------------------------
void Instrument::copyBar(int from, int to)
{
	// every map of the data of a bar, which the score and the exports read (see ScoreExporter)
	auto copy = [from, to](auto& map) {
		auto it = map.find(from);
		if (it != map.end()) map[to] = it->second;
	};
	copy(notes); copy(midiNotes); copy(durs); copy(dursWithoutSlurs); copy(midiDursWithoutSlurs); copy(pitchBendVals);
	copy(dursUnchanged); copy(dynamics); copy(midiVels); copy(dynamicsRamps); copy(midiDynamicsRampDurs); copy(glissandi);
	copy(openDynamicsRamp); copy(glissDursMs); copy(midiGlissDurs); copy(articulations); copy(midiArticulationVals);
	copy(isSlurred); copy(isCluster); copy(text); copy(textIndexes); copy(slurIndexes); copy(tieIndexes);
	copy(scoreNotes); copy(scoreDurs); copy(scoreDotIndexes); copy(scoreDotsCounter); copy(scoreAccidentals);
	copy(scoreNaturalSignsNotWritten); copy(scoreOctaves); copy(scoreOttavas); copy(scoreGlissandi); copy(scoreHarmonics);
	copy(scoreArticulations); copy(scoreDynamics); copy(scoreDynamicsIndexes); copy(scoreDynamicsRampStart);
	copy(scoreDynamicsRampEnd); copy(scoreDynamicsRampDir); copy(isWholeBarSlurred); copy(scoreTupletRatios);
	copy(scoreTupletStartStop); copy(scoreBeams); copy(scoreTexts); copy(barLines); copy(clefs); copy(meters);
}
