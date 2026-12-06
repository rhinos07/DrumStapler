# DrumStapler

DrumStapler is a drum layering instrument with three sample layers, a synth layer, and per-layer effects.
Shape your own drum hits and drag them into your DAW as WAV files.
Available as VST3, Audio Unit on macOS, and a standalone app.

![DrumStapler with sample layer S1 open](docs/screenshots/s1-edit.png)

More views: [docs/screenshots](docs/screenshots/README.md).

Start with the [DrumStapler user guide](docs/USER-GUIDE.md) to install the plugin and build your first drum hit.

## Features

The mixer is at the top, the selected channel is in the middle, and the time-based editors are at the bottom.
The macros stay visible, and the right panel shows assignments or presets. The window can be scaled from
75 to 200 % using the resize corner or the gear menu.

| Area | Function |
|---|---|
| **Channel strip** (S1, S2, S3, SY) | Fader with level meter, **M**ute and **S**olo, Pan, Tune. Sample layers have a bar with a menu (**Load Sample...**, **Remove Sample**), previous and next sample in the folder, and a dice for a random sample. Drop files from Explorer or Finder on a strip. |
| **Channel name** | A click opens the channel in the middle, a second click changes between **EDIT** and **FX**. A right-click opens the channel menu. |
| **EDIT** | Samples: sample bar, start, **END** (in % of the file), velocity, reverse, key track, pan, tune, fine, **NORMALISE** (the peak of the file to 0 dB), **STEREO** (matrix, phase L and R), **WIDTH** (width, mono below) **DELAY** (left/right in samples) and **LOOP** (on/off, loop end in % of the file, repeats; the loop jumps back to the start and plays on to the end point after the last repeat, 0 = endless; an endless loop with its loop end at or before the start is silent). Synth: power, **OSC** (wave, level, drive, click) and **NOISE** (level, decay, filter, tone, resonance, colour, width), pan, tune, velocity, key track. |
| **FX** | Clip Filter (filter type, cutoff, resonance, pre/post, model, drive, mix) and the 2-band EQ of the channel. Next to EDIT and FX: the low and high cut filter of the channel, with the slope 12, 24 or 48 dB (the resonance acts only with 12 dB). With MASTER, **FX** shows the delay and room returns: low and high cut filter, one EQ band and the **PUMP** (depth, loop; **Envelope...** opens its envelope in MOD ENV), all behind the delay and the room. |
| **MOD** | Digitize of the channel: bits, rate (sample hold), noise and mix. Flanger of the channel: mode (Normal or Through-Zero), delay, depth, feedback with a negative switch, mix, retrigger, shape (sine, triangle, saw up and down, square, random steps), period or a note value with sync and triplet, start phase. Mod Shift of the channel: a ring modulator or a frequency shifter (only the upper sideband) with a sine carrier from a frequency control or a fixed MIDI note, and mix. |
| **EDIT** | Each channel has **DELAY SEND** and **ROOM SEND** under MIX AND TUNING, with post-fader routing. Delay Mix and Room Mix on MASTER are the faders of the returns. |
| **AMP / PITCH** | The envelopes of the last opened channel: **SIMPLE** (a few knobs), **SHAPE** (up to 8 points with curves and length) or **OFF** (a sample plays to its end; no pitch envelope). The synth has no OFF. |
| **NOISE** | A dedicated envelope for the synth noise on SY. **SHAPE**: up to 8 points with curves; the length is a note value of the host tempo (1/128T to 4/1T). **OFF**: the noise uses its decay, or follows the AMP shape. |
| **SCATTER** | The fixed start offset of each channel (**SYNC**: in beats of the host tempo), and **HUMANIZE**: variation per hit (time, spread, level, pitch), added to the fixed offsets. |
| **GLOBAL** | The filters of all channels in the middle; below velocity of each channel, key track for all or single layers, choke, gate (a note-off fades all sounding voices out in 50 ms), root note. |
| **MASTER** | A click on MASTER shows the master effects: drive, 3-band EQ, compressor, and **SPACE** with the delay (**SYNC** on: 22 note values of the host tempo; off: free time in ms; **MODE** Feedback: the echos fade with the feedback, or Count: 1 to 20 echos, then silence, with **SHAPE** in place of Feedback (middle: all at full level; left: the level falls, right: it rises); **WIDTH**: the echos alternate between right and left; **DEPTH** and **RATE** modulate the delay time with a free-running sine, 0.01 to 10 Hz; at most 4 s between echos), ducking, room and **IMPULSE RESPONSE** (Load, Remove, **HIGH PASS** off / 252 Hz / 813 Hz, **SPEED** half / normal / double, **START** and **END** cut the file); Export WAV. **FX ACTIVE** below the preset name shows when drive, EQ or compressor change the sound. |
| **MOD ENV** | Use **1** to **4** to select a modulation envelope. **SHAPE** with up to 8 points and curves, the length a note value of the host tempo; **OFF**: their slots stay at 0; **LOOP**: the envelope starts again after its length as long as the note plays. They restart with each note and move low cut, high cut, Clip Filter cutoff and drive, and the synth wave, drive, noise colour and tone like a macro with their running value. **Delay Pump** and **Room Pump** are the envelopes of the return pumps: the level of the return is 1 − depth · (1 − envelope); **OFF**: no pump. |
| **Macros** | Four knobs, always visible. Rename with a double-click on the name, a right-click or the small menu. **ASSIGNMENTS** at the right lists what each macro and mod envelope moves. Click a row to edit source, channel, target, depth, UNI/BI and on/off; **ADD** creates an assignment (up to 9). Each channel offers only its own targets. |
| **Presets** | Preset bar with a menu (**Save Preset...**, **Export WAV...**, **Show Preset List**), previous, next and the name. **PRESETS** at the right: choose the preset source, double-click a preset to load it, or use **Save**. |
| **Gear menu** | Sample library, legacy preset folder and window size. |
| **?** | Help for users importing legacy presets. |

