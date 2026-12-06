// Import of Sample Magic Stacker presets (.sk).
//
// A .sk file is XML with one <Stacker> element. All values are normalised (0..1).
// Index 1-3 = sample layers, 4 = synth, 5 = delay return, 6 = impulse return.
//
// The conversions to physical units are in StackerCalibration.h. Most of them are estimates;
// the envelope shapes and lengths are exact. The sound always uses the curves of Stacker.

#include "PluginProcessor.h"
#include "StackerCalibration.h"

using namespace ds;
using Kind = ImportNote::Kind;

namespace
{
    // Notes with their channel and kind. The texts are the same as before step 7 of stage A.
    struct NoteList
    {
        std::vector<ImportNote>& records;
        void add (int channel, Kind kind, const juce::String& text) { records.push_back ({ channel, kind, text }); }
    };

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

    juce::String fileNameOf (const juce::String& path)
    {
        return path.fromLastOccurrenceOf ("/", false, false).fromLastOccurrenceOf ("\\", false, false);
    }

    // Transpose of the synth in whole semitones (the value of 'synTune').
    int synthTune (const Sk& sk)
    {
        return juce::roundToInt (stacker::transposeSemitones (sk.f ("SynthTranspose", 0.5f)));
    }

    // Reads an envelope ("AmpEnv2", "PitchEnv4"). 'TimeN' is the position of point N + 1 and
    // 'CurveN' the curve of the segment after point N. Without 'EndPoint' the envelope has 3 points
    // (the Stacker default). The values are for the curves of Stacker:
    //   positions with the warp ('Skew') applied, so the sound does not apply it again
    //   amp: gains from the measured table; with more than one point the last point is 0
    //   pitch of a sample layer: whole semitones (+/-36); pitch of the synth: see synthPitchEnvSemitones
    // The switch of the synth envelopes has no effect in Stacker: the synth always uses SHAPE.
    LayerEnvelope readEnvelope (const Sk& sk, bool pitch, int channel)
    {
        LayerEnvelope e;
        const auto name = (pitch ? "PitchEnv" : "AmpEnv") + juce::String (channel + 1);
        if (sk.on (name + "Switch") || channel == synthChannel)
            e.mode = EnvelopeMode::shape;
        else
            e.mode = EnvelopeMode::off;
        e.lengthMs = stacker::envelopeMs (sk.f (name + "Time", 0.358801f));
        e.shape.numPoints = stacker::envelopePoints (sk.f (name + "EndPoint", 2.0f / 7.0f));

        const float skew = sk.f (name + "Skew", 0.5f);
        const int tune = synthTune (sk);
        const int last = e.shape.numPoints - 1;
        const float defaultLevel = pitch ? 0.5f : 1.0f;
        for (int i = 0; i < e.shape.numPoints; ++i)
        {
            const auto n = juce::String (i + 1);
            const float level = sk.f (name + "Level" + n, i == last && ! pitch ? 0.0f : defaultLevel);
            if (! pitch)
                e.shape.level[(size_t) i] = last > 0 && i == last ? 0.0f : stacker::ampEnvGain (level);
            else if (channel == synthChannel)
                e.shape.level[(size_t) i] = stacker::synthPitchEnvSemitones (level, tune);
            else
                e.shape.level[(size_t) i] = stacker::samplePitchEnvSemitones (level);
            e.shape.curve[(size_t) i] = sk.f (name + "Curve" + n, 0.5f);
            if (i > 0)
                e.shape.pos[(size_t) i] = stacker::envelopeWarp (sk.f (name + "Time" + juce::String (i), 1.0f), skew);
        }
        e.shape.sanitise();
        return e;
    }

    // Global Length on the pitch envelope: it is not stretched but stops after factor x length and holds the level
    // it has there. ESTIMATE (ERGEBNIS-OFFEN-66, GL11: one measurement at factor 0.55): the cut segment keeps its
    // curve value on the shorter part.
    void cutPitchEnvelope (LayerEnvelope& e, float factor, bool synth)
    {
        auto& s = e.shape;
        const float endLevel = synth ? s.stackerSemitonesAt (factor) : (float) (12.0 * std::log2 (s.stackerSpeedAt (factor)));
        EnvelopeShape out;
        int n = 0;
        for (int i = 0; i < s.numPoints && n < maxEnvPoints - 1; ++i)
        {
            if (i > 0 && s.pos[(size_t) i] >= factor)
                break;
            out.level[(size_t) n] = s.level[(size_t) i];
            out.pos[(size_t) n] = s.pos[(size_t) i] / factor;
            out.curve[(size_t) n] = s.curve[(size_t) i];
            ++n;
        }
        out.level[(size_t) n] = endLevel;
        out.pos[(size_t) n] = 1.0f;
        out.curve[(size_t) n] = 0.5f;
        out.numPoints = n + 1;
        for (int i = out.numPoints; i < maxEnvPoints; ++i)
            out.pos[(size_t) i] = 1.0f;
        out.sanitise();
        s = out;
        e.lengthMs *= factor;
    }

    // Reads the noise envelope 'FXBPMEnv1' (2 = pump of the delay, 3 = pump of the impulse; 73 different .sksyn
    // presets have the same shape as index 1 of the .sk presets that use them). Point 1 is at the start, point
    // N + 1 at 'TimeN' of the length (no warp), 'CurveN' is the curve after point N, the levels are gains.
    // Missing attributes: the default of Stacker (1 -> 0.5 at the middle -> 0).
    NoiseEnvelope readNoiseEnvelope (const Sk& sk, int index = 1, float defaultDivision = 0.428f)
    {
        NoiseEnvelope e;
        const juce::String name ("FXBPMEnv" + juce::String (index));
        e.mode = sk.on (name + "Switch") ? EnvelopeMode::shape : EnvelopeMode::off;
        e.division = stacker::noiseDivisionStep (sk.f (name + "Division", defaultDivision));
        const NoiseEnvelope defaults;
        e.shape.numPoints = stacker::envelopePoints (sk.f (name + "EndPoint", 2.0f / 7.0f));
        for (int i = 0; i < e.shape.numPoints; ++i)
        {
            const auto n = juce::String (i + 1);
            e.shape.level[(size_t) i] = stacker::clamp01 (sk.f (name + "Level" + n, defaults.shape.level[(size_t) i]));
            e.shape.curve[(size_t) i] = sk.f (name + "Curve" + n, 0.5f);
            if (i > 0)
                e.shape.pos[(size_t) i] = stacker::clamp01 (sk.f (name + "Time" + juce::String (i), defaults.shape.pos[(size_t) i]));
        }
        e.sanitise();
        return e;
    }

