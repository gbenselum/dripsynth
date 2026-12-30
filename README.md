# drip

A small synthesizer, written in [Blood](https://blood-lang.org). It runs as an app and as a VST3 plugin.

It has two engines and one big slider that morphs between them:

- **glass** is FM: six sine operators, 32 ways to wire them, eight voices from electric piano to bells and brass.
- **velvet** is analog: saw, pulse, sub and noise into a soft four-pole filter, then a wide two-speed chorus.

Around them are 16 sounds, a 16-step pattern, an arpeggiator, chords, echo, reverb, and a drop called Drip who sings along.

## Play

The keys `a` to `'` play notes, with the sharps on the row above. `z` and `x` change octave, and the space bar starts the pattern.

## Skins

Pick one under the case. It changes how drip looks, never how it sounds, and both the app and your projects remember it.

- **plastic** is a white box with a few loud knobs. drip starts with this one.
- **dx** is dark brown with teal keys, red numbers and a green screen.
- **juno** is charcoal with red and blue strips, white sliders and bright buttons.
- **drip** is glossy, red and dripping.

## Build

```sh
./build.sh app       # out/drip.html
./build.sh plugin    # out/drip.vst3 for this computer
```

You need Blood 0.0.26. On Linux you also need a C compiler and the X11 headers, and on a Mac you need Xcode's command line tools.
`./build.sh windows` and `./build.sh mac` build those plugins from Linux; the top of the script lists what they need.

The plugin goes here:

| System | Folder | Needs |
|---|---|---|
| Windows | `C:\Program Files\Common Files\VST3` | 64-bit Intel or AMD |
| Mac | `~/Library/Audio/Plug-Ins/VST3` | macOS 15 |
| Linux | `~/.vst3` | 64-bit Intel or AMD, X11, glibc 2.34 |

The plugin is not signed by Apple. If a Mac refuses a downloaded copy, run `xattr -cr ~/Library/Audio/Plug-Ins/VST3/drip.vst3`.

## Where things are

| Folder | What it holds |
|---|---|
| `core/` | The whole synthesizer in Blood: sound, sequencer, and every pixel of the panel. `blood test` runs its tests. |
| `web/` | The page around the WebAssembly build. |
| `plugin/` | The C layer that hosts call, and one small window file per system. |

`plugin/vst3_c_api.h` is from version 3.8.1 of Steinberg's [VST3 C API](https://github.com/steinbergmedia/vst3_c_api), under the license in `plugin/vst3_c_api.LICENSE.txt`. VST is a trademark of Steinberg Media Technologies GmbH.
