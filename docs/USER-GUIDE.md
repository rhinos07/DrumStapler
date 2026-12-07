# DrumStapler user guide

DrumStapler layers up to three samples (**S1–S3**) with a drum synth (**SY**). A MIDI note triggers the whole stack. You can play the instrument in a DAW or open the standalone app.

## Install and open

Download and unpack the ZIP for your system from [GitHub Releases](https://github.com/rhinos07/DrumStapler/releases).

| Platform | Installation |
|---|---|
| Windows | Copy `DrumStapler.vst3` to `C:\Program Files\Common Files\VST3\`. |
| macOS | Copy `DrumStapler.vst3` to `~/Library/Audio/Plug-Ins/VST3/`. For a host that uses Audio Units, copy `DrumStapler.component` to `~/Library/Audio/Plug-Ins/Components/`. The builds are ad-hoc signed. If macOS blocks them, follow the [macOS installation steps](../README.md#macos). |
| Linux | Copy `DrumStapler.vst3` to `~/.vst3/`. |

In Ableton Live 12, enable VST3 system folders in **Settings → Plug-Ins** and rescan if DrumStapler is missing. In the browser, find DrumStapler under **Plug-Ins** and drag it onto a MIDI track. Create a short MIDI clip with a few notes, or click **PLAY** in the plug-in to audition a single hit.

## Play the factory presets

A new DrumStapler instance opens with **Punch Kick** loaded. Play a MIDI note or click **PLAY** to audition it.
Open **PRESETS → DrumStapler → Factory presets** to choose another sound. Each preset shows one part of DrumStapler:

| Group | Presets | What to listen for |
| --- | --- | --- |
| Kicks | **Punch Kick**, **Deep Kick** | a synth kick with and without a sample layer for the attack |
| | **808 Boom** | a long sine kick that follows the keys (Key Track, root note C1); turn **Dirt** for drive |
| | **Hard Kick**, **Lo-Fi Kick** | Clip Filter, Drive and Compressor; Digitize with the **Crush** macro |
| | **Kick Designer** | four macros: **Pitch**, **Click**, **Drive** and **Tone** |
| Snares | **Layered Snare**, **Noise Snare** | a sample body with synth noise; a snare from the synth layer alone |
| | **Arena Snare**, **Dub Snare** | the Room return; the feedback Delay with a filtered return |
| | **Snare Roll** | the Delay in Count mode: seven echoes that get louder |
| | **Rim Shot** | the rim sample with a short room |
| Claps | **Clap**, **Wide Clap**, **Snap** | three clap layers with offsets; wide panning and Scatter; a tuned-up snap |
| Hats | **Closed Hat**, **Open Hat** | the hat sample with a filter; with a long synth noise tail |
| | **Jet Hat** | a through-zero Flanger synced to quarter notes |
| | **Shaker Groove** | a shaker with three Count echoes in sixteenths |
| Percussion | **Perc Hit** | turn **Shade** to hear how a macro changes the sound |
| | **Tom** | a synth tom that follows the keys (root note C2) |
| | **Metal Perc**, **Cowbell** | Mod Shift as a ring modulator |
| | **Zap** | a fast pitch sweep with Flanger and ping-pong Delay |
| Effects | **Reverse Swell** | reversed sample layers into the Room |
| | **Ping Pong Perc** | a rim and a synth blip bouncing between left and right |
| Dub | **Dub Echo Snare** | long dotted-quarter echoes that get darker and wobble like tape |
| | **Endless Clap** | a clap that turns into a huge, bright room with echoes |
| | **Dub Rim** | a short comb delay makes the rim ring metallic, then a long room |
| | **Siren Perc** | a rising blip bouncing between left and right; the Pitch macro tunes it |
| | **Space Kick** | a short, dry kick whose high end hangs in a long room |

The factory samples are built into DrumStapler and are public domain (CC0), as are the factory presets: use them
and the hits you render in your own music without restriction. Saved projects and user presets can recall those samples on another
computer with the same or a newer version of the plug-in.

## Build a kick from two layers

![Sample layer S1 with its edit page and amp envelope](screenshots/s1-edit.png)

1. **Load a sample.** Drop a short kick WAV or AIFF onto **S1**. Click the **S1** channel name to open its controls. Use the channel fader to set its level and **START** to move past any silence before the transient.
2. **Add a synth body.** Open **SY**, enable the synth and choose a sine-like oscillator wave. With **SY** selected, use a short **AMP** envelope. In **PITCH**, start higher and fall quickly to the low note. Solo **SY** while tuning it, then use its fader to blend it with **S1**.
3. **Play the stack.** Use **PLAY** or the MIDI clip to hear both layers. Try starting with the synth quiet and bringing it in until the kick has the low-end weight you want.
4. **Save and export.** Use **Save Preset** in the preset menu. Use **DRAG HIT** to drag a rendered WAV onto an audio track, or choose **Export WAV** to save it to disk.

Both export commands render the effects tail as part of the hit and trim trailing silence below −80 dB.
The render stops after two minutes for sounds that keep playing, such as an endless loop.

## Find the effects and modulation

- Select a channel and open **FX** to edit its Clip Filter and EQ. Open **MOD** for Digitize, Flanger and Mod Shift.
- Set **Delay Send** and **Room Send** in a layer's **EDIT** page. On **MASTER**, use **SPACE** for delay and room controls and **MASTER → FX** for the return filters, EQ and pump. **Delay Mix** and **Room Mix** control the return levels.
- In **ASSIGNMENTS**, click **ADD**, choose a macro or one of **MOD 1–4**, and select a channel, target and depth. For a first test, assign Macro 1 to S1 high cut, then move the macro while replaying the clip.

The [feature reference](../README.md#features) lists the controls for each page. The [screenshot index](screenshots/README.md) shows where to find them.

## Import legacy presets (.sk)

1. Open the gear menu and choose the existing library folder containing `AudioFiles` and `Presets`.
2. In **PRESETS**, choose **Stacker** as the source, then double-click a preset.
3. Click the import status below the preset name to inspect any notes. It points out missing media, approximated settings and settings the importer could not convert. Compare the sound with your original if you rely on the match.
4. Use **Save** to keep an editable DrumStapler preset.

Imported presets use samples and impulse responses from your existing installation. See the [import reference](../README.md#stacker-presets) for conversion details.
