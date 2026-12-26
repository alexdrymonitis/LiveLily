#include "app.h"
#include "clock.h"
#include <iostream>
#include "system_command.h"
#include "clock.h"
#include "paths.h"
#include <set>
#include "pyo_classes.h" // the Python code of the Pyo synths (pyoClasses), defined in pyo_classes.cpp
#include <string>
#include <time.h> // to give random seed to srand()
#include <ctype.h> // to add isdigit()
#include <algorithm> // for replacing characters in a string
#include <cmath> // to add abs()
#include <utility> // to add pair and make_pair
#include <sstream> // to create a string from vector<string>
#include <iomanip> // std::setprecision

// the includes below are used to execute shell commands and store the output in a string
// sstream is already included above, also needed for shell output storage
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <random>
#include <sstream>
#include <string>

#ifndef _WIN32
	#include <sys/wait.h>
#endif

/**************************************************************/
/********************* Main OF class **************************/
//--------------------------------------------------------------
void App::setup(int width, int height, bool testModeOn, const std::string& resources)
{
	testMode = testModeOn;
	// setup() runs on the main thread, store its id to detect calls from other threads
	workspace.mainThreadId = std::this_thread::get_id();
	// the engine reaches the user interface through this app (see frontend.h), and its audio stream calls this app (see audio.h)
	session.frontend = this;
	session.audioCallback = this;
	// the editors reach the app through EditorHost (see editor_host.h)
	Editor::host = this;
	// the views draw with the canvas the front end has set (see canvas.h), before any instrument is created
	// relative paths (e.g. of a SoundFont) start from the user's folder of LiveLily, and \help looks in the search paths (see paths.h)
	// in test mode only in the resources of LiveLily, so that files of the user don't change the results of the tests
	std::filesystem::path resourcesPath = resources;
	session.dataDirectory = Paths::userFolder().string();
	session.searchPaths = (!testMode ? Paths::searchPaths(resourcesPath) : std::vector<std::filesystem::path>{resourcesPath});
	brightnessCoeff = 0.85;
	shellStrColor = Colors::white;

	// give a random seed to srand(), and a fixed one in test mode, so that \rand gives the same values every time (see test_run.h)
	srand(!testMode ? time(NULL) : 1);

	unsigned int framerate = 60;

	// in test mode, the MIDI ports are made-up ones, so that the dumps don't depend on the machine (see test_midi.cpp)
	// set before the session is set up, as the sequencer takes the MIDI output then
	if (testMode) {
		session.midi = makeTestMidiOutput();
		session.midiIn = makeTestMidiInput();
	}
	session.testMode = testMode;
	// the defaults of the session and the tables of the names of its languages (see session_setup.cpp)
	session.setup(foregroundColor);

	notesID = 0;
	fullScreen = false;
	isWindowResized = false;
	windowResizeTimeStamp = 0;

	window.setFrameRate(framerate);
	lineWidth = 2;
	Canvas::current->lineWidth = lineWidth;


	views.setWindow(width, height);

	shiftPressed = false;
	ctrlPressed = false;
	altPressed = false;

	numShellLines = 0;
	numShellLsOutputLines = 0;
	executingBind = false;
	editorBindingKey = -1;
	editorBindingArg = -1;
	editorBindingIsDollar = false;
	gPressed = false;
	dPressed = false;

	fontSize = 18;
	workspace.setupFirstPane();
	fontLoaded = false;
	// the function below calls setFontSize() which in turn sets various values
	// including the tracebackBase variable that is used to determine the coordinates and offsets of the panes
	setFontSize(true);
	screenSplitHorizontal = view.screenWidth;

	// the score, the beat, and the piano roll, once the panes are laid out (see Views::setup())
	views.setup();

	view.pyStdoutStr = "";
	view.pyStdoutStrNdx = 0;
	view.typePyStrCharByChar = true;
	view.typePyStrLineByLine = false;
	view.typePyStr = false;
	view.whichPyPane = 0;
	view.pyStdoutKeyModNdx = 0;
	view.pyStdoutStrVecNdx = 0;

	exiting = false;



	// commands that the editor needs to check in case of multi-line executing
	// but starting on the first line that is not indented
	noIndentCheck[Session::livelily].push_back("\\bar");
	noIndentCheck[Session::livelily].push_back("\\bars");
	noIndentCheck[Session::livelily].push_back("\\loop");
	noIndentCheck[Session::livelily].push_back("\\function");
	noIndentCheck[Session::livelily].push_back("\\list");
	noIndentCheck[Session::python].push_back("class");
	noIndentCheck[Session::python].push_back("def");
	noIndentCheck[Session::python].push_back("for");
	noIndentCheck[Session::python].push_back("while");
	noIndentCheck[Session::python].push_back("if");

	// LiveLily starts with an empty pane, as no file is opened when it starts, so it welcomes the user for ten seconds
	// (Esc hides it before), and points to the help of LiveLily (see \help), but not in test mode, whose screen the snapshots compare
	if (!testMode) workspace.showTimedMessage("Welcome to LiveLily! type \\help and press Ctrl+Enter for help", 10000);
}

//--------------------------------------------------------------
// a string received with OSC as one argument of the function it is mapped to: in quotes, if it has white space or curly brackets
// which would make it more arguments, or a part of the line that isn't an argument (see Session::tokenizeLine())
static std::string asOneArgument(const std::string& str)
{
	if (str.find_first_of(" \t\n{}") == std::string::npos) return str;
	if (str.size() >= 2 && str.front() == '"' && str.back() == '"') return str;
	return "\"" + str + "\"";
}

