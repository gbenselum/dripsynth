<h1 align="center">drip</h1>

<p align="center"><b>A small synthesizer with two big engines and a drop who sings along.</b><br>
557 sounds · a drum machine with 12 kits · 4 skins · MIDI · an app and a VST3 plugin, written in <a href="https://blood-lang.org">Blood</a></p>

<p align="center"><a href="https://github.com/jondot/dripsynth/raw/main/media/drip.mp4"><img src="media/drip.webp" width="800" alt="drip playing a tune in its four skins, then opening its library of sounds"></a></p>

<p align="center"><b><a href="https://github.com/jondot/dripsynth/raw/main/media/drip.mp4">▶ Get the video with sound</a></b> (35 seconds, 6 MB)<br>
Every sound in the song is drip: 15 of them, mixed together.</p>

<p align="center"><b><a href="https://github.com/jondot/dripsynth/releases/latest">⬇ Download drip</a></b><br>
<a href="https://github.com/jondot/dripsynth/releases/latest/download/drip.html">App</a> (any computer, opens in a browser) · VST3 plugin for
<a href="https://github.com/jondot/dripsynth/releases/latest/download/drip-windows.zip">Windows</a>,
<a href="https://github.com/jondot/dripsynth/releases/latest/download/drip-mac.zip">Mac</a> and
<a href="https://github.com/jondot/dripsynth/releases/latest/download/drip-linux.zip">Linux</a></p>

It has two engines and one big slider that morphs between them:

- **glass** is FM: six sine operators, 32 ways to wire them, eight voices from electric piano to bells and brass.
- **velvet** is analog: saw, pulse, sub and noise into a soft four-pole filter, then a wide two-speed chorus.

Around them are a sequencer, an arpeggiator, chords, echo and reverb. What you see first stays small and simple, and everything deeper is behind two buttons: **advanced** under the case, and the small arrows at the end of the pattern.

## Listen

One sound from each bank, straight out of one drip. Press a picture to download its clip (under 1 MB each).

<table>
<tr>
<td align="center" width="25%"><a href="https://github.com/jondot/dripsynth/raw/main/media/drip-bank.mp4"><img src="media/drip-bank.jpg" alt="Clip of drip: rainy arcade, and the big slider"></a><br><b>drip</b><br>rainy arcade, and the big slider</td>
<td align="center" width="25%"><a href="https://github.com/jondot/dripsynth/raw/main/media/fm-83.mp4"><img src="media/fm-83.jpg" alt="Clip of fm 83: e.piano 1"></a><br><b>fm 83</b><br>e.piano 1</td>
<td align="center" width="25%"><a href="https://github.com/jondot/dripsynth/raw/main/media/poly-84.mp4"><img src="media/poly-84.jpg" alt="Clip of poly 84: moving strings"></a><br><b>poly 84</b><br>moving strings</td>
<td align="center" width="25%"><a href="https://github.com/jondot/dripsynth/raw/main/media/pocket.mp4"><img src="media/pocket.jpg" alt="Clip of pocket: paperclip"></a><br><b>pocket</b><br>paperclip</td>
</tr>
<tr>
<td align="center" width="25%"><a href="https://github.com/jondot/dripsynth/raw/main/media/chip.mp4"><img src="media/chip.jpg" alt="Clip of chip: hero theme"></a><br><b>chip</b><br>hero theme</td>
<td align="center" width="25%"><a href="https://github.com/jondot/dripsynth/raw/main/media/neon.mp4"><img src="media/neon.jpg" alt="Clip of neon: neon runner"></a><br><b>neon</b><br>neon runner</td>
<td align="center" width="25%"><a href="https://github.com/jondot/dripsynth/raw/main/media/beats.mp4"><img src="media/beats.jpg" alt="Clip of beats: kit neon night"></a><br><b>beats</b><br>kit neon night</td>
<td align="center" width="25%"><a href="https://github.com/jondot/dripsynth/raw/main/media/more-fm.mp4"><img src="media/more-fm.jpg" alt="Clip of more fm: harp 1 b"></a><br><b>more fm</b><br>harp 1 b</td>
</tr>
</table>

## Install the plugin

Unpack the download and copy the whole `drip.vst3` folder here, then scan for plugins in your music program:

| System | Folder | Needs |
|---|---|---|
| Windows | `C:\Program Files\Common Files\VST3` | Intel, AMD or ARM, 64-bit |
| Mac | `~/Library/Audio/Plug-Ins/VST3` | macOS 15, Apple silicon or Intel |
| Linux | `~/.vst3` | Intel, AMD or ARM, 64-bit, X11, glibc 2.34 (Ubuntu 22.04 or newer) |

The plugin is not signed by Apple. If a Mac refuses a downloaded copy, run `xattr -cr ~/Library/Audio/Plug-Ins/VST3/drip.vst3`.