Moving a control of the filter, EQ, Clip Filter or synth switches the unit on. Automation,
loading, import, macros and undo do not switch anything on. A click on a unit title switches it on or off.

Every MIDI note triggers the full stack. With all key track switches off, all notes give the same sound.

Other functions:

- **PLAY** or a click on the scope plays one hit (velocity 110) at the root note without MIDI input. It works like a key: releasing the mouse is a note-off, so with gate on the sound lasts as long as you hold the button.
- **DRAG HIT** renders the current sound and lets you drag it as a WAV file into the DAW.
- **Export WAV** writes the current sound to a WAV file (24 bit, tail trimmed at −80 dB).
- Tooltips name the function and the current value. **Shift + drag** moves a control five times more finely;
  a double-click or Alt-click sets the default value.
- Presets are `.dspreset` files in `Documents/DrumStapler/Presets`. Sub-folders (for example *Kicks*, *Snares*) appear in the preset list.
- The sample library folder is kept for all instances.
  When a project is opened on another computer and a sample path does not exist,
  DrumStapler searches the library folder for a file with the same name.
- The EQ of each layer has a gain of ±15.6 dB and a Q of 0.03 to 8 (before: ±12 dB, 0.25 to 8).
  Presets and projects keep their EQ values. Host automation of EQ gain or Q that was written with an older
  version now gives other values, because the host stores the position within the range.
- In the DAW, the parameters keep their former names, so that existing automation keeps working
  (for example *Scatter Time* is HUMANIZE Time, *Pump Duck* is Ducking).

## Stacker presets

DrumStapler can import legacy `.sk` presets and load samples and impulse responses from an existing installation.

1. On Windows, DrumStapler finds the Stacker installation in `C:\ProgramData\Sample Magic\Stacker` automatically.
   On other systems, or for another location, choose it in the gear menu with **Choose Stacker Folder...**,
   or with **Choose Stacker folder...** in PRESETS (the folder that contains `AudioFiles` and `Presets`).
2. In PRESETS, select the source **Stacker**. Double-click a preset to load it.
3. Use **Save** to keep the result as a DrumStapler preset.

The import is an **approximation**. Stacker does not document its value ranges; most of them were measured on the
original (Stacker 1.0.1), the rest are estimates:

| Converted | Not converted |
|---|---|
| Samples and impulse response (also found by file name in the library and Stacker folders) | |
| Mixer fader, mute, solo, master fader (measured; the master is limited to −36 dB) | |
| Filter on/off, low cut, high cut, resonance, slope (12, 24, 48 dB; Rez is 12 dB with resonance) | |
| 2-band EQ and Clip Filter of each layer (the first model, Tube, measured: a high pass, a static asymmetric curve per drive and a second high pass; it also acts at drive 0) | The other Clip Filter models; transients at drive 0 (Stacker keeps more of the highs) |
| Filter, EQ band 1 and pump of the delay and impulse returns (measured: the layer filter and EQ behind the delay feedback and the impulse; the pump with depth, loop and restart per note; band 2 has no effect in Stacker) | The pump with Switch off (read as off, not measured) |
| Transpose, fine tune, pan, reverse, start point, velocity, key tracking per layer; stereo tools (matrix, phase, width with mono limit and global width, sample delay); Digitize; flanger; Mod Shift; normalise (measured: the peak of the whole file to 0 dB); end point and loop (measured: back to the start, repeats, the end point is passed over while the loop runs; the loop start has no effect in Stacker) | |
| Amp and pitch envelopes with up to 8 points, curves, warp and length (the Hz mode of the pitch envelope does not change the sound in Stacker) | |
| Synth: oscillator and noise on/off, transpose, waveform (also the mixed positions), oscillator level, drive, click, noise level, filter type (also off), frequency and resonance, noise colour and width, own noise envelope | |
| Macros: names, values and editable assignments to supported targets; mod envelopes 1-4 (measured: curves, length, start, holding the last level, LOOP, BI) on filters, Clip Filter, synth and the pan of sample layers (measured: the sum moves the pan, clamped to hard left and right) | Random per note, other modulation targets |
| Scatter positions (as time offsets; with tempo sync as offsets in beats: measured 0.5, 2 and 4 beats, between them estimated); global length (measured: it stretches the amp envelopes of the switched channels by 0.1 to 10, the pitch envelope stops early) and global tune (measured: whole semitones, ±12) | |
| Send levels per channel (measured curve), the return faders as Delay Mix and Room Mix (measured: the curve of the channel faders); delay time with and without Sync (measured), feedback from Length and the echo count mode with its shape (measured: a level ramp over the echoes), width (measured), the modulation of the delay time (measured: a sine upwards from the set time, swing 62.5 ms x depth in Fade and 25 ms x depth in Count, 0.01 to 10 Hz, free running from the start of the plugin, again in each pass; Triplet or Dotted off plays a triplet or dotted note value as the straight one; a time of 0 gives an echo after 4 s, measured), low pass, impulse size and damping (approximate); the impulse file sample by sample without rate conversion or normalising (a preset without an impulse file has the room off, measured), its high pass, tune, start and end (measured) | Macros on delay width, modulation and EQ, impulse reverse and width |