//--------------------------------------------------------------
void App::update()
{
	// apply any tracebacks set from the sequencer thread
	workspace.applyPendingTracebacks();
	// the bars defined again while they played, which the sequencer has copied from their next versions (see SharedData::BarSwap)
	session.finishBarSwaps();
	// the recording of \score.record ends when the sequencer has stopped
	session.updateRecording();
	// the lines of \after whose time has come
	session.runScheduledLines();
	// the pans of the SoundFonts that ugens move
	session.updatePans();
	// the attributes set with \note, which follow the tempo
	session.updateNoteFollowers();
	// the welcome text disappears after its time (see Workspace::showTimedMessage())
	workspace.updateTimedMessage();
	workspace.updateTerminals();
	// the text of \editor.type, typed once no modifier key is held in its pane (see Workspace::updateTyping())
	workspace.updateTyping();
	// check for OSC messages
	static float prevVal = 0;
	while (session.oscReceiver->hasWaitingMessages()) {
		OscMessage m;
		session.oscReceiver->getNextMessage(m);
		std::string address = m.getAddress();
		if (address == session.maestroAddress) {
			if (!session.sequencer.isThreadRunning() && view.setBeatAnimation) {
				view.beatAnimate = true;
				view.setBeatAnimation = false;
			}
			float val = m.getArgAsFloat(session.maestroValNdx);
			if (session.receivingMaestro) {
				if (val > session.maestroValThresh) {
					if (!view.beatUpdated && Clock::millis() - session.maestroTimeStamp > MAESTROTHRESH) {
						if (session.maestroInitialized) {
							int bar = session.getPlayingBarIndex();
							session.sharedData.beatCounter++;
							if (session.sharedData.beatCounter >= session.sharedData.numerator[bar]) {
								session.sharedData.beatCounter = 0;
								session.sharedData.thisBarIndex++;
								if (session.sharedData.thisBarIndex >= session.sharedData.loopData[session.sharedData.loopIndex].size()) {
									session.sharedData.thisBarIndex = 0;
								}
								bar = session.getPlayingBarIndex();
							}
							session.sharedData.BPMTempi[bar] = session.msToBPM(Clock::millis() - session.maestroTimeStamp);
							views.sendBeatVizInfo(bar);
						}
						else {
							session.maestroInitialized = true;
						}
						view.beatUpdated = true;
						session.maestroTimeStamp = Clock::millis();
						//std::cout << sharedData.beatCounter << std::endl;
						//printVector(maestroVec);
						float accum = 0;
						for (auto it = session.maestroVec.begin(); it != session.maestroVec.end(); ++it) {
							accum += *it;
						}
						accum /= (float)session.maestroVec.size();
						//std::cout << "accum: " << accum << std::endl;
						session.maestroVec.clear();
					}
				}
				else {
					view.beatUpdated = false;
					if (prevVal != 0) {
						session.maestroVec.push_back(abs(val - prevVal));
					}
					prevVal = val;
				}
			}
		}
		else if (address == session.maestroToggleAddress) {
			if (m.getArgType(0) == OscArgType::Int32) {
				int val = m.getArgAsInt32(0);
				if (val) session.receivingMaestro = true;
				else session.receivingMaestro = false;
			}
			else if (m.getArgType(0) == OscArgType::Float) {
				int val = (int)m.getArgAsFloat(0);
				if (val) session.receivingMaestro = true;
				else session.receivingMaestro = false;
			}
			else if (m.getArgType(0) == OscArgType::True || m.getArgType(0) == OscArgType::False) {
				session.receivingMaestro = m.getArgAsBool(0);
			}
			if (!session.receivingMaestro) {
				session.maestroInitialized = false;
			}
			else {
				session.parseString("\\score.beatsin " + std::to_string(session.maestroBeatsIn), 1, 1); // dummy 2nd and 3rd args
			}
		}
		else if (address == session.maestroLevareAddress) {
			session.maestroBeatsIn = m.getArgAsInt32(0);
		}
		else {
			for (std::map<int, std::string>::iterator it = fromOscAddr.begin(); it != fromOscAddr.end(); ++it) {
				if (address.substr(0, it->second.size()) == it->second) {
					int whichPaneOsc = it->first;
					std::map<int, Editor>::iterator editIt = editors.find(whichPaneOsc);
					if (editIt != editors.end()) {
						if (m.getArgType(0) == OscArgType::String) {
							std::string oscStr = m.getArgAsString(0);
							for (unsigned i = 0; i < oscStr.size(); i++) {
								if (address.find("/press") != std::string::npos) {
									editIt->second.fromOscPress((int)oscStr.at(i));
								}
								else if (address.find("/release") != std::string::npos) {
									editIt->second.fromOscRelease((int)oscStr.at(i));
								}
							}
						}
						else if (m.getArgType(0) == OscArgType::Int32) {
							size_t numArgs = m.getNumArgs();
							for (size_t j = 0; j < numArgs; j++) {
								int oscVal = (int)m.getArgAsInt32(j);
								if (address.find("/press") != std::string::npos) {
									editIt->second.fromOscPress(oscVal);
								}
								else if (address.find("/release") != std::string::npos) {
									editIt->second.fromOscRelease(oscVal);
								}
							}
						}
						else if (m.getArgType(0) == OscArgType::Int64) {
							size_t numArgs = m.getNumArgs();
							for (size_t j = 0; j < numArgs; j++) {
								int oscVal = (int)m.getArgAsInt64(j);
								if (address.find("/press") != std::string::npos) {
									editIt->second.fromOscPress(oscVal);
								}
								else if (address.find("/release") != std::string::npos) {
									editIt->second.fromOscRelease(oscVal);
								}
							}
						}
						else if (m.getArgType(0) == OscArgType::Float) {
							size_t numArgs = m.getNumArgs();
							for (size_t j = 0; j < numArgs; j++) {
								int oscVal = (int)m.getArgAsFloat(j);
								if (address.find("/press") != std::string::npos) {
									editIt->second.fromOscPress(oscVal);
								}
								else if (address.find("/release") != std::string::npos) {
									editIt->second.fromOscRelease(oscVal);
								}
							}
						}
						else {
							std::cout << "unknown OSC message type\n";
						}
					}
					break;
				}
			}
		}
	}

	for (auto it = session.oscServers.begin(); it != session.oscServers.end(); ++it) {
		while (it->second->hasWaitingMessages()) {
			OscMessage m;
			it->second->getNextMessage(m);
			std::string address = m.getAddress();
			if (session.oscServerFuncs.find(it->first) != session.oscServerFuncs.end()) {
				for (auto it2 = session.oscServerFuncs.at(it->first).begin(); it2 != session.oscServerFuncs.at(it->first).end(); ++it2) {
					// the first item of the pair inside the vector is the OSC address
					if (address == it2->first) {
						// the arguments of the message are the arguments of the mapped function ($1, $2, etc.)
						// numbers are converted to text here, as getArgAsString() would print a warning for every number
						std::string args;
						for (size_t argNdx = 0; argNdx < m.getNumArgs(); argNdx++) {
							if (argNdx > 0) args += " ";
							switch (m.getArgType(argNdx)) {
								case OscArgType::Int32:
									args += std::to_string(m.getArgAsInt32(argNdx));
									break;
								case OscArgType::Int64:
									args += std::to_string(m.getArgAsInt64(argNdx));
									break;
								case OscArgType::Float: {
									std::ostringstream stream;
									stream << m.getArgAsFloat(argNdx);
									args += stream.str();
									break;
								}
								case OscArgType::Double: {
									std::ostringstream stream;
									stream << m.getArgAsDouble(argNdx);
									args += stream.str();
									break;
								}
								case OscArgType::True:
									args += "1";
									break;
								case OscArgType::False:
									args += "0";
									break;
								// a string with white space or curly brackets is one argument in quotes, as it is written in a line
								// (so that e.g. \editor.type $1 types all of it), and a string without them stays as it is
								case OscArgType::String:
									args += asOneArgument(m.getArgAsString(argNdx));
									break;
								case OscArgType::Symbol:
									args += asOneArgument(m.getArgAsSymbol(argNdx));
									break;
								default:
									break;
							}
						}
						// the second item of the pair inside the vector is the mapped function
						// it is called like a bound function, so that its errors go to the line where it is defined
						if (logOscMessages) std::cerr << "osc " << it->first << " " << address << " " << args << std::endl;
						session.callBoundFunction(it2->second, args);
					}
				}
			}
		}
	}

	// check if any instrument has a delay for receiving OSC messages
	for (auto it = session.sharedData.instruments.begin(); it != session.sharedData.instruments.end(); ++it) {
		if (it->second.oscFifo.size() > 0) {
			uint64_t stamp = Clock::millis();
			if (stamp >= it->second.oscFifo.back().second) {
				it->second.scorePartSender->send(it->second.oscFifo.back().first);
				it->second.oscFifo.pop_back();
			}
		}
	}
	// collect the names of the functions to call while holding the lock
	// and call them after releasing it, as calling a function locks it again
	std::vector<std::string> framerateFuncs;
	{
		std::lock_guard<std::mutex> lock(session.sharedData.functionsMutex);
		for (auto func = session.sharedData.functions.begin(); func != session.sharedData.functions.end(); ++func) {
			// binding a function to the number of instruments + 2, binds to the framerate
			// (called at the frames of startat and every, see Function::countEvent())
			if (func->second.getBoundInst() == (int)session.sharedData.instruments.size() + 2 && func->second.countEvent()) {
				framerateFuncs.push_back(func->second.getName());
			}
		}
	}
	for (const std::string& funcName : framerateFuncs) {
		//parseCommand(genCmdInput(funcName), 1, 1);
		session.callBoundFunction(funcName);
	}

	if (isWindowResized) {
		if ((Clock::millis() - windowResizeTimeStamp) > WINDOW_RESIZE_GAP) {
			isWindowResized = false;
			resizeWindow();
		}
	}
	if (session.startSequencer) {
		session.startSequencer = false;
		// in test mode the sequencer plays a dry run instead, at the end of the test (see test_run.h)
		if (!session.sequencer.isThreadRunning() && !testMode) {
			session.sequencer.start();
		}
	}

	readPythonOutput();
	// the next text from Python is typed once the one before it is (see startTypingFromPython())
	if (!view.typePyStr && !pythonTypingQueue.empty()) {
		view.whichPyPane = pythonTypingQueue.front().first;
		view.pyStdoutStr = pythonTypingQueue.front().second;
		view.pyStdoutStrNdx = 0;
		view.typePyStr = true;
		pythonTypingQueue.pop_front();
	}
	if (view.typePyStr && ((view.pyStdoutStrNdx == 0 && !ctrlPressed && !shiftPressed) || view.pyStdoutStrNdx > 0)) {
		if (view.typePyStrCharByChar) {
			pyStdoutStrKeyModifier keyMod = checkPyStdoutKeyModifier(view.pyStdoutStrNdx);
			view.pyStdoutStrNdx += keyMod.ndxInc;
			if (keyMod.isModifier) {
				handleKeyModifier(keyMod);
			}
			else {
				int charToType = (int)view.pyStdoutStr[view.pyStdoutStrNdx];
				if (view.pyStdoutStr[view.pyStdoutStrNdx] == '\n') {
					charToType = 13;
				}
				if (view.whichPyPane == session.whichPane) {
					keyPressed(charToType);
				}
				else {
					keyPressedOsc(charToType, view.whichPyPane);
				}
				view.pyStdoutStrNdx++;
			}
			if (view.pyStdoutStrNdx >= view.pyStdoutStr.size()) {
				view.pyStdoutStr.clear();
				view.pyStdoutStrNdx = 0;
				view.typePyStr = false;
			}
		}
		else if (view.typePyStrLineByLine) {
			// check if we have a key modifier at the very beginning
			if (view.pyStdoutStrVecNdx == 0 && view.pyStdoutKeyModNdxs.size() > 0 && view.pyStdoutStrVecNdx == view.pyStdoutKeyModNdxs[view.pyStdoutKeyModNdx]) {
				handleKeyModifier(view.pyStdoutKeyModifiers[view.pyStdoutKeyModNdx]);
				view.pyStdoutKeyModNdx++;
				// if we have a key modifier, we increment the char by char index so that the test in which typing Python strings is included is true
				view.pyStdoutStrNdx++;
			}
			editors[view.whichPyPane].setString(view.pyStdoutStrVec[view.pyStdoutStrVecNdx]);
			view.pyStdoutStrVecNdx++;
			// then check if we have a key modifier after the current string chunk
			if (view.pyStdoutKeyModNdxs.size() > 0 && view.pyStdoutStrVecNdx == view.pyStdoutKeyModNdxs[view.pyStdoutKeyModNdx]) {
				handleKeyModifier(view.pyStdoutKeyModifiers[view.pyStdoutKeyModNdx]);
				view.pyStdoutKeyModNdx++;
				// if we have a key modifier, we increment the char by char index so that the test in which typing Python strings is included is true
				view.pyStdoutStrNdx++;
			}
			if (view.pyStdoutStrVecNdx >= (int)view.pyStdoutStrVec.size()) {
				view.typePyStrLineByLine = false;
				view.pyStdoutStrVec.clear();
				view.pyStdoutKeyModifiers.clear();
				view.pyStdoutKeyModNdxs.clear();
				view.typePyStr = false;
				view.pyStdoutStrVecNdx = 0;
				view.pyStdoutKeyModNdx = 0;
				view.pyStdoutStrNdx = 0;
			}
		}
		else {
			std::vector<int> angleBracketNdxs = session.findIndexesOfCharInStr(view.pyStdoutStr, "<");
			bool hasModifiers = false;
			std::vector<pyStdoutStrKeyModifier> keyModifiers;
			// run through the indexes of the angle brackets and test each one separately for a key modifier
			for (auto it = angleBracketNdxs.begin(); it != angleBracketNdxs.end(); ++it) {
				keyModifiers.push_back(checkPyStdoutKeyModifier(*it));
				if (keyModifiers.back().isModifier) {
					hasModifiers = true;
				}
			}
			if (!hasModifiers) {
				std::vector<std::string> v = session.tokenizeString(view.pyStdoutStr, "\n", true);
				for (std::string s : v) {
					std::vector<std::string> v2 = session.tokenizeString(s, "\b", true);
					view.pyStdoutStrVec.insert(view.pyStdoutStrVec.end(), v2.begin(), v2.end());
				}
				//editors[whichPane].setString(sharedData.pyStdoutStr);
			}
			else {
				size_t lastModifierNdx = 0;
				int prevEnd = 0;
				for (size_t i = 0; i < keyModifiers.size(); i++) {
					if (keyModifiers[i].isModifier) {
						int bracketStart = angleBracketNdxs[i];
						int bracketEnd = bracketStart + keyModifiers[i].ndxInc;
						if (bracketStart > prevEnd) {
							std::vector<std::string> v = session.tokenizeString(view.pyStdoutStr.substr(prevEnd, bracketStart-prevEnd), "\n", true);
							for (std::string s : v) {
								std::vector<std::string> v2 = session.tokenizeString(s, "\b", true);
								view.pyStdoutStrVec.insert(view.pyStdoutStrVec.end(), v2.begin(), v2.end());
							}
							int keyModNdx = 0;
							if (view.pyStdoutKeyModNdxs.size() > 0) keyModNdx = view.pyStdoutKeyModNdxs.back();
							view.pyStdoutKeyModNdxs.push_back((int)v.size() + keyModNdx);
							//editors[sharedData.whichPyPane].setString(sharedData.pyStdoutStr.substr(prevEnd, bracketStart-prevEnd));
						}
						// if we start with a key modifier, the modifiers indexes vector will be empty
						// so we populate it with a 0
						if (view.pyStdoutKeyModNdxs.empty()) view.pyStdoutKeyModNdxs.push_back(0);
						view.pyStdoutKeyModifiers.push_back(keyModifiers[i]);
						//handleKeyModifier(keyModifiers[i]);
						prevEnd = bracketEnd;
						lastModifierNdx = i;
					}
				}
				// check if there is anything remaining in the string after the last modifier key
				if ((int)view.pyStdoutStr.size() > angleBracketNdxs[lastModifierNdx] + keyModifiers[lastModifierNdx].ndxInc + 1) {
					int substrStart = angleBracketNdxs[lastModifierNdx] + keyModifiers[lastModifierNdx].ndxInc;
					std::vector<std::string> v = session.tokenizeString(view.pyStdoutStr.substr(substrStart), "\n", true);
					for (std::string s : v) {
						std::vector<std::string> v2 = session.tokenizeString(s, "\b", true);
						view.pyStdoutStrVec.insert(view.pyStdoutStrVec.end(), v2.begin(), v2.end());
					}
					//editors[sharedData.whichPyPane].setString(sharedData.pyStdoutStr.substr(substrStart));
				}
			}
			view.typePyStrLineByLine = true;
			view.pyStdoutStr.clear();
			view.pyStdoutStrNdx = 0;
			//sharedData.typePyStr = false;
		}
	}

	if (showScope && session.pyoSet) {
		// one waveform for every output channel, sized here as pyo starts in the engine (see Session::initPyo())
		if ((int)scopeWaveforms.size() != session.outChannels) scopeWaveforms.resize(session.outChannels);
		for (int i = 0; i < session.outChannels; i++) {
			scopeWaveforms[i].clear();
		}
		// the last output buffer, copied from the audio thread
		std::vector<float> samples;
		int channels;
		{
			std::lock_guard<std::mutex> lock(scopeMutex);
			samples = scopeSamples;
			channels = scopeChannels;
		}
		size_t numFrames = (channels > 0 ? samples.size() / channels : 0);
		// the root mean square of all the samples, as ofSoundBuffer::getRMSAmplitude() computed it
		double squares = 0;
		for (float sample : samples) squares += (double)sample * sample;
		scopeRms = (samples.empty() ? 0.0f : (float)std::sqrt(squares / samples.size()));
		for(size_t i = 0; i < numFrames; i++) {
			for (int j = 0; j < session.outChannels && j < channels; j++) {
				float sample = samples[i * channels + j];
				// the place of the sample across the oscilloscope, as openFrameworks' ofMap() computes it
				float x = (((float)i - 0.0f) / ((float)numFrames - 0.0f) * ((scoreBackgroundWidth + scoreXOffset) - scoreXOffset)) + scoreXOffset;
				// positive samples above the middle, as y grows downwards on the screen
				// divided by the range (\scope.range), so that a smaller range makes the waveforms taller
				float y = (scoreBackgroundHeight / 2) - ((sample * (scoreBackgroundHeight / 2)) * scopeRms / views.scopeRange);
				if (scoreOrientation == 1) y += scoreYOffset;
				scopeWaveforms[j].push_back({x, y});
			}
		}
	}
}

