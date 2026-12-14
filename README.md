# LiveLily
![LiveLily logo](images/livelily_logo_scaled.png?raw=true)
   
version-beta0.1

LiveLily is a live sequencing and live scoring system through live coding with a [Lilypond]-like language. The system includes a text editor, a parser, a sequencer, and an interactive/animated score. The commands are inspired by the Lilypond language, with certain commands that accommodate fast typing and fast coding sequences being added.

LiveLily sends OSC or MIDI messages to control other software and hardware, and it can also make sound by itself: it plays SoundFonts (with FluidSynth), and synthesizes sound with [pyo] in the Python it embeds. It can be combined with the LiveLily-Score, to display parts of the full score separately, that can be sight-read by instrumentalists. The possible setups that LiveLily supports are pure electronic, electroacoustic, or acoustic only.

LiveLily-part, which displays one part of the score for a performer to sight-read, has a repository of its own: [LiveLily-part].
   
![LiveLily screenshow](images/livelily_screenshot.png?raw=true)
  
[Demo video] (including earlier syntax with some quotation symbols that are now removed):

## Building

LiveLily is written in C++ with [JUCE] and is built with CMake (3.20 or later), with a C++20 compiler. CMake fetches JUCE by itself, and libvterm, for the terminal panes. LiveLily also needs FluidSynth and zlib, and, for its embedded Python and [pyo], Python 3 with its development files and pyo installed in that Python.

### Dependencies

On Linux (Debian, Ubuntu), the packages of FluidSynth and of what JUCE needs (ALSA, JACK, FreeType, fontconfig, X11 and OpenGL):

```
sudo apt-get install build-essential cmake pkg-config libfluidsynth-dev libasound2-dev libjack-jackd2-dev \
    libfreetype-dev libfontconfig1-dev libx11-dev libxcomposite-dev libxcursor-dev libxext-dev libxinerama-dev \
    libxrandr-dev libxrender-dev libglu1-mesa-dev mesa-common-dev
```

and for Python and pyo:

```
sudo apt-get install python3-dev python3-pip
pip install --user pyo
```

pyo is installed for the Python that LiveLily embeds, the system's Python 3 (recent Debian and Ubuntu refuse to install packages outside a virtual environment, unless `--break-system-packages` is added).

On macOS, with the Xcode command line tools and [Homebrew]:

```
brew install cmake pkg-config fluid-synth
```

On Windows, with Visual Studio 2022 (its C++ workload) and [vcpkg]:

```
vcpkg install fluidsynth:x64-windows zlib:x64-windows
```

### Compiling

```
cmake -B build
cmake --build build
bin/livelily
```

This builds the desktop app in `bin` (`bin/livelily`, or `bin/livelily.app` on macOS), and `bin/livelily_headless`, which runs a `.lyv` file without a window, for the tests.

On macOS, CMake needs to be told where Homebrew's packages are, and FluidSynth's pkg-config file needs readline's:

```
export PKG_CONFIG_PATH="$(brew --prefix readline)/lib/pkgconfig:$PKG_CONFIG_PATH"
cmake -B build -DCMAKE_PREFIX_PATH=$(brew --prefix)
```

On Windows, CMake is given vcpkg's toolchain, and the build its configuration:

```
cmake -B build -DCMAKE_TOOLCHAIN_FILE=<vcpkg root>/scripts/buildsystems/vcpkg.cmake
cmake --build build --config Release
```

The options of CMake (given as `-DNAME=value` when configuring):

| Option | Default | Meaning |
| --- | --- | --- |
| `LIVELILY_PYO` | `ON` | Python and pyo, embedded; `OFF` builds without them |
| `LIVELILY_JUCE_DIR` | (empty) | a JUCE checkout to build with, instead of fetching JUCE |
| `LIVELILY_VTERM_DIR` | (empty) | a libvterm checkout to build with, instead of fetching it (for the terminal panes) |
| `CMAKE_BUILD_TYPE` | (empty) | `Release` for an optimised build (on Linux and macOS) |

For example, a release build without Python, with a local JUCE: `cmake -B build -DCMAKE_BUILD_TYPE=Release -DLIVELILY_PYO=OFF -DLIVELILY_JUCE_DIR=~/JUCE`.

After a change to the sources, `cmake --build build` builds again (add `-j2`, or more, to build in parallel). The tests run with `ctest --test-dir build`. The workflow of the continuous integration, `.github/workflows/ci.yml`, builds LiveLily on Linux, macOS and Windows in the same way.

## License

LiveLily is licensed under the GNU General Public License, version 3 (see `LICENSE`).
The software and fonts it is built with, and their licences, are listed in `THIRD_PARTY_NOTICES.md`.

## Citing

If you use this software in an academic context, please cite it as follows:
```
 @article{nime2023_37,
 abstract = {LiveLily is an open-source system for live sequencing and live scoring through live coding in a subset of the Lilypond language. It is written in openFrameworks and consists of four distinct parts, the text editor, the language parser, the sequencer, and the music score. It supports the MIDI and OSC protocols to communicate the sequencer with other software or hardware, as LiveLily does not produce any sound. It can be combined with audio synthesis software that supports OSC, like Pure Data, SuperCollider, and others, or hardware synthesizers that support MIDI. This way, the users can create their sounds in another, audio-complete framework or device, and use LiveLily to control their music.
LiveLily can also be used as a live scoring system to write music scores for acoustic instruments live. This feature can be combined with its live sequencing capabilities, so acoustic instruments can be combined with live electronics. Both live scoring and live sequencing in LiveLily provide expressiveness to a great extent, as many musical gestures can be included either in the score or the sequencer. Such gestures include dynamics, articulation, and arbitrary text that can be interpreted in any desired way, much like the way Western-music notation scores are written.},
 address = {Mexico City, Mexico},
 articleno = {37},
 author = {Alexandros Drymonitis},
 booktitle = {Proceedings of the International Conference on New Interfaces for Musical Expression},
 editor = {Miguel Ortiz and Adnan Marquez-Borbon},
 issn = {2220-4806},
 month = {May},
 numpages = {6},
 pages = {256--261},
 title = {LiveLily: An Expressive Live Sequencing and Live Scoring System Through Live Coding With the Lilypond Language},
 track = {Papers},
 url = {http://nime.org/proceedings/2023/nime2023_37.pdf},
 year = {2023}
}
```

[pyo]: https://github.com/belangeo/pyo
[Homebrew]: https://brew.sh/
[vcpkg]: https://vcpkg.io/
[JUCE]: https://juce.com/
[LiveLily-part]: https://github.com/alexdrymonitis/LiveLily-part
[Demo video]: https://vimeo.com/781559305
[Lilypond]: https://lilypond.org/
