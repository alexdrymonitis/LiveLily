#include "main_component.h"
#include "grid_painter.h"
#include "keys.h"
#include "test_run.h"
#include "x11_keys.h"
#include <fstream>
#include <iostream>
#include <cctype>

//--------------------------------------------------------------
MainComponent::MainComponent(const std::string& resourcesDirectory, const Test& testToRun)
	: resources(resourcesDirectory), canvas(resourcesDirectory), test(testToRun)
{
	// wide enough for a help file in a pane beside another one (\help \name vert): 61 columns of the editor's font at 18 points
	// with the line numbers of a help file, which are written up to 60 characters a line
	// a test runs at 1350 pixels, as large as the headless runner (see headless/main.cpp), which the snapshots are made with
	setSize(testToRun.file.empty() ? 1440 : 1350, 900);
	setWantsKeyboardFocus(true);
	// the views draw with this canvas (see canvas.h), which LiveLily loads its fonts with too
	Canvas::current = &canvas;
	app.setup(getWidth(), getHeight(), !test.file.empty(), resources);
	// drawn with JUCE's own renderer of each system, which keeps up with the frame rate (an OpenGL context delayed the keys on Linux
	// as its thread reads the events of the window's X connection, see doc/stage4_inventory.md)
	setFrameRate(60);
	started = true;
}

//--------------------------------------------------------------
MainComponent::~MainComponent()
{
	stopTimer();
	if (!app.exiting) app.exit();
	Canvas::current = nullptr;
}

//--------------------------------------------------------------
void MainComponent::timerCallback()
{
	if (!test.file.empty()) {
		testFrameCallback();
		return;
	}
	if (inDialog) return;
	takeKeys();
	if (resyncKeys) syncKeys(false);
	releaseKeys();
	app.update();
	// only the regions that differ from the last frame are painted (see App::changedRegions()); the system still asks for a paint
	// when it needs one (e.g. when the window is uncovered), which paints what it asks for as it is
	for (const Rect& region : app.changedRegions()) {
		repaint(juce::Rectangle<float>(region.x, region.y, region.width, region.height).getSmallestIntegerContainer());
	}
}

//--------------------------------------------------------------
void MainComponent::testFrameCallback()
{
	if (testEnded) return;
	testFrame++;
	// the file runs once a frame has been drawn, as in the openFrameworks app
	if (!testDone && testFrame > 1) {
		testDone = true;
		testDoneFrame = testFrame;
		std::ofstream out(test.out);
		if (!out.is_open()) std::cerr << "livelily test: could not write to " << test.out << std::endl;
		else TestRun::runFile(app.workspace, app.session, test.file, out, testKeys);
	}
	else if (testDone && testKeyNdx < testKeys.size()) {
		const KeyEvent& event = testKeys[testKeyNdx++];
		switch (event.kind) {
			case KeyEvent::Kind::mouseDown: app.mousePressed((float)event.x, (float)event.y); break;
			case KeyEvent::Kind::mouseDrag: app.mouseDragged((float)event.x, (float)event.y); break;
			case KeyEvent::Kind::mouseUp: app.mouseReleased((float)event.x, (float)event.y); break;
			case KeyEvent::Kind::wheel: app.mouseWheel((float)event.x, (float)event.y, event.lines); break;
			default:
				if (event.press) app.keyPressed(event.key);
				else app.keyReleased(event.key);
				break;
		}
		testDoneFrame = testFrame;
	}
	// with --listen, the app updates as in every frame of the app, for that many seconds after the file and its keys, e.g. handling
	// the OSC messages of its servers, which it writes to the error stream (see App::logOscMessages)
	bool listening = false;
	if (test.listenSeconds > 0 && testDone && testKeyNdx >= testKeys.size()) {
		double now = juce::Time::getMillisecondCounterHiRes() / 1000.0;
		if (testListenStart < 0) {
			testListenStart = now;
			app.logOscMessages = true;
			std::cerr << "livelily test: listening for " << test.listenSeconds << " seconds" << std::endl;
		}
		if (now - testListenStart < test.listenSeconds) {
			app.update();
			listening = true;
			testDoneFrame = testFrame;
		}
	}
	// the terminal panes get what their shells wrote, and the text of \editor.type is typed, as in every frame of the app (see App::update())
	if (!listening) {
		app.workspace.updateTerminals();
		app.workspace.updateTyping();
	}
	// the frame, drawn offscreen (LiveLily lays the views out as it draws them)
	juce::Image frame = createComponentSnapshot(getLocalBounds(), true, 1.0f);
	if (app.exiting) {
		testEnded = true;
		return;
	}
	if (testDone && testKeyNdx >= testKeys.size() && testFrame > testDoneFrame + 3) {
		testEnded = true;
		std::ofstream out(test.out, std::ios::app);
		if (out.is_open()) {
			TestRun::writeState(app.workspace, app.session, out, targetFrameRate);
			TestRun::writeScreen(app.workspace, out);
		}
		if (!test.screenshot.empty()) {
			juce::File file(juce::String::fromUTF8(test.screenshot.c_str()));
			file.deleteFile();
			juce::FileOutputStream stream(file);
			juce::PNGImageFormat png;
			if (!stream.openedOk() || !png.writeImageToStream(frame.convertedToFormat(juce::Image::RGB), stream)) {
				std::cerr << "livelily test: could not write " << test.screenshot << std::endl;
			}
		}
		stopTimer();
		juce::JUCEApplication::quit();
	}
}