/********************* drawing functions ***********************/
//--------------------------------------------------------------
Rect App::paintBounds(const GridPaint& paint)
{
	if (!paint.grid) return {};
	const GridGeometry& g = paint.geometry;
	// from the top of its first row to the bottom of its last, and to the end of its region (a selection can reach past the last column)
	float top = (g.rowOffset * g.cellHeight) + g.y;
	float width = std::max((paint.grid->cols + 1) * (float)g.cellWidth + g.textInset, g.toEndWidth);
	// a pixel or two around it, for antialiasing and the cursor
	return {g.x - 2, top - 2, width + 4, (paint.grid->rows * g.cellHeight) + std::abs(g.cursorShift) + 4};
}

namespace {
Rect unite(const Rect& a, const Rect& b)
{
	if (a.width <= 0 || a.height <= 0) return b;
	if (b.width <= 0 || b.height <= 0) return a;
	float x = std::min(a.x, b.x), y = std::min(a.y, b.y);
	return {x, y, std::max(a.x + a.width, b.x + b.width) - x, std::max(a.y + a.height, b.y + b.height) - y};
}
}

void App::paintVisible(const std::vector<GridPaint>& paints)
{
	std::vector<GridPaint> visible;
	for (const GridPaint& paint : paints) {
		if (window.regionVisible(paintBounds(paint))) visible.push_back(paint);
	}
	if (!visible.empty()) window.paintGrids(visible, brightnessCoeff);
}

