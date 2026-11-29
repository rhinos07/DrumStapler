// Import of Sample Magic Stacker presets (.sk).
//
// A .sk file is XML with one <Stacker> element. All values are normalised (0..1).
// Stacker has 3 sample layers, 1 synth layer, and mixer channels 5/6 for the effect returns.
// Index 1-3 = sample layers, index 4 = synth.
//
// The value ranges of Stacker are not documented. The mappings below are estimates
// (see the comments); the result is a starting point, not an exact copy of the sound.

#include "PluginProcessor.h"

using namespace ds;

namespace
{
    struct Sk
    {
        const juce::XmlElement& xml;

        bool has (const juce::String& name) const { return xml.hasAttribute (name); }
        float f (const juce::String& name, float def = 0.0f) const
        {
            return has (name) ? (float) xml.getDoubleAttribute (name, def) : def;
        }
        bool on (const juce::String& name) const { return f (name) > 0.5f; }
        juce::String s (const juce::String& name) const { return xml.getStringAttribute (name); }
    };

    // Logarithmic frequency: 0 -> 20 Hz, 1 -> 20 kHz (estimate).
    float normToHz (float x) { return 20.0f * std::pow (1000.0f, juce::jlimit (0.0f, 1.0f, x)); }

    // Envelope length: 0 -> 10 ms, 1 -> 10 s (estimate).
    float normToMs (float x) { return 10.0f * std::pow (1000.0f, juce::jlimit (0.0f, 1.0f, x)); }

    // Mixer fader: 0.76 is the Stacker default and taken as 0 dB; 1.0 = +6 dB (estimate).
    float faderToDb (float x)
    {
        constexpr float unity = 0.76f;
        if (x <= 0.001f)
            return -60.0f;
        if (x >= unity)
            return (x - unity) / (1.0f - unity) * 6.0f;
        return juce::jmax (-60.0f, 40.0f * std::log10 (x / unity));
    }

    // Resonance: 0 -> Q 0.707 (no peak), 1 -> Q 8 (estimate).
    float normToRes (float x) { return 0.707f + juce::jlimit (0.0f, 1.0f, x) * 7.3f; }

    juce::String fileNameOf (const juce::String& path)
    {
        return path.fromLastOccurrenceOf ("/", false, false).fromLastOccurrenceOf ("\\", false, false);
    }
}

juce::File DrumStaplerProcessor::resolveStackerPath (const juce::String& rawPath) const
{
    if (rawPath.isEmpty())
        return {};

    // 1. The path as written (works on the computer where Stacker is installed).
    if (juce::File::isAbsolutePath (rawPath))
        if (const juce::File direct (rawPath); direct.existsAsFile())
            return direct;

    // 2. Path relative to "AudioFiles" below the Stacker folder or the library folder.
    const auto normalised = rawPath.replaceCharacter ('\\', '/');
    const auto relative = normalised.fromFirstOccurrenceOf ("AudioFiles/", false, true);
    if (relative.isNotEmpty())
    {
        for (const auto& base : { stackerFolder.getChildFile ("AudioFiles"), libraryFolder })
            if (base.isDirectory())
            {
                const auto candidate = base.getChildFile (relative);
                if (candidate.existsAsFile())
                    return candidate;
            }
    }

    // 3. Search by file name.
    const auto name = fileNameOf (normalised);
    for (const auto& base : { libraryFolder, stackerFolder })
        if (base.isDirectory() && name.isNotEmpty())
            for (const auto& entry : juce::RangedDirectoryIterator (base, true, name, juce::File::findFiles))
                return entry.getFile();

    return {};
}

void DrumStaplerProcessor::resetAllParameters()
{
    for (auto* p : getParameters())
        if (auto* rp = dynamic_cast<juce::RangedAudioParameter*> (p))
            rp->setValueNotifyingHost (rp->getDefaultValue());
}

void DrumStaplerProcessor::setParamValue (const juce::String& id, float value)
{
    if (auto* p = apvts.getParameter (id))
        p->setValueNotifyingHost (p->convertTo0to1 (p->getNormalisableRange().snapToLegalValue (value)));
}