## Play

The keys `a` to `'` play notes, with the sharps on the row above. `z` and `x` change octave, and the space bar starts the pattern.

## The library

<p align="center"><img src="media/library.jpg" width="720" alt="The library: banks along the top, kinds of sound below, and 72 sounds on a page"></p>

Press **library** under the case, or click the name on the screen, to open it. Click a sound to load it and hear it, and pick a bank or a kind of sound at the top. **more knobs** holds the settings that have no knob on the panel, such as wave shape, trills, pitch bends and bit crushing.

| Bank | Sounds | What is in it |
|---|---|---|
| **drip** | 16 | drip's own, each with a pattern |
| **fm 83** | 128 | The factory sounds of the best-known FM keyboard of 1983: pianos, basses, bells, brass, effects |
| **poly 84** | 128 | The factory sounds of a much-loved polysynth of 1984: strings, pads, brass, sweeps |
| **pocket** | 48 | Small, odd and friendly, like a toy you keep in a coat |
| **chip** | 64 | Old consoles and home computers: square leads, fast arps, coins and jumps |
| **neon** | 48 | Chiptune meets synthwave: big leads, rolling basses, glitches, city pads |
| **beats** | 48 | 12 drum kits and 36 single drums and effects |
| **more fm** | 77 | Later sounds for the same FM keyboard, without those that nearly repeat one in **fm 83** |

The fm and poly sounds use the settings of the original factory sounds, and have their own voices inside drip that follow the originals: whole-number envelopes and levels for fm, and a filter, envelope and chorus with the right curves for poly. They were tuned against open source versions of both keyboards, not against the keyboards themselves. The hiss of the old hardware is left out, and sounds that would ring for ever fade after you let go.

A sound keeps its place in the list for good, so songs you save keep working.

## The sequencer

<p align="center"><img src="media/sequencer.jpg" width="720" alt="The sequencer: a grid of notes with their loudness below"></p>

Press the small arrows at the end of the pattern. Tap the grid to add a note, drag it to move it, and pull its end to make it longer. A pattern can have up to 64 steps.

The strip below sets how loud each step is. Tap its name for the chance that a step plays, repeats, and slides. **drag midi** gives you the pattern as a MIDI file: drag it into your song from the plugin, or save it from the app.

## The drum machine

<p align="center"><a href="https://github.com/jondot/dripsynth/raw/main/media/drums.mp4"><img src="media/drums.webp" width="720" alt="drip turning into a drum machine: the drop becomes a bunny, a beat plays, and hands add hits to it"></a><br>
<b><a href="https://github.com/jondot/dripsynth/raw/main/media/drums.mp4">▶ Get the clip with sound</a></b></p>

Press **drums** under the case. The whole panel turns into a drum machine, and the drop turns into a bunny. **synth** brings the drop back, and each side keeps what you made.

- **Pads.** Play them with the mouse or the keys `z x c v`, `a s d f` and `q w e r`. The last pad, `r`, picks a roll: then hold any pad and it repeats in time.
- **Grid.** Eleven drums, sixteen steps. Click for a hit, or drag to paint a row. **m** and **s** mute a drum or play it alone.
- **Step keys.** The big keys at the bottom edit the drum you picked. Choose **hit**, **repeat**, **chance** or **nudge**, then drag a key up or down.
- **Eight patterns**, `a` to `h`, or the keys `1` to `8`. Click the numbers above the grid to make one shorter. **chain** plays up to sixteen of them in a row.
- **Record.** Press the red dot, press play, and what you play is written into the grid.
- **Knobs.** Eight for the drum you picked, and seven for the whole machine: drive, squash, two for echo, room, human and volume.
- **Help.** **dice** makes up a beat, **tap** takes your tempo, **copy** and **paste** move a pattern, and **midi** gives you the beat as a file.

There are 12 kits and a set of ready beats on the screen. In the plugin the beat follows your song, and every drum can still have its own output.

## The advanced panel

Five pages, for when you want to go further.

<table>
<tr>
<td align="center" width="50%"><img src="media/operators.jpg" alt="The operators page"><br><b>operators</b><br>The whole FM voice: six operators, their envelopes and how they connect. <b>import</b> reads .syx files made for the DX7.</td>
<td align="center" width="50%"><img src="media/motion.jpg" alt="The motion page"><br><b>motion</b><br>Knobs that move by themselves. Three waves, two shapes, two macros and your playing, sent to any of 39 places.</td>
</tr>
<tr>
<td align="center" width="50%"><img src="media/effects.jpg" alt="The effects page"><br><b>effects</b><br>Drag the effects into any order. An eq, a compressor, and ducking that makes room for the beat. <b>quality</b> makes bright sounds cleaner and asks more of your computer.</td>
<td align="center" width="50%"><img src="media/playing.jpg" alt="The playing page"><br><b>playing</b><br>Pick a scale and every key fits. One finger can play a chord, spread out, strummed, or with a bass note.</td>
</tr>
</table>