    // Reads mod envelope k ('BPMEnv1..4'), the source of modulation slots: the same layout as the noise envelope.
    // Missing attributes: Default.sk (0 -> 1 at the middle -> 0, Division 0.8, Loop off).
    ModEnvelope readModEnvelope (const Sk& sk, int k)
    {
        ModEnvelope e;
        const juce::String name ("BPMEnv" + juce::String (k + 1));
        e.mode = sk.on (name + "Switch") ? EnvelopeMode::shape : EnvelopeMode::off;
        e.division = stacker::noiseDivisionStep (sk.f (name + "Division", 0.8f));
        e.loop = sk.on (name + "Loop");
        constexpr float defaultLevel[] { 0.0f, 1.0f, 0.0f };
        constexpr float defaultPos[] { 0.0f, 0.5f, 1.0f };
        e.shape.numPoints = stacker::envelopePoints (sk.f (name + "EndPoint", 2.0f / 7.0f));
        for (int i = 0; i < e.shape.numPoints; ++i)
        {
            const auto n = juce::String (i + 1);
            e.shape.level[(size_t) i] = stacker::clamp01 (sk.f (name + "Level" + n, i < 3 ? defaultLevel[i] : 0.0f));
            e.shape.curve[(size_t) i] = sk.f (name + "Curve" + n, 0.5f);
            if (i > 0)
                e.shape.pos[(size_t) i] = stacker::clamp01 (sk.f (name + "Time" + juce::String (i), i < 3 ? defaultPos[i] : 1.0f));
        }
        e.sanitise();
        return e;
    }

    // Differences up to this value count as neutral (many presets store 0.001 instead of 0).
    bool differs (float value, float neutral) { return std::abs (value - neutral) > 0.002f; }

    // Adds notes for settings that the import does not read. This function only reads the preset and
    // adds text; it must not change the sound. A note appears only when the function is on and its
    // channel sounds. Missing attributes count as neutral. Neutral values: see Default.sk.
    // A channel sounds when it is not muted, its fader is above 0.001, and it has a source: a sample path,
    // or for the synth an oscillator that is on or noise with a level above 0.
    std::array<bool, numChannels> channelSounds (const Sk& sk)
    {
        const bool oscOn = sk.on ("SynthActive");
        const bool noiseOn = sk.on ("SynthNoiseActive") && sk.f ("SynthNoiseAmp") > 0.0f;
        std::array<bool, numChannels> sounds {};
        for (int ch = 0; ch < numChannels; ++ch)
        {
            const auto n = juce::String (ch + 1);
            const bool hasSource = ch == synthChannel ? (oscOn || noiseOn) : sk.s ("SampleLayerPath" + n).isNotEmpty();
            sounds[(size_t) ch] = hasSource && ! sk.on ("MixerMute" + n) && sk.f ("MixerFader" + n, 0.76f) > 0.001f;
        }
        return sounds;
    }

    juce::String channelName (int ch) { return ch == synthChannel ? juce::String ("Synth") : "Layer " + juce::String (ch + 1); }

    void addNotesForUnreadSettings (const Sk& sk, NoteList& notes)
    {
        auto addNote = [&notes] (int channel, const juce::String& where, const juce::StringArray& items)
        {
            if (! items.isEmpty())
                notes.add (channel, Kind::notConverted, where + ": not converted: " + items.joinIntoString (", "));
        };

        const auto sounds = channelSounds (sk);

        // Normalise, Global Length and Global Tune are converted; the Clip Filter option ('DistOption') and the
        // delay switches Triplet and Dotted have no effect in the original (ERGEBNIS-OFFEN-66).

        // An amp envelope with one point is not measured: it keeps its level to the end.
        for (int ch = 0; ch < numChannels; ++ch)
        {
            const auto n = juce::String (ch + 1);
            if (sounds[(size_t) ch] && (ch == synthChannel || sk.on ("AmpEnv" + n + "Switch"))
                && stacker::envelopePoints (sk.f ("AmpEnv" + n + "EndPoint", 2.0f / 7.0f)) == 1)
                notes.add (ch, Kind::approximated, (ch == synthChannel ? juce::String ("Synth") : "Layer " + n)
                                                       + ": amp envelope with one point is approximated");
        }

        //--- Delay (send A, return 5) and impulse (send B, return 6)
        // Each channel has its own send (VERIFIED, RT30 to RT32).
        auto returnSounds = [&] (const juce::String& send, const juce::String& channel)
        {
            float highest = 0.0f;
            for (int ch = 0; ch < numChannels; ++ch)
                if (sounds[(size_t) ch])
                    highest = juce::jmax (highest, sk.f ("MixerSend" + send + juce::String (ch + 1)));
            return highest > 0.0f && ! sk.on ("MixerMute" + channel) && sk.f ("MixerFader" + channel, 0.76f) > 0.001f;
        };

        if (returnSounds ("B", "6"))
        {
            juce::StringArray items;
            if (sk.on ("ReverbReverse"))
                items.add ("reverse");
            if (differs (sk.f ("ReverbWidth", 0.5f), 0.5f))
                items.add ("width");
            addNote (ImportNote::impulse, "Impulse", items);
        }
    }

    // Number of equal path parts at the end of two paths ('/' as separator, case ignored).
    int commonTailParts (const juce::String& a, const juce::String& b)
    {
        const auto pa = juce::StringArray::fromTokens (a, "/", "");
        const auto pb = juce::StringArray::fromTokens (b, "/", "");
        int n = 0;
        while (n < pa.size() && n < pb.size()
               && pa[pa.size() - 1 - n].equalsIgnoreCase (pb[pb.size() - 1 - n]))
            ++n;
        return n;
    }
}

juce::File DrumStaplerProcessor::findAudioByName (const juce::String& normalisedPath) const
{
    if (! audioIndexValid)
    {
        audioIndex.clear();
        for (const auto& base : { getLibraryFolder(), getStackerFolder() })
            if (base.isDirectory())
                for (const auto& entry : juce::RangedDirectoryIterator (base, true, "*", juce::File::findFiles))
                {
                    auto& list = audioIndex[entry.getFile().getFileName().toLowerCase()];
                    list.addIfNotAlreadyThere (entry.getFile());
                }
        audioIndexValid = true;
    }

    const auto found = audioIndex.find (fileNameOf (normalisedPath).toLowerCase());
    if (found == audioIndex.end())
        return {};

    // Several files can have the same name: take the one whose folders match best.
    juce::File best;
    int bestParts = -1;
    for (const auto& candidate : found->second)
    {
        const int parts = commonTailParts (normalisedPath, candidate.getFullPathName().replaceCharacter ('\\', '/'));
        if (parts > bestParts)
        {
            bestParts = parts;
            best = candidate;
        }
    }
    return best;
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
        for (const auto& base : { getStackerFolder().getChildFile ("AudioFiles"), getLibraryFolder() })
            if (base.isDirectory())
            {
                const auto candidate = base.getChildFile (relative);
                if (candidate.existsAsFile())
                    return candidate;
            }
    }

    // 3. Search by file name. Nearly half of the references in the factory presets need this.
    return findAudioByName (normalised);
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

