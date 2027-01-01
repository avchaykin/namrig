# Building NamRig

**English** · [Русский](building.ru.md)

The first build downloads JUCE 9.0.7, NeuralAmpModelerCore 0.6.2 and LAME 3.100.

## macOS

The Xcode command line tools are enough.

    brew install cmake ninja
    ./build.sh          # builds and installs ~/Applications/NamRig.app
    ./build.sh test     # runs the tests

Build files go to `~/Library/Caches/NamRig`.

## Windows

Needs Windows 10 or 11, [Git](https://git-scm.com), [CMake](https://cmake.org) and the "Desktop development with C++" part of Visual Studio 2022
(the free Build Tools are enough). In PowerShell:

    .\build.ps1          # builds NamRig.exe
    .\build.ps1 -Test    # also runs the tests

Build files go to `%LOCALAPPDATA%\NamRig\build`.

## On GitHub

`.github/workflows/build.yml` builds and tests both versions. A tag such as `v1.0.0` makes a release.

## Source

| | |
|---|---|
| `Engine` | graph, routing, undo, state |
| `Processors`, `NamProcessor`, `PluginHost` | the blocks |
| `Looper`, `MidiInputs` | the looper, and the connected MIDI devices |
| `Midi` | MIDI input and filter; what the devices send, on its way to the audio thread |
| `Recorder`, `Player` | recordings, the list of them, MP3s; playing them |
| `Spectrum`, `Displays` | the spectrum block; what it and the looper draw |
| `AudioHost`, `DeviceOut` | main device, additional output devices with drift correction |
| `DemoAudio` | simulated devices for tests and pictures |
| `Library` | finds and describes captures |
| `Canvas`, `NodeView`, `Sidebar`, `MainComponent`, `Theme` | user interface |

`docs/screenshots.sh` draws the pictures of the manual.