std::vector<Rect> App::changedRegions()
{
	// what draw() paints besides the regions: the background, the lines between the panes, and the layout they are drawn from
	uint64_t layout = fingerprintStart;
	for (double value : {(double)brightnessCoeff, (double)lineWidth, (double)view.screenWidth, (double)view.screenHeight, (double)paneSplitOrientation,
			(double)workspace.belowBase, (double)workspace.belowTop, (double)workspace.panesBottom(), (double)foregroundColor.r, (double)foregroundColor.g,
			(double)foregroundColor.b, (double)backgroundColor.r, (double)backgroundColor.g, (double)backgroundColor.b}) {
		layout = fingerprintAdd(layout, value);
	}
	for (const auto& row : numPanes) layout = fingerprintAdd(fingerprintAdd(layout, row.first), row.second);
	// the regions, with the grids made as draw() makes them
	std::map<std::string, Region> regions;
	auto addPaints = [&](Region& region, const std::vector<GridPaint>& paints) {
		for (const GridPaint& paint : paints) {
			region.print = paintFingerprint(paint, region.print);
			region.bounds = unite(region.bounds, paintBounds(paint));
		}
	};
	for (auto& editor : editors) {
		Region& region = regions["pane " + std::to_string(editor.first)];
		region.print = fingerprintStart;
		editor.second.drawText();
		addPaints(region, editor.second.takePaints());
		editor.second.drawPaneSeparator();
		addPaints(region, editor.second.takePaints());
	}
	workspace.fillBelowArea();
	Region& below = regions["below"];
	below.print = gridFingerprint(workspace.belowGrid, fingerprintStart);
	// the area below the panes reaches the bottom of the window, from the line that separates it
	below.bounds = {0, workspace.belowTop - (float)lineWidth - 2, (float)view.screenWidth, (float)view.screenHeight - workspace.belowTop + (float)lineWidth + 2};
	Region& completion = regions["completion"];
	completion.print = fingerprintStart;
	editors[session.whichPane].drawCompletions();
	addPaints(completion, editors[session.whichPane].takePaints());
	// the views are drawn once, into a recording of the canvas, whose fingerprint is that of what they draw, and which draw() paints
	// (they are drawn once a frame, as before, as drawing them changes their state, e.g. the score's update at the last bar)
	// with a canvas that can't record, they are drawn by draw(), and the whole window is painted in every frame
	viewsRecorded = false;
	if (showScore) {
		Canvas& canvas = *Canvas::current;
		canvas.brightness = brightnessCoeff;
		canvas.setLineWidth(lineWidth);
		if (!canvas.startRecording()) {
			lastRegions.clear();
			return {Rect{0, 0, (float)view.screenWidth, (float)view.screenHeight}};
		}
		drawViews();
		Region& views = regions["views"];
		views.print = canvas.stopRecording();
		views.bounds = canvas.recordedBounds();
		viewsBounds = views.bounds;
		viewsRecorded = true;
	}
	// the whole window when the layout changed, or a region came or went (e.g. a pane, or the views)
	std::vector<Rect> changed;
	bool sameRegions = (regions.size() == lastRegions.size());
	for (auto it = regions.begin(); sameRegions && it != regions.end(); ++it) sameRegions = (lastRegions.count(it->first) > 0);
	if (layout != lastLayout || !sameRegions) {
		changed.push_back({0, 0, (float)view.screenWidth, (float)view.screenHeight});
	}
	else {
		for (const auto& region : regions) {
			const Region& last = lastRegions[region.first];
			if (region.second.print == last.print) continue;
			Rect area = unite(region.second.bounds, last.bounds);
			if (area.width > 0 && area.height > 0) changed.push_back(area);
		}
	}
	lastLayout = layout;
	lastRegions = std::move(regions);
	return changed;
}

