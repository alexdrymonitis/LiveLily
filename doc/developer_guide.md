# LiveLily developer guide

This guide is for people who work on LiveLily's code. It explains how the program is put together, how a line of
LiveLily code becomes sound and a score, which thread does what, how the program is built and tested, and what every
source file contains. For adding commands to the language, see [how_to_add_commands.md](how_to_add_commands.md).

The `stage*_inventory.md` files in this directory are the record of the migration of LiveLily from openFrameworks to
its current form (an engine with no framework, and a JUCE front end). They explain why the code is split as it is, and
the comments of the code refer to them, but they describe the work as it was done, not the code as it is.

## Contents

1. [Overview](#overview)
2. [The repository](#the-repository)
3. [Building](#building)
4. [Architecture](#architecture)
5. [From a line of code to sound and a score](#from-a-line-of-code-to-sound-and-a-score)
6. [Threads and locks](#threads-and-locks)
7. [Audio](#audio)
8. [The editor and the workspace](#the-editor-and-the-workspace)
9. [The views](#the-views)
10. [Drawing the window](#drawing-the-window)
11. [Input and output: MIDI, OSC, serial, LiveLily-part](#input-and-output-midi-osc-serial-livelily-part)
12. [Python and pyo](#python-and-pyo)
13. [Tests](#tests)
14. [Conventions](#conventions)
15. [File reference](#file-reference)

## Overview

LiveLily is a live coding environment for live sequencing and live scoring, with a language inspired by Lilypond.
The user writes bars, loops and functions in panes of a text editor and runs them. The program parses them, plays them
with its sequencer (sending MIDI, OSC, notes to SoundFonts or to Python), and draws them as a score that it animates as
it plays.

The code is written in C++20 and is split into an engine and its front ends:

- **The engine** (`Session`) is the language and the music: the parser, the instruments, bars and loops, and the
  sequencer. It has no user interface and no framework. It reaches the user interface only through an interface
  (`FrontendHost`), and the system only through interfaces of the platform (audio, MIDI, OSC, serial).
- **The workspace** (`Workspace`) is the editor's panes, their layout, the keys, and the area below the panes (the
  messages of the lines, and a Vim-like shell). It has no framework either.
- **The views** (`Views`) are the score, the piano roll, the sequencer view, the polygon view and the oscilloscope. They draw with an
  abstract canvas (`Canvas`).
- **The app** (`App`) holds the three and connects them: it implements what each asks of the others, and runs what
  happens in every frame.
- **A front end** gives the app a window and a canvas: the desktop app (JUCE, in `desktop/`), or the headless runner
  (no window, in `headless/`), which runs the tests.

LiveLily-part, a separate program in its own repository, shows the part of one instrument for a performer. It uses
LiveLily's core as a library (see [LiveLily-part](#livelily-part)).

## The repository

| Path | Contents |
| --- | --- |
| `src/` | the core: the engine, the editor, the workspace, the views, and the interfaces of the platform |
| `desktop/` | the JUCE desktop app: the window, the canvas, the main function |
| `platform/` | the implementations of the interfaces of the platform with JUCE (audio, MIDI), and ALSA MIDI on Linux |
| `headless/` | the headless runner, which runs test files without a window |
| `resources/` | what ships with LiveLily: the fonts (`fonts/`), the help files (`help/`), the logo |
| `tests/` | the scripts of the tests, and `tests/private`, a separate private repository with the test files and snapshots |
| `doc/` | this guide, the guide to adding commands, and the record of the migration |
| `bin/` | where the programs are built (not in the repository) |
| `build/` | CMake's build directory (not in the repository) |
| `.github/workflows/ci.yml` | continuous integration: builds and tests on Linux, macOS and Windows |

## Building

LiveLily is built with CMake 3.20 or later. The README tells the dependencies on every system. In short:

```
cmake -B build                      # once; e.g. -DLIVELILY_JUCE_DIR=~/Applications/JUCE for a local JUCE
cmake --build build -j2             # after every change
ctest --test-dir build              # the tests
```

The options are `LIVELILY_PYO` (default `ON`: Python and pyo, embedded), `LIVELILY_JUCE_DIR` (a JUCE checkout instead
of fetching JUCE), and `LIVELILY_BUILD_PROGRAMS` (default `ON` when LiveLily is the top project).

The targets (see `CMakeLists.txt`):

| Target | What it is |
| --- | --- |
| `livelily_core` | a static library: everything in `src/`, with FluidSynth, zlib, and Python if `LIVELILY_PYO` is on (which defines `USEPYO`) |
| `livelily_platform_juce` | the JUCE modules and `platform/`, the audio and MIDI of the system |
| `livelily_juce_canvas` | the JUCE canvas (`desktop/juce_canvas.*`), which LiveLily-part uses too |
| `livelily_desktop` | the desktop app, `bin/livelily` (`bin/livelily.app` on macOS) |
| `livelily_headless` | the headless runner, `bin/livelily_headless` |
| `livelily_osc_test` | a test of OSC packets and sockets |

When another project includes LiveLily (LiveLily-part does, with `FetchContent` or `add_subdirectory`), only the three
libraries are built. The programs find LiveLily's resources from their own path (see `src/paths.h`).

The code compiled without Python is guarded by `#ifdef USEPYO`. A LiveLily built without it gives an error for the
commands that need Python (e.g. `\instname.ugen`).

## Architecture

```
            desktop/ (JUCE window, canvas)        headless/ (no window)
                          \                          /
                           App  (src/app.*)  ── implements FrontendHost, EditorHost, WorkspaceHost, AudioCallback
                          /     |        \
             Workspace (panes)  Views     Session (engine)
             Editor × n         ScoreView  parser, instruments, bars, loops
             shell, keys        piano roll Sequencer (thread)
                                scope      SharedData
                                           \
                              interfaces of the platform: AudioStream, MidiOutput, OscSender/Receiver, SerialPort
```

The parts know each other only through interfaces, so that each can be tested and replaced on its own:

| Interface | File | Who asks | Who implements |
| --- | --- | --- | --- |
| `FrontendHost` | `frontend.h` | the engine (parser, sequencer) | `App`, and `PartApp` in LiveLily-part |
| `EditorHost` | `editor_host.h` | an `Editor` | `App`, passed on to the `Workspace` |
| `WorkspaceHost` | `workspace.h` | the `Workspace` | `App` |
| `AppWindow` | `app_window.h` | `App` | the front end's window (`MainComponent`, `HeadlessWindow`) |
| `Canvas`, `Font` | `canvas.h` | the views | `JuceCanvas`, `NullCanvas` |
| `AudioStream`, `AudioCallback` | `audio.h` | the session; the stream calls the callback | `JuceAudioStream`, `NullAudioStream`; `App` |
| `MidiOutput` | `midi.h` | the sequencer | `AlsaMidiOutput` (Linux), `JuceMidiOutput`, `TestMidiOutput` |
| `OscSender`, `OscReceiver` | `osc.h` | the session, the sequencer | `UdpOscSender`, `UdpOscReceiver` (`osc_udp.cpp`) |
| `SerialPort` | `serial.h` | the session | `SystemSerialPort` (`serial_port.cpp`) |
| `InstrumentDisplay` | `instrument.h` | an `Instrument` | `ScoreView` (what is drawn of it) |

Every interface has a `make...()` function that the platform defines, e.g. `makeAudioStream()` in
`platform/juce_audio.cpp`, and the headless runner replaces some of them in test mode (a null audio stream, made-up MIDI
ports), so that the tests don't depend on the machine.

### The engine: Session

`Session` (`session.h`) holds the state of a session and runs the language. Its code is spread over several files:

- `parser.cpp`: the parser. It tokenizes lines, evaluates the arguments of commands, dispatches commands to their
  handlers (`cmd...()` functions, registered in `commandTable()`), and parses melodic lines into the notes of bars.
  Names defined in a session (instruments, bars, loops, functions, lists, variables, OSC clients and servers, groups)
  are dispatched by their kind (`nameKind()`), e.g. `isInstrument()` for the methods of instruments.
- `session.cpp`: the engine's helpers: storing and removing bars, loops and instruments, the parts of LiveLily-part,
  the stacks of Pyo, the audio stream, pan and volume, and the score commands (`scoreCommands()`).
- `session_setup.cpp`: the defaults of a session, and the tables of the names of the languages (their colors in the
  editor, completion, and reserved names).
- `session_dump.cpp`: the text of the test dumps.

The state that the sequencer shares with the parser is in `SharedData` (`utils.h`): the instruments, the notes and
durations of every bar, the loops, the tempi and meters, the functions, the click track, the SoundFonts, and pyo.

An `Instrument` (`instrument.h`) holds the notes of an instrument in every bar (pitches, durations, dynamics,
articulations, and more), its outputs (MIDI port and channel, OSC, Python, SoundFont, a stack of Pyo), its part in
LiveLily-part, and its state while the sequencer plays it.

The `Sequencer` (`sequencer.h`) plays the loops on a thread of its own, from `SharedData`. It also has a dry run, which
steps through playback without waiting and writes what it sends, for the tests.

### The language

The language is a sequence of lines, each starting with a command. A command's arguments are none, one token, several
in curly brackets, or a first argument followed by curly brackets, and methods are joined with a dot (e.g.
`\score.show`, `\violin.out 3`). The command that starts a line takes the whole line, while a command inside a line
takes one argument or brackets (`\print \rand {1 10}`). A command that takes arguments, written as the one argument of a
command of values, runs first with its own arguments, and gives its value to it (`\mstohz \note 4` is `\mstohz {\note 4}`).

How arguments are evaluated depends on the command's mode (`CommandSpec` in `session.h`): `values` (all evaluated
before the command runs), `names` (instrument names as written), or `raw` (the command evaluates what it needs, e.g.
definitions that store their lines). See [how_to_add_commands.md](how_to_add_commands.md).

The kinds of names defined in a session (variables, instruments, bars and loops, lists, ugens, ...) are described in one
place, `nameKinds()` in `parser.cpp` (`NameKindEntry` in `session.h`): their wording, methods, signatures, handler, and
clearing. A dotted token is a chain read left to right: where a part stands for a name (`NameKindEntry::resolve`), the
token stands for that name with the rest of the chain, so `\waves.1.cycles` is `\wave1.cycles` (an item of a list that
is a name), at any depth (`\outer.1.2.rec`). A variable holds a value and never stands for a name, so bars, loops,
functions, and lists are reached by their names or through the items of a list. The definitions (`\bar`, `\bars`, `\loop`,
`\function`, and `\list`) take their name as one expression when it is written with a backslash (`CommandSpec::evaluatesName`,
see `Session::evaluateName()`), e.g. `\bar \n {...}` with `\var n 5` defines bar 5, and `\n` stays 5.
`resolveChain()` does this before a command's signature is looked up (`commandSpec()`) and before it is dispatched
(`parseCommand()`), so a new kind that stands for names only needs a `resolve`.

## From a line of code to sound and a score

1. **Running a line.** Ctrl+Enter in a pane (`Editor::allOtherKeys()`) marks the line, or the chunk of code the cursor
   is in (a definition in curly brackets, see `CodeText` and `Editor::findExecutingChunk()`), and the workspace runs it
   (`workspace_editors.cpp`), which calls `Session::parseLines()`.
2. **Parsing.** `parseString()` strips comments and tokenizes the line (`tokenizeLine()`), `evaluateTokens()`
   evaluates the commands inside the line, and `parseCommand()` runs the command that starts it: its handler from
   `commandTable()`, a variable definition, or a name of the session.
3. **A bar.** `\bar name { ... }` stores its lines, and parses them: every melodic line (`\violin c'4 d' e'`) is
   parsed by `parseMelodicLine()` into the notes of the instrument in that bar, and the bar's meter, tempo and beats
   go into `SharedData`. The engine then tells the front end (`FrontendHost`) to lay out the bar in the score
   (`setScoreNotes()`, `setNotePositions()`), to connect the line of the editor to the bar (`connectLineToBar()`), and
   to store which token of the line every note comes from (`storeEditorNoteSpans()`), for highlighting.
   Messages of lines (errors, warnings, notes) go back to the editor with `setLineMessage()`.
4. **Playing.** Calling a bar or a loop (`\1`) makes it the loop to play, and `\score.play` starts the sequencer's
   thread. On every step, the sequencer goes through the instruments (`fireNote()`), and sends each note where the
   instrument plays: a MIDI port, a SoundFont, OSC, Python (`setFreq()`/`setAmp()` of its object), or a stack of Pyo.
   It triggers the clicks of the click track, calls the functions bound to instruments and beats, and tells the
   front end what plays (`notePlaying()`, `beat()`, `barStarted()`), which the views and the editor draw.
5. **Sound.** The audio stream's callback (`App::onAudioOut()`) mixes pyo, the SoundFonts and the click track into the
   output (see [Audio](#audio)).

## Threads and locks

| Thread | What runs on it |
| --- | --- |
| main | the front end's frames: `App::update()` (OSC messages, the parts' replies, typing from Python) and `App::draw()`; keys; running lines (the parser) |
| sequencer | `Sequencer::threadedFunction()`: the steps of playback, the notes, the clicks' triggers, the functions bound to the sequencer |
| audio | `App::onAudioOut()`, called by the audio stream: pyo, the SoundFonts, the click track, the overall volume, the oscilloscope |
| others | JUCE's own threads (audio and MIDI devices); the receiver thread of LiveLily-part |

The rules that keep them apart:

- `SharedData::instrumentsMutex` (recursive) is held by the sequencer for every step, and by the main thread while it
  adds or removes instruments or changes what the sequencer reads (e.g. `\instname.ahead`).
- `SharedData::functionsMutex` guards the functions. Never call `parseString()` or `parseCommand()` while holding it,
  as they may lock it again.
- The messages of lines set from the sequencer's thread (e.g. by a bound function) are queued and applied on the main
  thread (`Workspace::applyPendingTracebacks()`), and so are the notes that light up in the editor
  (`activeEditorNotesMutex`).
- The audio thread never waits for long and never allocates: the SoundFont player renders into buffers allocated
  in advance, plays silence while its synthesizer is made again (`SoundFontPlayer::render()`), and the click track
  and the volume are read from atomics.
- Python is reached from the main and the sequencer threads; `m_pyo.h` takes Python's lock (the GIL) around every call.
  The sequencer runs Python code only once pyo runs (`Sequencer::execPyo()`).

## Audio

LiveLily has one audio output, `Session::audioStream` (an `AudioStream`, with JUCE in `platform/juce_audio.cpp`), which
starts when something needs it: the click track, the first SoundFont, or pyo (`Session::startSoundStream()` and
`initPyo()`). The audio settings (`\samplerate`, `\buffersize`, `\outchannels`, `\setaudiodev`...) apply when it starts.

`App::onAudioOut()` builds every buffer in this order:

1. **pyo** (`Pyo::process()`), if it runs: the objects of the Python panes, and the stacks of the instruments, which
   go through one `Mixer` and a linked limiter (see `pyoStackHelpers` in `pyo_classes.cpp`).
2. **The SoundFonts** (`SoundFontPlayer::render()`): one FluidSynth synthesizer, which renders a group for every
   destination (center, and every channel of the output), each with its own reverb and chorus.
3. **The click track** (`ClickTrack::process()`), sample-accurate from the times of the beats.
4. **The overall volume** (`\score.volume`), ramped across the buffer.
5. **The oscilloscope** gets a copy, when it is shown.

Every instrument and the click track play to a destination: center (the first two channels), or a channel of the
output from 1 (`\instname.pan`, `\clicktrack.pan`, `Session::outputDestination()`).

FluidSynth can't change its sample rate or its number of groups after it is made, so when the stream opens with
another rate or another number of channels, the synthesizer is made again with its SoundFonts and presets
(`SoundFontPlayer::setOutputs()`). Instruments know their SoundFont channel by a handle, which stays the same while
the channel of the synthesizer behind it changes with the destination.

## The editor and the workspace

An `Editor` (`editor.*`) is a pane: its lines (`allLines`, a map from line index to `line`), the cursor, Vim-like
modes (insert, normal, visual), selections, undo and redo, completion, the hint of the arguments of a Python callable,
and the code's colors. It draws itself into grids of character cells (`CellGrid`, see `cellgrid.h`), which the front
end paints (`grid_painter.*`). This keeps the editor free of any framework, and lets the test dumps compare what is
drawn as text.

The `Workspace` (`workspace.*`, split over four files) holds the editors and lays them out in rows or columns, runs
their lines, handles the keys (`workspace_keys.cpp`), the area below the panes with the messages and the shell
(`workspace_shell.cpp`), and the alignment of bars (`workspace_alignment.cpp`).

A pane can be a terminal (`:vert term`, `:horz term`): its `Editor` holds a `Terminal` (`terminal.*`), and draws the
terminal's screen into its text grid instead of its lines, so it is laid out, covered by the score, and moved between like
any pane. The `Terminal` starts the user's shell in a pseudo-terminal, as a process of its own (`forkpty()` with `$SHELL` on Linux and
macOS, and ConPTY with `%COMSPEC%` on Windows 10 1809 or later, looked up when it is needed, so that LiveLily still runs on
older versions); a thread
waits for what the shell writes, and the main thread gives it to libvterm in every frame (`Workspace::updateTerminals()`,
which also closes the panes whose shells have ended), so libvterm is only used on the main thread. While the terminal takes
the keys, `Workspace::terminalKey()` sends them to it, apart from Alt with a digit, Ctrl+\ Ctrl+N, Shift+Page Up and Down
(the scrollback) and Ctrl+Shift+V (paste). The lines that scroll off the screen are kept in the scrollback (libvterm's
`sb_pushline`), numbered together with the lines of the screen, so a line keeps its number when it scrolls; after Ctrl+\
Ctrl+N the terminal is in its copy mode (`Terminal::normalKey()`), with a cursor and a selection over both.

The mouse works as in Neovim, in every pane: the front end sends the left button and the wheel to the `App`
(`mousePressed()`, `mouseDragged()`, `mouseReleased()`, `mouseWheel()`), which leaves out the points the score covers, and
the `Workspace` finds the pane under the pointer (`paneAt()`): a press makes it active and moves its cursor
(`Editor::moveCursorToCell()`), a drag selects characters in visual mode, or in insert mode from insert mode, as Shift and the arrows do (in a terminal, in its copy mode), and the wheel
scrolls the pane under the pointer (`Editor::scrollLines()`, `Terminal::scroll()`). The test notation has mouse events too
(`<Click:x,y>`, `<MouseDrag:x,y>`, `<Wheel:x,y,lines>`, see `keys.h`). libvterm is fetched
and compiled by `CMakeLists.txt`. On Windows, the pipe from the pseudo-console stays open after the shell ends, so the end of
the shell is found from its process (`processEnded()`), and closing a pane cancels the read the thread may still wait in.

The colors of the code come from `Session::commandsMap` (a color for every word of each language, built in
`session_setup.cpp`), and `Session::methodsMap` for words that are methods only right after a dot (the stages of
stacks). A line of a LiveLily pane that doesn't start with a backslash, a comment, or a variable definition is not
colored (e.g. the text of the help files).

## The views

`Views` (`views.*`) draws beside or below the panes: the score (horizontal or vertical), the piano roll, the
sequencer view, the beat visualization, and the oscilloscope. They draw with a `Canvas` (`canvas.h`), which the front
end sets.

The score of an instrument is its `ScoreView` (`score_view.*`), attached to the instrument as its `InstrumentDisplay`.
It has a `Staff` and `Notes` (`score.*`), which lay out and draw the staff, the clef, the meter, and the notes, with
their beams, accidentals, articulations, dynamics, ties, slurs, tuplets and glissandi, with the glyphs of the Bravura
font (`smufl.h`).

## Drawing the window

Drawing is most of what LiveLily costs when it doesn't play sound, so the window is drawn only where it changes. In
every frame, LiveLily works out what the frame would look like, compares it with the last frame, and asks the system to
paint only the parts that differ. A frame where nothing changed costs a small fraction of one that is painted.

### A frame

The desktop app's timer (`MainComponent::timerCallback()`, 60 times a second by default, see `\framerate`) does:

1. `App::update()`: the OSC messages, the messages of lines from other threads, timed messages, typing from Python.
2. `App::changedRegions()`: builds the frame without painting it, and returns the rectangles that changed: none, some,
   or the whole window.
3. `repaint()` of each of these rectangles. JUCE then calls `MainComponent::paint()`, with the graphics clipped to
   them, which calls `App::draw()`.

The system can also ask for a paint by itself (e.g. when the window is uncovered), which `App::draw()` paints as the
frame is.

### Regions and fingerprints

`changedRegions()` divides the frame into regions, each with a fingerprint of what it shows and the rectangle it covers:

| Region | What it is | Its fingerprint |
| --- | --- | --- |
| `pane n` | a pane: its text, line numbers and status line | the grids the editor fills (`Editor::drawText()`, `drawPaneSeparator()`) and where they are painted |
| `below` | the area below the panes: the messages of the lines, or the shell | its grid (`Workspace::fillBelowArea()`) |
| `completion` | the pop-up of completion | its grid (`Editor::drawCompletions()`) |
| `views` | the score, the piano roll, the sequencer, or the oscilloscope, if shown | what the views draw, recorded by the canvas (see below) |

A fingerprint is a 64-bit hash (`gridFingerprint()`, `paintFingerprint()` in `cellgrid.*`), made from what a grid
holds: every cell's character and color, its backgrounds, selections, outlines, marks and cursor, and the geometry it is
painted with. A region whose fingerprint differs from the last frame's is painted again, over the rectangle it covered
and the one it covers now, so that nothing is left behind where it was.

What `App::draw()` paints outside the regions (the background, the lines between the panes, the line above the area
below them) comes from the layout: the size of the window, the brightness, the colors, and where the panes are. The
layout has a fingerprint of its own, and when it changes, or a region comes or goes (a pane is opened or closed, the
score is shown or hidden), the whole window is painted.

While painting, `App::draw()` paints only the grids and the views that are in the rectangles being painted
(`AppWindow::regionVisible()`, which asks the graphics for its clip), so a pane that changed doesn't draw the others.

### The views: a recording of the canvas

The views draw straight with the canvas, and drawing the score changes its state (e.g. the change of the score at the
last bar of a loop), so they can't be drawn once to compare and again to paint. Instead, `changedRegions()` draws them
once, into a recording: `Canvas::startRecording()` makes the canvas record every call (colors, lines, rectangles,
shapes, transformations, and the text of its fonts) instead of drawing it, `stopRecording()` returns the fingerprint of
the calls, and `recordedBounds()` the rectangle they cover, through their transformations. `App::draw()` then replays
the recording (`Canvas::replay()`) where the views are drawn. The fonts are kept by the recording, so a recording stays
valid if the views load other fonts before it is replayed.

A canvas that can't record (the `Canvas` interface records nothing by default) has the views drawn in `App::draw()`, and
the whole window painted in every frame.

### Text

The editor's grids are painted in runs of text of the same color (`grid_painter.cpp`). With JUCE, every run is shaped
(its glyphs laid out with HarfBuzz) once, and kept: `JuceFont` (`juce_canvas.cpp`) shapes a text at the origin, rounds
the advances of its glyphs to whole pixels as openFrameworks did (so the editor's text stays in its cells), and draws
it where it goes with a translation, which gives the same pixels as shaping it there.

### On every system

JUCE paints with the renderer of each system: Direct2D (with the graphics card) on Windows, Core Graphics on macOS,
and its own software renderer on Linux, which draws every pixel with the processor. The costs above were measured on
Linux, where they are the highest.

### Keeping it correct

- **Anything new that is drawn** must be in a region's fingerprint: in a grid of the editor or of the workspace, or
  drawn by the views (which the recording sees). Something that `App::draw()` paints by itself must be part of the
  layout's fingerprint in `changedRegions()`. Otherwise it is painted only when something else changes around it.
- **Something that changes with time** (e.g. the flash of a line that runs, as it fades) changes its region's
  fingerprint in every frame it changes, and is painted in every such frame, with no more to do.
- **Test mode** (`MainComponent::testFrameCallback()`) paints every frame whole, and draws the views directly, so the
  screenshots and the dumps of the tests don't depend on regions; a change to drawing should also be checked by
  comparing screenshots (`tests/screenshots.sh`).

## Input and output: MIDI, OSC, serial, LiveLily-part

- **MIDI** (`midi.h`): the sequencer sends notes, control changes and pitch bends to ports (`\openmidiport`,
  `\instname.midiport`), and the MIDI clock. On Linux with ALSA's sequencer (`platform/alsa_midi.cpp`), elsewhere with
  JUCE. MIDI files are read by `MIDIFileLoader` (`midifile.*`), and MusicXML by `MusicXMLLoader` (`musicxml.*`), which
  both return LiveLily code for the editor.
- **OSC** (`osc.h`): in-house, with OSC 1.0 packets (`osc_packet.*`) over UDP (`udp.*`, `osc_udp.cpp`). Instruments
  can send their notes with OSC, `\osc` makes clients and `\oscserver` servers, and the app reads the receivers in
  every frame.
- **Serial** (`serial.h`, `serial_port.cpp`): writing to a serial port (`\openserialport`, `\serialwrite`).

### LiveLily-part

An instrument that sends to a part (`\instname.sendto host port`) has its bars sent with OSC to LiveLily-part, which
parses them with LiveLily's own `Session` and draws them with LiveLily's `Views`. LiveLily-part lives in its own
repository and builds with LiveLily's core as a library, fetched by CMake at a fixed commit (`GIT_TAG` in its
`CMakeLists.txt`), or from a local clone with `-DLIVELILY_DIR`. The messages are listed in LiveLily-part's
`doc/migration_inventory.md`. Methods of instruments that the part runs (its click track and audio) are sent as lines
of LiveLily, and answered (`Session::askPart()`).

A change to the core that LiveLily-part needs is committed and pushed in LiveLily first, and then LiveLily-part's
`GIT_TAG` is updated to that commit.

## Python and pyo

With `LIVELILY_PYO`, LiveLily embeds Python and runs pyo in it (`m_pyo.h`, from pyo's sources, and the `Pyo` class in
`PyoClass.*`). pyo runs in its embedded mode: its server doesn't open a device, and LiveLily's audio callback asks it
for every buffer.

- **Python panes** (`\python`) run Python code in the interpreter. Their output can type into a pane (`\pystr`).
- **`\instname.sendto python`** sends an instrument's notes to a Python object named after it, as `setFreq()` and
  `setAmp()`.
- **Stacks** (`\instname.ugen` makes one, `\instname.stack` adds to it) are made of the classes of `pyo_classes.cpp`:
  tone generators, filters and effects, written with pyo's `@pyoObj` decorator. A stack is a Python object
  (`_LiveLilyStack`, in `pyoStackHelpers`), which mixes its generators, routes them through its filters and effects, and
  plays into the `Mixer` of all the stacks. The attributes of every stage can be set with numbers or expressions of the
  note (`Session::setPyoStage()`, which calls `Session::setStackStage()`).
- **Ugens** (`\ugen name {classes}`) are stacks that no instrument plays (`_LiveLilyUgen`, a subclass of `_LiveLilyStack`),
  made stopped, with `play`, `stop`, `amp`, `pan`, `stack`, and the attributes of their stages (`Session::isUgen()`).
  The name of a ugen among classes stands for its classes (`Session::resolveStackClasses()`), which are copied with the
  numbers their attributes are set to (kept in `Instrument::PyoStage::values`), e.g. `\violin.ugen \foo`.

## Tests

The test files are LiveLily code (`.lyv`) in `tests/private/lyv`, which is a separate, private git repository, kept
out of LiveLily's. A test file is run in test mode (`test_run.*`): every chunk runs in a pane in turn, the keys of its
`% test keys:` lines are typed (in Vim notation, see `keys.cpp`), and a dump is written. The dump holds the messages of
the lines, the state of the session, the tokens that notes highlight, what a dry run of the sequencer sends with
times, the text of the editor, and the cells of the screen with their colors.

| Script | What it does |
| --- | --- |
| `ctest --test-dir build` | runs every test file that has a snapshot in the headless runner, and compares its dump with the snapshot (`tests/compare.cmake`) |
| `tests/snapshots.sh check` | runs every test file in the app's test mode, and compares with `tests/private/snapshots` |
| `tests/snapshots.sh save` | saves the dumps as the snapshots, after a change that is meant to change them |
| `tests/screenshots.sh` | saves and compares screenshots of the test files, for changes to drawing |
| `tests/headless.sh` | builds the headless runner and runs CTest |

`tests/snapshots.sh save` also writes snapshots for test files that had none, which turns them into tests; files
used only for checking by hand (named `..._live.lyv`) are meant to have none.

`bin/livelily_headless --test file.lyv --out dump.txt` runs one file, and `--play seconds file.lyv` plays it for real
and writes the times of the beats and notes, for checking the timing of the sequencer's thread.

A change is checked by running the tests before and after it, and every difference in the snapshots is read and
explained before a snapshot is saved again.

## Conventions

- **Comments** say what code is for and why, in lowercase sentences, above the code they describe. A class or a
  function that other parts use has a comment that tells what it holds or does, and which files it relates to.
- **Interfaces over dependencies:** the engine, the workspace and the views don't include a framework; what they need
  of the system or of each other goes through an interface (see [Architecture](#architecture)).
- **Errors of the language** are returned as `CmdOutput` (`genError()`, `genErrorAt()`, `genWarning()`, `genNote()`), with
  a message that tells what the command takes, and the characters of the line that cause them (see [errors.md](errors.md)).
- **The language's rules** (see [The language](#the-language)) apply to every new command or method.
- **Help files** (`resources/help/name-help.lyv`) are plain text with examples on their own lines, about 60 characters
  wide, and are updated with the commands they describe.

## File reference

### src/: the core

#### The engine

| File | Contents |
| --- | --- |
| `session.h` | `Session`, the engine: the state of a session, the parser's declarations, `CmdInput`/`CmdOutput`, `CommandSpec` and the command table, the names of a session by kind, the audio settings, the stacks of Pyo |
| `session.cpp` | the engine's helpers: bars, loops and instruments, the parts of LiveLily-part (`askPart()`, sending bars), the stacks of Pyo (`stackPyo()`, `setPyoStage()`), pan (`setPan()`, `outputDestination()`), pyo and the audio stream (`initPyo()`, `startSoundStream()`), `\score` commands, and the generic outputs (`genError()`...) |
| `parser.cpp` | the parser: tokenizing and evaluating lines, the command table and every `cmd...()` handler, melodic lines, bars, loops, functions, lists, variables, the methods of instruments (`isInstrument()`), groups and OSC names |
| `session_setup.cpp` | the defaults of a session, and the tables of the names of LiveLily and Python (colors, completion, reserved names) |
| `session_dump.h`, `session_dump.cpp` | the text of the test dumps, shared by the app's test mode and the headless runner |
| `utils.h` | `SharedData`, the state that the parser and the sequencer share, with its mutexes, and small helpers |
| `instrument.h`, `instrument.cpp` | `Instrument`: the notes of an instrument in every bar, its outputs, its part, its state while it plays; `InstrumentDisplay`, what the front end draws of it |
| `sequencer.h`, `sequencer.cpp` | `Sequencer`: playback on its own thread, firing notes to MIDI, SoundFonts, OSC and Python, the click track's triggers, bound functions, instruments that play ahead, the MIDI clock, the parts, and the dry run for the tests |
| `function.h`, `function.cpp` | `Function`: a function of the language (`\function`), its lines, its arguments, and what it is bound to (an instrument, or the sequencer, e.g. the end of the score) |
| `clock.h`, `clock.cpp` | the time of the sequencer and the click track, in microseconds, simulated in test mode |
| `clicktrack.h` | `ClickTrack`: sample-accurate clicks on the beats, with their tuning, volume and destination |
| `soundfont.h`, `soundfont.cpp` | `SoundFontPlayer`: FluidSynth, rendered into LiveLily's output, with a group for every destination, instruments known by handles |
| `codetext.h`, `codetext.cpp` | `CodeText`: finding the chunks of LiveLily code (definitions in curly brackets) in lines, for the editor and the parser |
| `tokens.h` | positioned tokens of a line and the steps of the x - notation, for highlighting and aligning bars |
| `pyo_classes.h`, `pyo_classes.cpp` | the Python code of the classes of stacks (tone generators, filters, effects) by name, and `pyoStackHelpers`, the Python side of stacks (`_LiveLilyStack`, the Mixer and the limiter) |
| `PyoClass.h`, `PyoClass.cpp` | `Pyo`: an embedded Python interpreter running pyo: setup, `exec()`, `eval()`, the names and help of Python for the editor, and processing audio |
| `m_pyo.h` | pyo's header for embedding it in a host (from pyo's sources, under the LGPL), which `Pyo` uses |
| `midifile.h`, `midifile.cpp` | `MIDIFileLoader`: a Standard MIDI File to LiveLily code, inferring the written values of the notes |
| `musicxml.h`, `musicxml.cpp` | `MusicXMLLoader`: a MusicXML or compressed MusicXML file to LiveLily code |
| `system_command.h`, `system_command.cpp` | running a command of the system's shell (`\system`, the editor's shell), and the home directory |
| `paths.h`, `paths.cpp` | `Paths`: where LiveLily finds its resources and the search paths of the help files on every system |

#### Interfaces of the platform, and in-house implementations

| File | Contents |
| --- | --- |
| `audio.h` | `AudioStream`, `AudioCallback`, `AudioSettings`, `AudioDevice`: the audio input and output |
| `midi.h` | `MidiOutput`: the MIDI output |
| `test_midi.cpp` | `TestMidiOutput`: made-up MIDI ports for test mode |
| `osc.h`, `osc.cpp` | `OscMessage`, `OscSender`, `OscReceiver`: OSC messages and the interfaces that send and receive them |
| `osc_packet.h`, `osc_packet.cpp` | `OscPacket`: encoding and decoding OSC 1.0 packets and bundles |
| `osc_udp.cpp` | `UdpOscSender`, `UdpOscReceiver`: OSC over UDP |
| `udp.h`, `udp.cpp` | `UdpSocket`: a UDP socket over IPv4, POSIX or Winsock |
| `serial.h`, `serial_port.cpp` | `SerialPort`, `SystemSerialPort`: writing to serial ports (termios, or Win32) |
| `keys.h`, `keys.cpp` | the codes of keys and modifiers, `KeyEvent`, and parsing keys in Vim notation for the tests |

#### The front end (with no framework)

| File | Contents |
| --- | --- |
| `app.h`, `app.cpp` | `App`: holds the session, the workspace and the views, implements their hosts, runs every frame (`update()`, `changedRegions()`, `draw()`), the keys, and the audio callback (`onAudioOut()`) |
| `app_window.h` | `AppWindow`: what the app asks of the window of its front end (fonts, painting grids, the region being painted, clipboard, dialogs, frame rate, full screen) |
| `frontend.h` | `FrontendHost`: what the engine asks of the user interface |
| `editor_host.h` | `EditorHost`: what an editor asks of the workspace |
| `workspace.h` | `Workspace`: the panes, their layout, and the area below them; `WorkspaceHost`; `PendingTraceback` |
| `workspace.cpp` | creating, closing and laying out panes, and the sizes of the area below them |
| `workspace_editors.cpp` | running the lines of a pane, messages of lines (also from the sequencer's thread), highlighting the notes that play (`storeEditorNoteSpans()`), and completion |
| `workspace_keys.cpp` | what every key does: the modes as in Vim, panes, the shell, bindings of keys, quitting |
| `workspace_shell.cpp` | the area below the panes: the messages of the lines, and the shell (`:` commands and their output, timed messages) |
| `workspace_alignment.cpp` | aligning the melodic lines of bars (`\editor.alignment`) |
| `terminal.h`, `terminal.cpp` | `Terminal`: the shell of a terminal pane in a pseudo-terminal, its screen (libvterm), its keys, and filling a pane's grid with it |
| `editor.h`, `editor.cpp` | `Editor`: a pane: its lines, cursor, modes, selections, undo, completion, colors, files, and drawing into cell grids |
| `cellgrid.h`, `cellgrid.cpp` | `CellGrid`: what the editor shows, as a grid of character cells with colors, rectangles and cursors; its dump for the tests, and its fingerprint for drawing only what changed |
| `grid_painter.h`, `grid_painter.cpp` | `CanvasGrid`: painting cell grids with a canvas |
| `test_run.h`, `test_run.cpp` | `TestRun`: test mode: running a file chunk by chunk, typing keys, writing the dump |
| `view_state.h` | `ViewState`: the state of the view that the app keeps (window size, staff positions, the area below the panes, typing from Python) |
| `color.h` | `Color` and the named colors (`Colors`) |

#### The views

| File | Contents |
| --- | --- |
| `views.h`, `views.cpp` | `Views`: the score, the piano roll, the sequencer view, the beat visualization and the oscilloscope: their layout, what the engine tells them, and drawing them |
| `score_view.h`, `score_view.cpp` | `ScoreView`: what is drawn of an instrument in the score, attached to it as its display |
| `score.h`, `score.cpp` | `Staff` and `Notes`: laying out and drawing staves and notes |
| `smufl.h` | the glyphs of the Bravura font, by their SMuFL names |
| `canvas.h`, `canvas.cpp` | `Canvas`, `Font`, `Rect`: what the views draw with, and recording it; `NullCanvas` and the canvas the front end sets |

### desktop/: the JUCE app

| File | Contents |
| --- | --- |
| `main.cpp` | the JUCE application and its window; the command line of test mode (`--test`, `--out`, `--screenshot`) |
| `main_component.h`, `main_component.cpp` | `MainComponent`: the window's component, which runs the app every frame, repaints the regions that changed, passes on keys, the mouse and the size, paints the grids, and implements `AppWindow` |
| `juce_canvas.h`, `juce_canvas.cpp` | `JuceCanvas`, `JuceFont`: the canvas of the views with JUCE's graphics, measuring fonts as openFrameworks did, keeping shaped text, and recording and replaying what is drawn |
| `x11_keys.h`, `x11_keys.cpp` | reading Alt from X11, as JUCE on Linux can leave it held after Alt+Tab |

### platform/: the system, with JUCE

| File | Contents |
| --- | --- |
| `platform.h` | `PlatformScope`: JUCE's message manager for a program that isn't a JUCE app (the headless runner) |
| `juce_platform.cpp` | its implementation |
| `juce_audio.cpp` | `JuceAudioStream`: audio devices of every type of the system, opening a stream, reporting its rate |
| `juce_midi.cpp` | `JuceMidiOutput`: MIDI output on macOS and Windows |
| `alsa_midi.cpp` | `AlsaMidiOutput`: MIDI 1.0 output on Linux with ALSA's sequencer |

### headless/: the headless runner

| File | Contents |
| --- | --- |
| `main.cpp` | `livelily_headless --test` (a test file and its dump, as the app's test mode) and `--play` (playing for real and writing the times of beats and notes); `HeadlessWindow` |
| `platform.cpp` | `NullAudioStream`, the audio stream of test mode, which never plays |

### tests/

| File | Contents |
| --- | --- |
| `compare.cmake` | one CTest test: runs a file in the headless runner, and compares its dump with the snapshot |
| `snapshots.sh` | runs every test file in the app's test mode, and checks or saves the snapshots |
| `screenshots.sh` | saves and compares screenshots of the test files |
| `headless.sh` | builds and runs the tests with CTest |
| `osc_test.cpp` | a test of OSC packets and of messages through a socket |
| `private/` | the private repository of test files (`lyv/`) and snapshots (`snapshots/`) |
| `current/` | the dumps and screenshots of the last runs (not in the repository) |

### resources/

| Path | Contents |
| --- | --- |
| `fonts/` | Bravura (the music font, SMuFL), Liberation Serif (the text of the score), and DroidSansMono (the editor), with their licenses |
| `help/` | the help files, `name-help.lyv` for `\help \name`, and `help.lyv`, which `\help` alone opens |
| `livelily_logo.png` | the logo |
