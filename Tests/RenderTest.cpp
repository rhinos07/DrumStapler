// Headless test: loads samples, plays notes, checks the output and the state round trip.
// It also writes WAV files and a screenshot of the editor to the output folder.

#include "PluginProcessor.h"
#include "PluginEditor.h"
#include <iostream>

using namespace ds;

namespace
{
int failures = 0;

void check (bool condition, const juce::String& what)
{
    std::cout << (condition ? "[PASS] " : "[FAIL] ") << what << std::endl;
    if (! condition)
        ++failures;
}

void setParam (DrumStaplerProcessor& p, const juce::String& id, float value)
{
    auto* param = p.apvts.getParameter (id);
    jassert (param != nullptr);
    param->setValueNotifyingHost (param->convertTo0to1 (value));
}

juce::File writeTestSample (const juce::File& folder, const juce::String& name, float freq, float decaySec, bool noise)
{
    const double sr = 44100.0;
    const int n = (int) (sr * 1.0);
    juce::AudioBuffer<float> b (1, n);
    juce::Random r (42);
    for (int i = 0; i < n; ++i)
    {
        const float t = (float) i / (float) sr;
        const float env = std::exp (-t / decaySec);
        float x = std::sin (juce::MathConstants<float>::twoPi * freq * t);
        if (noise)
            x = 0.5f * x + 0.5f * (r.nextFloat() * 2.0f - 1.0f);
        b.setSample (0, i, 0.8f * env * x);
    }
    auto f = folder.getChildFile (name);
    DrumStaplerProcessor::writeWavFile (b, sr, f);
    return f;
}

juce::File writeTestImpulse (const juce::File& folder)
{
    const double sr = 48000.0;
    const int n = (int) (sr * 0.4);
    juce::AudioBuffer<float> b (2, n);
    juce::Random r (7);
    for (int ch = 0; ch < 2; ++ch)
        for (int i = 0; i < n; ++i)
            b.setSample (ch, i, (r.nextFloat() * 2.0f - 1.0f) * std::exp (-(float) i / (float) (0.08 * sr)));
    auto f = folder.getChildFile ("test_ir.wav");
    DrumStaplerProcessor::writeWavFile (b, sr, f);
    return f;
}

struct Stats { float peak = 0.0f; bool finite = true; };

Stats analyse (const juce::AudioBuffer<float>& b)
{
    Stats s;
    for (int ch = 0; ch < b.getNumChannels(); ++ch)
        for (int i = 0; i < b.getNumSamples(); ++i)
        {
            const float v = b.getSample (ch, i);
            if (! std::isfinite (v)) s.finite = false;
            s.peak = juce::jmax (s.peak, std::abs (v));
        }
    return s;
}

// Renders 'seconds' of audio with notes at the given times (seconds).
juce::AudioBuffer<float> renderNotes (DrumStaplerProcessor& p, double sr, int blockSize, double seconds,
                                      std::vector<double> noteTimes, int velocity = 110)
{
    const int total = (int) (seconds * sr);
    juce::AudioBuffer<float> out (2, total);
    juce::AudioBuffer<float> block (2, blockSize);
    for (int pos = 0; pos < total; pos += blockSize)
    {
        const int n = juce::jmin (blockSize, total - pos);
        block.setSize (2, n, false, false, true);
        juce::MidiBuffer midi;
        for (double t : noteTimes)
        {
            const int s = (int) (t * sr);
            if (s >= pos && s < pos + n)
                midi.addEvent (juce::MidiMessage::noteOn (1, 60, (juce::uint8) velocity), s - pos);
        }
        p.processBlock (block, midi);
        for (int ch = 0; ch < 2; ++ch)
            out.copyFrom (ch, pos, block, ch, 0, n);
    }
    return out;
}
} // namespace