Measured and converted: frequency and resonance of the low and high cut (the resonance acts only with the type
Rez), the filter slope (24 and 48 dB are two and four Butterworth stages), EQ frequency, gain and Q (also the
form of the shelves), channel and
master fader, scatter range, macro sources and the amount of tune macros, noise filter type, frequency and resonance (the tone control
has the full range of Stacker, 20 Hz to 22 kHz), noise colour (sample and hold) and width, the noise envelope (length in beats of the host tempo; it replaces the amp
envelope for the noise), envelope warp and
curves, amp levels (the synth oscillator drops twice as many dB as a sample layer), the pitch envelopes of the sample layers (±36 semitones) and of the synth, the velocity curve, the gate (every note-off fades all sounding voices out in 50 ms; the amp envelope stops and goes to 0;
delay, impulse and flanger ring on), the synth waveform (odd harmonics: a triangle series left of the centre, a square series
right of it; the control sets their number, from 1 at the centre to 255 at the ends),
macros on the low and high cut, EQ gain and frequency, synth drive and click, noise tone, colour and width, the Clip Filter,
Digitize bits, rate and mix, the sample start (it moves along the rest of the way to the end or the beginning), the synth waveform (it adds or removes harmonics), flanger delay, depth, feedback and mix, and delay time and length
(all slots on a target are added, then limited), the drive of the synth (it acts only while the amp envelope is high; the noise
does not go through it), the oscillator and noise levels of the synth, the order of noise colour, filter and width, and
the order of the effects on a layer (amp envelope, Digitize, Clip Filter, EQ, low and high cut, then the stereo tools: matrix,
phase, width with mono limit, sample delay, pan), the stereo tools themselves and pan (a linear balance, 0 dB on both
sides in the centre; macros and mod envelopes add to it), and the flanger (delay, depth, period, sync, feedback, shapes, through-zero mode, start and
running of the movement, the curves of delay and depth, feedback up to 1, linear mix), and Mod Shift (carrier frequency from the control or a fixed note, sine carrier running free from the start of processing and one
sample ahead of the other free-running oscillators, ring and shift modes, its phase network, linear mix, its place after the flanger), and Digitize (bit grid, hold lengths at 48 and 44.1 kHz,
the noise and the level it follows, mix). The oscillator level is kept with
the imported sound; it has no control. Still estimated: the Digitize hold
lengths at other sample rates and whether its noise is the same on both sides, the Clip Filter models other than Tube,
click, the delay return, the curve of the Clip Filter cutoff, macros on other targets, the order of filter and pump on a return, and
the timing of a looping pump (Stacker repeats it about 5 samples later per period at 48 kHz). A preset without notes can also sound different
from Stacker.

Every sound uses the measured curves of Stacker, imported or not: the amp envelope fades as in the original and
ends at its last point, the pitch envelope of a sample layer runs straight in playback speed, and the pitch envelope
of the synth sets the frequency directly. Velocity, the synth drive and levels, and the macros work as measured. Sounds saved with an older version of DrumStapler load, but can sound different.

After an import, the line below the preset name shows the import status: `Stacker import · N notes`, or
`Stacker import · approximate` without notes. A click lists the notes by channel, each as *not converted*,
*approximated* or *missing file*; a click on a note opens its channel (or MASTER for the delay and the impulse).
Master effects and HUMANIZE are off after an import. The notes are not saved with a preset or a project.
Compare the result with Stacker by ear and adjust it.

## Download