//--------------------------------------------------------------
void App::drawViews()
{
	switch (scoreType) {
		case 0:
			views.drawScore();
			break;
		case 1:
			views.drawPianoRoll();
			break;
		case 2:
			views.drawScope();
			break;
		case 3:
			views.drawSequencer();
			break;
		case 4:
			views.drawPolygon();
			break;
	}
}

//--------------------------------------------------------------
void App::draw()
{
	// the brightness the views draw at, which the keys change (see WorkspaceHost::changeBrightness())
	Canvas& canvas = *Canvas::current;
	canvas.brightness = brightnessCoeff;
	canvas.setLineWidth(lineWidth);
	// the grids are painted where the window is painted (see changedRegions()), all of it in a full paint
	for (std::map<int, Editor>::iterator it = editors.begin(); it != editors.end(); ++it) {
		it->second.drawText();
		paintVisible(it->second.takePaints());
		// draw the pane separator for panes that do not touch the traceback printing area
		if ((paneSplitOrientation == 0 && numPanes.find(it->second.getPaneRow()+1) != numPanes.end()) || \
				(paneSplitOrientation == 1 && it->second.getPaneCol() < numPanes[it->second.getPaneRow()])) {
			it->second.drawPaneSeparator();
			paintVisible(it->second.takePaints());
		}
	}
	canvas.setColor(atBrightness(foregroundColor, brightnessCoeff));
	// draw the lines that separate the different editors
	// initializing to 0 to avoid warning messages during compilation
	float paneWidth = 0, paneHeight = 0;
	// depending on the orientation, we must first create either the height or the width of the editors
	if (paneSplitOrientation == 0) {
		paneHeight = workspace.belowBase / (float)numPanes.size();
	}
	else {
		paneWidth = (float)view.screenWidth / (float)numPanes.size();
	}
	// with a maximized pane (see Workspace::layoutMaximized()), the panes have widths of their own, so a line goes at the left side of
	// every pane where another pane ends, as high as the two of them are side by side
	bool maximized = (workspace.maximizedWidthPane >= 0 || workspace.maximizedHeightPane >= 0) && editors.size() > 1;
	if (maximized) {
		for (auto& a : editors) {
			float x = a.second.getFrameXOffset();
			float top = a.second.getFrameYOffset(), bottom = top + a.second.getFrameHeight();
			for (auto& b : editors) {
				if (a.first == b.first) continue;
				float right = b.second.getFrameXOffset() + b.second.getFrameWidth();
				float bTop = b.second.getFrameYOffset(), bBottom = bTop + b.second.getFrameHeight();
				if (std::fabs(right - x) > 1.0f || bBottom <= top || bTop >= bottom) continue;
				canvas.line(x, std::max(top, bTop), x, std::min({bottom, bBottom, workspace.panesBottom()}));
			}
		}
	}
	for (std::map<int, int>::iterator it = numPanes.begin(); it != numPanes.end() && !maximized; ++it) {
		if (paneSplitOrientation == 0) {
			paneWidth = (float)view.screenWidth / (float)it->second;
			// we start the following loop from 1 because if we have one column only
			// we don't need to draw any separating lines
			for (int col = 1; col < it->second; col++) {
				canvas.line(paneWidth*(float)col, paneHeight*(float)it->first, paneWidth*(float)col, std::min(paneHeight*(float)(it->first+1), workspace.panesBottom()));
			}
		}
		else {
			// if the orientation is switched, we treat rows as columns and vice versa
			if (it->first > 0) {
				canvas.line(paneWidth*(float)it->first, 0, paneWidth*(float)it->first, workspace.panesBottom());
			}
			paneHeight = workspace.belowBase / (float)it->second;
		}
	}
	//if (sharedData.showNotes) {
	//	views.drawScore();
	//}
	//else if (showPianoRoll) {
	//	views.drawPianoRoll();
	//}
	//else if (showScope) {
	//	views.drawScope();
	//}
	// the views, as changedRegions() recorded them in this frame, if they are where the window is painted, or drawn now
	// (e.g. in test mode, which doesn't ask changedRegions())
	if (showScore) {
		if (!viewsRecorded) drawViews();
		else if (window.regionVisible(viewsBounds)) canvas.replay();
	}
	// draw a horizontal line to separate the panes and score from the traceback area
	canvas.setColor(atBrightness(foregroundColor, brightnessCoeff));
	// at the bottom of the panes, or of the score when it is below them in horizontal view (where the bottom of the panes is
	// their status lines, whose letters would be cut by the line)
	WorkspaceHost::ScorePlacement placement = views.scorePlacement();
	float separatorY = (placement.visible && placement.orientation == 1 && !placement.atStart ? workspace.belowTop : workspace.panesBottom());
	canvas.line(0, separatorY, view.screenWidth, separatorY);
	// draw the pane separator for panes that do touch the traceback printing area, after the line above, so that the letters
	// of their status lines that go below their baseline (e.g. y) are drawn over it, and not cut by it
	for (std::map<int, Editor>::iterator it = editors.begin(); it != editors.end(); ++it) {
		if ((paneSplitOrientation == 0 && numPanes.find(it->second.getPaneRow()+1) == numPanes.end()) || \
				(paneSplitOrientation == 1 && it->second.getPaneCol() >= numPanes[it->second.getPaneRow()])) {
			it->second.drawPaneSeparator();
			paintVisible(it->second.takePaints());
		}
	}
	// the places in the bottom row of the panes left by panes that are above the score, below them, as empty status lines
	// so that the status lines of the other panes in that row don't look cut, if there are any (see Workspace::fitPanesToScore())
	if (!workspace.statusGaps.empty() && placement.visible && placement.orientation == 1 && !placement.atStart) {
		bool othersInRow = false;
		for (auto& editor : editors) {
			if (editor.second.getFrameYOffset() + editor.second.getFrameHeight() >= workspace.belowBase - 1) othersInRow = true;
		}
		if (othersInRow) {
			float cellHeight = workspaceMetrics().cellHeight;
			canvas.setColor(atBrightness(Colors::white, brightnessCoeff));
			for (const auto& gap : workspace.statusGaps) canvas.rect(gap.first, workspace.panesBottom() - cellHeight, gap.second, cellHeight);
		}
	}
	// the shell, or the messages of the lines, below the panes (see Workspace::fillBelowArea())
	workspace.fillBelowArea();
	paintBelowGrid();
	// the pop-up of autocompletion is drawn last, so that it is on top of everything
	editors[session.whichPane].drawCompletions();
	paintVisible(editors[session.whichPane].takePaints());
}