int main (int argc, char* argv[])
{
    juce::ScopedJuceInitialiser_GUI juceInit;

    const juce::File outDir = argc > 1 ? juce::File (argv[1]) : juce::File::getCurrentWorkingDirectory().getChildFile ("test-output");
    outDir.createDirectory();
    const auto lib = outDir.getChildFile ("library");
    lib.createDirectory();

    const auto kick  = writeTestSample (lib, "01_kick.wav", 60.0f, 0.15f, false);
    const auto snare = writeTestSample (lib, "02_snare.wav", 200.0f, 0.08f, true);
    writeTestSample (lib, "03_tom.wav", 120.0f, 0.2f, false);
    const auto ir = writeTestImpulse (outDir);

    const double sr = 48000.0;
    const int blockSize = 512;

    // 1. Empty plugin is silent
    {
        DrumStaplerProcessor p;
        p.setPlayConfigDetails (0, 2, sr, blockSize);
        p.prepareToPlay (sr, blockSize);
        const auto out = renderNotes (p, sr, blockSize, 0.5, { 0.0 });
        check (analyse (out).peak == 0.0f, "no sample and synth off -> silence");
    }

    // 2. Full chain
    DrumStaplerProcessor p;
    p.setPlayConfigDetails (0, 2, sr, blockSize);
    p.prepareToPlay (sr, blockSize);
    p.setLibraryFolder (lib);

    check (p.loadSampleIntoLayer (0, kick), "load sample into layer 1");
    check (p.loadSampleIntoLayer (1, snare), "load sample into layer 2");
    check (! p.loadSampleIntoLayer (2, outDir.getChildFile ("missing.wav")), "missing file is rejected");

    setParam (p, channelId (1, ids::filterOn), 1.0f);
    setParam (p, channelId (1, ids::lowCut), 800.0f);
    setParam (p, channelId (synthChannel, ids::filterOn), 1.0f);
    setParam (p, channelId (synthChannel, ids::highCut), 3000.0f);
    setParam (p, layerId (1, ids::tune), 3.0f);
    setParam (p, layerId (0, ids::decay), 300.0f);
    setParam (p, layerId (0, ids::hold), 20.0f);
    setParam (p, ids::synOn, 1.0f);
    setParam (p, ids::synNoise, 0.3f);
    setParam (p, ids::scTime, 10.0f);
    setParam (p, ids::scGain, 2.0f);
    setParam (p, ids::scPitch, 20.0f);
    setParam (p, ids::fxDrive, 0.3f);
    setParam (p, ids::fxLow, 3.0f);
    setParam (p, ids::fxCompThr, -18.0f);
    setParam (p, ids::fxCompMakeup, 4.0f);
    setParam (p, ids::pDelayMix, 0.3f);
    setParam (p, ids::pRoomMix, 0.3f);
    setParam (p, ids::outGain, -6.0f);
    check (p.loadImpulse (ir), "load impulse response");

    // Let the convolution load the impulse on its background thread.
    {
        juce::AudioBuffer<float> b (2, blockSize);
        juce::MidiBuffer m;
        for (int i = 0; i < 100; ++i) { juce::Thread::sleep (10); p.processBlock (b, m); }
    }

    const auto out = renderNotes (p, sr, blockSize, 3.0, { 0.0, 0.5, 0.75, 1.0, 1.5 });
    const auto st = analyse (out);
    check (st.finite, "output has no NaN/Inf");
    check (st.peak > 0.05f, "output is audible (peak " + juce::String (st.peak, 3) + ")");
    check (st.peak < 4.0f, "output is not exploding");
    DrumStaplerProcessor::writeWavFile (out, sr, outDir.getChildFile ("sequence.wav"));

    // 3. Large host block (larger than prepared) must not crash
    {
        juce::AudioBuffer<float> big (2, 4096);
        juce::MidiBuffer m;
        m.addEvent (juce::MidiMessage::noteOn (1, 60, (juce::uint8) 100), 100);
        p.processBlock (big, m);
        const auto s = analyse (big);
        check (s.finite && s.peak > 0.0f, "block of 4096 samples with prepared size 512");
    }

    // 4. Polyphony stress: many fast notes without choke
    {
        setParam (p, ids::choke, 0.0f);
        std::vector<double> times;
        for (int i = 0; i < 64; ++i) times.push_back (i * 0.01);
        const auto s = analyse (renderNotes (p, sr, blockSize, 1.0, times));
        check (s.finite, "64 fast notes (voice stealing) stay finite");
        setParam (p, ids::choke, 1.0f);
    }

    // 4b. Mute and solo
    {
        DrumStaplerProcessor q;
        q.setPlayConfigDetails (0, 2, sr, blockSize);
        q.prepareToPlay (sr, blockSize);
        q.loadSampleIntoLayer (0, kick);
        setParam (q, ids::synOn, 1.0f);

        setParam (q, channelId (synthChannel, ids::solo), 1.0f);
        renderNotes (q, sr, blockSize, 0.3, { 0.0 });
        const float soloLayer = q.takeChannelPeak (0), soloSynth = q.takeChannelPeak (synthChannel);
        check (soloLayer == 0.0f && soloSynth > 0.0f, "solo on synth silences layer 1");

        setParam (q, channelId (synthChannel, ids::solo), 0.0f);
        setParam (q, channelId (0, ids::mute), 1.0f);
        renderNotes (q, sr, blockSize, 0.3, { 0.0 });
        const float muteLayer = q.takeChannelPeak (0), muteSynth = q.takeChannelPeak (synthChannel);
        check (muteLayer == 0.0f && muteSynth > 0.0f, "mute on layer 1 silences only layer 1");

        setParam (q, channelId (0, ids::mute), 0.0f);
        renderNotes (q, sr, blockSize, 0.3, { 0.0 });
        check (q.takeChannelPeak (0) > 0.0f, "layer 1 plays again after unmute");
        check (q.getScopeBin (2) > 0.0f, "scope shows the last hit");
    }

    // 5. State round trip
    juce::MemoryBlock state;
    p.getStateInformation (state);
    {
        DrumStaplerProcessor q;
        q.setPlayConfigDetails (0, 2, sr, blockSize);
        q.prepareToPlay (sr, blockSize);
        q.setStateInformation (state.getData(), (int) state.getSize());
        auto d0 = q.getLayerSample (0), d1 = q.getLayerSample (1), d2 = q.getLayerSample (2);
        check (d0 != nullptr && d0->file == kick, "state restores layer 1 sample");
        check (d1 != nullptr && d1->file == snare, "state restores layer 2 sample");
        check (d2 == nullptr, "state keeps layer 3 empty");
        check (q.getImpulseFile() == ir, "state restores impulse file");
        check (std::abs (q.apvts.getRawParameterValue (channelId (1, ids::lowCut))->load() - 800.0f) < 1.0f,
               "state restores parameter value");
    }

    // 6. Preset file
    {
        const auto presetFile = outDir.getChildFile ("test.dspreset");
        check (p.savePresetFile (presetFile), "save preset file");
        DrumStaplerProcessor q;
        q.prepareToPlay (sr, blockSize);
        check (q.loadPresetFile (presetFile) && q.getLayerSample (0) != nullptr, "load preset file");
    }

    // 7. Offline hit render (used by Export WAV and drag to DAW)
    {
        const auto hit = DrumStaplerProcessor::renderHitOffline (state, sr, 4.0, 110);
        const auto s = analyse (hit);
        check (hit.getNumSamples() > (int) (0.05 * sr) && hit.getNumSamples() <= (int) (4.0 * sr),
               "offline hit has a trimmed length (" + juce::String (hit.getNumSamples() / sr, 2) + " s)");
        check (s.finite && s.peak > 0.05f, "offline hit is audible");
        check (DrumStaplerProcessor::writeWavFile (hit, sr, outDir.getChildFile ("hit.wav")), "write hit.wav");
    }

    // 8. Synth only, reverse sample
    {
        DrumStaplerProcessor q;
        q.setPlayConfigDetails (0, 2, sr, blockSize);
        q.prepareToPlay (sr, blockSize);
        setParam (q, ids::synOn, 1.0f);
        const auto s = analyse (renderNotes (q, sr, blockSize, 1.0, { 0.0 }));
        check (s.finite && s.peak > 0.1f, "synth layer alone is audible");

        q.loadSampleIntoLayer (0, kick);
        setParam (q, ids::synOn, 0.0f);
        setParam (q, layerId (0, ids::reverse), 1.0f);
        const auto r = renderNotes (q, sr, blockSize, 1.2, { 0.0 });
        // Reversed kick: the end is louder than the start
        const float early = r.getMagnitude (0, 0, (int) (0.05 * sr));
        const float late = r.getMagnitude (0, (int) (0.9 * sr), (int) (0.09 * sr));
        check (late > early, "reverse plays the sample backwards");
        DrumStaplerProcessor::writeWavFile (r, sr, outDir.getChildFile ("reverse.wav"));
    }

    // 9. Stacker preset import (synthetic preset with Windows paths)
    {
        const auto stacker = outDir.getChildFile ("stacker");
        const auto audio = stacker.getChildFile ("AudioFiles");
        audio.getChildFile ("HiHat/HH Test").createDirectory();
        audio.getChildFile ("Kicks/Tops").createDirectory();
        audio.getChildFile ("Impulse Core/IR Test").createDirectory();
        kick.copyFileTo (audio.getChildFile ("HiHat/HH Test/HH Test 01.wav"));
        snare.copyFileTo (audio.getChildFile ("Kicks/Tops/Kick Click 01.wav"));
        ir.copyFileTo (audio.getChildFile ("Impulse Core/IR Test/IR Test 01.wav"));

        const juce::String sk = R"(<?xml version="1.0" encoding="UTF-8"?>
<Stacker Polyphonic="0" Velocity2="1" Velocity3="0.5" Velocity4="1"
  MixerFader1="0.76" MixerFader2="0.517" MixerFader3="0.545" MixerFader4="0.605" MixerMute2="0"
  MixerSendB2="0.2" MixerFader6="0.76" MixerMasterFader="0.76"
  FilterBandSwitch2="1" FilterBandLo2="0.692" FilterBandHi2="1" FilterBandLoQ2="0" FilterBandHiQ2="0"
  SampleTranspose2="0.5" SampleFineTune2="0.5" SamplePan2="0.5" SampleStartPhase2="0" SampleReverse2="0"
  SampleTranspose3="0.5625" SampleFineTune3="0.5" SamplePan3="0.25"
  SynthActive="1" SynthTranspose="0.5" SynthWaveform="0" SynthDrive="0.1" SynthClick="0.3"
  AmpEnv2Switch="1" AmpEnv2Time="0.36" AmpEnv2Level1="1" AmpEnv4Switch="1" AmpEnv4Time="0.54" AmpEnv4Level1="1"
  PitchEnv4Switch="1" PitchEnv4Time="0.43" PitchEnv4EndPoint="0.2857" PitchEnv4Level1="0.376"
  PitchEnv4Level2="0.277" PitchEnv4Level3="0.0757"
  SampleLayerPath2="C:\ProgramData\Sample Magic\Stacker\AudioFiles/HiHat/HH Test/HH Test 01.wav"
  SampleLayerPath3="C:\ProgramData\Sample Magic\Stacker\AudioFiles/Kicks/Tops/Kick Click 01.wav"
  ReverbImpulsePath="C:\ProgramData\Sample Magic\Stacker\AudioFiles/Impulse Core/IR Test/IR Test 01.wav"/>
)";
        const auto skFile = outDir.getChildFile ("Test Kick.sk");
        skFile.replaceWithText (sk);

        DrumStaplerProcessor q;
        q.setPlayConfigDetails (0, 2, sr, blockSize);
        q.prepareToPlay (sr, blockSize);
        q.setStackerFolder (stacker);
        check (q.loadPresetFile (skFile), "import Stacker preset");
        auto value = [&q] (const juce::String& id) { return q.apvts.getRawParameterValue (id)->load(); };
        check (q.getLayerSample (0) == nullptr, "Stacker layer 1 empty");
        check (q.getLayerSample (1) != nullptr && q.getLayerSample (1)->file.getFileName() == "HH Test 01.wav",
               "Stacker layer 2 sample found via AudioFiles path");
        check (q.getLayerSample (2) != nullptr, "Stacker layer 3 sample found");
        check (q.getImpulseFile().getFileName() == "IR Test 01.wav", "Stacker impulse response found");
        check (value (channelId (1, ids::filterOn)) > 0.5f
                   && std::abs (value (channelId (1, ids::lowCut)) - 20.0f * std::pow (1000.0f, 0.692f)) < 30.0f,
               "Stacker filter of layer 2 (" + juce::String (value (channelId (1, ids::lowCut)), 0) + " Hz)");
        check (std::abs (value (layerId (2, ids::tune)) - 3.0f) < 0.01f, "Stacker transpose of layer 3 = +3 st");
        check (std::abs (value (layerId (2, ids::pan)) + 0.5f) < 0.01f, "Stacker pan of layer 3");
        check (value (ids::synOn) > 0.5f && value (ids::synStartFreq) > value (ids::synEndFreq),
               "Stacker synth with falling pitch (" + juce::String (value (ids::synStartFreq), 0) + " -> "
                   + juce::String (value (ids::synEndFreq), 0) + " Hz)");
        check (q.getPresetName() == "Test Kick", "Stacker preset name");

        const auto s = analyse (renderNotes (q, sr, blockSize, 1.0, { 0.0 }));
        check (s.finite && s.peak > 0.05f, "imported Stacker preset is audible");

        // Optional: a real Stacker preset given as second argument
        if (argc > 2)
        {
            juce::StringArray notes;
            const bool ok = q.importStackerPreset (juce::File (argv[2]), notes);
            check (ok, "import real Stacker preset " + juce::File (argv[2]).getFileName());
            for (const auto& n : notes)
                std::cout << "    note: " << n << std::endl;
            const auto r = renderNotes (q, sr, blockSize, 1.5, { 0.0 });
            DrumStaplerProcessor::writeWavFile (r, sr, outDir.getChildFile ("real_stacker_preset.wav"));
        }
    }

    // 10. Editor screenshot
    {
        std::unique_ptr<juce::AudioProcessorEditor> editor (p.createEditor());
        editor->setBounds (0, 0, editor->getWidth(), editor->getHeight());
        const auto image = editor->createComponentSnapshot (editor->getLocalBounds(), true, 1.0f);
        juce::PNGImageFormat png;
        const auto file = outDir.getChildFile ("editor.png");
        file.deleteFile();
        juce::FileOutputStream stream (file);
        check (stream.openedOk() && png.writeImageToStream (image, stream), "editor screenshot");
    }

    std::cout << (failures == 0 ? "ALL TESTS PASSED" : juce::String (failures) + " TEST(S) FAILED") << std::endl;
    return failures == 0 ? 0 : 1;
}