The fifth page, **sounds**, is for keeping your own: save, name, search, and mark favourites, up to 256 of them. **export** and **import** share them as small `.drip` files.

Everywhere in the panel, **undo** goes back a step, and **a** and **b** hold two versions of a sound to compare.

## MIDI

<p align="center"><img src="media/settings.jpg" width="720" alt="The settings screen with an MPK mini connected, waiting for a knob to be turned"></p>

Plug in a keyboard and play. In the app, use Chrome or Edge, click the page once, and say yes when the browser asks. In a plugin, the host passes your keyboard on.

Press **settings** under the case to see what drip hears, and to choose the keyboard, channel, octave, touch, bend range and drum kit for the pads.

To give a knob another job, press a name on the right, then turn the knob. The small **x** forgets it, and **forget all** goes back to the start.

Keys, pitch bend, mod wheel, aftertouch, sustain pedal, volume and the usual knob numbers work with any keyboard. Pads on channel 10 play drums. Program changes pick sounds, and bank select picks the bank. The app can also follow a MIDI clock.

**Akai MPK mini.** drip knows the factory settings. The eight knobs are morph, cutoff, resonance, envelope, attack, release, echo and space.

- On the mk2, knob 1 and the joystick send the same number, so knob 1 is the mod wheel and knob 4 is morph.
- On the MPK mini IV, the knobs are known only for its DAW program. If they do nothing, teach them.
- A plugin can't see the name of your keyboard. Pick it once at **made for**.

**M-VAVE FM-1.** Its keys play drip. As it comes from the shop it sends only notes, so its knobs can't move anything. With the free CTL-1 or NOCT FM firmware they can, and drip knows their numbers.

Some hosts keep program changes and a few controllers to themselves.

## Make a whole song

Put one drip on each track and give each its own sound. A start: a kit from **beats**, a bass from **neon**, strings from **poly 84**, an electric piano from **fm 83**, and a lead from **chip**.

Kits put their drums where most drum machines do: 36 kick, 38 snare, 39 clap, 42 closed hat, 46 open hat, 49 crash. Keys below 35 play the kick as a bass.

The pattern plays only when you press play on drip. Arpeggios, echoes and the pattern follow the tempo of your song.

## In your music program

- **Drums on their own tracks.** The plugin has 11 extra outputs, from kick to shaker. Turn on the ones you want. Those drums then leave the main output and skip drip's effects.
- **Ducking from another track.** Send a kick to drip's side input, then choose it on the **effects** page.
- **Automation.** Every setting has a plain name, in groups.
- **Your own sounds** are shared by every project on the computer.

On Linux, opening and saving files needs `zenity` or `kdialog`.

## Skins

Pick one under the case. It changes how drip looks, never how it sounds, and both the app and your projects remember it.

- **plastic** is a white box with a few loud knobs. drip starts with this one.
- **fm 83** is dark brown with teal keys, red numbers and a green screen.
- **poly 84** is charcoal with red and blue strips, white sliders and bright buttons.
- **drip** is glossy, red and dripping.

## Build

```sh
./build.sh app       # out/drip.html
./build.sh plugin    # out/drip.vst3 for this computer
```

You need Blood 0.0.26. On Linux you also need a C compiler and the X11 headers, and on a Mac you need Xcode's command line tools.
`./build.sh windows` and `./build.sh mac` build those plugins from Linux; the top of the script lists what they need.

Every push is built and tried on Windows, Mac and Linux by `.github/workflows/build.yml`. To make a release, set the number in `VERSION`, write what changed in `CHANGELOG.md`, then press **Run workflow** under Actions with **release** ticked, or push a tag such as `v1.0.0`.

## Where things are

| Folder | What it holds |
|---|---|
| `core/` | The whole synthesizer in Blood: sound, sequencer, and every pixel of the panel. `blood test` runs its tests. |
| `media/` | The pictures and clips on this page. |
| `web/` | The page around the WebAssembly build. |
| `plugin/` | The C layer that hosts call, and one small window file per system. |

`plugin/vst3_c_api.h` is from version 3.8.1 of Steinberg's [VST3 C API](https://github.com/steinbergmedia/vst3_c_api), under the license in `plugin/vst3_c_api.LICENSE.txt`. VST is a trademark of Steinberg Media Technologies GmbH.

The fm voices come from Dexed's engine, under the Apache License 2.0. See `NOTICE` and `licenses/`. DX7 is a trademark of Yamaha. drip is not connected to Yamaha, Roland, Akai or M-VAVE.
