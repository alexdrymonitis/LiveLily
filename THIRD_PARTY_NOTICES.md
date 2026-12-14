# Third-party notices

LiveLily is licensed under the GNU General Public License, version 3 (see `LICENSE`). It is built with the software
and fonts below, under their own licences, which are compatible with it. A binary distribution of LiveLily (e.g. an
app bundle or an installer) should include this file, and the licence files of the fonts in `resources/fonts`.

## libvterm

The terminal emulator of the terminal panes (`:vert term`, `:horz term`). Fetched by CMake when LiveLily is built
(see `CMakeLists.txt`), from https://github.com/neovim/libvterm, and linked into LiveLily.

```
The MIT License

Copyright (c) 2008 Paul Evans <leonerd@leonerd.org.uk>

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in
all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
THE SOFTWARE.
```

## JUCE

The windows, graphics, audio, and MIDI of LiveLily. Fetched by CMake when LiveLily is built (version 8), from
https://github.com/juce-framework/JUCE, and linked into LiveLily. Copyright Raw Material Software Limited.

The JUCE Framework modules are dual-licensed under the GNU Affero General Public License, version 3
(https://www.gnu.org/licenses/agpl-3.0.html), and the commercial JUCE licence. LiveLily uses them under the AGPLv3,
which section 13 of the GPLv3 allows to be combined with LiveLily; the parts of JUCE stay under the AGPLv3.
The licence of JUCE and of its own dependencies is in `LICENSE.md` of its repository.

## FluidSynth

The SoundFont synthesizer of LiveLily, linked from the system's library when LiveLily is built.
Licensed under the GNU Lesser General Public License, version 2.1 or later (https://www.fluidsynth.org).

## pyo and Python

Optional (built unless `-DLIVELILY_PYO=OFF`): the Python panes and the audio of pyo, linked from the system's Python
and the pyo installed in it. pyo is licensed under the GNU Lesser General Public License, version 3
(https://github.com/belangeo/pyo), and Python under the Python Software Foundation License (https://www.python.org).

## Fonts

In `resources/fonts`, each with its licence file next to it (see `resources/fonts/README.md`):

| Font | Used for | Licence |
| --- | --- | --- |
| Bravura (Steinberg Media Technologies GmbH) | the notation of the score | SIL Open Font License 1.1 (`Bravura-LICENSE.txt`) |
| Liberation Serif 2.1.5 (Red Hat, Inc., Google Corporation) | the names of instruments and the tempo in the score | SIL Open Font License 1.1 (`LiberationSerif-LICENSE.txt`) |
| Droid Sans Mono (The Android Open Source Project) | the editor | Apache License 2.0 (`DroidSansMono-LICENSE.txt`) |