//--------------------------------------------------------------
void MainComponent::paint(juce::Graphics& g)
{
	if (inDialog) {
		g.drawImageAt(frameInDialog, 0, 0);
		return;
	}
	Color background = atBrightness(app.backgroundColor, app.brightnessCoeff);
	g.fillAll(juce::Colour(background.r, background.g, background.b));
	canvas.setGraphics(&g);
	app.draw();
	canvas.setGraphics(nullptr);
}

//--------------------------------------------------------------
void MainComponent::resized()
{
	if (started) app.windowResized(getWidth(), getHeight());
}

//--------------------------------------------------------------
int MainComponent::keyCode(const juce::KeyPress& key)
{
	int code = key.getKeyCode();
	if (code == juce::KeyPress::escapeKey) return Key::escape;
	if (code == juce::KeyPress::returnKey) return Key::enter;
	if (code == juce::KeyPress::backspaceKey) return Key::backspace;
	if (code == juce::KeyPress::tabKey) return Key::tab;
	if (code == juce::KeyPress::deleteKey) return Key::del;
	if (code == juce::KeyPress::spaceKey) return Key::space;
	if (code == juce::KeyPress::leftKey) return Key::left;
	if (code == juce::KeyPress::rightKey) return Key::right;
	if (code == juce::KeyPress::upKey) return Key::up;
	if (code == juce::KeyPress::downKey) return Key::down;
	if (code == juce::KeyPress::pageUpKey) return Key::pageUp;
	if (code == juce::KeyPress::pageDownKey) return Key::pageDown;
	if (code == juce::KeyPress::homeKey) return Key::home;
	if (code == juce::KeyPress::endKey) return Key::end;
	if (code == juce::KeyPress::insertKey) return Key::insert;
	if (code >= juce::KeyPress::F1Key && code <= juce::KeyPress::F12Key) return Key::f1 + (code - juce::KeyPress::F1Key);
	juce::ModifierKeys mods = key.getModifiers();
	// letters as they are typed, which JUCE gives with Caps Lock applied (upper case, or lower case with Shift)
	// and with Ctrl or Alt held, when JUCE gives no character, lower case, or upper case with Shift, as openFrameworks gave them
	// (e.g. Ctrl+Shift+V), so that Caps Lock doesn't change a shortcut
	if (code < 128 && std::isalpha(code)) {
		juce::juce_wchar typed = key.getTextCharacter();
		if (!mods.isCtrlDown() && !mods.isAltDown() && typed < 128 && std::isalpha((int)typed)) return (int)typed;
		return (mods.isShiftDown() ? std::toupper(code) : std::tolower(code));
	}
	// any other character as it is typed (e.g. : or + with Shift), which JUCE gives when Ctrl and Alt aren't held
	juce::juce_wchar typed = key.getTextCharacter();
	if (typed >= 32 && typed != 127) return (int)typed;
	// with Ctrl or Alt, JUCE gives the key without Shift, which is applied as on a US keyboard
	if (code >= 32 && code < 127) {
		if (!mods.isShiftDown()) return code;
		static const std::string plain = "`1234567890-=[]\\;',./";
		static const std::string shifted = "~!@#$%^&*()_+{}|:\"<>?";
		size_t at = plain.find((char)code);
		return (at != std::string::npos ? (int)(unsigned char)shifted[at] : code);
	}
	return -1;
}

//--------------------------------------------------------------
bool MainComponent::keyPressed(const juce::KeyPress& key)
{
	if (inDialog) return true;
	// the modifiers as they are now, asked of the system, in case a change of them was missed: the release of Alt after Alt+Tab
	// goes to the window manager, and JUCE would keep Alt held (and every key would be typed with Alt, e.g. Tab and the digits)
	juce::ModifierKeys modifiers = modifiersNow();
	modifierKeysChanged(modifiers);
	int code = keyCode(juce::KeyPress(key.getKeyCode(), modifiers, key.getTextCharacter()));
	if (code < 0) return false;
	heldKeys[key.getKeyCode()] = code;
	handlingKey = true;
	app.keyPressed(code);
	handlingKey = false;
	return true;
}

