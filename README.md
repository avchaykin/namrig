# NamRig

Play guitar through [Neural Amp Modeler](https://www.neuralampmodeler.com) (NAM) captures and VST3/AU plugins, on macOS and Windows.
Blocks on a canvas are joined by cables: in a line, split into parallel paths, mixed again, or sent to different outputs.

![Two amplifiers side by side, mixed into one output](docs/images/two-amps.png)

**What do you want to do?**

- [Install it and play the first note](#install-it-and-play-the-first-note)
- [Play through one amplifier](#play-through-one-amplifier)
- [Blend two amplifiers](#blend-two-amplifiers)
- [Send amplifiers to different outputs](#send-amplifiers-to-different-outputs)
- [Build a pedalboard](#build-a-pedalboard)
- [Switch sounds, guitars or outputs while playing](#switch-sounds-guitars-or-outputs-while-playing)
- [Record what you play](#record-what-you-play)
- [Keep a large rig clear](#keep-a-large-rig-clear)
- [Get low latency](#get-low-latency)
- [Look something up: blocks, cables, shortcuts](#reference) · [Solve a problem](#if-something-goes-wrong) · [Build it from source](docs/building.md)

In this text, `cmd` is `ctrl` on Windows.

## Install it and play the first note

1. **Download** `NamRig-macOS.zip` or `NamRig-Windows.zip` from the [releases](../../releases) and unpack it.
   The apps are not signed with a paid certificate, so the system warns at the first start:
   - macOS 12 or later (Apple Silicon and Intel): try to open it, then choose `Open Anyway` in System Settings > Privacy & Security.
   - Windows 10 or 11 (64 bit): choose `More info` > `Run anyway`.
2. **Allow microphone access.** The system treats every audio input as a microphone.
3. **Choose your audio interface** as input and output in `settings` (top right), with a buffer of 64 or 128, or the smallest offered.
   On Windows, first choose the driver: `ASIO` if your interface has one, otherwise `Windows Audio (Low Latency Mode)`.
4. **Add your captures:** `models` > `+ add folder`, then choose the folders that contain your `.nam` files. Subfolders are included.
5. **Load one** with a double-click.
6. **Press `muted`** to start playing. The first start is silent on purpose.

![Settings: audio input and output, sample rate, buffer, colours and cables](docs/images/settings.png)

## Play through one amplifier

![Input, NAM block and output in a line](docs/images/one-amp.png)

This is what a new rig looks like: `File > New rig: one amp`.

- **Try captures quickly:** the arrows in the NAM block step through the folder.
- **Choose your input:** the Input block says which channel your guitar is on.
- **Add a cabinet:** if the capture is of an amplifier alone, double-click a `.wav` impulse response. It becomes a Cab block after the selected one.
- **Add a plugin:** open the `plugins` tab, scan once, and double-click an effect. `Open editor` shows its window.
- **Put something in between:** drop it on a cable, or right-click the cable.

## Blend two amplifiers

`File > New rig: two amps mixed` gives you the rig in the first picture.

- **Split** copies the signal to both amplifiers. It can also separate left and right, or lows and highs.
- **Mix** sets level and pan of each path. If the sound is thin, try `Invert phase` on one of them.
- Parallel paths stay in time, even if one contains plugins with latency.

## Send amplifiers to different outputs

![One amplifier on the left output, the other on the right](docs/images/left-right.png)

`File > New rig: two amps, left and right` puts one amplifier on each side.

- **Left or right only:** connect to the `L` or `R` port of an Output block. The port in the middle is stereo.
- **More outputs of the same interface:** add another Output block and choose its channels, for example 3 and 4.
- **A second device,** such as headphones next to the interface: choose it in the Output block. It plays about 25 ms later
  than the main one. This isn't possible with ASIO.

## Build a pedalboard

![A pedalboard with a noise gate, an amplifier and a cabinet](docs/images/pedalboard.png)

A **Pedalboard** (in `blocks`) holds any number of effects: captures, cabinets, the noise gate and plugins.

| To do this | Do that |
|---|---|
| Add an effect before, between or after others | Press `+` at that place, or drop it there from the left column |
| Change an effect | `…` in its title |
| Move it | `←` `→` in its title, or drag the title |
| Switch one on or off | The large `ON` / `OFF` switch below it (to its right in a column) |
| Switch all of them off | `●` in the title of the board |
| Remove it | `×` in its title |
| Use a column instead of a row | The arrow in the title of the board |

## Switch sounds, guitars or outputs while playing

![An input switch with keys 1 to 4 and an output switch with keys 5 to 8](docs/images/switches.png)

**Input switch** plays one of four inputs, **Output switch** sends to one of four outputs, without clicks.

- **Two guitars:** connect two Input blocks to an Input switch.
- **Two amplifiers:** put an Output switch before them and connect both to one output.
- **Speakers or headphones:** connect an Output switch to two Output blocks.

Each switch has its own keys, shown on it: `1`-`4` for the first, `5`-`8` for the second, then `A`-`D`, `E`-`H` and so on.
A switch keeps its keys when others are removed.

## Record what you play

![A recorder between the amplifier and the output](docs/images/recorder.png)

A **Recorder** (in `blocks`) records the sound that passes through it. Put it before the output to record everything,
or behind one amplifier to record only that one. It doesn't change the sound, and it also works at the end of a cable.

1. Press `REC`, play, and press `STOP`.
2. Press `save mp3`. The file is named after the date and time at which the recording began, such as `2027-01-01 18-30-05.mp3`.

- **What did I play through?** The description (comment) of the MP3 lists the blocks that the sound went through, in order:
  captures, plugins and their settings. If you changed something while recording, it contains both versions.
  Of plugins, it lists the settings that differ from their defaults.
- **Trim silence** leaves out the silence at the beginning and the end, when you save. `Below` sets what counts as silence:
  raise it if hum is kept, lower it if soft notes are cut off. You can change it and save again.
- **Where are the files?** In `NamRig` in your Music folder. Click the folder's name to choose another one, `show` to open it.
- **Nothing gets lost:** while you play, the recording is written to a `.wav` file in the same folder. It stays there
  until the take is saved as an MP3 and you record the next one, or you press `delete`.

MP3s have 256 kbit/s. If a recording is too loud for an MP3, all of it is made softer instead of distorting.

## Keep a large rig clear

![The same rig with some blocks made small, black on white](docs/images/compact.png)

- **Make a block small:** double-click its title. Only its name and ports remain.
- **Move around:** scroll to zoom, drag the background to move. The canvas has no edges.
- **Tidy up:** `cmd L` arranges the blocks, `cmd 0` shows everything.
- **On a standard (not Retina) display:** `settings` > `lines` > `bold` draws thicker lines and larger icons.
- **Change the colours:** `settings` > `colours` has white on black, black on white, Monokai, Twilight, Dracula, Nord and Gruvbox.
  `cmd I` switches to black on white and back.
- **Change the cables:** `cmd B` for straight or bent ones. Sound can travel along the cables
  as [waves or circles](#cables).

![A pedalboard with bold lines and large icons](docs/images/bold.png)

Monokai, Twilight and Dracula:

![Monokai](docs/images/monokai.png)
![Twilight](docs/images/twilight.png)
![Dracula](docs/images/dracula.png)

## Get low latency

- Use **one device** for input and output, and the smallest buffer that plays without crackling. The latency is shown at the top.
- On Windows, choose the `ASIO` driver in `settings` if your interface has one, otherwise `Windows Audio (Low Latency Mode)`.
- Captures are made for one sample rate, nearly always 48 kHz. Other rates work, with a little extra latency.

## Reference

### Blocks

| Block | What it does |
|---|---|
| Input, Output | Channels of your audio devices, with a level. Output has a limiter that protects ears and speakers |
| NAM | Plays a `.nam` capture |
| Cab | Loads a `.wav` impulse response, with low and high cut |
| Noise gate | Silences hum between notes |
| Plugin | A VST3 effect, or an Audio Unit on macOS |
| Pedalboard | Any number of effects in one block |
| Split, Mix | Divide the signal into two paths, and join paths |
| Input switch, Output switch | Choose one of four paths |
| Recorder | Records, and saves as MP3 |

### Cables

| To do this | Do that |
|---|---|
| Connect | Drag from a round port to another one |
| Disconnect | Drag the cable off its input, or click it and press delete |
| Add signals together | Connect several cables to one port |

A cable carries a stereo pair. `settings` > `signal` (or the View menu) decides how cables show the sound:

| | |
|---|---|
| Travelling waves | The waveform of the real sound moves along the cable, as in an audio editor |
| Travelling circles | Dots move along the cable: the louder, the larger |
| Solid, dashed when silent | No movement |
| Not shown | Plain lines |

`settings` > `amplitude` makes waves larger: from `x1` for loud signals to `x16` for weak ones.

![Sound as circles that travel along the cables](docs/images/circles.png)

### Shortcuts

| Key | |
|---|---|
| `M` | mute |
| `1`-`4`, `5`-`8`, `A`-`D`, ... | switches |
| `cmd Z`, `shift cmd Z` | undo, redo |
| `cmd N`, `cmd O`, `cmd S` | new, open, save |
| `cmd L`, `cmd 0` | arrange, show everything |
| `cmd B`, `cmd I` | straight or bent cables, black on white and back |
| `cmd ,` | settings |
| scroll, `shift` + scroll | zoom, move |

## If something goes wrong

| Problem | Try this |
|---|---|
| No sound | Press `muted`. Check the devices in `settings` and the channels on the Input and Output blocks |
| No input signal | Allow microphone access: System Settings > Privacy & Security on macOS, privacy settings (desktop apps) on Windows |
| It says `Not connected` | Plug the interface in again, or choose another one in `settings`. NamRig mutes instead of using the built-in microphone |
| Crackling | Choose a larger buffer, or `Lite` in the NAM block if the capture offers it |
| A plugin is missing | Instruments are not listed. A plugin that crashes during the scan is skipped |
| A plugin crashes NamRig at the start | The next start leaves plugins out. Press `Load plugin` on a block to try it again |

The rig is saved continuously and restored at the next start. Settings and rigs are in `~/Library/Application Support/NamRig`
on macOS and in `%APPDATA%\NamRig` on Windows.

## Licences

NamRig is free software under the [GNU AGPLv3](LICENSE), because it uses JUCE under these terms. It comes without any
warranty. `THIRD-PARTY.txt` lists the other software in it.
