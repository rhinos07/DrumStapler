# DrumStapler

DrumStapler is a drum layering instrument plugin (VST3, AU on macOS, and Standalone).
It is a replacement for the discontinued *Sample Magic Stacker* workflow: it can load the
WAV/AIFF samples and impulse responses of an existing Stacker installation.
It does not contain any Stacker code or content.

## Features

| Section | Function |
|---|---|
| **Layer 1–3** | One sample per layer (WAV, AIFF, FLAC, OGG). Gain, pan, tune, fine tune, start offset, time offset, attack / hold / decay envelope, reverse, filter (low pass, high pass, band pass) with cutoff and resonance, velocity sensitivity. Browse the samples of a folder with `<` and `>`. Drag and drop files from Explorer / Finder. |
| **Drum Synth** | Analogue-style layer: sine / triangle / soft square body with pitch sweep (start Hz → end Hz), attack, decay, band-pass noise with its own decay and tone, click transient, drive, velocity, time offset. |
| **Scatter** | Displaces the layers in time for each hit. *Time* sets the maximum offset; *Spread* blends from random (0) to an ordered roll from layer 1 to the synth (1). *Level* and *Pitch* add random variation per hit. |
| **FX** | Drive with dry/wet, 3-band EQ (low shelf 100 Hz, mid peak, high shelf 8 kHz), compressor with makeup gain and parallel mix. |
| **Pump** | Tempo-synced delay (feedback, tone) and a room. The dry signal ducks both (*Duck*, *Duck Rel*). Load an impulse response with **Load IR** to use convolution; *Size* and *Damp* only apply to the built-in algorithmic room (when no IR is loaded). |
| **Master** | Output gain, Choke (a new hit fades out the previous hits), Key Track (pitch follows the MIDI note relative to *Root*). |

Every MIDI note triggers the full stack. With *Key Track* off, all notes give the same sound.

Other functions:

- **PLAY** plays one hit (velocity 110) without MIDI input.
- **Drag hit to DAW** renders the current sound and lets you drag it as a WAV file into the DAW.
- **Export WAV** writes the current sound to a WAV file (24 bit, tail trimmed at −80 dB).
- **Load / Save Preset** uses `.dspreset` files in `Documents/DrumStapler/Presets`.
- **Library...** sets the folder of your sample library. The setting is kept for all instances.
  When a project is opened on another computer and a sample path does not exist,
  DrumStapler searches the library folder for a file with the same name.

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