//--------------------------------------------------------------
bool MainComponent::keyStateChanged(bool)
{
	// JUCE has no release of a key, so the keys that are no longer down are released in the next frame (see releaseKeys())
	keysChanged = true;
	return false;
}

//--------------------------------------------------------------
void MainComponent::releaseKeys()
{
	if (!keysChanged) return;
	keysChanged = false;
	for (auto it = heldKeys.begin(); it != heldKeys.end();) {
		if (!juce::KeyPress::isKeyCurrentlyDown(it->first)) {
			app.keyReleased(it->second);
			it = heldKeys.erase(it);
		}
		else ++it;
	}
}

//--------------------------------------------------------------
void MainComponent::focusLost(FocusChangeType)
{
	// the keys held when another window takes them are released, as their releases go to that window
	if (handlingKey) resyncKeys = true;
	else syncKeys(true);
}

//--------------------------------------------------------------
void MainComponent::focusGained(FocusChangeType)
{
	if (handlingKey) resyncKeys = true;
	else syncKeys(false);
}

//--------------------------------------------------------------
void MainComponent::syncKeys(bool released)
{
	resyncKeys = false;
	if (released) {
		for (auto& key : heldKeys) app.keyReleased(key.second);
		heldKeys.clear();
		modifierKeysChanged(juce::ModifierKeys());
	}
	else {
		keysChanged = true;
		releaseKeys();
		modifierKeysChanged(modifiersNow());
	}
}

//--------------------------------------------------------------
juce::ModifierKeys MainComponent::modifiersNow()
{
	juce::ModifierKeys modifiers = juce::ModifierKeys::getCurrentModifiersRealtime().withoutMouseButtons();
	int alt = altHeldNow();
	if (alt == 1) modifiers = modifiers.withFlags(juce::ModifierKeys::altModifier);
	else if (alt == 0) modifiers = modifiers.withoutFlags(juce::ModifierKeys::altModifier);
	return modifiers;
}

//--------------------------------------------------------------
void MainComponent::modifierKeysChanged(const juce::ModifierKeys& modifiers)
{
	if (handlingKey) {
		resyncKeys = true;
		return;
	}
	// the modifiers are keys of their own for LiveLily (see keys.h), pressed and released around the keys they modify
	auto change = [&](bool was, bool is, int code) {
		if (is && !was) app.keyPressed(code);
		else if (!is && was) app.keyReleased(code);
	};
	change(heldModifiers.isShiftDown(), modifiers.isShiftDown(), Key::shift);
	change(heldModifiers.isCtrlDown(), modifiers.isCtrlDown(), Key::control);
	change(heldModifiers.isAltDown(), modifiers.isAltDown(), Key::alt);
	heldModifiers = modifiers;
}

//--------------------------------------------------------------
void MainComponent::mouseMove(const juce::MouseEvent& event)
{
	mouseX = event.x;
	mouseY = event.y;
}

//--------------------------------------------------------------
void MainComponent::mouseDown(const juce::MouseEvent& event)
{
	grabKeyboardFocus();
	if (inDialog || !test.file.empty() || !event.mods.isLeftButtonDown()) return;
	app.mousePressed((float)event.x, (float)event.y);
}

//--------------------------------------------------------------
void MainComponent::mouseDrag(const juce::MouseEvent& event)
{
	mouseMove(event);
	if (inDialog || !test.file.empty() || !event.mods.isLeftButtonDown()) return;
	app.mouseDragged((float)event.x, (float)event.y);
}

//--------------------------------------------------------------
void MainComponent::mouseUp(const juce::MouseEvent& event)
{
	if (inDialog || !test.file.empty()) return;
	app.mouseReleased((float)event.x, (float)event.y);
}

//--------------------------------------------------------------
void MainComponent::mouseWheelMove(const juce::MouseEvent& event, const juce::MouseWheelDetails& wheel)
{
	if (inDialog || !test.file.empty()) return;
	// a notch of a wheel (about 0.2 of JUCE's units) scrolls three lines, as in Neovim, and a touchpad in proportion
	wheelLines += wheel.deltaY * (wheel.isReversed ? -15.0f : 15.0f);
	int lines = (int)wheelLines;
	if (lines == 0) return;
	wheelLines -= (float)lines;
	app.mouseWheel((float)event.x, (float)event.y, lines);
}

//--------------------------------------------------------------
AppWindow::FontMetrics MainComponent::loadEditorFont(int size)
{
	editorFont = canvas.loadFont("fonts/DroidSansMono.ttf", size);
	FontMetrics metrics;
	// as openFrameworks measured the font: the cells are 11x22 at size 18
	metrics.cellWidth = editorFont->width("a");
	metrics.cellHeight = editorFont->height("q") + (editorFont->height("l") - editorFont->height("o"));
	metrics.characterOffset = (editorFont->height("j") - editorFont->height("l")) / 2;
	return metrics;
}