//--------------------------------------------------------------
void App::paintBelowGrid()
{
	// the text sits at the bottom of every row (as the editor's), and the cursor of the shell is lower than its row
	GridGeometry geometry;
	geometry.x = halfCharacterWidth;
	geometry.y = workspace.belowTop;
	geometry.cellWidth = (int)oneCharacterWidth;
	geometry.cellHeight = cursorHeight;
	geometry.descent = 0;
	geometry.snapCursor = false;
	geometry.cursorShift = cursorHeight - (cursorHeight * 0.85);
	window.paintGrid(belowGrid, geometry, brightnessCoeff);
}

/******************** key press functions **********************/
//--------------------------------------------------------------
// overloaded keyPressed() function called from OSC
void App::keyPressedOsc(int key, int thisEditor)
{
	// called from an editor when it receives keys from OSC, or for keys typed from Python, in a pane that may be out of focus
	mutex.lock();
	workspace.keyPressedInPane(key, thisEditor);
	mutex.unlock();
}

//--------------------------------------------------------------
// overloaded keyReleased() function called from OSC
void App::keyReleasedOsc(int key, int thisPane)
{
	// the same applies to releasing a key
	mutex.lock();
	workspace.keyReleasedInPane(key, thisPane);
	mutex.unlock();
}

//--------------------------------------------------------------
// OF's default keyPressed() function
void App::keyPressed(int key)
{
	mutex.lock();
	workspace.keyPressed(key);
	mutex.unlock();
}

//--------------------------------------------------------------
void App::mousePressed(float x, float y)
{
	std::lock_guard<std::mutex> lock(mutex);
	if (views.scoreContains(x, y)) return;
	workspace.mousePressed(x, y);
}

//--------------------------------------------------------------
void App::mouseDragged(float x, float y)
{
	// a drag that started in a pane goes on over the score, as it is only the pane's (see Workspace::mouseDragged())
	std::lock_guard<std::mutex> lock(mutex);
	workspace.mouseDragged(x, y);
}

//--------------------------------------------------------------
void App::mouseReleased(float x, float y)
{
	std::lock_guard<std::mutex> lock(mutex);
	workspace.mouseReleased(x, y);
}

//--------------------------------------------------------------
void App::mouseWheel(float x, float y, int lines)
{
	std::lock_guard<std::mutex> lock(mutex);
	if (views.scoreContains(x, y)) return;
	workspace.mouseWheel(x, y, lines);
}

