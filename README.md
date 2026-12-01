# DrumStapler

DrumStapler is a drum layering instrument plugin (VST3, AU on macOS, and Standalone).
It is a replacement for the discontinued *Sample Magic Stacker* workflow: it can load the
WAV/AIFF samples and impulse responses of an existing Stacker installation.
It does not contain any Stacker code or content.

## Features

The user interface follows the Stacker layout: four channel strips (layer 1–3 and the drum synth),
a filter section, tabs for the details, and a right panel with output, hit display and presets.

| Area | Function |
|---|---|
| **Channel strip** | Fader (gain) with level meter, **M**ute and **S**olo, Pan, Tune. Sample layers: `...` load, `<` / `>` previous / next sample in the folder, `RND` random sample from the folder. Drop files from Explorer / Finder on a strip. Right-click the sample name to remove the sample. Synth strip: power and waveform. |
| **Filters** | Per channel: power, LOW (low cut / high pass) and HI (high cut / low pass) with resonance (REZ). |
| **AMP tab** | Per channel: start offset, attack, hold, decay, velocity sensitivity, time offset, reverse. |
| **PITCH tab** | Fine tune of the layers; start frequency, end frequency and pitch decay of the synth. |
| **SYNTH tab** | Noise level, decay and tone, click, drive. |
| **SCATTER tab** | Displaces the channels in time for each hit. *Time* sets the maximum offset; *Spread* blends from random (0) to an ordered roll from layer 1 to the synth (1). *Level* and *Pitch* add random variation per hit. |
| **FX tab** | Drive with dry/wet, 3-band EQ (low shelf 100 Hz, mid peak, high shelf 8 kHz), compressor with makeup gain and parallel mix. |
| **PUMP tab** | Tempo-synced delay (feedback, tone) and a room. The dry signal ducks both (*Duck*, *Duck Rel*). **Load IR** loads an impulse response for convolution; *Size* and *Damp* only apply to the built-in algorithmic room (when no IR is loaded). |
| **GLOBAL tab** | Choke (a new hit fades out the previous hits), Keytrack (pitch follows the MIDI note relative to the root note) for all layers or for single layers and the synth, root note, sample library folder. |
| **Right panel** | Output fader with meter, display of the last hit, PLAY, DRAG HIT, preset name with `<` / `>`, preset browser (double-click to load), Save, Export WAV. |

Every MIDI note triggers the full stack. With all *Keytrack* switches off, all notes give the same sound.

Other functions:

- **PLAY** plays one hit (velocity 110) at the root note without MIDI input.
- **DRAG HIT** renders the current sound and lets you drag it as a WAV file into the DAW.
- **Export WAV** writes the current sound to a WAV file (24 bit, tail trimmed at −80 dB).
- Presets are `.dspreset` files in `Documents/DrumStapler/Presets`. Sub-folders (for example *Kicks*, *Snares*) appear in the preset browser.
- The sample library folder is kept for all instances.
  When a project is opened on another computer and a sample path does not exist,
  DrumStapler searches the library folder for a file with the same name.

## Stacker presets

DrumStapler can load Sample Magic Stacker presets (`.sk`).

1. On Windows, DrumStapler finds the Stacker installation in `C:\ProgramData\Sample Magic\Stacker` automatically.
   On other systems, or for another location, set it in the GLOBAL tab with **Stacker Folder...**
   (the folder that contains `AudioFiles` and `Presets`).
2. In the preset browser, select **Stacker**. Double-click a preset to load it.
3. Use **Save** to keep the result as a DrumStapler preset.

The import is an **approximation**. Stacker does not document its value ranges, so the conversion uses estimates:

| Converted | Not converted |
|---|---|
| Samples and impulse response (also found by file name in the library and Stacker folders) | Digitize, Zero Flanger, Mod Shift and the Clip Filter option |
| Mixer fader, mute, solo, master fader (limited to 0 dB) | Stereo tools |
| Filter on/off, low cut, high cut, resonance | Filter slope |
| 2-band EQ and Clip Filter of each layer | EQ, filters and pump of the delay and impulse returns |
| Transpose, fine tune, pan, reverse, start point, velocity, key tracking per layer | Sample end point, loop mode, normalise, gate mode |
| Amp and pitch envelopes with up to 8 points, curves and length | Envelope warp; Hz mode of the pitch envelope (read as semitones) |
| Synth: oscillator and noise on/off, transpose, nearest waveform, drive, click, noise level, filter type and frequency | Mixed waveforms, oscillator level, noise colour, width, filter resonance and own envelope |
| Macros: names, values and assignments to supported targets | Other modulation sources and targets |
| Scatter positions (as time offsets) | Scatter tempo sync; global length, tune and width |
| Delay and impulse: the highest send level (used for all layers), delay time and low pass, impulse size and damping (approximate) | Send levels per layer, other delay settings, impulse high pass, tune, start, end, reverse and width |

Most conversions of values (for example frequencies, resonance, levels and tuning) are still estimates.
A preset without notes can also sound different from Stacker.

After an import, a yellow line below the preset browser shows the number of notes. Hover over it to see the details.
Compare the result with Stacker by ear and adjust it.

## Download

Each push to `main` builds the plugin for Windows, macOS and Linux.
Open the **Actions** tab, select the latest *Build* run, and download the ZIP file for your system
from *Artifacts*. When you push a tag such as `v1.0.0`, the ZIP files are also attached to a GitHub release.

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
plays notes through the full chain, checks the state and preset round trip and the offline render,
and writes a screenshot of the editor:

```
build/DrumStaplerTest_artefacts/Release/DrumStaplerTest test-output
```

## Project structure

| File | Content |
|---|---|
| `Source/Parameters.*` | Parameter IDs and ranges |
| `Source/SampleData.*` | Sample loading and folder listing |
| `Source/DrumVoice.*` | One voice: 3 sample layers and the synth layer |
| `Source/FxChain.*` | Drive, EQ, compressor, pump delay, room / convolution, output |
| `Source/PluginProcessor.*` | Voice handling, MIDI, scatter, state, presets, offline render |
| `Source/PluginEditor.*` | User interface |
| `Tests/RenderTest.cpp` | Headless tests |

## Licence

DrumStapler uses JUCE. JUCE is available under the AGPLv3 or a commercial JUCE licence.
Check the JUCE licence terms before you distribute binaries.