//--------------------------------------------------------------
bool MainComponent::regionVisible(const Rect& region)
{
	// in the region the paint going on paints (the regions repainted, see App::changedRegions(), or all of the window)
	juce::Graphics* g = canvas.graphics();
	if (g == nullptr) return true;
	return g->clipRegionIntersects(juce::Rectangle<float>(region.x, region.y, region.width, region.height).getSmallestIntegerContainer());
}

//--------------------------------------------------------------
void MainComponent::paintGrids(const std::vector<GridPaint>& paints, float brightness)
{
	if (editorFont) CanvasGrid::paintGrids(paints, *editorFont, brightness);
}

//--------------------------------------------------------------
void MainComponent::paintGrid(const CellGrid& grid, const GridGeometry& geometry, float brightness)
{
	if (editorFont) CanvasGrid::paintGrid(grid, geometry, *editorFont, brightness);
}

//--------------------------------------------------------------
std::string MainComponent::clipboard()
{
	return juce::SystemClipboard::getTextFromClipboard().toStdString();
}

//--------------------------------------------------------------
void MainComponent::setClipboard(const std::string& text)
{
	juce::SystemClipboard::copyTextToClipboard(juce::String::fromUTF8(text.c_str()));
}

//--------------------------------------------------------------
std::string MainComponent::chooseFile(const std::string& message, const std::string& defaultName, bool save)
{
	const bool native = true;
	juce::File start = juce::File::getCurrentWorkingDirectory();
	if (!defaultName.empty()) start = start.getChildFile(juce::String::fromUTF8(defaultName.c_str()));
	juce::FileChooser chooser(juce::String::fromUTF8(message.c_str()), start, "*", native);
	// the frames stop while the dialog waits, as LiveLily is in the middle of the key that opened it, and the last frame stays shown
	frameInDialog = createComponentSnapshot(getLocalBounds());
	inDialog = true;
	bool chosen = (save ? chooser.browseForFileToSave(true) : chooser.browseForFileToOpen());
	inDialog = false;
	frameInDialog = juce::Image();
	reclaimKeys();
	return (chosen ? chooser.getResult().getFullPathName().toStdString() : std::string());
}

//--------------------------------------------------------------
std::string MainComponent::chooseFileToSave(const std::string& defaultName, const std::string& message)
{
	return chooseFile(message, defaultName, true);
}

//--------------------------------------------------------------
std::string MainComponent::chooseFileToOpen(const std::string& message)
{
	return chooseFile(message, "", false);
}

//--------------------------------------------------------------
void MainComponent::showMouseCursor(bool show)
{
	setMouseCursor(show ? juce::MouseCursor::NormalCursor : juce::MouseCursor::NoCursor);
}

//--------------------------------------------------------------
void MainComponent::setFrameRate(int framesPerSecond)
{
	if (framesPerSecond <= 0) return;
	targetFrameRate = (float)framesPerSecond;
	startTimerHz(framesPerSecond);
}

//--------------------------------------------------------------
void MainComponent::toggleFullscreen()
{
	// the whole screen, without the title bar of the window (kiosk mode), or the window as it was
	// a window with the system's title bar keeps it in kiosk mode on Linux, so the window has JUCE's own title bar, which JUCE hides
	// while it is full screen, and gets the system's back afterwards
	auto* window = dynamic_cast<juce::DocumentWindow*>(getTopLevelComponent());
	if (window == nullptr) return;
	juce::Desktop& desktop = juce::Desktop::getInstance();
	if (desktop.getKioskModeComponent() == window) {
		desktop.setKioskModeComponent(nullptr, false);
		window->setUsingNativeTitleBar(true);
	}
	else {
		window->setUsingNativeTitleBar(false);
		desktop.setKioskModeComponent(window, false);
	}
	reclaimKeys();
}

//--------------------------------------------------------------
void MainComponent::reclaimKeys()
{
	framesToReclaimKeys = 60;
	grabKeyboardFocus();
}

//--------------------------------------------------------------
void MainComponent::takeKeys()
{
	if (hasKeyboardFocus(true)) {
		framesToReclaimKeys = 0;
		return;
	}
	juce::ComponentPeer* peer = getPeer();
	if (peer == nullptr) return;
	if (peer->isFocused()) {
		grabKeyboardFocus();
		framesToReclaimKeys = 0;
	}
	else if (framesToReclaimKeys > 0) {
		// the window (made anew, or left behind the dialog) is brought to the front, so that it gets the keys
		if (framesToReclaimKeys-- % 10 == 0) {
			if (auto* window = getTopLevelComponent()) window->toFront(true);
		}
	}
}

//--------------------------------------------------------------
void MainComponent::quit()
{
	juce::JUCEApplication::quit();
}