bool DrumStaplerProcessor::importStackerPreset (const juce::File& file, juce::StringArray& texts)
{
    std::vector<ImportNote> records;
    const bool ok = importStackerPreset (file, records);
    texts.clear();
    for (const auto& note : records)
        texts.add (note.text);
    return ok;
}

bool DrumStaplerProcessor::importStackerPreset (const juce::File& file, std::vector<ImportNote>& records)
{
    records.clear();
    NoteList notes { records };
    auto xml = juce::XmlDocument::parse (file);
    if (xml == nullptr || ! xml->hasTagName ("Stacker"))
        return false;

    const Sk sk { *xml };
    resetAllParameters();
    for (int i = 0; i < numSampleLayers; ++i)
        clearLayer (i);
    loadImpulse ({});

    EnvelopeSet envs;
    envs.stackerSynthAmp = std::clamp (sk.f ("SynthAmp", 1.0f), 0.0f, 1.0f);

    // Stacker mixer channel index (1-based) for each DrumStapler channel.
    auto idx = [] (int channel) { return juce::String (channel + 1); };

    //--- Mixer and filters (all four channels)
    const auto sounds = channelSounds (sk);
    constexpr float maxResonance = 10.0f, maxEqHz = 20000.0f;     // ends of the DrumStapler controls
    for (int ch = 0; ch < numChannels; ++ch)
    {
        const auto n = idx (ch);
        setParamValue (channelId (ch, ids::gain), stacker::channelFaderDb (sk.f ("MixerFader" + n, 0.76f)));
        setParamValue (channelId (ch, ids::mute), sk.f ("MixerMute" + n));
        setParamValue (channelId (ch, ids::solo), sk.f ("MixerSolo" + n));

        setParamValue (channelId (ch, ids::filterOn), sk.on ("FilterBandSwitch" + n) ? 1.0f : 0.0f);
        setParamValue (channelId (ch, ids::lowCut),  stacker::filterFrequencyHz (sk.f ("FilterBandLo" + n, 0.0f)));
        setParamValue (channelId (ch, ids::highCut), stacker::filterFrequencyHz (sk.f ("FilterBandHi" + n, 1.0f)));
        // The Q acts only with the type Rez; the other types play with Q 0. Rez is 12 dB with resonance.
        setParamValue (channelId (ch, ids::filterSlope), (float) stacker::filterSlopeIndex (sk.f ("FilterBandSlope" + n, 1.0f)));
        const bool rez = stacker::filterSlopeIsRez (sk.f ("FilterBandSlope" + n, 1.0f));
        const float lowQ = stacker::filterResonanceQ (rez ? sk.f ("FilterBandLoQ" + n) : 0.0f);
        const float highQ = stacker::filterResonanceQ (rez ? sk.f ("FilterBandHiQ" + n) : 0.0f);
        setParamValue (channelId (ch, ids::lowRes),  juce::jmin (lowQ, maxResonance));
        setParamValue (channelId (ch, ids::highRes), juce::jmin (highQ, maxResonance));
        if (sounds[(size_t) ch] && sk.on ("FilterBandSwitch" + n) && juce::jmax (lowQ, highQ) > maxResonance)
            notes.add (ch, Kind::approximated, channelName (ch) + ": filter resonance above Q 10 is limited");

        // Insert EQ: attribute names have the band first, then the channel ("EQGain12").
        setParamValue (channelId (ch, ids::eqOn), sk.on ("EQSwitch" + n) ? 1.0f : 0.0f);
        const std::array<std::array<const juce::String*, 4>, 2> eqIds {{
            { &ids::eq1Mode, &ids::eq1Freq, &ids::eq1Gain, &ids::eq1Q },
            { &ids::eq2Mode, &ids::eq2Freq, &ids::eq2Gain, &ids::eq2Q } }};
        for (int band = 0; band < 2; ++band)
        {
            const auto b = juce::String (band + 1) + n;
            const auto& id = eqIds[(size_t) band];
            setParamValue (channelId (ch, *id[0]), (float) stacker::eqMode (sk.f ("EQMode" + b, 1.0f)));
            const float eqHz = stacker::eqFrequencyHz (sk.f ("EQFrequency" + b, 0.5f));
            setParamValue (channelId (ch, *id[1]), juce::jmin (eqHz, maxEqHz));
            if (eqHz > maxEqHz && sounds[(size_t) ch] && sk.on ("EQSwitch" + n)
                && std::abs (stacker::eqGainDb (sk.f ("EQGain" + b, 0.5f))) > 0.01f)
                notes.add (ch, Kind::approximated, channelName (ch) + ": EQ frequency above 20 kHz is limited");
            setParamValue (channelId (ch, *id[2]), stacker::eqGainDb (sk.f ("EQGain" + b, 0.5f)));
            setParamValue (channelId (ch, *id[3]), stacker::eqQ (sk.f ("EQQ" + b, 0.5f)));
        }

        // Clip Filter ("Dist")
        setParamValue (channelId (ch, ids::clipOn), sk.on ("DistSwitch" + n) ? 1.0f : 0.0f);
        setParamValue (channelId (ch, ids::clipDrive), sk.f ("DistDrive" + n));
        setParamValue (channelId (ch, ids::clipModel), (float) stacker::clipModel (sk.f ("DistMode" + n)));
        setParamValue (channelId (ch, ids::clipFilterMode), (float) stacker::clipFilterMode (sk.f ("DistFilterMode" + n)));
        setParamValue (channelId (ch, ids::clipCutoff), stacker::frequencyHz (sk.f ("DistFilter" + n, 0.602949f)));
        setParamValue (channelId (ch, ids::clipRes), stacker::resonanceQ (sk.f ("DistBandwidth" + n)));
        setParamValue (channelId (ch, ids::clipPost), sk.on ("DistFilterPos" + n) ? 1.0f : 0.0f);
        setParamValue (channelId (ch, ids::clipMix), sk.f ("DistMix" + n, 1.0f));

        // Flanger (calibration, packages 50 to 60): delay and depth through the curves of the display, the speed
        // as a period or, with Sync, a note value. 'FlangerDotted' has no effect in the original. Values are
        // rounded to six places, so that the defaults of Stacker give exactly the defaults of DrumStapler.
        auto round6 = [] (double v) { return (float) (std::round (v * 1.0e6) / 1.0e6); };
        setParamValue (channelId (ch, ids::flOn), sk.on ("FlangerSwitch" + n) ? 1.0f : 0.0f);
        setParamValue (channelId (ch, ids::flMode), sk.f ("FlangerMode" + n) > 0.5f ? 1.0f : 0.0f);
        setParamValue (channelId (ch, ids::flDelay), round6 (25.0 * std::expm1 (4.0 * (double) sk.f ("FlangerDelay" + n, 0.28636807f)) / std::expm1 (4.0)));
        setParamValue (channelId (ch, ids::flDepth), round6 (std::expm1 (2.0 * (double) sk.f ("FlangerModRate" + n, 0.24701436f)) / std::expm1 (2.0)));
        setParamValue (channelId (ch, ids::flShape), (float) stacker::flangerShapeIndex (sk.f ("FlangerModSource" + n)));
        const float flSpeed = sk.f ("FlangerModSpeed" + n, 0.5f);
        setParamValue (channelId (ch, ids::flPeriod), round6 (stacker::flangerPeriodSeconds (flSpeed)));
        setParamValue (channelId (ch, ids::flSync), sk.on ("FlangerSync" + n) ? 1.0f : 0.0f);
        setParamValue (channelId (ch, ids::flNote), (float) stacker::flangerSyncStep (flSpeed));
        setParamValue (channelId (ch, ids::flTriplet), sk.on ("FlangerTriplet" + n) ? 1.0f : 0.0f);
        setParamValue (channelId (ch, ids::flRetrig), sk.on ("FlangerOscRetrigger" + n) ? 1.0f : 0.0f);
        setParamValue (channelId (ch, ids::flPhase), sk.f ("FlangerModPhase" + n));
        setParamValue (channelId (ch, ids::flFeedback), round6 (0.999 * (double) sk.f ("FlangerFeedback" + n, 0.5005005f)));
        setParamValue (channelId (ch, ids::flNegative), sk.on ("FlangerFeedbackMode" + n) ? 1.0f : 0.0f);
        setParamValue (channelId (ch, ids::flMix), sk.f ("FlangerMix" + n, 0.5f));
        // VERIFIED (ERGEBNIS-OFFEN-56, -57): 'FlangerLowPass' has no effect in the original (all modes), so it is not read.

        // Digitize (calibration, packages 43, 44, 74, 76): the controls are taken as stored. 'LoFiMode' has no
        // effect in the original (ZN0 to ZN2).
        setParamValue (channelId (ch, ids::dgOn), sk.on ("LoFiSwitch" + n) ? 1.0f : 0.0f);
        setParamValue (channelId (ch, ids::dgBits), sk.f ("LoFiBits" + n));
        setParamValue (channelId (ch, ids::dgRate), sk.f ("LoFiRate" + n));
        setParamValue (channelId (ch, ids::dgNoise), sk.f ("LoFiNoise" + n));
        setParamValue (channelId (ch, ids::dgMix), sk.f ("LoFiMix" + n, 1.0f));

        // Mod Shift (ring modulator, calibration, packages 45, 46, 51): mode 2 has no effect and imports as off.
        // 'RingModMIDISwitch' stored 1 means the frequency control. 'RingModWidth' has no effect in the original.
        const int msMode = stacker::modShiftModeIndex (sk.f ("RingModMode" + n));
        setParamValue (channelId (ch, ids::msOn), sk.on ("RingModSwitch" + n) && msMode < 2 ? 1.0f : 0.0f);
        setParamValue (channelId (ch, ids::msMode), msMode == 1 ? 1.0f : 0.0f);
        setParamValue (channelId (ch, ids::msSource), sk.f ("RingModMIDISwitch" + n, 1.0f) > 0.5f ? 0.0f : 1.0f);
        setParamValue (channelId (ch, ids::msFreq),
                       (float) (std::round (stacker::modShiftCarrierHz (sk.f ("RingModFrequency" + n, 0.32572189f)) * 1000.0) / 1000.0));
        setParamValue (channelId (ch, ids::msNote), (float) stacker::modShiftNote (sk.f ("RingModMIDINote" + n, 0.47244096f)));
        setParamValue (channelId (ch, ids::msMix), sk.f ("RingModMix" + n, 0.5f));

        envs.amp[(size_t) ch] = readEnvelope (sk, false, ch);
        envs.pitch[(size_t) ch] = readEnvelope (sk, true, ch);
        // VERIFIED (ERGEBNIS-OFFEN-66, GL1 to GL10): Global Length stretches the amp envelope of each channel whose
        // switch 'GlobalLengthN' is on ('GlobalLengthAmountN' has no effect); a layer without amp envelope keeps its
        // length. The pitch envelope stops early (cutPitchEnvelope).
        if (const float lengthFactor = (float) stacker::globalLengthFactor (sk.f ("GlobalLength", 0.5f));
            differs (lengthFactor, 1.0f) && sk.f ("GlobalLength" + n, 1.0f) > 0.5f)
        {
            auto& amp = envs.amp[(size_t) ch];
            if (amp.usesShape())
                amp.lengthMs = juce::jmin (60000.0f, amp.lengthMs * lengthFactor);
            auto& pitch = envs.pitch[(size_t) ch];
            if (pitch.usesShape() && lengthFactor < 1.0f)
                cutPitchEnvelope (pitch, lengthFactor, ch == synthChannel);
        }
        if (ch == synthChannel)
            envs.noise = readNoiseEnvelope (sk);
        // VERIFIED (ERGEBNIS-OFFEN-65, HZ1 to HZ26): 'PitchEnvNHzMode' does not change the sound; it is ignored.
    }

    // The simple controls get values near the envelope. They sound when the user turns the
    // multi-point envelope off.
    auto applySimpleAmp = [&] (int ch, const juce::String& attackId, const juce::String& holdId,
                               const juce::String& decayId)
    {
        const auto& e = envs.amp[(size_t) ch];
        if (! e.usesShape())
        {
            // Envelope off. The sample layers use the mode OFF and play to the end of the sample. These
            // values are for older versions of DrumStapler, which read OFF as SIMPLE, and for the synth.
            if (holdId.isNotEmpty())
                setParamValue (holdId, 3000.0f);
            setParamValue (decayId, 1000.0f);
            return;
        }
        setParamValue (attackId, e.shape.level[0] < 0.5f ? juce::jmin (20.0f, e.lengthMs * 0.05f) : 0.0f);
        if (holdId.isNotEmpty())
            setParamValue (holdId, 0.0f);
        setParamValue (decayId, e.lengthMs);
    };

    // VERIFIED (ERGEBNIS-OFFEN-66, GN1 to GN10): Global Tune moves the channels whose switch 'GlobalTuneN' is on by
    // whole semitones ('GlobalTuneAmountN' has no effect); with Key Track the semitones add up.
    auto globalTune = [&] (int ch)
    {
        return sk.f ("GlobalTune" + idx (ch), 1.0f) > 0.5f ? stacker::globalTuneSemitones (sk.f ("GlobalTune", 0.5f)) : 0;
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
                notes.add (i, Kind::missingFile, "Layer " + n + ": sample not found: " + fileNameOf (path));
        }

        // The remainder of the transpose value goes to fine tune.
        const float semis = stacker::transposeSemitones (sk.f ("SampleTranspose" + n, 0.5f));
        const float whole = (float) juce::roundToInt (semis);
        const float cents = (semis - whole) * 100.0f + (sk.f ("SampleFineTune" + n, 0.5f) - 0.5f) * 200.0f;
        setParamValue (layerId (i, ids::tune), juce::jlimit (-24.0f, 24.0f, whole + (float) globalTune (i)));
        setParamValue (layerId (i, ids::fine), cents);
        setParamValue (layerId (i, ids::pan), (sk.f ("SamplePan" + n, 0.5f) - 0.5f) * 2.0f);
        setParamValue (layerId (i, ids::reverse), sk.f ("SampleReverse" + n));
        setParamValue (layerId (i, ids::normalise), sk.on ("SampleNormalize" + n) ? 1.0f : 0.0f);
        setParamValue (layerId (i, ids::velSens), sk.f ("Velocity" + n, 1.0f));

        // Start phase is a fraction of the sample length.
        if (auto data = getLayerSample (i))
        {
            const float lengthMs = (float) (data->numFrames() / data->sampleRate * 1000.0);
            setParamValue (layerId (i, ids::start), sk.f ("SampleStartPhase" + n) * lengthMs);
        }
        // End point and loop, VERIFIED (ERGEBNIS-OFFEN-10 to -12): fractions of the whole file; 'SampleLoopRepeats'
        // stores the number of jumps / 100 (0 = endless); 'SampleLoopStartPhase' has no effect in the original.
        setParamValue (layerId (i, ids::end), 100.0f * stacker::clamp01 (sk.f ("SampleEndPhase" + n, 1.0f)));
        setParamValue (layerId (i, ids::loopOn), sk.on ("SampleLoopMode" + n) ? 1.0f : 0.0f);
        setParamValue (layerId (i, ids::loopEnd), 100.0f * stacker::clamp01 (sk.f ("SampleLoopEndPhase" + n, 0.5f)));
        setParamValue (layerId (i, ids::loopRepeats), (float) juce::jlimit (0, 100, (int) std::lround (100.0 * sk.f ("SampleLoopRepeats" + n))));

        applySimpleAmp (i, layerId (i, ids::attack), layerId (i, ids::hold), layerId (i, ids::decay));

        // Stereo tools (calibration, packages 47a to 49c). Global Width shifts the width of each layer whose
        // width switch and 'GlobalWidthN' are on; 'GlobalWidthAmountN' has no effect in the original.
        setParamValue (layerId (i, ids::stereoOn), sk.on ("StereoSwitch" + n) ? 1.0f : 0.0f);
        setParamValue (layerId (i, ids::stereoMode), (float) stacker::stereoModeIndex (sk.f ("StereoMode" + n)));
        setParamValue (layerId (i, ids::phaseLeft), sk.on ("PhaseInvertL" + n) ? 1.0f : 0.0f);
        setParamValue (layerId (i, ids::phaseRight), sk.on ("PhaseInvertR" + n) ? 1.0f : 0.0f);
        const bool widthOn = sk.on ("WidthSwitch" + n);
        float width = sk.f ("StereoWidth" + n, 0.5f);
        if (widthOn && sk.f ("GlobalWidth" + n, 1.0f) > 0.5f)
            width = stacker::clamp01 (width + 2.0f * sk.f ("GlobalWidth", 0.5f) - 1.0f);
        setParamValue (layerId (i, ids::widthOn), widthOn ? 1.0f : 0.0f);
        setParamValue (layerId (i, ids::width), width);
        setParamValue (layerId (i, ids::monoFreq), stacker::monoFrequencyHz (sk.f ("MonoFrequency" + n)));
        setParamValue (layerId (i, ids::sampleDelay), (float) stacker::sampleDelaySamples (sk.f ("SampleDelay" + n, 0.5f)));
    }

    //--- Synth layer (index 4)
    // 'SynthActive' is the switch of the oscillator, 'SynthNoiseActive' the switch of the noise.
    // The synth layer sounds when one of them is on (182 factory presets use the noise alone).
    const bool oscOn = sk.on ("SynthActive");
    const bool noiseOn = sk.on ("SynthNoiseActive") && sk.f ("SynthNoiseAmp") > 0.0f;
    const bool synthOn = oscOn || noiseOn;
    setParamValue (ids::synOn, synthOn ? 1.0f : 0.0f);
    if (synthOn)
    {
        setParamValue (ids::synTune, (float) juce::jlimit (-24, 24, synthTune (sk) + globalTune (synthChannel)));
        const float waveform = sk.f ("SynthWaveform", 0.5f);
        setParamValue (ids::synWave, stacker::clamp01 (waveform));
        // ESTIMATE: the click belongs to the oscillator and is off with it.
        setParamValue (ids::synClick, oscOn ? sk.f ("SynthClick") : 0.0f);
        setParamValue (ids::synOsc, oscOn ? 1.0f : 0.0f);
        setParamValue (ids::synVelSens, sk.f ("Velocity4", 1.0f));

        setParamValue (ids::synDrive, sk.f ("SynthDrive"));
        if (noiseOn)
        {
            setParamValue (ids::synNoise, sk.f ("SynthNoiseAmp"));
            setParamValue (ids::synNoiseMode, (float) stacker::noiseFilterMode (sk.f ("SynthNoiseFilterMode")));
            const float noiseHz = stacker::noiseFilterHz (sk.f ("SynthNoiseFilterFreq", 0.6f));
            setParamValue (ids::synNoiseTone, noiseHz);
            setParamValue (ids::synNoiseRes, stacker::clamp01 (sk.f ("SynthNoiseFilterQ")));
            setParamValue (ids::synNoiseColour, stacker::clamp01 (sk.f ("SynthNoiseColour")));
            setParamValue (ids::synNoiseWidth, stacker::clamp01 (sk.f ("SynthNoiseWidth")));
            setParamValue (ids::synNoiseDecay, envs.amp[(size_t) synthChannel].lengthMs * 0.5f);
        }

        // The pitch envelope is relative to the end frequency. The start frequency and the decay
        // of the simple sweep get matching values for the case that the envelope is turned off.
        const auto& pe = envs.pitch[(size_t) synthChannel];
        setParamValue (ids::synEndFreq, stacker::synthBaseHz);
        setParamValue (ids::synStartFreq, pe.usesShape() ? stacker::synthBaseHz * std::exp2 (pe.shape.level[0] / 12.0f)
                                                : stacker::synthBaseHz);
        if (pe.usesShape())
            setParamValue (ids::synPitchDecay, pe.lengthMs * 0.5f);

        applySimpleAmp (synthChannel, ids::synAttack, {}, ids::synDecay);
    }

    //--- Scatter: fixed time position per layer inside the time range -> layer offsets.
    // VERIFIED (ERGEBNIS-OFFEN-66, SB1, SB2, SB12, SB13): 'ScatterSwitch' has no effect on the offsets.
    // With 'ScatterTimeBPMSwitch' the offset is position x range in beats ('ScatterDivision'); 'ScatterTimeRange',
    // 'ScatterGrid' and 'ScatterSnap' have no effect then (SB2 to SB11).
    {
        const bool sync = sk.on ("ScatterTimeBPMSwitch");
        const float division = sk.f ("ScatterDivision", 0.5f);
        const double rangeBeats = stacker::scatterSyncRangeBeats (division);
        setParamValue (ids::scSync, sync ? 1.0f : 0.0f);
        for (int ch = 0; ch < numChannels; ++ch)
            setParamValue (ch == synthChannel ? ids::synOffsetBeats : layerId (ch, ids::offsetBeats),
                           (float) (stacker::clamp01 (sk.f ("ScatterPos" + idx (ch))) * rangeBeats));
        bool positions = false;
        for (int ch = 0; ch < numChannels; ++ch)
            positions = positions || (sounds[(size_t) ch] && sk.f ("ScatterPos" + idx (ch)) > 0.0f);
        const bool measured = std::abs (division - 0.025f) < 0.002f || std::abs (division - 0.5f) < 0.002f || std::abs (division - 1.0f) < 0.002f;
        if (sync && positions && ! measured)
            notes.add (ImportNote::general, Kind::approximated, "Scatter: the range of this tempo sync division is estimated");
        constexpr float maxOffsetMs = 100.0f;      // end of the offset control
        const float rangeMs = stacker::scatterRangeMs (sk.f ("ScatterTimeRange", 0.378664f));
        bool limited = false;
        for (int ch = 0; ch < numChannels; ++ch)
        {
            const float offsetMs = sk.f ("ScatterPos" + idx (ch)) * rangeMs;
            setParamValue (channelId (ch, ids::offset), juce::jmin (offsetMs, maxOffsetMs));
            limited = limited || (sounds[(size_t) ch] && offsetMs > maxOffsetMs);
        }
        if (limited && ! sk.on ("ScatterTimeBPMSwitch"))
            notes.add (ImportNote::general, Kind::approximated, "Scatter: offsets above 100 ms are limited");
    }

    //--- Sends: delay (A, return channel 5) and impulse (B, return channel 6)
    // VERIFIED (RT30 to RT32): each channel has its own send with the gain stacker::sendGain.
    float sendA = 0.0f, sendB = 0.0f;
    for (int ch = 0; ch < numChannels; ++ch)
    {
        const float a = stacker::clamp01 (sk.f ("MixerSendA" + idx (ch)));
        const float b = stacker::clamp01 (sk.f ("MixerSendB" + idx (ch)));
        setParamValue (channelId (ch, ids::sendDelay), a);
        setParamValue (channelId (ch, ids::sendRoom), b);
        sendA = juce::jmax (sendA, a);
        sendB = juce::jmax (sendB, b);
    }
    // VERIFIED (RT9, ERGEBNIS-OFFEN-63): the return faders 5 and 6 have the curve of the channel faders.
    const float returnA = juce::Decibels::decibelsToGain (stacker::channelFaderDb (sk.f ("MixerFader5", 0.76f)));
    const float returnB = juce::Decibels::decibelsToGain (stacker::channelFaderDb (sk.f ("MixerFader6", 0.76f)));
    setParamValue (ids::pDuck, 0.0f);
    // Delay: time, Sync, feedback (calibration, packages 25, 39, 40, 65, 67, 68). In 'DelayMode' 0 Stacker scales
    // every echo with the feedback, also the first; DrumStapler plays the first echo with the mix, so the mix gets
    // the feedback factor too. In 'DelayMode' 1 'DelayLength' is the number of echoes, each at the full level.
    const float delayTime = sk.f ("DelayTime", 0.5f);
    const float delayLength = sk.f ("DelayLength", 0.5f);
    const bool echoCount = sk.on ("DelayMode");
    const float feedback = stacker::delayFeedback (delayLength);
    setParamValue (ids::pDelayMix, juce::jlimit (0.0f, 1.0f, returnA * (echoCount ? 1.0f : feedback) * stacker::delayEchoLevel));
    setParamValue (ids::pDelayFb, feedback);
    setParamValue (ids::pDelayMode, echoCount ? 1.0f : 0.0f);
    setParamValue (ids::pDelayEchoes, (float) stacker::delayEchoCount (delayLength));
    setParamValue (ids::pDelayWidth, stacker::clamp01 (sk.f ("DelayWidth")));
    setParamValue (ids::pDelaySyncOn, sk.f ("DelaySync", 1.0f) > 0.5f ? 1.0f : 0.0f);
    setParamValue (ids::pDelaySync, (float) stacker::delaySyncStepWithFlags (stacker::delaySyncStep (delayTime),
                                                                             sk.f ("DelayTriplet", 1.0f) > 0.5f, sk.f ("DelayDotted", 1.0f) > 0.5f));
    setParamValue (ids::pDelayFree, (float) stacker::delayFreeMs (delayTime));
    setParamValue (ids::pDelayTone, stacker::frequencyHz (sk.f ("DelayLowPass", 1.0f)));
    // VERIFIED (ERGEBNIS-OFFEN-66): the modulation of the delay time. Triplet and Dotted: see delaySyncStepWithFlags.
    setParamValue (ids::pDelayShape, stacker::clamp01 (sk.f ("DelayShape", 0.5f)));
    setParamValue (ids::pDelayModDepth, stacker::clamp01 (sk.f ("DelayModDepth")));
    setParamValue (ids::pDelayModRate, stacker::clamp01 (sk.f ("DelayModRate")));
    // VERIFIED (ERGEBNIS-OFFEN-64): the return is send x file at the level of fader 6.
    setParamValue (ids::pRoomMix, juce::jlimit (0.0f, 1.0f, returnB));
    setParamValue (ids::pRoomHiPass, (float) stacker::impulseStep (sk.f ("ReverbHiPass", 0.5f)));
    setParamValue (ids::pRoomTune, (float) stacker::impulseStep (sk.f ("ReverbTune", 0.5f)));
    setParamValue (ids::pRoomStart, stacker::clamp01 (sk.f ("ReverbStartPhase", 0.0f)));
    setParamValue (ids::pRoomEnd, stacker::clamp01 (sk.f ("ReverbEndPhase", 1.0f)));
    setParamValue (ids::pRoomSize, sk.f ("ReverbSize", 0.5f));
    setParamValue (ids::pRoomDamp, sk.f ("ReverbDamping", 0.5f));

    const auto irPath = sk.s ("ReverbImpulsePath");
    // VERIFIED (HN, ERGEBNIS-OFFEN-15): without an impulse file Stacker has no reverb at all. DrumStapler would play
    // its algorithmic room then, so the import turns the room off.
    if (irPath.isEmpty())
        setParamValue (ids::pRoomMix, 0.0f);
    else
    {
        const auto irFile = resolveStackerPath (irPath);
        if (! loadImpulse (irFile))
            notes.add (ImportNote::impulse, Kind::missingFile, "Impulse response not found: " + fileNameOf (irPath));
    }

    // Channels 5 and 6 are the delay and impulse return. VERIFIED (ERGEBNIS-OFFEN-63, -64): their filter and EQ band 1
    // act as on the layers, on the output of the return; EQ band 2 has no effect there and is not read. The pump of
    // the delay is 'FXBPMEnv2', the pump of the impulse 'FXBPMEnv3' (RU9, RU11); only 'AmpDepth' acts ('LowDepth',
    // 'HighDepth' do not). ESTIMATE: with 'Switch' off there is no pump (not measured; the 116 factory presets with an
    // impulse pump that the count found all have it on). Missing pump values: Default.sk.
    for (int r = 0; r < numReturns; ++r)
    {
        const auto n = juce::String (5 + r);
        const auto noteKind = r == 0 ? ImportNote::delay : ImportNote::impulse;
        const bool used = (r == 0 ? sendA : sendB) > 0.0f;
        auto id = [r] (const juce::String& base) { return returnId (r, base); };
        setParamValue (id (ids::filterOn), sk.on ("FilterBandSwitch" + n) ? 1.0f : 0.0f);
        setParamValue (id (ids::lowCut),  stacker::filterFrequencyHz (sk.f ("FilterBandLo" + n, 0.0f)));
        setParamValue (id (ids::highCut), stacker::filterFrequencyHz (sk.f ("FilterBandHi" + n, 1.0f)));
        setParamValue (id (ids::filterSlope), (float) stacker::filterSlopeIndex (sk.f ("FilterBandSlope" + n, 1.0f)));
        const bool rez = stacker::filterSlopeIsRez (sk.f ("FilterBandSlope" + n, 1.0f));
        const float lowQ = stacker::filterResonanceQ (rez ? sk.f ("FilterBandLoQ" + n) : 0.0f);
        const float highQ = stacker::filterResonanceQ (rez ? sk.f ("FilterBandHiQ" + n) : 0.0f);
        setParamValue (id (ids::lowRes),  juce::jmin (lowQ, maxResonance));
        setParamValue (id (ids::highRes), juce::jmin (highQ, maxResonance));
        if (used && sk.on ("FilterBandSwitch" + n) && juce::jmax (lowQ, highQ) > maxResonance)
            notes.add (noteKind, Kind::approximated, returnName (r) + ": filter resonance above Q 10 is limited");

        const auto b = "1" + n;
        setParamValue (id (ids::eqOn), sk.on ("EQSwitch" + n) ? 1.0f : 0.0f);
        setParamValue (id (ids::eq1Mode), (float) stacker::eqMode (sk.f ("EQMode" + b, 1.0f)));
        const float eqHz = stacker::eqFrequencyHz (sk.f ("EQFrequency" + b, 0.5f));
        setParamValue (id (ids::eq1Freq), juce::jmin (eqHz, maxEqHz));
        if (eqHz > maxEqHz && used && sk.on ("EQSwitch" + n) && std::abs (stacker::eqGainDb (sk.f ("EQGain" + b, 0.5f))) > 0.01f)
            notes.add (noteKind, Kind::approximated, returnName (r) + ": EQ frequency above 20 kHz is limited");
        setParamValue (id (ids::eq1Gain), stacker::eqGainDb (sk.f ("EQGain" + b, 0.5f)));
        setParamValue (id (ids::eq1Q), stacker::eqQ (sk.f ("EQQ" + b, 0.5f)));

        const int index = 2 + r;
        const auto pumpName = "FXBPMEnv" + juce::String (index);
        envs.pump[(size_t) r] = readNoiseEnvelope (sk, index, r == 0 ? 0.541862f : 0.472554f);
        setParamValue (id (ids::pumpDepth), stacker::clamp01 (sk.f (pumpName + "AmpDepth", r == 0 ? 0.0f : 1.0f)));
        setParamValue (id (ids::pumpLoop), sk.f (pumpName + "Loop", r == 0 ? 1.0f : 0.0f) > 0.5f ? 1.0f : 0.0f);
    }

    //--- Global
    // The level of the original (decision E2): 0.76 gives -8.6 dB. The control ends at -36 dB.
    {
        constexpr float minMasterDb = -36.0f;
        const float masterDb = stacker::masterFaderDb (sk.f ("MixerMasterFader", 0.76f));
        setParamValue (ids::outGain, juce::jmax (minMasterDb, masterDb));
        if (masterDb < minMasterDb)
            notes.add (ImportNote::general, Kind::approximated, "Master fader below -36 dB is limited");
    }
    setParamValue (ids::choke, sk.on ("Polyphonic") ? 0.0f : 1.0f);
    // VERIFIED. 'KeyTracking1..4' are the switches of the four channels ("Classic DM Reverb Kick 03"
    // stores 1/1/0/1 and Stacker shows it); all are on in Default.sk.
    // The root note is MIDI note 60 (the default): VERIFIED for the synth (notes 48, 60 and 72 give 220,
    // 440 and 880 Hz), ESTIMATE for the samples.
    setParamValue (ids::keyTrack, 0.0f);
    for (int ch = 0; ch < numChannels; ++ch)
        setParamValue (channelId (ch, ids::channelKeyTrack), sk.f ("KeyTracking" + idx (ch), 1.0f) > 0.5f ? 1.0f : 0.0f);
    setParamValue (ids::gate, sk.on ("GlobalGate") ? 1.0f : 0.0f);

    //--- Macros and modulation slots
    // The target numbers come from the macro names of the factory presets (for example the macros
    // named "EQ 1" use target 24, "HI-PASS" target 25). Targets 0-7 depend on the kind of layer.
    // VERIFIED. 12 is the Clip Filter drive: the matrix of "Stacker Kick STK 14" shows it.
    // VERIFIED. 7 is Digitize Bits, 8 Digitize Rate (package 32), 10 Digitize Mix (packages 24, 26).
    auto modTarget = [] (int target, bool synth)
    {
        switch (target)
        {
            case 0:  return ModTarget::tune;
            case 1:  return synth ? ModTarget::synthWave : ModTarget::samplePan;   // VERIFIED (ERGEBNIS-19, -20, WS/WG/WM/WP; MP, HK)
            case 2:  return synth ? ModTarget::synthDrive : ModTarget::sampleStart;   // VERIFIED (ERGEBNIS-OFFEN-9, -10)
            case 3:  return synth ? ModTarget::synthClick : ModTarget::sampleLoop;   // VERIFIED (ERGEBNIS-OFFEN-10, -11)
            case 4:  return synth ? ModTarget::noiseColour : ModTarget::none;
            case 5:  return synth ? ModTarget::noiseTone : ModTarget::none;
            case 6:  return synth ? ModTarget::noiseWidth : ModTarget::none;
            case 11: return ModTarget::clipCutoff;
            case 12: return ModTarget::clipDrive;
            case 7:  return ModTarget::digitizeBits;
            case 8:  return ModTarget::digitizeRate;
            case 10: return ModTarget::digitizeMix;
            case 13: return ModTarget::clipMix;
            case 14: return ModTarget::flangerDelay;     // VERIFIED (ERGEBNIS-OFFEN-21/23): +99.8 ms per unit
            case 15: return ModTarget::flangerFeedback;  // VERIFIED (ERGEBNIS-OFFEN-23): +1 per unit
            case 17: return ModTarget::flangerDepth;     // VERIFIED (ERGEBNIS-OFFEN-24): +25.1 ms per unit
            case 18: return ModTarget::flangerMix;       // VERIFIED (ERGEBNIS-OFFEN-25): +1 per unit
            case 21: return ModTarget::eq1Freq;     // VERIFIED (package 36)
            case 22: return ModTarget::eq1Gain;
            case 23: return ModTarget::eq2Freq;
            case 24: return ModTarget::eq2Gain;
            case 25: return ModTarget::lowCut;
            case 26: return ModTarget::highCut;
            default: return ModTarget::none;
        }
    };

    for (int m = 0; m < numMacros; ++m)
    {
        setParamValue (macroId (m), sk.f ("Macro" + juce::String (m + 1)));
        setMacroName (m, sk.s ("MacroName" + juce::String (m + 1)));
    }

    // VERIFIED (ERGEBNIS-OFFEN-62): source index round (10 x): 0..3 = mod envelope 1..4 ('BPMEnv1..4'),
    // 4..7 = macro 1..4, 9 = random per note, 8 and 10 have no effect.
    for (int k = 0; k < numModEnvelopes; ++k)
        envs.mod[(size_t) k] = readModEnvelope (sk, k);

    // A slot acts when it is on and its depth is not the centre value 0.5.
    ModSlots slots;
    int otherSource = 0, otherTarget = 0, envelopeTarget = 0;
    for (int slot = 1; slot <= 9; ++slot)
    {
        const auto m = "Mod" + juce::String (slot);
        if (! sk.on (m + "Switch") || std::abs (sk.f (m + "Depth", 0.5f) - 0.5f) <= 0.001f)
            continue;

        ModSlot s;
        s.macro = stacker::modMacroIndex (sk.f (m + "Source"));
        s.envelope = stacker::modEnvelopeIndex (sk.f (m + "Source"));
        s.channel = stacker::modChannel (sk.f (m + "Layer"));
        s.amount = stacker::modAmount (sk.f (m + "Depth", 0.5f));
        s.bipolar = sk.on (m + "Polarity");
        if (s.envelope >= 0)
            s.macro = 0;
        else if (s.macro < 0)            { ++otherSource; continue; }
        if (s.channel > delayModChannel) { ++otherTarget; continue; }
        const int targetIndex = stacker::modTargetIndex (sk.f (m + "Target"));
        if (s.channel == delayModChannel && s.envelope >= 0) { ++envelopeTarget; continue; }
        if (s.channel == delayModChannel)
        {
            // VERIFIED (ERGEBNIS-OFFEN-52/53): on the master delay target 0 is the time, 1 the length.
            // The other delay targets (width, modulation, EQ) are not measured yet.
            s.target = targetIndex == 0 ? ModTarget::delayTime : targetIndex == 1 ? ModTarget::delayLength : ModTarget::none;
            if (s.target == ModTarget::none) { ++otherTarget; continue; }
            slots.add (s);
            continue;
        }
        if (targetIndex == 9 || targetIndex == 16)
            continue;   // VERIFIED (packages 22, 23): these targets have no effect in Stacker
        s.target = modTarget (targetIndex, s.channel == synthChannel);
        if (s.target == ModTarget::none) { ++otherTarget; continue; }
        if (s.envelope >= 0 && ! isEnvelopeTarget (s.target)) { ++envelopeTarget; continue; }
        if (s.target == ModTarget::tune)
            s.amount *= stacker::modTuneAmountScale;
        slots.add (s);
    }
    setModSlots (slots);
    if (otherSource > 0)
        notes.add (ImportNote::general, Kind::notConverted, "Modulation: " + juce::String (otherSource) + " slot(s) with a source other than a macro are not converted");
    if (otherTarget > 0)
        notes.add (ImportNote::general, Kind::notConverted, "Modulation: " + juce::String (otherTarget) + " macro slot(s) with a target that is not supported yet");
    if (envelopeTarget > 0)
        notes.add (ImportNote::general, Kind::notConverted, "Modulation: " + juce::String (envelopeTarget) + " mod envelope slot(s) with a target that is not supported yet");

    addNotesForUnreadSettings (sk, notes);

    setEnvelopes (envs);
    setPresetSelection ({ file.getFileNameWithoutExtension(), file.getFullPathName() });
    updateEchoHistory();
    sendChangeMessage();
    return true;
}