Download the ZIP for your system from [GitHub Releases](https://github.com/rhinos07/DrumStapler/releases).
Each push to `main` also builds the plugin for Windows, macOS and Linux.
Open the **Actions** tab, select the latest *Build* run, and download the ZIP file for your system
from *Artifacts*. Tags such as `v0.9.0-beta.1` publish a pre-release after all three builds and tests pass.

## Installation

### Windows
1. Unpack `DrumStapler-Windows.zip`.
2. Copy `DrumStapler.vst3` to `C:\Program Files\Common Files\VST3\`.
3. Rescan the plugins in your DAW.

### macOS
1. Unpack `DrumStapler-macOS.zip`.
2. Copy `DrumStapler.vst3` to `~/Library/Audio/Plug-Ins/VST3/` and `DrumStapler.component` to `~/Library/Audio/Plug-Ins/Components/`.
3. The plugin is not notarized. Remove the quarantine flag in Terminal:
   ```
   xattr -dr com.apple.quarantine ~/Library/Audio/Plug-Ins/VST3/DrumStapler.vst3
   xattr -dr com.apple.quarantine ~/Library/Audio/Plug-Ins/Components/DrumStapler.component
   ```
4. Rescan the plugins in your DAW. For Logic, you can check the AU with `auval -v aumu Dstp Crst`.

### Linux
1. Unpack `DrumStapler-Linux.zip`.
2. Copy `DrumStapler.vst3` to `~/.vst3/`.
3. Rescan the plugins in your DAW (for example Reaper or Bitwig).

## Building from source

Requirements: CMake 3.22 or later, a C++17 compiler (Visual Studio 2022, Xcode, or GCC/Clang), Git.
JUCE 8.0.9 is downloaded during the configure step.

```
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release
```

On Linux, install the JUCE dependencies first (see `.github/workflows/build.yml`).

To use a local JUCE checkout, add `-DJUCE_DIR=/path/to/JUCE`.

### Tests

The target `DrumStaplerTest` is a headless test program. It creates test samples and an impulse response,
plays notes through the full chain, checks the state and preset round trip, the offline render and the
user interface, and writes screenshots of the editor:

```
build/DrumStaplerTest_artefacts/Release/DrumStaplerTest test-output
```

With a Stacker installation, `--scan <Stacker folder> <csv>` imports and renders every preset, and
`--render <Stacker folder> <list> <folder> [--no-wav]` renders a list of presets repeatably to compare versions.
`--docs-screenshots <folder>` writes the screenshots of `docs/screenshots` (test tones and an example import only).
The tests and the scan change the saved DrumStapler folders; keep a copy of the settings file if you need them.

For a strict factory-preset check, run the scan wrapper with Python 3.10 or later:

```bash
python3 Tests/scan_stacker.py build/DrumStaplerTest_artefacts/Release/DrumStaplerTest \
  "/path/to/Stacker" scan.csv --expect 1219 --baseline previous-scan.csv
```

Omit `--baseline` for the first run. The wrapper exits with an error for an empty scan, a wrong preset
count, failed imports, missing files, non-finite output, or a peak below −40 dB. The optional baseline
comparison reports added and removed presets, changed import notes and peak or RMS changes of at least
3 dB by default. Review level differences by ear, since some presets contain randomized noise.
Keep the scan reports local if they contain private preset or sample names.

## Project structure

| File | Content |
|---|---|
| `Source/Parameters.*` | Parameter IDs and ranges |
| `Source/SampleData.*` | Sample loading and folder listing |
| `Source/DrumVoice.*` | One voice: 3 sample layers and the synth layer |
| `Source/FxChain.*` | Drive, EQ, compressor, delay, room / convolution, the return channels (filter, EQ, pump), output |
| `Source/PluginProcessor.*` | Voice handling, MIDI, scatter, state, presets, offline render |
| `Source/StackerImport.cpp`, `Source/StackerCalibration.h` | Import of Stacker presets and its value conversions |
| `Source/Envelope.h`, `Source/Modulation.h`, `Source/LayerFx.*` | Envelopes, macros, insert effects of a layer |
| `Source/EditorViewState.h` | What the window shows (channel, EDIT or FX, tab, right panel, size); not saved |
| `Source/PluginEditor.*`, `Source/ChannelPages.*`, `Source/EnvelopeEditor.*`, `Source/MacroPage.*` | User interface |
| `Source/UnitInput.*`, `Source/IconButton.*`, `Source/Theme.h` | Controls that switch their unit on, symbols, colours and sizes |
| `Resources/` | Logo and app icon, the factory samples with their generator script, the factory presets and the licence of the factory content |
| `Tests/RenderTest.cpp` | Headless tests |

## Licence

Copyright (C) 2026 the DrumStapler contributors (https://github.com/rhinos07/DrumStapler)

DrumStapler is free software: you can redistribute it and/or modify it under the terms of the
GNU Affero General Public License as published by the Free Software Foundation, version 3
(AGPLv3). It comes without any warranty. The full text is in [`LICENSE`](LICENSE).

Factory content and your sounds: the four factory samples (`Resources/*.wav`) and the six factory presets
(`Resources/factory_presets.xml`) are dedicated to the public domain under
[CC0 1.0](https://creativecommons.org/publicdomain/zero/1.0/), see
[`Resources/LICENSE-factory-content.md`](Resources/LICENSE-factory-content.md). The AGPLv3 covers the program, not the
audio you make with it: use what you play, render or export, including sounds made from the factory content, in your
own work without restriction and without attribution.

Third-party parts:

- [JUCE](https://juce.com) 8, used under the AGPLv3 (JUCE is also available under a commercial licence).
- The VST3 SDK by Steinberg Media Technologies (version 3.7.12, bundled with JUCE 8.0.9), used under the GPLv3.
  VST is a registered trademark of Steinberg Media Technologies GmbH.

DrumStapler can import Stacker presets (`.sk`). It is not affiliated with or endorsed by Sample Magic.
No Stacker presets, samples or other Stacker content are part of this repository.