bool DrumStaplerProcessor::importStackerPreset (const juce::File& file, juce::StringArray& notes)
{
    notes.clear();
    auto xml = juce::XmlDocument::parse (file);
    if (xml == nullptr || ! xml->hasTagName ("Stacker"))
        return false;

    const Sk sk { *xml };
    resetAllParameters();
    for (int i = 0; i < numSampleLayers; ++i)
        clearLayer (i);
    loadImpulse ({});

    // Stacker mixer channel index (1-based) for each DrumStapler channel.
    auto idx = [] (int channel) { return juce::String (channel + 1); };

    //--- Mixer and filters (all four channels)
    bool anyFilterOn = false;
    for (int ch = 0; ch < numChannels; ++ch)
    {
        const auto n = idx (ch);
        setParamValue (channelId (ch, ids::gain), faderToDb (sk.f ("MixerFader" + n, 0.76f)));
        setParamValue (channelId (ch, ids::mute), sk.f ("MixerMute" + n));
        setParamValue (channelId (ch, ids::solo), sk.f ("MixerSolo" + n));

        const bool filterOn = sk.on ("FilterBandSwitch" + n);
        anyFilterOn |= filterOn;
        setParamValue (channelId (ch, ids::filterOn), filterOn ? 1.0f : 0.0f);
        setParamValue (channelId (ch, ids::lowCut),  normToHz (sk.f ("FilterBandLo" + n, 0.0f)));
        setParamValue (channelId (ch, ids::highCut), normToHz (sk.f ("FilterBandHi" + n, 1.0f)));
        setParamValue (channelId (ch, ids::lowRes),  normToRes (sk.f ("FilterBandLoQ" + n)));
        setParamValue (channelId (ch, ids::highRes), normToRes (sk.f ("FilterBandHiQ" + n)));
    }

    //--- Amp envelopes -> attack / hold / decay
    auto applyAmpEnv = [&] (int stackerIndex, const juce::String& attackId, const juce::String& holdId,
                            const juce::String& decayId)
    {
        const auto e = "AmpEnv" + juce::String (stackerIndex);
        if (! sk.on (e + "Switch"))
        {
            // Envelope off: the sample plays to its end.
            if (holdId.isNotEmpty())
                setParamValue (holdId, 3000.0f);
            setParamValue (decayId, 1000.0f);
            return;
        }
        // The envelope has up to 8 points; EndPoint selects the last one. Only the total
        // length and the start level are converted.
        const float total = normToMs (sk.f (e + "Time", 0.36f));
        const float startLevel = sk.f (e + "Level1", 1.0f);
        setParamValue (attackId, startLevel < 0.5f ? juce::jmin (20.0f, total * 0.05f) : 0.0f);
        if (holdId.isNotEmpty())
            setParamValue (holdId, 0.0f);
        setParamValue (decayId, total);
    };

    //--- Sample layers
    for (int i = 0; i < numSampleLayers; ++i)
    {
        const auto n = idx (i);
        const auto path = sk.s ("SampleLayerPath" + n);
        if (path.isNotEmpty())
        {
            const auto sampleFile = resolveStackerPath (path);
            if (! loadSampleIntoLayer (i, sampleFile))
                notes.add ("Layer " + n + ": sample not found: " + fileNameOf (path));
        }

        // Transpose: 0.5 = 0, estimated range +/-24 semitones. The remainder goes to fine tune.
        const float semis = (sk.f ("SampleTranspose" + n, 0.5f) - 0.5f) * 48.0f;
        const float whole = (float) juce::roundToInt (semis);
        const float cents = (semis - whole) * 100.0f + (sk.f ("SampleFineTune" + n, 0.5f) - 0.5f) * 200.0f;
        setParamValue (layerId (i, ids::tune), whole);
        setParamValue (layerId (i, ids::fine), cents);
        setParamValue (layerId (i, ids::pan), (sk.f ("SamplePan" + n, 0.5f) - 0.5f) * 2.0f);
        setParamValue (layerId (i, ids::reverse), sk.f ("SampleReverse" + n));
        setParamValue (layerId (i, ids::velSens), sk.f ("Velocity" + n, 1.0f));

        // Start phase is a fraction of the sample length.
        if (auto data = getLayerSample (i))
        {
            const float lengthMs = (float) (data->numFrames() / data->sampleRate * 1000.0);
            setParamValue (layerId (i, ids::start), sk.f ("SampleStartPhase" + n) * lengthMs);
            if (sk.f ("SampleEndPhase" + n, 1.0f) < 0.99f)
                notes.add ("Layer " + n + ": sample end point is not converted");
        }
        if (sk.on ("SampleLoopMode" + n))
            notes.add ("Layer " + n + ": loop mode is not supported");

        applyAmpEnv (i + 1, layerId (i, ids::attack), layerId (i, ids::hold), layerId (i, ids::decay));

        if (sk.on ("PitchEnv" + n + "Switch"))
            notes.add ("Layer " + n + ": pitch envelope is not supported for sample layers");
        if (sk.on ("DistSwitch" + n) || sk.on ("LoFiSwitch" + n) || sk.on ("FlangerSwitch" + n)
            || sk.on ("RingModSwitch" + n) || sk.on ("EQSwitch" + n))
            notes.add ("Layer " + n + ": layer effects (EQ, distortion, lo-fi, flanger, ring mod) are not converted");
    }

    //--- Synth layer (index 4)
    const bool synthOn = sk.on ("SynthActive");
    setParamValue (ids::synOn, synthOn ? 1.0f : 0.0f);
    if (synthOn)
    {
        setParamValue (ids::synTune, (float) juce::roundToInt ((sk.f ("SynthTranspose", 0.5f) - 0.5f) * 48.0f));
        setParamValue (ids::synWave, (float) juce::roundToInt (sk.f ("SynthWaveform") * 2.0f));
        setParamValue (ids::synClick, sk.f ("SynthClick"));
        setParamValue (ids::synVelSens, sk.f ("Velocity4", 1.0f));

        float drive = sk.f ("SynthDrive");
        if (sk.on ("DistSwitch4"))
            drive = juce::jmax (drive, sk.f ("DistDrive4") * sk.f ("DistMix4", 1.0f));
        setParamValue (ids::synDrive, drive);

        if (sk.on ("SynthNoiseActive"))
        {
            setParamValue (ids::synNoise, sk.f ("SynthNoiseAmp"));
            setParamValue (ids::synNoiseTone, normToHz (sk.f ("SynthNoiseFilterFreq", 0.6f)));
        }

        // Pitch envelope 4: levels are taken as absolute frequencies on the log scale (estimate).
        if (sk.on ("PitchEnv4Switch"))
        {
            const int lastPoint = juce::jlimit (1, 8, juce::roundToInt (sk.f ("PitchEnv4EndPoint", 0.29f) * 7.0f) + 1);
            setParamValue (ids::synStartFreq, normToHz (sk.f ("PitchEnv4Level1", 0.3f)));
            setParamValue (ids::synEndFreq, normToHz (sk.f ("PitchEnv4Level" + juce::String (lastPoint), 0.1f)));
            setParamValue (ids::synPitchDecay, normToMs (sk.f ("PitchEnv4Time", 0.36f)) * 0.5f);
        }
        else
        {
            setParamValue (ids::synStartFreq, 55.0f);
            setParamValue (ids::synEndFreq, 55.0f);
        }

        applyAmpEnv (4, ids::synAttack, {}, ids::synDecay);
        if (sk.on ("SynthNoiseActive"))
            setParamValue (ids::synNoiseDecay, normToMs (sk.f ("AmpEnv4Time", 0.36f)) * 0.5f);
    }

    //--- Scatter: fixed time position per layer inside the time range -> layer offsets
    if (sk.on ("ScatterSwitch"))
    {
        const float rangeMs = sk.f ("ScatterTimeRange") * 100.0f;   // estimate
        for (int ch = 0; ch < numChannels; ++ch)
            setParamValue (channelId (ch, ids::offset), sk.f ("ScatterPos" + idx (ch)) * rangeMs);
    }

    //--- Sends: delay (A, return channel 5) and reverb (B, return channel 6)
    float sendA = 0.0f, sendB = 0.0f;
    for (int ch = 0; ch < numChannels; ++ch)
    {
        sendA = juce::jmax (sendA, sk.f ("MixerSendA" + idx (ch)));
        sendB = juce::jmax (sendB, sk.f ("MixerSendB" + idx (ch)));
    }
    const float returnA = juce::Decibels::decibelsToGain (faderToDb (sk.f ("MixerFader5", 0.76f)));
    const float returnB = juce::Decibels::decibelsToGain (faderToDb (sk.f ("MixerFader6", 0.76f)));
    setParamValue (ids::pDuck, 0.0f);
    setParamValue (ids::pDelayMix, juce::jlimit (0.0f, 1.0f, sendA * returnA));
    setParamValue (ids::pDelaySync, (float) juce::roundToInt (sk.f ("DelayTime", 0.5f) * 8.0f));
    setParamValue (ids::pDelayTone, normToHz (sk.f ("DelayLowPass", 1.0f)));
    setParamValue (ids::pRoomMix, juce::jlimit (0.0f, 1.0f, sendB * returnB));
    setParamValue (ids::pRoomSize, sk.f ("ReverbSize", 0.5f));
    setParamValue (ids::pRoomDamp, sk.f ("ReverbDamping", 0.5f));

    const auto irPath = sk.s ("ReverbImpulsePath");
    if (irPath.isNotEmpty())
    {
        const auto irFile = resolveStackerPath (irPath);
        if (! loadImpulse (irFile))
            notes.add ("Impulse response not found: " + fileNameOf (irPath));
    }

    //--- Master EQ (Stacker EQ 6) -> mid band and high shelf (estimate)
    if (sk.on ("EQSwitch6"))
    {
        setParamValue (ids::fxMidFreq, normToHz (sk.f ("EQFrequency16", 0.45f)));
        setParamValue (ids::fxMid, (sk.f ("EQGain16", 0.5f) - 0.5f) * 24.0f);
        setParamValue (ids::fxHigh, (sk.f ("EQGain26", 0.5f) - 0.5f) * 24.0f);
    }

    //--- Global
    setParamValue (ids::outGain, juce::jmin (0.0f, faderToDb (sk.f ("MixerMasterFader", 0.76f))));
    setParamValue (ids::choke, sk.on ("Polyphonic") ? 0.0f : 1.0f);
    setParamValue (ids::keyTrack, 0.0f);

    if (sk.has ("Mod1Switch"))
        notes.add ("Modulation matrix, macros and BPM envelopes are not converted");

    presetName = file.getFileNameWithoutExtension();
    sendChangeMessage();
    return true;
}