//--------------------------------------------------------------
// OF's default keyReleased() function
void App::keyReleased(int key)
{
	mutex.lock();
	workspace.keyReleased(key);
	mutex.unlock();
}

//--------------------------------------------------------------
// the following two functions are used to check for key modifiers received from a Python pane
pyStdoutStrKeyModifier App::checkPyStdoutKeyModifier(int ndx)
{
	pyStdoutStrKeyModifier keyMod = {false, 0, 0, 0};
	if (view.pyStdoutStr[ndx] == '<' && ((ndx > 0 && view.pyStdoutStr[ndx-1] != '\\') || ndx == 0)) {
		if (view.pyStdoutStr.substr(ndx).find(">") == std::string::npos) {
			return keyMod;
		}
		std::string s = view.pyStdoutStr.substr(ndx+1, view.pyStdoutStr.substr(ndx+1).find(">"));
		int modifierKey = 0;
		int action = 0;
		if (s.compare("SHIFT_DOWN") == 0) {
			modifierKey = 1;
			action = 1;
		}
		else if (s.compare("SHIFT_UP") == 0) {
			modifierKey = 1;
			action = 2;
		}
		else if (s.compare("CTRL_DOWN") == 0) {
			modifierKey = 2;
			action = 1;
		}
		else if (s.compare("CTRL_UP") == 0) {
			modifierKey = 2;
			action = 2;
		}
		else if (s.compare("ALT_DOWN") == 0) {
			modifierKey = 4;
			action = 1;
		}
		else if (s.compare("ALT_UP") == 0) {
			modifierKey = 4;
			action = 2;
		}
		if (modifierKey > 0) {
			keyMod.isModifier = true;
			keyMod.ndxInc = (int)s.size() + 2;
			keyMod.modifier = modifierKey;
			keyMod.action = action;
			return keyMod;
		}
	}
	return keyMod;
}

//--------------------------------------------------------------
void App::handleKeyModifier(pyStdoutStrKeyModifier modifierStruct)
{
	if (modifierStruct.action == 1) {
		if (view.whichPyPane == session.whichPane) {
			keyPressed(modifierStruct.modifier);
		}
		else {
			keyPressedOsc(modifierStruct.modifier, view.whichPyPane);
		}
	}
	else {
		if (view.whichPyPane == session.whichPane) {
			keyReleased(modifierStruct.modifier);
		}
		else {
			keyReleasedOsc(modifierStruct.modifier, view.whichPyPane);
		}
	}
}

/********************* panes functions ************************/
/*************** arithmetic operations functions **************/

/********************* clearing functions *********************/

/************ command typing/executing functions **************/
/****************** miscellaneous functions ********************/

/****************** OSC to parts functions ********************/

/******************** debugging functions *********************/

/************** string/char state query functions *************/

/*************** index/char location functions ***************/

/******************** tokenizing functions *********************/

/*************** token balance ckeck functions ****************/

/******************* list handling functions ******************/

/******************** new bar/loop functions ******************/

/*************** API type generating functions ****************/

/************* bar/loop index querying functions **************/

/***** functions that contain commands/data for the score *****/
//--------------------------------------------------------------
void App::changeFontSize(int delta)
{
	fontSize += delta;
	if (fontSize <= 0) fontSize = 2;
	fontLoaded = false;
	setFontSize(true); // set font size and calculate pane coordinates
}

/********************* instrument functions *******************/

/*********** coordinates/positions/sizes functions ************/
//--------------------------------------------------------------
void App::setFontSize(bool calculateCoords)
{
	if (!fontLoaded) {
		// the window loads and measures the font of the editor (see Window::loadEditorFont())
		AppWindow::FontMetrics metrics = window.loadEditorFont(fontSize);
		// the same font for the labels of the views (see views.h)
		views.labelFont = Canvas::current->loadFont("fonts/DroidSansMono.ttf", fontSize);
		fontLoaded = true;
		oneCharacterWidth = metrics.cellWidth;
		halfCharacterWidth = oneCharacterWidth / 2;
		cursorHeight = metrics.cellHeight;
		characterOffset = metrics.characterOffset;
		maxShellChars = (size_t)(view.screenWidth / oneCharacterWidth);
	}
	for (std::map<int, Editor>::iterator it = editors.begin(); it != editors.end(); ++it) {
		it->second.setFontSize(fontSize, oneCharacterWidth, cursorHeight, characterOffset);
	}
	if (calculateCoords) workspace.layout();
}

//--------------------------------------------------------------
void App::exit()
{
	// should print a warning message first
	session.sequencer.stopNow();
	// the sequencer's thread calls the app (e.g. to highlight the notes that play), and it is held by Session
	// which is destroyed after the members of the app, so the thread ends here
	session.sequencer.waitForThread();
	OscMessage m;
	m.setAddress("/exit");
	m.addIntArg(1);
	session.sendToParts(m, false);
	m.clear();
	session.midi->closeAll();
	if (session.serialPortOpen) {
		session.serial->close();
	}
	exiting = true;
	// the audio stream stops before the app is destroyed, as its callback uses members of the app (e.g. sharedData)
	// and the stream is held by Session, which is destroyed after them
	if (session.soundStreamSet) session.audioStream->close();
	window.quit();
}

//--------------------------------------------------------------
void App::resizeWindow()
{
	workspace.layout();
	if (scoreOrientation == 0) {
		scoreBackgroundWidth = view.screenWidth / 2;
		scoreBackgroundHeight = workspace.belowBase - cursorHeight;
		view.pianoRollKeysWidth = scoreBackgroundWidth / KEYSWIDTHCOEFF;
		view.pianoRollKeysHeight = scoreBackgroundHeight / view.pianoRollLength;
		if (scoreXOffset > 0) scoreXOffset = view.screenWidth / 2;
	}
	else {
		scoreBackgroundWidth = view.screenWidth;
		scoreBackgroundHeight = (workspace.belowBase / 2) - cursorHeight;
		view.pianoRollKeysWidth = scoreBackgroundWidth / view.pianoRollLength;
		view.pianoRollKeysHeight = scoreBackgroundHeight / KEYSWIDTHCOEFF;
	}
	views.resetScoreYOffset();
	views.setScoreSizes();
	views.calculateStaffPositions(session.getLastBarIndex(), true);
}

