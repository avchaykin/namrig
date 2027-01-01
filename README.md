# NamRig

**English** · [Русский](README.ru.md)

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
- [Play along with yourself: the looper](#play-along-with-yourself-the-looper)
- [Play software instruments from a keyboard](#play-software-instruments-from-a-keyboard)
- [See your sound](#see-your-sound)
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
- **The last five recordings** are listed in the block. Click one to hear it through your Output block, and again to stop it.
  It also stops when you press `mute`, mute the Output block or close NamRig.
  `to mp3` converts a `.wav` with the `Trim silence` setting of the block, and moves the `.wav` to the trash. `show` opens the folder of an MP3.
- **Nothing gets lost:** while you play, the recording is written to a `.wav` file in the same folder. It goes to
  the trash when the take is saved as an MP3 and you record the next one, or when you press `delete`.

MP3s have 256 kbit/s. If a recording is too loud for an MP3, all of it is made softer instead of distorting.

## Play along with yourself: the looper

![A looper: three tracks in the first channel, one in the next two, and a recording in the last](docs/images/looper.png)

A **Looper** (in `blocks`) has one, two or four channels: `Looper 1ch`, `2ch` and `4ch`. Usually it goes behind the
amplifier, before the output.

1. Press `rec` and play. Press `end`: the loop plays from now on.
2. Press `dub` to play on top of it, and `end` when you are done. Or record in the next channel.
3. `stop` and `clear` are for one channel, `stop all` is for all of them.

- **Record again in the same channel:** the menu at the right says what happens.
  - `overdub` adds what you play to the loop, and `overwrite` replaces that part of it. Both use the lowest track of the channel.
  - `overtrack` makes a new track with a waveform of its own. All tracks of a channel play together. If you play longer
    than the loop, the new track becomes two or more rounds long; where you played nothing, it is silent.
- **Move a track:** drag its waveform to another channel, where it goes on in time, with the level and the output of that
  channel. Drag it within its channel to bring it to the bottom. `×` removes it. There is room for 16 tracks.
- **See where you are:** while you record, lines show the bars and ticks the beats, and `bar 2.3` means bar 2, beat 3.
- **See where it will end:** with `snap`, two small triangles mark the beat where the recording stops if you press `end` now.
  What is dark behind them will be cut off. After you press `end`, `end 3.1` means: it goes on until bar 3, beat 1.
- **Compare channels:** as soon as two channels are used, coloured stripes lie behind the waveforms, one for each bar.
  The same colour sounds at the same time in all channels. If the first loop doesn't consist of whole beats, a stripe is a quarter of it.
- **Choose where your guitar is heard:** click the number of a channel. What you play goes live through the output of
  that channel. With `live`, you can switch this off, or let each input go through its own channel.
- **Stay on the beat:** set `snap` to beats or bars. Recordings then begin and end at the nearest beat. If you press
  too late, what was played after the beat is cut off; if you press too early, the recording goes on until the beat.
  A recording is at least one beat or bar long.
- **Take your time before it starts:** with `start`, some bars are counted before the recording: 1, 2 or 4, as clicks, and the
  looper shows how many beats are left. Then play on the next beat. Press the same button again to cancel (it says `end` during the count). This is for a channel that
  is silent. If its loops are stopped, they start together with the recording. Loops are then always whole beats long.
- **Play to a click:** set the tempo at the top, and turn on the click with the button next to `snap`. Below it you choose
  when it starts, and how loud it is.
  With a click, loops are always whole beats long, even if `snap` is off.
  - `from first rec`: beat 1 is the moment you press `rec`. The click stops and starts again with the loops.
  - `always`: the click is there before you record, and recordings join its beat. Set `snap`, too, so that they begin on it.
- **Another tempo?** The tempo of loops can't change afterwards. Clear all of them to use another one.
- **Hear the click only in your headphones:** connect port `C` to another Output block.
- **Separate inputs and outputs:** each channel has its own ports. A port without a cable uses the one above it,
  so one cable on each side is enough for all channels.
- **Doubled sound?** If your guitar already reaches the output another way, set `live` to `off`.
- **Keep the loops:** `save wav` writes them to the folder of your recordings. They are not part of the rig file, and are
  gone when you close NamRig; it asks before that. A layer can't be undone, so save before you try something.

What you play is placed where you heard it, so the latency of your devices doesn't shift it. A loop can last five minutes.

**With your feet:** connect a MIDI pedal board, and press `midi` in the block. Click a button, such as `rec`, then press the pedal.
Click it twice to remove the pedal. Press `midi` again to finish.
With two or four channels, a few pedals are enough for all of them: `selected rec`, `selected stop` and `selected clear` work in the
channel that is selected at that moment, and `next channel` selects the next one. These appear at the bottom after you press `midi`. The click button can have a pedal, too.
 Notes, controllers and program changes of all connected
MIDI devices work, and the rig remembers them. This is independent of MIDI input blocks.

## Play software instruments from a keyboard

![A MIDI input, a MIDI filter and a synthesizer, beside the guitar](docs/images/midi.png)

1. Open the `plugins` tab and press `scan plugins`. VST3 and AU instruments are listed below the effects.
   If you scanned with an older version, scan once more: it left out AU instruments.
2. Double-click an **instrument**. It is connected to your Output block. `Open editor` shows its window.
3. Double-click **MIDI input** (in `blocks`). It is connected to the instrument. Play.

Everything that works for the sound of a guitar works behind an instrument, too: captures, effects, mixers, the looper and the recorder.

- **MIDI has its own cables:** double lines between square ports. Sound runs between round ones. Each message is a pulse on the cable, except the release of a key and the clock.
- **Choose what you hear:** a MIDI input listens to all devices, or to the one you choose, on all channels or on one.
  For a second keyboard, add another MIDI input.
- **Layers:** connect one MIDI input to several instruments. Several inputs can also play the same instrument.
- **Filter:** a **MIDI filter** lets through only what is ticked. Double-click it in `blocks`, and it goes between the input and the instrument.

| Switch | What it lets through |
|---|---|
| Notes | Keys and pads |
| Pedals | Sustain, sostenuto, soft and hold 2 (cc 64, 66, 67, 69) |
| Pitch bend, Mod wheel | The two wheels. The second one includes breath (cc 1, 2) |
| Aftertouch | Pressure on keys that are held |
| Volume, pan | Volume, expression, foot controller, balance and pan (cc 7, 11, 4, 8, 10) |
| Sound | Filter, envelope, vibrato, portamento and effects (cc 5, 65, 68, 70-79, 84, 91-95) |
| Other cc | All other controllers |
| Program | Program change and bank select (cc 0, 32) |
| Transport | Start, stop, continue, clock and song position |

Keys that are held are released when you switch something off, pull out a cable or unplug the keyboard, so no note goes on forever.
System exclusive messages are not passed on. Of an instrument with many outputs, only the first one is heard.

## See your sound

![The spectrum of a guitar: now at the top, and the last seconds below](docs/images/spectrum.png)

A **Spectrum** block (in `blocks`) shows the sound that passes through it, from 20 Hz to 20 kHz, and doesn't change it.

- **Spectrum** is this moment. The thin line stays at the peaks for a while.
- **Spectrogram** is the last seconds, with the newest at the top: the brighter (or darker, in light colours), the louder.
- **Ridges** draws the spectrogram as lines, one behind the other, like the cover of Joy Division's "Unknown Pleasures":
  the newest line is at the top, and the louder a frequency, the higher its peak. It works in all colours.
- **Colours of the spectrogram:** choose them next to `Floor`: those of the app, magma, fire, viridis, ice, rainbow or grey.
- **Read a frequency:** point at it. Otherwise the loudest one is shown, with the name of its note.
- `fast` follows quick notes, `fine pitch` tells low notes apart. `Freeze` stops the picture, `Floor` sets the softest sound that is shown.

![The same sound as ridges](docs/images/ridges.png)

Put one before and one behind an amplifier to see what it adds.

## Volume, mute, and one signal to many places

![One amplifier, a node, and two volume blocks, one of them muted](docs/images/node.png)

- **Volume** (in `blocks`) makes the signal louder or softer. Its button `mute` cuts it off. It also works as a pedal on a pedalboard.
  Made small with a double-click on its title, it keeps this button.
- **Node** is a small circle that copies its input to any number of cables. Drag from its right side to each destination.
  Drag its middle to move it, and press delete to remove it.

## Keep a large rig clear

![The same rig with some blocks made small, black on white](docs/images/compact.png)

- **Make a block small:** double-click its title. Only its name and ports remain. A small switch keeps its four buttons, as squares beside the ports.
- **Copy a block:** `cmd C` and `cmd V`, or the menu of the right mouse button. The copy has the same settings, and a pedalboard
  brings its pedals. With a pedalboard or a pedal selected, a copied effect goes onto the board. You can also paste into another rig.
  Cables and recorded loops are not copied.
- **Move around:** scroll to zoom, drag the background to move. The canvas has no edges.
- **Tidy up:** `cmd L` arranges the blocks, `cmd 0` shows everything.
- **On a standard (not Retina) display:** the `lines` slider in `settings` makes lines thicker, and icons and ports larger. Try 2 px.
- **Change the colours:** `settings` > `colours` has white on black, Monokai, Twilight, Dracula, Nord, Gruvbox and Tokyo Night, the vivid
  Synthwave, Cyberpunk, Neon, Sunset and Jungle, and a light version of each. `cmd I` switches between dark and light.
- **Change the cables:** `cmd B` for straight or bent ones. Sound can travel along the cables
  as [waves or circles](#cables).

![A pedalboard with lines of 2 px and large icons](docs/images/bold.png)

Monokai, Twilight and Dracula, then the light versions of Monokai, Dracula and Gruvbox:

![Monokai](docs/images/monokai.png)
![Twilight](docs/images/twilight.png)
![Dracula](docs/images/dracula.png)
![Monokai light](docs/images/monokai-light.png)
![Dracula light](docs/images/dracula-light.png)
![Gruvbox light](docs/images/gruvbox-light.png)

Synthwave, Sunset, Neon, and the light version of Cyberpunk:

![Synthwave](docs/images/synthwave.png)
![Sunset](docs/images/sunset.png)
![Neon](docs/images/neon.png)
![Cyberpunk light](docs/images/cyberpunk-light.png)

- **What does this do?** Point at it: for most controls, the line at the bottom of the window says what they do. There are no pop-up tips.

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
| Volume | Changes the level, or mutes |
| Plugin | A VST3 effect, or an Audio Unit on macOS |
| Instrument | A VST3 or AU instrument, played by MIDI |
| MIDI input | Receives from a keyboard, pads or pedals |
| MIDI filter | Lets through notes, pedals, other controllers or transport, as you choose |
| Pedalboard | Any number of effects in one block |
| Node | Copies one signal to any number of cables |
| Split, Mix | Divide the signal into two paths, and join paths |
| Input switch, Output switch | Choose one of four paths |
| Recorder | Records, and saves as MP3 |
| Looper | One, two or four channels with loops, with a click and MIDI control |
| Spectrum | Shows the frequencies in the sound |

### Cables

| To do this | Do that |
|---|---|
| Connect | Drag from a port to another one: round ones are for sound, square ones for MIDI |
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
| `cmd X`, `cmd C`, `cmd V` | cut, copy, paste the selected block |
| `cmd N`, `cmd O`, `cmd S` | new, open, save |
| `cmd L`, `cmd 0` | arrange, show everything |
| `cmd B`, `cmd I` | straight or bent cables, dark or light colours |
| `cmd ,` | settings |
| scroll, `shift` + scroll | zoom, move |

## If something goes wrong

| Problem | Try this |
|---|---|
| No sound | Press `muted`. Check the devices in `settings` and the channels on the Input and Output blocks |
| No input signal | Allow microphone access: System Settings > Privacy & Security on macOS, privacy settings (desktop apps) on Windows |
| It says `Not connected` | Plug the interface in again, or choose another one in `settings`. NamRig mutes instead of using the built-in microphone |
| The looper ignores a pedal | Press `midi` in the block: it says if no device is connected. Pedals must send a note, a program change, or a controller value of 64 or more |
| Loops sound a little late or early | Check the latency in `settings`. Some devices report a wrong one |
| Crackling | Choose a larger buffer, or `Lite` in the NAM block if the capture offers it |
| A plugin is missing | Scan again: new plugins are found only then. A plugin that crashes during the scan is skipped. MIDI effects are not listed |
| An instrument is silent | Is a MIDI input connected to it? The block shows what it hears. If nothing appears there, check its device and channel. On Windows, another program may be using the keyboard: close it. If notes appear, see whether the instrument has a sound loaded |
| A plugin crashes NamRig at the start | The next start leaves plugins out. Press `Load plugin` on a block to try it again |

The rig is saved continuously and restored at the next start. Settings and rigs are in `~/Library/Application Support/NamRig`
on macOS and in `%APPDATA%\NamRig` on Windows.

## Licences

NamRig is free software under the [GNU AGPLv3](LICENSE), because it uses JUCE under these terms. It comes without any
warranty. `THIRD-PARTY.txt` lists the other software in it.
