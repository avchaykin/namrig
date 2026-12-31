# NamRig

Play guitar through [Neural Amp Modeler](https://www.neuralampmodeler.com) captures and VST3/AU plugins, on macOS and Windows.
Blocks on a canvas are joined by cables: in a line, split into parallel paths, mixed again, or sent to different outputs.

## Download

Get `NamRig-macOS.zip` or `NamRig-Windows.zip` from the Releases page of this repository.

The apps are not signed with a paid certificate, so the system warns at the first start:

- **macOS 12 or later** (Apple Silicon and Intel): try to open NamRig, then allow it in System Settings > Privacy & Security > `Open Anyway`.
- **Windows 10 or 11** (64 bit): choose `More info` > `Run anyway`.

## Build

### macOS


    brew install cmake ninja
    ./build.sh          # builds and installs ~/Applications/NamRig.app
    ./build.sh test     # runs the tests

The Xcode command line tools are enough. The first build downloads JUCE 9.0.7 and NeuralAmpModelerCore 0.6.2.
Build files go to `~/Library/Caches/NamRig`, outside iCloud Drive.

### Windows

Needs Windows 10 or 11, [CMake](https://cmake.org) and the "Desktop development with C++" part of Visual Studio 2022
(the free Build Tools are enough). Then, in PowerShell:

    .\build.ps1          # builds NamRig.exe
    .\build.ps1 -Test    # also runs the tests

`.github/workflows/build.yml` builds and tests both versions on GitHub; a tag such as `v1.0.0` makes a release.

On Windows, choose `ASIO` as the driver in `settings` if your interface has an ASIO driver: it has the lowest latency.
One device is then both input and output, and Output blocks can't use a second device. Without it, choose
`Windows Audio (Low Latency Mode)`. Hosted plugins are VST3 only, and `cmd` in this text is `ctrl`. Settings and rigs are
in `%APPDATA%\NamRig`. If there is no signal, allow microphone access for desktop apps in the Windows privacy settings.

## First start

1. Allow microphone access: macOS treats every audio input as a microphone.
2. Click `settings` (top right). Choose your interface as input and output, and a small buffer (64 or 128).
3. `models` > `+ add folder`: choose the folders that contain your `.nam` files. Subfolders are included.
4. Double-click a capture to load it.
5. Press `muted` to start playing. The first start is silent on purpose.

## Signal chain

| To do this | Do that |
|---|---|
| Add a block after the selected one | Double-click it in the left column |
| Put a block into a cable | Drop it on the cable, or right-click the cable |
| Connect | Drag from a round port to another one |
| Disconnect | Drag the cable off its input, or click it and press delete |
| Try captures quickly | The arrows in the NAM block step through the folder |
| Two amps at once | File > New rig: two amps mixed |
| One amp left, one amp right | File > New rig: two amps, left and right |
| Play on a second device | Add an Output block and choose its device |
| Only the left or right channel | Connect to the `L` or `R` port of the Output block. The port on top is stereo |
| Change quickly between inputs or outputs | Connect them to an Input switch or Output switch, then press the keys shown on it |
| Several effects in one block | Add a Pedalboard and press its `+` buttons |
| Make a block small | Double-click its title: only the name and the ports remain. Again to expand it |
| Open a plugin's window | `Open editor`, also in the right-click menu of the block |

A cable carries a stereo pair. Its signal travels along it as waves: the louder, the thicker. `settings` (or the View menu)
changes this to a solid line that is dashed when silent, or to plain lines. Several cables into one port are added together. Parallel paths are kept in time, even if one contains plugins with latency.

**Split** copies the signal, separates left and right, or separates lows and highs.
**Mix** has level, pan and polarity for each input.
**Pedalboard** holds any number of effects (NAM, cab IR, gate, plugins) in a row. `+` adds one before, between or after
the others, and so does dropping it from the left column. In the title of each effect, `…` changes it, `←` `→` move it, `●`
switches it off and `×` removes it; dragging the title also changes the order. The `●` of the board switches off all of them, and
the arrow beside it puts them in a row or in a column.
**Input switch** plays one of four inputs, **Output switch** sends to one of four outputs, both without clicks. The first
switch has the keys `1` to `4`, the next one `5` to `8`, then `A` to `D`, `E` to `H` and so on (without `M`). A switch keeps
its keys when others are removed. Switches also work in the middle of a chain, for example to change between two amplifiers.
**Cab IR** loads `.wav` impulse responses, for captures of an amplifier without a cabinet.

The canvas has no edges: scroll or pinch to zoom, drag the background or `shift` + scroll to move
around, and drag a block past the border to continue there.

Shortcuts: `M` mute, `1`-`4`, `5`-`8`, `A`-`D`... switches, `cmd Z` undo, `cmd L` arrange, `cmd 0` show everything, `cmd I` black on white, `cmd B` straight or bent cables, `cmd ,` settings.

## Good to know

- One device for input and output has the lowest latency. An additional output device plays about 25 ms later than the
  main one, because the two clocks have to be matched continuously.
- Captures are made for one sample rate, nearly always 48 kHz. Other rates work, with a little extra latency.
- Plugins are scanned in separate processes, so one that crashes is skipped. Instruments are not listed.
- If a plugin crashes NamRig at the start, the next start leaves plugins out and offers to load them one by one.
- The rig is saved continuously and restored at the next start.
  Files are in `~/Library/Application Support/NamRig`.

## Source

| | |
|---|---|
| `Engine` | graph, routing, undo, state |
| `Processors`, `NamProcessor`, `PluginHost` | the blocks |
| `AudioHost`, `DeviceOut` | main device, additional output devices with drift correction |
| `Library` | finds and describes captures |
| `Canvas`, `NodeView`, `Sidebar`, `MainComponent`, `Theme` | user interface |

## Licences

NamRig is free software under the [GNU AGPLv3](LICENSE), because it uses JUCE under these terms. It comes without any
warranty. `THIRD-PARTY.txt` lists the other software in it.