//--------------------------------------------------------------
void App::windowResized(int w, int h)
{
	// hold the previous middle of screen value so the score is also properly updated
	int prevMiddleOfScreenX = view.middleOfScreenX;
	view.screenWidth = w;
	view.screenHeight = h;
	view.middleOfScreenX = view.screenWidth / 2;
	view.middleOfScreenY = view.screenHeight / 2;
	// once the screen coordinates have been updated, update the score coordinates too
	if (view.staffXOffset == prevMiddleOfScreenX) {
		view.staffXOffset = 0;
		view.staffWidth = view.screenWidth / 2;
	}
	else {
		view.staffXOffset = view.middleOfScreenX;
		view.staffWidth = view.screenWidth;
	}
	windowResizeTimeStamp = Clock::millis();
	isWindowResized = true;
}

/********************** audio functions ***********************/

//--------------------------------------------------------------
void App::onAudioIn(const float* in, int numFrames, int numChannels)
{
	// the channel the score follows, if it follows the audio input (see \score.follow), with the time the block came in
	session.noteInput.push(in, numFrames, numChannels, Clock::micros());
#ifdef USEPYO
	if (session.pyoSet && !exiting) {
		// send audio samples to pyo
		session.sharedData.pyo.fillin(const_cast<float*>(in));
	}
#endif
}

//--------------------------------------------------------------
void App::onAudioOut(float* out, int numFrames, int numChannels, int sampleRate)
{
	bool pyoProcessed = false;
#ifdef USEPYO
	if (session.pyoSet && !exiting) {
		// the SoundFonts first, as the ones that go through stacks of Pyo (see \instname.stack) are rendered into the input of Pyo
		// before it processes it, and the others into a buffer of their own, which is added to the output after Pyo has written it
		size_t samples = (size_t)numFrames * numChannels;
		if (soundFontBuffer.size() < samples) soundFontBuffer.resize(samples);
		std::fill(soundFontBuffer.begin(), soundFontBuffer.begin() + samples, 0.0f);
		Pyo& pyo = session.sharedData.pyo;
		session.sharedData.soundFonts.render(soundFontBuffer.data(), numFrames, numChannels, pyo.inputBuffer(), pyo.inputChannels(), pyo.soundFontInput());
		// process and get new audio samples from pyo
		pyo.process(out);
		for (size_t i = 0; i < samples; i++) out[i] += soundFontBuffer[i];
		pyoProcessed = true;
	}
#endif
	// without pyo, the stream plays the SoundFonts and the click track only (see \instname.sndfont)
	if (!pyoProcessed) {
		std::fill(out, out + (size_t)numFrames * numChannels, 0.0f);
		if (!exiting) session.sharedData.soundFonts.render(out, numFrames, numChannels);
	}
	// the click track is added to the output (see \clicktrack)
	if (!exiting) session.sharedData.clickTrack.process(out, numFrames, numChannels, sampleRate);
	// all of it goes through the limiter, so that summed it doesn't go over the full scale of the outputs (see limiter.h)
	limiter.process(out, numFrames, numChannels, sampleRate);
	// the overall volume of all of it (see \score.volume), ramping from the volume of the last buffer, so that changing it doesn't click
	float volume = session.volume.load();
	if (volume != 1.0f || lastVolume != 1.0f) {
		float step = (numFrames > 0 ? (volume - lastVolume) / (float)numFrames : 0.0f);
		float gain = lastVolume;
		float* frame = out;
		for (int i = 0; i < numFrames; i++, frame += numChannels) {
			gain += step;
			for (int c = 0; c < numChannels; c++) frame[c] *= gain;
		}
		lastVolume = volume;
	}
	// the channels of the PA are copied to the channels of the monitor (e.g. headphones) while nothing is monitored, so that the monitor
	// hears what plays (see \monitor.follow), pair to pair, one channel to both of a pair, and a pair mixed to one channel
	if (session.monitorFollowOn.load() && !session.monitoring.load()) {
		// the channels of a destination, from 0 (see Session::outputChannels()), without allocating in the audio thread
		auto channels = [](int destination, int (&c)[2]) {
			if (destination == 0) { c[0] = 0; c[1] = 1; return 2; }
			if (destination < 0) { c[0] = -destination - 1; c[1] = -destination; return 2; }
			c[0] = c[1] = destination - 1;
			return 1;
		};
		int from[2], to[2];
		int numFrom = channels(session.monitorFollow.load(), from);
		int numTo = channels(session.monitorOut.load(), to);
		bool fits = (from[1] < numChannels && to[1] < numChannels);
		bool same = (numFrom == numTo && from[0] == to[0]);
		if (fits && !same) {
			float* frame = out;
			for (int i = 0; i < numFrames; i++, frame += numChannels) {
				float left = frame[from[0]], right = frame[from[1]];
				if (numTo == 1) frame[to[0]] += (numFrom > 1 ? (left + right) * 0.5f : left);
				else {
					frame[to[0]] += left;
					frame[to[1]] += right;
				}
			}
		}
	}
	// the recording of \score.record gets all that plays, as it reaches the speakers (see recorder.h)
	session.recorder.push(out, numFrames, numChannels);
	// the oscilloscope shows all that plays (see \score.show scope)
	if (showScope) {
		std::lock_guard<std::mutex> lock(scopeMutex);
		scopeSamples.assign(out, out + (size_t)numFrames * numChannels);
		scopeChannels = numChannels;
	}
}

/*********** front-end functions moved from the parser (see Session in session.h) ***********/
//--------------------------------------------------------------
void App::instrumentsCleared()
{
	workspace.instrumentsCleared();
}

//--------------------------------------------------------------
void App::setPythonTyping(bool charByChar)
{
	view.typePyStrCharByChar = charByChar;
}


//--------------------------------------------------------------
void App::readPythonOutput()
{
#ifdef USEPYO
	// what Python prints while a line of a Python pane is executed is read right after it (see Editor::executeLine())
	// and what it prints at other times (e.g. in a thread that receives OSC, or in a callback) is read here, every frame
	// which costs only a check of an empty queue when Python prints nothing (see pyo_dequeue_stdout() in m_pyo.h)
	if (!session.pyoSet) return;
	std::vector<std::string> entries = session.sharedData.pyo.getStdout();
	if (entries.empty()) return;
	Pyo::Output output = Pyo::routeStdout(entries, session.whichPane);
	for (const std::pair<int, std::string>& typed : output.typed) {
		typeFromPython(typed.second);
		startTypingFromPython(typed.first);
	}
	// plain output has no line to be shown at, so it is shown below the panes for a while
	if (!output.plain.empty()) workspace.showTimedMessage(output.plain, 5000);
#endif
}
