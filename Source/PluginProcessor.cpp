#include "PluginProcessor.h"
#include "PluginEditor.h"
#include "StackerCalibration.h"
#include "BinaryData.h"

using namespace ds;

static_assert (envSynthChannel == synthChannel && EnvelopeSet::numEnvChannels == numChannels);

namespace
{
    const juce::Identifier filesTag ("Files");
    const juce::Identifier impulseProp ("impulse");
    const juce::Identifier libraryProp ("library");
    const juce::Identifier presetProp ("preset");
    const juce::Identifier presetFileProp ("presetFile");
    const juce::Identifier factoryPresetProp ("factoryPreset");
    const juce::String factorySamplePrefix ("factory:");
    const juce::Identifier envelopesTag ("Envelopes");
    const juce::Identifier envOnProp ("on");
    const juce::Identifier envModeProp ("mode");
    const juce::Identifier envMsProp ("ms");
    const juce::Identifier envPointsProp ("points");
    const juce::Identifier noiseEnvTag ("Noise4");
    const juce::Identifier envDivisionProp ("division");
    const juce::Identifier envLoopProp ("loop");        // mod envelopes, only written when on
    // Older states may still have the property 'stackerCurves'; it is ignored (the curves of Stacker always apply).
    const juce::Identifier stackerSynthAmpProp ("stackerSynthAmp"); // only written below 1

    const juce::Identifier macrosTag ("Macros");
    const juce::Identifier slotTag ("Slot");
    const juce::Identifier slotMacroProp ("macro");
    const juce::Identifier slotChannelProp ("channel");
    const juce::Identifier slotTargetProp ("target");
    const juce::Identifier slotAmountProp ("amount");
    const juce::Identifier slotBipolarProp ("bipolar");
    const juce::Identifier slotEnvelopeProp ("envelope");   // 1..4: the source is a mod envelope (written only then)
    const juce::Identifier slotOnProp ("on");               // false: the slot is off (written only then)

    juce::Identifier macroNameProp (int macro) { return juce::Identifier ("name" + juce::String (macro + 1)); }

    ModTarget modTargetFromId (const juce::String& id)
    {
        for (int t = 0; t < (int) ModTarget::count; ++t)
            if (id == modTargetId ((ModTarget) t))
                return (ModTarget) t;
        return ModTarget::none;
    }

    juce::Identifier envelopeTag (bool pitch, int channel)
    {
        return juce::Identifier ((pitch ? "Pitch" : "Amp") + juce::String (channel + 1));
    }

    // The names are stored in states and presets; do not rename.
    juce::String envelopeModeName (EnvelopeMode mode)
    {
        return mode == EnvelopeMode::shape ? "shape" : mode == EnvelopeMode::off ? "off" : "simple";
    }

    // Reads the mode. Older states have only 'on'. They and modes that are unknown or not allowed
    // use the same rule: 'on' = multi-point envelope, else the default mode of this envelope.
    EnvelopeMode readEnvelopeMode (const juce::ValueTree& t, bool pitch, int channel)
    {
        const auto name = t.getProperty (envModeProp).toString();
        for (const auto mode : { EnvelopeMode::simple, EnvelopeMode::shape, EnvelopeMode::off })
            if (name == envelopeModeName (mode) && isEnvelopeModeAllowed (pitch, channel, mode))
                return mode;
        return (bool) t.getProperty (envOnProp, false) ? EnvelopeMode::shape : defaultEnvelopeMode (pitch, channel);
    }

    // Points as text: "level,position,curve;level,position,curve;..."
    juce::ValueTree envelopeToTree (const juce::Identifier& tag, const LayerEnvelope& e)
    {
        juce::StringArray points;
        for (int i = 0; i < e.shape.numPoints; ++i)
            points.add (juce::String (e.shape.level[(size_t) i], 6) + "," + juce::String (e.shape.pos[(size_t) i], 6)
                        + "," + juce::String (e.shape.curve[(size_t) i], 6));
        juce::ValueTree t (tag);
        t.setProperty (envModeProp, envelopeModeName (e.mode), nullptr);
        t.setProperty (envOnProp, e.usesShape(), nullptr);     // for older versions, which do not know 'mode'
        t.setProperty (envMsProp, e.lengthMs, nullptr);
        t.setProperty (envPointsProp, points.joinIntoString (";"), nullptr);
        return t;
    }

    juce::Identifier modEnvelopeTag (int k) { return juce::Identifier ("Mod" + juce::String (k + 1)); }
    juce::Identifier pumpEnvelopeTag (int r) { return juce::Identifier (r == 0 ? "PumpDelay" : "PumpRoom"); }

    juce::ValueTree noiseEnvelopeToTree (const NoiseEnvelope& n, const juce::Identifier& tag = noiseEnvTag)
    {
        LayerEnvelope e;
        e.mode = n.mode;
        e.shape = n.shape;
        auto t = envelopeToTree (tag, e);
        t.removeProperty (envMsProp, nullptr);
        t.removeProperty (envOnProp, nullptr);
        t.setProperty (envDivisionProp, n.division, nullptr);
        return t;
    }

    // Without the child (older states) the noise envelope is off.
    NoiseEnvelope noiseEnvelopeFromTree (const juce::ValueTree& t)
    {
        NoiseEnvelope n;
        if (! t.isValid())
            return n;
        n.mode = t.getProperty (envModeProp).toString() == envelopeModeName (EnvelopeMode::shape) ? EnvelopeMode::shape
                                                                                                    : EnvelopeMode::off;
        n.division = (int) t.getProperty (envDivisionProp, 4);
        const auto points = juce::StringArray::fromTokens (t.getProperty (envPointsProp).toString(), ";", "");
        const int count = juce::jmin (maxEnvPoints, points.size());
        if (count > 0)
        {
            n.shape.numPoints = count;
            for (int i = 0; i < count; ++i)
            {
                const auto v = juce::StringArray::fromTokens (points[i], ",", "");
                n.shape.level[(size_t) i] = v[0].getFloatValue();
                n.shape.pos[(size_t) i]   = v[1].getFloatValue();
                n.shape.curve[(size_t) i] = v.size() > 2 ? v[2].getFloatValue() : 0.5f;
            }
        }
        n.sanitise();
        return n;
    }

    LayerEnvelope envelopeFromTree (const juce::ValueTree& t, bool pitch, int channel)
    {
        LayerEnvelope e;
        e.mode = readEnvelopeMode (t, pitch, channel);
        if (! t.isValid())
            return e;

        e.lengthMs = juce::jlimit (1.0f, 60000.0f, (float) t.getProperty (envMsProp, 500.0f));
        const auto points = juce::StringArray::fromTokens (t.getProperty (envPointsProp).toString(), ";", "");
        const int n = juce::jmin (maxEnvPoints, points.size());
        if (n > 0)
        {
            e.shape.numPoints = n;
            for (int i = 0; i < n; ++i)
            {
                const auto v = juce::StringArray::fromTokens (points[i], ",", "");
                e.shape.level[(size_t) i] = v[0].getFloatValue();
                e.shape.pos[(size_t) i]   = v[1].getFloatValue();
                e.shape.curve[(size_t) i] = v.size() > 2 ? v[2].getFloatValue() : 0.5f;
            }
        }
        e.shape.sanitise();
        return e;
    }

    juce::Identifier layerProp (int layer) { return juce::Identifier ("layer" + juce::String (layer + 1)); }

    const juce::XmlElement& factoryPresets()
    {
        static const auto presets = juce::XmlDocument::parse (juce::String::fromUTF8 (BinaryData::factory_presets_xml,
                                                                                    BinaryData::factory_presets_xmlSize));
        jassert (presets != nullptr);
        return *presets;
    }

    juce::PropertiesFile::Options settingsOptions()
    {
        juce::PropertiesFile::Options o;
        o.applicationName = "DrumStapler";
        o.folderName = "DrumStapler";
        o.filenameSuffix = ".settings";
        o.osxLibrarySubFolder = "Application Support";
        return o;
    }

    inline int msToSamples (float ms, double sr) { return juce::jmax (0, (int) std::lround (ms * 0.001 * sr)); }

    // Pan as in Stacker: a linear balance, 0 dB on both sides in the centre (calibration, package 7).
    inline void panGains (float pan, float gain, float& l, float& r)
    {
        l = stacker::panGainLeft (pan) * gain;
        r = stacker::panGainRight (pan) * gain;
    }
}

DrumStaplerProcessor::DrumStaplerProcessor()
    : AudioProcessor (BusesProperties().withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
      apvts (*this, nullptr, "DrumStapler", createParameterLayout())
{
    formatManager.registerBasicFormats();

    settings = std::make_unique<juce::PropertiesFile> (settingsOptions());
    libraryFolder = juce::File (settings->getValue ("libraryFolder"));
    stackerFolder = juce::File (settings->getValue ("stackerFolder"));

    // Default location of a Stacker installation on Windows.
    if (! stackerFolder.isDirectory())
    {
        const auto defaultStacker = juce::File::getSpecialLocation (juce::File::commonApplicationDataDirectory)
                                        .getChildFile ("Sample Magic").getChildFile ("Stacker");
        if (defaultStacker.isDirectory())
            stackerFolder = defaultStacker;
    }
    if (! libraryFolder.isDirectory() && stackerFolder.getChildFile ("AudioFiles").isDirectory())
        libraryFolder = stackerFolder.getChildFile ("AudioFiles");

    apvts.addParameterListener (ids::pDelayMode, this);
    for (auto* id : { &ids::pRoomTune, &ids::pRoomStart, &ids::pRoomEnd })
        apvts.addParameterListener (*id, this);

#if ! DRUMSTAPLER_HEADLESS_TEST
    startTimer (2000);
#endif
}

DrumStaplerProcessor::~DrumStaplerProcessor()
{
    apvts.removeParameterListener (ids::pDelayMode, this);
    for (auto* id : { &ids::pRoomTune, &ids::pRoomStart, &ids::pRoomEnd })
        apvts.removeParameterListener (*id, this);
    cancelPendingUpdate();
    stopTimer();
}

float DrumStaplerProcessor::param (const juce::String& id) const
{
    auto* p = apvts.getRawParameterValue (id);
    jassert (p != nullptr);
    return p != nullptr ? p->load() : 0.0f;
}

void DrumStaplerProcessor::prepareToPlay (double sampleRate, int samplesPerBlock)
{
    currentSampleRate = sampleRate;
    // A host may prepare with a block size of 0; voices, sends and effects all use the same size of at least 1.
    preparedBlockSize = juce::jmax (1, samplesPerBlock);
    sampleClock = 0;
    for (auto& v : voices)
        v.prepare (sampleRate, preparedBlockSize);
    sendBuffer.setSize (4, preparedBlockSize);
    fx.prepare (sampleRate, preparedBlockSize);
    refreshAudioSnapshot (true);
    updateEchoHistory();
    hostTailSeconds.store (tailSecondsFor (readFxSettings()));
}

double DrumStaplerProcessor::tailSecondsFor (const FxSettings& s) const
{
    constexpr double minSeconds = 2.0, maxSeconds = 120.0, hitSeconds = 0.5;
    const double level = std::log (1.0e-4);   // -80 dB, as the WAV export
    // Round trips of a loop with gain g until -80 dB.
    auto passes = [level] (double g)
    {
        g = std::abs (g);
        return g > 1.0e-6 ? std::ceil (level / std::log (std::min (g, 0.999999))) : 0.0;
    };
    double flanger = 0.0;
    for (int ch = 0; ch < numChannels; ++ch)
    {
        if (param (channelId (ch, ids::flOn)) < 0.5f)
            continue;
        const double delayMs = param (channelId (ch, ids::flDelay)), depth = param (channelId (ch, ids::flDepth));
        const double longestMs = (int) param (channelId (ch, ids::flMode)) == 1 ? delayMs * (1.0 + depth)
                                                                              : delayMs + Flanger::hubMs * depth;
        const double g = stacker::flangerFeedbackGain (juce::jlimit (0.0f, 0.999f, param (channelId (ch, ids::flFeedback))),
                                                       param (channelId (ch, ids::flNegative)) > 0.5f);
        flanger = std::max (flanger, std::min ((passes (g) + 1.0) * std::max (longestMs, 0.02) * 0.001, 10.0));
    }
    double returns = 0.0;
    if (s.delayMix > 0.001f && s.delaySeconds > 0.0005)
    {
        const double gap = s.delaySeconds + s.delayModHub;
        returns = s.delayEchoes > 0 ? s.delayEchoes * gap
                                    : (passes (juce::jlimit (0.0f, stacker::maxDelayFeedback(), s.delayFeedback)) + 1.0) * gap;
    }
    if (s.roomMix > 0.001f)
    {
        const double sr = currentSampleRate > 0.0 ? currentSampleRate : 44100.0;
        if (fx.hasImpulse())
            returns = std::max (returns, (fx.impulseLength() + stacker::impulseLatencySamples) / sr);
        else
            // juce::Reverb: comb feedback 0.7 + 0.28 room size, the longest comb 1617 + 23 samples at 44.1 kHz.
            returns = std::max (returns, passes (0.7 + 0.28 * s.roomSize) * (1617.0 + 23.0) / 44100.0);
    }
    return juce::jlimit (minSeconds, maxSeconds, hitSeconds + flanger + returns);
}

void DrumStaplerProcessor::updateEchoHistory()
{
    if ((int) param (ids::pDelayMode) == 1)
        fx.ensureEchoHistory();
}

void DrumStaplerProcessor::parameterChanged (const juce::String& parameterID, float newValue)
{
    if (parameterID == ids::pRoomTune || parameterID == ids::pRoomStart || parameterID == ids::pRoomEnd)
    {
        if (juce::MessageManager::existsAndIsCurrentThread())
            fx.setImpulseShape (impulseShapeFromParams());
        else if (! isNonRealtime())   // offline processBlock applies it
        {
            impulseShapeChanged.store (true);
            triggerAsyncUpdate();
        }
        return;
    }
    if (parameterID != ids::pDelayMode || (int) std::lround (newValue) != 1)
        return;
    if (juce::MessageManager::existsAndIsCurrentThread())
        updateEchoHistory();
    else
        triggerAsyncUpdate();
}

void DrumStaplerProcessor::handleAsyncUpdate()
{
    updateEchoHistory();
    if (impulseShapeChanged.exchange (false))
        fx.setImpulseShape (impulseShapeFromParams());
}

void DrumStaplerProcessor::setNonRealtime (bool nonRealtime) noexcept
{
    juce::AudioProcessor::setNonRealtime (nonRealtime);
    fx.setSynchronousImpulse (nonRealtime);
}

void DrumStaplerProcessor::releaseResources()
{
    for (auto& v : voices)
        v.kill();
    fx.reset();
}

bool DrumStaplerProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    return layouts.getMainOutputChannelSet() == juce::AudioChannelSet::stereo();
}

//==============================================================================
void DrumStaplerProcessor::storeSample (int layer, SampleDataPtr data)
{
    SampleDataPtr old;
    {
        const juce::SpinLock::ScopedLockType sl (slots[(size_t) layer].lock);
        old = std::move (slots[(size_t) layer].data);
        slots[(size_t) layer].data = std::move (data);
    }
    if (old != nullptr)
    {
        const juce::ScopedLock gl (graveyardLock);
        graveyard.push_back (std::move (old));
    }
    sendChangeMessage();
}

bool DrumStaplerProcessor::loadSampleIntoLayer (int layer, const juce::File& file, juce::String* error)
{
    if (! juce::isPositiveAndBelow (layer, numSampleLayers))
        return false;

    auto data = loadSampleFile (formatManager, file, 30.0, error);
    if (data == nullptr)
        return false;

    setMissingSample (layer, {});
    storeSample (layer, std::move (data));
    return true;
}

void DrumStaplerProcessor::clearLayer (int layer)
{
    if (! juce::isPositiveAndBelow (layer, numSampleLayers))
        return;
    setMissingSample (layer, {});
    storeSample (layer, nullptr);
}

DrumStaplerProcessor::MissingMedia DrumStaplerProcessor::getMissingSample (int layer) const
{
    if (! juce::isPositiveAndBelow (layer, numSampleLayers))
        return {};
    const juce::ScopedLock lock (missingLock);
    return missingSamples[(size_t) layer];
}

DrumStaplerProcessor::MissingMedia DrumStaplerProcessor::getMissingImpulse() const
{
    const juce::ScopedLock lock (missingLock);
    return missingImpulse;
}

bool DrumStaplerProcessor::hasMissingMedia() const
{
    const juce::ScopedLock lock (missingLock);
    return missingImpulse.isMissing()
           || std::any_of (missingSamples.begin(), missingSamples.end(), [] (const MissingMedia& m) { return m.isMissing(); });
}

void DrumStaplerProcessor::setMissingSample (int layer, MissingMedia missing)
{
    {
        const juce::ScopedLock lock (missingLock);
        missingSamples[(size_t) layer] = std::move (missing);
    }
    sendChangeMessage();
}

void DrumStaplerProcessor::setMissingImpulse (MissingMedia missing)
{
    {
        const juce::ScopedLock lock (missingLock);
        missingImpulse = std::move (missing);
    }
    sendChangeMessage();
}

SampleDataPtr DrumStaplerProcessor::getLayerSample (int layer) const
{
    if (! juce::isPositiveAndBelow (layer, numSampleLayers))
        return nullptr;
    const juce::SpinLock::ScopedLockType sl (slots[(size_t) layer].lock);
    return slots[(size_t) layer].data;
}

ImpulseShape DrumStaplerProcessor::impulseShapeFromParams() const
{
    ImpulseShape shape;
    shape.tuneStep = (int) param (ids::pRoomTune);
    shape.start = param (ids::pRoomStart);
    shape.end = param (ids::pRoomEnd);
    return shape;
}

bool DrumStaplerProcessor::loadImpulse (const juce::File& file)
{
    bool ok;
    {
        const juce::ScopedLock lock (impulseFileLock);
        ok = fx.loadImpulse (file, impulseShapeFromParams());
        impulseFile = ok ? file : juce::File();
    }
    // A new impulse, or removing it, ends a missing reference; a failed load of a file keeps it.
    if (ok || file == juce::File())
        setMissingImpulse ({});
    sendChangeMessage();
    return ok;
}

juce::File DrumStaplerProcessor::getImpulseFile() const
{
    const juce::ScopedLock lock (impulseFileLock);
    return impulseFile;
}

EnvelopeSet DrumStaplerProcessor::getEnvelopes() const
{
    const juce::SpinLock::ScopedLockType sl (envelopeLock);
    return envelopes;
}

void DrumStaplerProcessor::setEnvelopes (const EnvelopeSet& set)
{
    auto clean = set;
    clean.sanitiseModes();
    for (auto* group : { &clean.amp, &clean.pitch })
        for (auto& e : *group)
            e.shape.sanitise();
    {
        const juce::SpinLock::ScopedLockType sl (envelopeLock);
        envelopes = clean;
        ++envelopeVersion;
    }
    sendChangeMessage();
}

ModSlots DrumStaplerProcessor::getModSlots() const
{
    const juce::SpinLock::ScopedLockType sl (envelopeLock);
    return modSlots;
}

void DrumStaplerProcessor::setModSlots (const ModSlots& slots)
{
    {
        const juce::SpinLock::ScopedLockType sl (envelopeLock);
        modSlots = slots;
        modSlots.num = juce::jlimit (0, maxModSlots, modSlots.num);
        ++envelopeVersion;
    }
    sendChangeMessage();
}

juce::String DrumStaplerProcessor::getMacroName (int macro) const
{
    const juce::ScopedLock lock (namesLock);
    return macroNames[(size_t) juce::jlimit (0, numMacros - 1, macro)];
}

void DrumStaplerProcessor::setMacroName (int macro, const juce::String& name)
{
    const auto newName = name.trim().isEmpty() ? "Macro " + juce::String (macro + 1) : name.trim();
    {
        const juce::ScopedLock lock (namesLock);
        macroNames[(size_t) juce::jlimit (0, numMacros - 1, macro)] = newName;
    }
    sendChangeMessage();
}

juce::File DrumStaplerProcessor::getLibraryFolder() const
{
    const juce::ScopedLock lock (namesLock);
    return libraryFolder;
}

juce::File DrumStaplerProcessor::getStackerFolder() const
{
    const juce::ScopedLock lock (namesLock);
    return stackerFolder;
}

void DrumStaplerProcessor::setLibraryFolder (const juce::File& folder)
{
    {
        const juce::ScopedLock lock (namesLock);
        libraryFolder = folder;
    }
    audioIndexValid = false;
    settings->setValue ("libraryFolder", folder.getFullPathName());
    settings->saveIfNeeded();
    sendChangeMessage();
}

void DrumStaplerProcessor::setStackerFolder (const juce::File& folder)
{
    {
        const juce::ScopedLock lock (namesLock);
        stackerFolder = folder;
    }
    audioIndexValid = false;
    settings->setValue ("stackerFolder", folder.getFullPathName());
    settings->saveIfNeeded();
    if (! getLibraryFolder().isDirectory() && folder.getChildFile ("AudioFiles").isDirectory())
        setLibraryFolder (folder.getChildFile ("AudioFiles"));
    sendChangeMessage();
}

void DrumStaplerProcessor::timerCallback()
{
    updateEchoHistory();

    // Release samples that no voice uses any more.
    const juce::ScopedLock gl (graveyardLock);
    graveyard.erase (std::remove_if (graveyard.begin(), graveyard.end(),
                                     [] (const SampleDataPtr& p) { return p.use_count() <= 1; }),
                     graveyard.end());
}

//==============================================================================
void DrumStaplerProcessor::buildVoiceSetup (int note, int velocity, VoiceSetup& setup)
{
    const double sr = currentSampleRate;
    const float vel = (float) velocity / 127.0f;
    const auto& envs = audioEnvelopes;   // called on the audio thread
    // The measured velocity curve of Stacker (calibration step 4).
    const float velCurve = stacker::velocityCurve (vel);
    const bool keyTrackAll = param (ids::keyTrack) > 0.5f;
    const float noteSemis = (float) (note - (int) param (ids::rootNote));
    auto keySemis = [&] (int ch)
    {
        return keyTrackAll || param (channelId (ch, ids::channelKeyTrack)) > 0.5f ? noteSemis : 0.0f;
    };

    const float scTime = param (ids::scTime);
    const float scGain = param (ids::scGain);
    const float scPitch = param (ids::scPitch);
    const float scSpread = param (ids::scSpread);
    constexpr int numAllLayers = numSampleLayers + 1;
    const auto mod = evaluateMacros (audioModSlots, { param (macroId (0)), param (macroId (1)),
                                                      param (macroId (2)), param (macroId (3)) });

    // Fixed offset of a layer: in ms, or with Scatter Sync in beats of the host tempo (VERIFIED, ERGEBNIS-OFFEN-66,
    // SB2 to SB11: position x range in beats, it follows the tempo).
    const bool scatterSync = param (ids::scSync) > 0.5f;
    auto offsetMs = [&] (const juce::String& msId, const juce::String& beatsId)
    {
        return scatterSync ? (float) (param (beatsId) * 60000.0 / getTempo()) : param (msId);
    };

    // Scatter: each layer gets a time offset. 'Spread' blends from random (0) to an ordered roll (1).
    auto scatterDelayMs = [&] (int layerIndex)
    {
        const float ordered = scTime * (float) layerIndex / (float) (numAllLayers - 1);
        const float randomPart = scTime * random.nextFloat();
        return scSpread * ordered + (1.0f - scSpread) * randomPart;
    };
    auto scatterGain = [&]
    {
        return juce::Decibels::decibelsToGain ((random.nextFloat() * 2.0f - 1.0f) * scGain);
    };
    auto scatterCents = [&] { return (random.nextFloat() * 2.0f - 1.0f) * scPitch; };

    // Mute and solo: if any channel has solo, only channels with solo play.
    bool anySolo = false;
    for (int ch = 0; ch < numChannels; ++ch)
        anySolo |= param (channelId (ch, ids::solo)) > 0.5f;

    auto channelPlays = [&] (int ch)
    {
        if (param (channelId (ch, ids::mute)) > 0.5f)
            return false;
        return ! anySolo || param (channelId (ch, ids::solo)) > 0.5f;
    };

    auto filterSetup = [&] (int ch)
    {
        ChannelFilterSetup f;
        f.on = param (channelId (ch, ids::filterOn)) > 0.5f;
        // Macros on the layer filters move the control position of Stacker (calibration step 4).
        auto cutoff = [&] (ModTarget t, const juce::String& id)
        {
            return stacker::modulatedFilterHz (param (channelId (ch, id)), mod.get (ch, t));
        };
        f.lowCut = cutoff (ModTarget::lowCut, ids::lowCut);
        f.lowRes = param (channelId (ch, ids::lowRes));
        f.highCut = cutoff (ModTarget::highCut, ids::highCut);
        f.highRes = param (channelId (ch, ids::highRes));
        f.stages = 1 << juce::jlimit (0, 2, (int) param (channelId (ch, ids::filterSlope)));
        return f;
    };

    auto fxSetup = [&] (int ch)
    {
        LayerFxSetup f;
        f.eqOn = param (channelId (ch, ids::eqOn)) > 0.5f;
        // A macro moves the stored value of Stacker (calibration step 9).
        auto eqGain = [&] (ModTarget t, const juce::String& id)
        {
            return stacker::modulatedEqGainDb (param (channelId (ch, id)), mod.get (ch, t));
        };
        auto eqFreq = [&] (ModTarget t, const juce::String& id)
        {
            return stacker::modulatedEqFrequencyHz (param (channelId (ch, id)), mod.get (ch, t));
        };
        f.bands[0] = { (EqMode) (int) param (channelId (ch, ids::eq1Mode)), eqFreq (ModTarget::eq1Freq, ids::eq1Freq),
                       eqGain (ModTarget::eq1Gain, ids::eq1Gain), param (channelId (ch, ids::eq1Q)) };
        f.bands[1] = { (EqMode) (int) param (channelId (ch, ids::eq2Mode)), eqFreq (ModTarget::eq2Freq, ids::eq2Freq),
                       eqGain (ModTarget::eq2Gain, ids::eq2Gain), param (channelId (ch, ids::eq2Q)) };
        f.clipOn = param (channelId (ch, ids::clipOn)) > 0.5f;
        f.drive = mod.unit (ch, ModTarget::clipDrive, param (channelId (ch, ids::clipDrive)));
        f.model = (ClipModel) (int) param (channelId (ch, ids::clipModel));
        f.filterMode = (ClipFilterMode) (int) param (channelId (ch, ids::clipFilterMode));
        f.cutoff = mod.frequency (ch, ModTarget::clipCutoff, param (channelId (ch, ids::clipCutoff)));
        f.resonance = mod.resonance (ch, ModTarget::clipResonance, param (channelId (ch, ids::clipRes)));
        f.filterPost = param (channelId (ch, ids::clipPost)) > 0.5f;
        f.mix = mod.unit (ch, ModTarget::clipMix, param (channelId (ch, ids::clipMix)));

        auto& fl = f.flanger;
        fl.on = param (channelId (ch, ids::flOn)) > 0.5f;
        fl.throughZero = (int) param (channelId (ch, ids::flMode)) == 1;
        // Macros on the flanger act on the times (calibration, packages 32, 38, 71).
        fl.delayMs = (float) juce::jlimit (0.0, Flanger::maxDelayMs,
                                           (double) param (channelId (ch, ids::flDelay)) + stacker::modFlangerDelayMs * mod.get (ch, ModTarget::flangerDelay));
        fl.depth = (float) juce::jlimit (0.0, 1.0, (double) param (channelId (ch, ids::flDepth))
                                                       + stacker::modFlangerDepthMs / Flanger::hubMs * mod.get (ch, ModTarget::flangerDepth));
        fl.shape = (FlangerShape) (int) param (channelId (ch, ids::flShape));
        fl.periodSeconds = flangerPeriodSeconds (ch);
        // With Retrigger the movement starts with the note (plus the phase); the random
        // steps go on with the fixed sequence. Without it the note joins the free-running movement.
        const double clock = flangerClock[(size_t) ch];
        fl.randomIndex = (std::uint32_t) (std::int64_t) std::floor (clock);
        if (param (channelId (ch, ids::flRetrig)) > 0.5f)
        {
            fl.startPhase = (double) param (channelId (ch, ids::flPhase));
            fl.startDelaySeconds = 0.001;     // VERIFIED (SP, TS): the movement starts 1 ms after the note
        }
        else
            fl.startPhase = clock - std::floor (clock);
        const float flFeedback = juce::jlimit (0.0f, 0.999f, param (channelId (ch, ids::flFeedback)) + 0.999f * mod.get (ch, ModTarget::flangerFeedback));
        fl.feedback = stacker::flangerFeedbackGain (flFeedback, param (channelId (ch, ids::flNegative)) > 0.5f);
        fl.mix = mod.unit (ch, ModTarget::flangerMix, param (channelId (ch, ids::flMix)));

        auto& dg = f.digitize;
        dg.on = param (channelId (ch, ids::dgOn)) > 0.5f;
        // Macros (calibration, packages 32 to 35, 76): Bits moves by sign (S) S^2 of the sum of all slots,
        // Rate by S (limited), Mix by S without a limit (packages 24, 26).
        const float bitsSum = mod.get (ch, ModTarget::digitizeBits);
        dg.bits = juce::jlimit (0.0f, 1.0f, param (channelId (ch, ids::dgBits)) + (bitsSum < 0.0f ? -1.0f : 1.0f) * bitsSum * bitsSum);
        dg.rate = mod.unit (ch, ModTarget::digitizeRate, param (channelId (ch, ids::dgRate)));
        dg.noise = param (channelId (ch, ids::dgNoise));
        dg.mix = param (channelId (ch, ids::dgMix)) + mod.get (ch, ModTarget::digitizeMix);
        dg.clock = sampleClock;

        auto& ms = f.modShift;
        ms.on = param (channelId (ch, ids::msOn)) > 0.5f;
        ms.mode = (ModShiftMode) (int) param (channelId (ch, ids::msMode));
        ms.carrierHz = (float) modShiftCarrierHz (ch);
        ms.startPhase = modShiftClock[(size_t) ch];
        ms.mix = param (channelId (ch, ids::msMix));
        return f;
    };

    for (int i = 0; i < numSampleLayers; ++i)
    {
        auto& L = setup.layers[(size_t) i];
        L = {};
        L.active = channelPlays (i);
        if (! L.active)
            continue;

        L.data = getLayerSample (i);
        if (L.data == nullptr)
        {
            L.active = false;
            continue;
        }

        const float velSens = param (layerId (i, ids::velSens));
        const float velGain = 1.0f - velSens * (1.0f - velCurve);
        // VERIFIED (ERGEBNIS-OFFEN-66, NM1 to NM5): Normalise brings the peak of the whole file to 0 dBFS.
        const float normalise = param (layerId (i, ids::normalise)) > 0.5f && L.data->peak > 0.0f ? 1.0f / L.data->peak : 1.0f;
        const float gain = juce::Decibels::decibelsToGain (param (layerId (i, ids::gain)), -60.0f)
                           * velGain * scatterGain() * normalise;
        L.pan = param (layerId (i, ids::pan));
        L.level = gain;
        panGains (stacker::modulatedPan (L.pan, mod.get (i, ModTarget::samplePan)), gain, L.gainL, L.gainR);
        L.sendDelay = (float) stacker::sendGain (param (channelId (i, ids::sendDelay)));
        L.sendRoom = (float) stacker::sendGain (param (channelId (i, ids::sendRoom)));

        const float semis = mod.semitones (i, param (layerId (i, ids::tune))) + (param (layerId (i, ids::fine)) + scatterCents()) / 100.0f + keySemis (i);
        L.rate = (L.data->sampleRate / sr) * std::pow (2.0, (double) semis / 12.0);
        L.startPos = param (layerId (i, ids::start)) * 0.001 * L.data->sampleRate;
        if (const float startSum = mod.get (i, ModTarget::sampleStart); startSum != 0.0f && L.data->numFrames() > 0)
        {
            const double frames = (double) L.data->numFrames();
            L.startPos = stacker::modulatedStartFraction (L.startPos / frames, startSum) * frames;
        }
        {
            const double frames = (double) L.data->numFrames();
            L.endPos = param (layerId (i, ids::end)) * 0.01 * frames;
            L.loopOn = param (layerId (i, ids::loopOn)) > 0.5f;
            L.loopRepeats = juce::roundToInt (param (layerId (i, ids::loopRepeats)));
            double loopEnd = param (layerId (i, ids::loopEnd)) * 0.01;
            if (const float loopSum = mod.get (i, ModTarget::sampleLoop); loopSum != 0.0f && frames > 0.0)
                loopEnd = stacker::modulatedLoopEnd (loopEnd, L.startPos / frames, loopSum);
            L.loopEndPos = loopEnd * frames;
        }
        L.delaySamples = msToSamples (offsetMs (layerId (i, ids::offset), layerId (i, ids::offsetBeats)) + scatterDelayMs (i), sr);
        L.attackSamples = msToSamples (param (layerId (i, ids::attack)), sr);
        L.holdSamples = msToSamples (param (layerId (i, ids::hold)), sr);
        L.decaySamples = juce::jmax (1, msToSamples (param (layerId (i, ids::decay)), sr));
        L.reverse = param (layerId (i, ids::reverse)) > 0.5f;
        L.filter = filterSetup (i);
        L.ampEnv = envs.amp[(size_t) i];
        L.pitchEnv = envs.pitch[(size_t) i];
        L.fx = fxSetup (i);

        auto& st = L.stereo;
        st.stereoOn = param (layerId (i, ids::stereoOn)) > 0.5f;
        st.mode = (StereoMode) juce::jlimit (0, 3, (int) param (layerId (i, ids::stereoMode)));
        st.phaseLeft = param (layerId (i, ids::phaseLeft)) > 0.5f;
        st.phaseRight = param (layerId (i, ids::phaseRight)) > 0.5f;
        st.widthOn = param (layerId (i, ids::widthOn)) > 0.5f;
        st.width = param (layerId (i, ids::width));
        st.monoHz = param (layerId (i, ids::monoFreq));
        st.delaySamples = (int) std::lround (param (layerId (i, ids::sampleDelay)));
    }

    auto& S = setup.synth;
    S = {};
    S.active = param (ids::synOn) > 0.5f && channelPlays (synthChannel);
    if (S.active)
    {
        const float velSens = param (ids::synVelSens);
        const float velGain = 1.0f - velSens * (1.0f - velCurve);
        const float gain = juce::Decibels::decibelsToGain (param (ids::synGain), -60.0f) * velGain * scatterGain();
        panGains (param (ids::synPan), gain, S.gainL, S.gainR);
        S.sendDelay = (float) stacker::sendGain (param (channelId (synthChannel, ids::sendDelay)));
        S.sendRoom = (float) stacker::sendGain (param (channelId (synthChannel, ids::sendRoom)));

        const float pitchFactor = std::pow (2.0f, (mod.semitones (synthChannel, param (ids::synTune)) + keySemis (synthChannel) + scatterCents() / 100.0f) / 12.0f);
        S.waveHarmonics = (float) stacker::modulatedSynthWaveHarmonics (param (ids::synWave), mod.get (synthChannel, ModTarget::synthWave));
        S.waveSquare = stacker::synthWaveIsSquare (param (ids::synWave));
        S.startFreq = param (ids::synStartFreq) * pitchFactor;
        S.endFreq = param (ids::synEndFreq) * pitchFactor;
        S.pitchDecaySamples = (float) msToSamples (param (ids::synPitchDecay), sr);
        S.attackSamples = msToSamples (param (ids::synAttack), sr);
        S.decaySamples = juce::jmax (1, msToSamples (param (ids::synDecay), sr));
        S.noise = param (ids::synNoise);
        S.noiseDecaySamples = (float) juce::jmax (1, msToSamples (param (ids::synNoiseDecay), sr));
        S.noiseMode = (int) param (ids::synNoiseMode);
        S.noiseResonance = stacker::noiseFilterResonance (param (ids::synNoiseRes));
        S.noiseHold = stacker::noiseColourHoldSamples (mod.unit (synthChannel, ModTarget::noiseColour, param (ids::synNoiseColour)), sr);
        S.noiseWidth = juce::jlimit (0.0f, 1.0f, param (ids::synNoiseWidth)
                                                     + stacker::modNoiseWidthStrength * mod.get (synthChannel, ModTarget::noiseWidth));
        S.oscLevel = param (ids::synOsc);
        // A macro moves the control position of Stacker (calibration step 11).
        S.noiseTone = stacker::modulatedNoiseFilterHz (param (ids::synNoiseTone), mod.get (synthChannel, ModTarget::noiseTone));
        S.click = mod.unit (synthChannel, ModTarget::synthClick, param (ids::synClick));
        S.drive = mod.unit (synthChannel, ModTarget::synthDrive, param (ids::synDrive));
        S.delaySamples = msToSamples (offsetMs (ids::synOffset, ids::synOffsetBeats) + scatterDelayMs (numSampleLayers), sr);
        S.filter = filterSetup (synthChannel);
        S.ampEnv = envs.amp[(size_t) synthChannel];
        S.pitchEnv = envs.pitch[(size_t) synthChannel];
        S.noiseEnvelope = envs.noise;
        // VERIFIED (NT1 to NT6, NR9): the length follows the host tempo and is the same at every sample rate.
        S.noiseEnvSamples = juce::jmax (1, (int) std::lround (stacker::noiseEnvelopeBeats (envs.noise.division) * 60.0
                                                              / getTempo() * sr));
        S.oscOutGain = stacker::synthAmpGain (envs.stackerSynthAmp);
        S.fx = fxSetup (synthChannel);
    }

    // Mod envelopes: the slots with an envelope as source and the control values of their targets.
    auto& M = setup.modEnv;
    M = {};
    const auto& allSlots = audioModSlots;
    for (int i = 0; i < allSlots.num; ++i)
    {
        const auto& slot = allSlots.slots[(size_t) i];
        if (slot.on && slot.envelope >= 0 && slot.envelope < numModEnvelopes && slot.channel >= 0 && slot.channel < numChannels
            && isEnvelopeTarget (slot.target))
            M.slots.add (slot);
    }
    if (M.any())
    {
        M.macros = mod;
        for (int k = 0; k < numModEnvelopes; ++k)
        {
            M.envelopes[(size_t) k] = envs.mod[(size_t) k];
            // VERIFIED (HK1, HK4, HK29, HK30): the length follows the host tempo as with the noise envelope.
            M.lengthSamples[(size_t) k] = juce::jmax (1, (int) std::lround (stacker::noiseEnvelopeBeats (envs.mod[(size_t) k].division)
                                                                            * 60.0 / getTempo() * sr));
        }
        for (int ch = 0; ch < numChannels; ++ch)
        {
            auto& c = M.channels[(size_t) ch];
            c.lowCutHz = param (channelId (ch, ids::lowCut));
            c.highCutHz = param (channelId (ch, ids::highCut));
            c.clipCutoffHz = param (channelId (ch, ids::clipCutoff));
            c.clipDrive = param (channelId (ch, ids::clipDrive));
        }
        M.synthWave = param (ids::synWave);
        M.synthDrive = param (ids::synDrive);
        M.noiseColour = param (ids::synNoiseColour);
        M.noiseToneHz = param (ids::synNoiseTone);
    }
}

void DrumStaplerProcessor::handleNoteOn (int note, int velocity)
{
    if (param (ids::choke) > 0.5f)
        for (auto& v : voices)
            v.choke();

    // At most maxVoices sound at once. When they are all in use, the oldest one fades out over 5 ms (as with choke)
    // instead of being cut, and the new hit starts at once on a free voice.
    int sounding = 0;
    DrumVoice* oldest = nullptr;
    for (auto& v : voices)
        if (v.isActive() && ! v.isFading())
        {
            ++sounding;
            if (oldest == nullptr || v.getAge() < oldest->getAge())
                oldest = &v;
        }
    if (sounding >= maxVoices && oldest != nullptr)
        oldest->choke();

    DrumVoice* target = nullptr;
    for (auto& v : voices)
        if (! v.isActive()) { target = &v; break; }

    // Every voice is busy, also the fading ones (many hits within 5 ms): cut the oldest fading voice.
    if (target == nullptr)
    {
        for (auto& v : voices)
            if (v.isFading() && (target == nullptr || v.getAge() < target->getAge()))
                target = &v;
        if (target == nullptr)
            target = oldest != nullptr ? oldest : &voices[0];
        target->kill();
    }

    VoiceSetup setup;
    buildVoiceSetup (note, velocity, setup);
    auto voiceSeed = (juce::uint32) random.nextInt();
#if DRUMSTAPLER_HEADLESS_TEST
    if (useTestSeed)
        voiceSeed = testVoiceSeed;
#endif
    target->start (note, setup, voiceSeed);
    target->setAge (++voiceCounter);
    scopeRestart = true;
}

double DrumStaplerProcessor::flangerPeriodSeconds (int ch) const
{
    if (param (channelId (ch, ids::flSync)) > 0.5f)
        return stacker::flangerSyncQuarters ((int) param (channelId (ch, ids::flNote))) * 60.0 / getTempo()
               * (param (channelId (ch, ids::flTriplet)) > 0.5f ? 2.0 / 3.0 : 1.0);
    return juce::jmax (0.001, (double) param (channelId (ch, ids::flPeriod)));
}

double DrumStaplerProcessor::modShiftCarrierHz (int ch) const
{
    if ((int) param (channelId (ch, ids::msSource)) == 1)
        return juce::MidiMessage::getMidiNoteInHertz ((int) param (channelId (ch, ids::msNote)));
    return (double) param (channelId (ch, ids::msFreq));
}

void DrumStaplerProcessor::renderVoices (juce::AudioBuffer<float>& buffer, int start, int num)
{
    sampleClock += num;
    for (int ch = 0; ch < numChannels; ++ch)
    {
        if (param (channelId (ch, ids::flOn)) > 0.5f)
            flangerClock[(size_t) ch] = std::fmod (flangerClock[(size_t) ch] + num / (flangerPeriodSeconds (ch) * currentSampleRate), 1.0e9);
        if (param (channelId (ch, ids::msOn)) > 0.5f)
        {
            const double c = modShiftClock[(size_t) ch] + num * modShiftCarrierHz (ch) / currentSampleRate;
            modShiftClock[(size_t) ch] = c - std::floor (c);
        }
    }

    // Voices have a scratch buffer of the prepared block size; render in chunks.
    while (num > 0)
    {
        const int n = juce::jmin (num, preparedBlockSize);
        for (auto& v : voices)
            v.render (buffer, sendBuffer, start, n, blockPeaks.data());
        start += n;
        num -= n;
    }
}

void DrumStaplerProcessor::refreshAudioSnapshot (bool wait)
{
    if (wait)
        envelopeLock.enter();
    else if (! envelopeLock.tryEnter())
        return;   // the message thread is writing: keep the last copy, try again next block
    if (audioEnvelopeVersion != envelopeVersion)
    {
        audioEnvelopes = envelopes;
        audioModSlots = modSlots;
        audioEnvelopeVersion = envelopeVersion;
    }
    envelopeLock.exit();
}

FxSettings DrumStaplerProcessor::readMasterFxSettings() const
{
    FxSettings s;
    s.drive = param (ids::fxDrive);
    s.driveMix = param (ids::fxDriveMix);
    s.lowDb = param (ids::fxLow);
    s.midDb = param (ids::fxMid);
    s.midFreq = param (ids::fxMidFreq);
    s.highDb = param (ids::fxHigh);
    s.compThreshold = param (ids::fxCompThr);
    s.compRatio = param (ids::fxCompRatio);
    s.compAttack = param (ids::fxCompAtk);
    s.compRelease = param (ids::fxCompRel);
    s.compMakeupDb = param (ids::fxCompMakeup);
    s.compMix = param (ids::fxCompMix);
    return s;
}

FxSettings DrumStaplerProcessor::readFxSettings() const
{
    std::array<PumpEnvelope, numReturns> pumps;
    ModSlots slots;
    {
        const juce::SpinLock::ScopedLockType sl (envelopeLock);
        pumps = envelopes.pump;
        slots = modSlots;
    }
    return buildFxSettings (slots, pumps);
}

FxSettings DrumStaplerProcessor::buildFxSettings (const ModSlots& slots, const std::array<PumpEnvelope, numReturns>& pumps) const
{
    FxSettings s = readMasterFxSettings();
    s.delaySeconds = param (ids::pDelaySyncOn) > 0.5f ? delaySyncBeats ((int) param (ids::pDelaySync)) * 60.0 / getTempo()
                                                      : param (ids::pDelayFree) * 0.001;
    s.delaySeconds = juce::jmin (s.delaySeconds, FxChain::maxDelaySeconds);    // VERIFIED: at most 4000 ms
    s.delayEchoes = (int) param (ids::pDelayMode) == 1 ? juce::jlimit (1, FxChain::maxDelayEchoes, (int) param (ids::pDelayEchoes)) : 0;
    s.delayFeedback = param (ids::pDelayFb);
    s.delayMix = param (ids::pDelayMix);

    // Macros on the master delay (Stacker: mod layer 4). They act all the time, not only at note-on.
    const auto mod = evaluateMacros (slots, { param (macroId (0)), param (macroId (1)),
                                              param (macroId (2)), param (macroId (3)) });
    s.delaySeconds = stacker::modulatedDelaySeconds (s.delaySeconds, mod.get (delayModChannel, ModTarget::delayTime));
    if (const float lengthSum = mod.get (delayModChannel, ModTarget::delayLength); lengthSum != 0.0f)
    {
        if (s.delayEchoes > 0)
        {
            // ESTIMATE: Length at the lower edge of the echo count, then moved like the feedback.
            const float length = juce::jlimit (0.0f, 1.0f, (float) (s.delayEchoes - 1) / 19.0f + lengthSum);
            s.delayEchoes = stacker::delayEchoCount (length);
        }
        else
        {
            // Imported mixes include the original feedback. Keep that proportional correction at ordinary
            // feedback levels, and fade it out near zero where Mix can be set independently of Feedback.
            constexpr float fullTrackingFeedback = 0.25f;
            const float g = stacker::modulatedDelayFeedback (stacker::delayLengthFromFeedback (s.delayFeedback), lengthSum);
            const float reference = juce::jmax (s.delayFeedback, fullTrackingFeedback);
            const float tracking = s.delayFeedback / reference;
            s.delayMix = juce::jlimit (0.0f, 1.0f, s.delayMix * (1.0f + tracking * (g - s.delayFeedback) / reference));
            s.delayFeedback = g;
        }
    }
    s.delayWidth = param (ids::pDelayWidth);
    s.delayTone = param (ids::pDelayTone);
    s.delayShape = param (ids::pDelayShape);
    s.delayModHub = (float) stacker::delayModHubSeconds (param (ids::pDelayModDepth), s.delayEchoes > 0);
    s.delayModRateHz = (float) stacker::delayModRateHz (param (ids::pDelayModRate));
    s.duck = param (ids::pDuck);
    s.duckReleaseMs = param (ids::pDuckRel);
    s.roomSize = param (ids::pRoomSize);
    s.roomDamp = param (ids::pRoomDamp);
    s.roomMix = param (ids::pRoomMix);
    s.impulseHighPass = (int) param (ids::pRoomHiPass);

    for (int r = 0; r < numReturns; ++r)
    {
        auto& R = s.returns[(size_t) r];
        auto id = [r] (const juce::String& base) { return returnId (r, base); };
        R.filter.on = param (id (ids::filterOn)) > 0.5f;
        R.filter.lowCut = param (id (ids::lowCut));
        R.filter.lowRes = param (id (ids::lowRes));
        R.filter.highCut = param (id (ids::highCut));
        R.filter.highRes = param (id (ids::highRes));
        R.filter.stages = 1 << juce::jlimit (0, 2, (int) param (id (ids::filterSlope)));
        R.eqOn = param (id (ids::eqOn)) > 0.5f;
        R.eq = { (EqMode) (int) param (id (ids::eq1Mode)), param (id (ids::eq1Freq)), param (id (ids::eq1Gain)), param (id (ids::eq1Q)) };
        R.pump = pumps[(size_t) r];
        R.pumpDepth = param (id (ids::pumpDepth));
        R.pumpLoop = param (id (ids::pumpLoop)) > 0.5f;
        // As the noise envelope: the length follows the host tempo.
        R.pumpSamples = juce::jmax (1, (int) std::lround (stacker::noiseEnvelopeBeats (R.pump.division) * 60.0 / getTempo() * currentSampleRate));
    }
    s.outputDb = param (ids::outGain);
    return s;
}

void DrumStaplerProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi)
{
    juce::ScopedNoDenormals noDenormals;
    const int numSamples = buffer.getNumSamples();
    buffer.clear();
    if (sendBuffer.getNumSamples() < numSamples)
        sendBuffer.setSize (4, numSamples, false, false, true);
    sendBuffer.clear (0, numSamples);

    if (auto* ph = getPlayHead())
        if (auto pos = ph->getPosition())
            if (auto bpm = pos->getBpm())
                currentBpm = *bpm;
    refreshAudioSnapshot (false);
    // Offline the shape of the impulse follows the parameters exactly from this block on (see parameterChanged).
    if (isNonRealtime() && fx.hasImpulse())
        fx.setImpulseShape (impulseShapeFromParams());

    if (const int auditionVel = pendingAudition.exchange (0); auditionVel > 0)
    {
        handleNoteOn ((int) param (ids::rootNote), auditionVel);
        fx.noteStarted (0);
    }
    // The release of PLAY is a note-off: like every note-off it gates all sounding voices when Gate is on.
    if (pendingAuditionOff.exchange (false) && param (ids::gate) > 0.5f)
        for (auto& v : voices)
            v.gate();

    int cursor = 0;
    for (const auto meta : midi)
    {
        const auto msg = meta.getMessage();
        const int pos = juce::jlimit (0, numSamples, meta.samplePosition);
        if (pos > cursor)
        {
            renderVoices (buffer, cursor, pos - cursor);
            cursor = pos;
        }

        if (msg.isNoteOn())
        {
            handleNoteOn (msg.getNoteNumber(), msg.getVelocity());
            fx.noteStarted (pos);
        }
        else if (msg.isNoteOff() && param (ids::gate) > 0.5f)
        {
            // VERIFIED (GT11, GQ1, GQ2): every note-off gates all voices that sound, also those of held notes.
            // Stacker starts it at the beginning of the block; here it starts at the note-off.
            for (auto& v : voices)
                v.gate();
        }
        else if (msg.isAllNotesOff() || msg.isAllSoundOff())
            for (auto& v : voices)
                v.choke();
    }
    if (cursor < numSamples)
        renderVoices (buffer, cursor, numSamples - cursor);

    const auto fxSettings = buildFxSettings (audioModSlots, audioEnvelopes.pump);
    fx.process (buffer, sendBuffer, numSamples, fxSettings);
    hostTailSeconds.store (tailSecondsFor (fxSettings));
    updateMetersAndScope (buffer, numSamples);
    midi.clear();
}

void DrumStaplerProcessor::updateMetersAndScope (const juce::AudioBuffer<float>& buffer, int numSamples)
{
    for (size_t ch = 0; ch < blockPeaks.size(); ++ch)
    {
        if (blockPeaks[ch] > channelPeaks[ch].load())
            channelPeaks[ch].store (blockPeaks[ch]);
        blockPeaks[ch] = 0.0f;
    }

    for (int side = 0; side < 2; ++side)
    {
        const float peak = buffer.getMagnitude (side, 0, numSamples);
        if (peak > outputPeaks[(size_t) side].load())
            outputPeaks[(size_t) side].store (peak);
    }

    if (scopeRestart)
    {
        for (auto& bin : scope)
            bin.store (0.0f);
        scopePos = 0;
        scopeRestart = false;
    }

    const int scopeLength = (int) (scopeSeconds * currentSampleRate);
    if (scopePos < 0 || scopePos >= scopeLength)
        return;

    const auto* l = buffer.getReadPointer (0);
    const auto* r = buffer.getReadPointer (1);
    for (int i = 0; i < numSamples && scopePos < scopeLength; ++i, ++scopePos)
    {
        const auto bin = (size_t) ((juce::int64) scopePos * scopeBins / scopeLength);
        const float v = juce::jmax (std::abs (l[i]), std::abs (r[i]));
        if (v > scope[bin].load())
            scope[bin].store (v);
    }
}

//==============================================================================
juce::File DrumStaplerProcessor::resolveFile (const juce::String& path, bool& ambiguous) const
{
    ambiguous = false;
    if (path.isEmpty())
        return {};

    const juce::File f (path);
    if (f.existsAsFile())
        return f;

    // The project may come from another computer: search the library folder by file name. Never pick one of
    // several files of the same name at random: prefer the one in a folder of the same name, else none.
    const auto library = getLibraryFolder();
    if (! library.isDirectory())
        return f;
    juce::Array<juce::File> matches;
    for (const auto& entry : juce::RangedDirectoryIterator (library, true, f.getFileName(), juce::File::findFiles))
        matches.add (entry.getFile());
    if (matches.size() == 1)
        return matches.getFirst();
    if (matches.isEmpty())
        return f;
    juce::Array<juce::File> sameFolder;
    for (const auto& m : matches)
        if (m.getParentDirectory().getFileName() == f.getParentDirectory().getFileName())
            sameFolder.add (m);
    if (sameFolder.size() == 1)
        return sameFolder.getFirst();
    ambiguous = true;
    return {};
}

void DrumStaplerProcessor::getStateInformation (juce::MemoryBlock& destData)
{
    auto state = apvts.copyState();
    state.removeChild (state.getChildWithName (filesTag), nullptr);

    juce::ValueTree files (filesTag);
    for (int i = 0; i < numSampleLayers; ++i)
    {
        auto data = getLayerSample (i);
        const auto path = data == nullptr ? getMissingSample (i).reference : data->file.getFullPathName();
        const auto reference = data != nullptr && data->factoryId.isNotEmpty() ? factorySamplePrefix + data->factoryId : path;
        files.setProperty (layerProp (i), reference, nullptr);
    }
    const auto impulse = getImpulseFile();
    files.setProperty (impulseProp, impulse != juce::File() ? impulse.getFullPathName() : getMissingImpulse().reference, nullptr);
    files.setProperty (libraryProp, getLibraryFolder().getFullPathName(), nullptr);
    const auto selection = getPresetSelection();
    files.setProperty (presetProp, selection.name, nullptr);
    if (selection.filePath.isNotEmpty())
        files.setProperty (presetFileProp, selection.filePath, nullptr);
    if (selection.factory)
        files.setProperty (factoryPresetProp, true, nullptr);
    state.appendChild (files, nullptr);

    state.removeChild (state.getChildWithName (envelopesTag), nullptr);
    juce::ValueTree envTree (envelopesTag);
    const auto envs = getEnvelopes();
    for (int ch = 0; ch < numChannels; ++ch)
    {
        envTree.appendChild (envelopeToTree (envelopeTag (false, ch), envs.amp[(size_t) ch]), nullptr);
        envTree.appendChild (envelopeToTree (envelopeTag (true, ch), envs.pitch[(size_t) ch]), nullptr);
    }
    envTree.appendChild (noiseEnvelopeToTree (envs.noise), nullptr);
    for (int k = 0; k < numModEnvelopes; ++k)
    {
        auto t = noiseEnvelopeToTree (envs.mod[(size_t) k], modEnvelopeTag (k));
        if (envs.mod[(size_t) k].loop)
            t.setProperty (envLoopProp, true, nullptr);
        envTree.appendChild (t, nullptr);
    }
    for (int r = 0; r < numReturns; ++r)
        envTree.appendChild (noiseEnvelopeToTree (envs.pump[(size_t) r], pumpEnvelopeTag (r)), nullptr);
    if (envs.stackerSynthAmp < 1.0f)
        envTree.setProperty (stackerSynthAmpProp, envs.stackerSynthAmp, nullptr);
    state.appendChild (envTree, nullptr);

    state.removeChild (state.getChildWithName (macrosTag), nullptr);
    juce::ValueTree macroTree (macrosTag);
    for (int m = 0; m < numMacros; ++m)
        macroTree.setProperty (macroNameProp (m), getMacroName (m), nullptr);
    const auto slots = getModSlots();
    for (int i = 0; i < slots.num; ++i)
    {
        const auto& s = slots.slots[(size_t) i];
        juce::ValueTree t (slotTag);
        t.setProperty (slotMacroProp, s.macro, nullptr);
        t.setProperty (slotChannelProp, s.channel, nullptr);
        t.setProperty (slotTargetProp, juce::String (modTargetId (s.target)), nullptr);
        t.setProperty (slotAmountProp, s.amount, nullptr);
        t.setProperty (slotBipolarProp, s.bipolar, nullptr);
        if (s.envelope >= 0)
            t.setProperty (slotEnvelopeProp, s.envelope + 1, nullptr);
        if (! s.on)
            t.setProperty (slotOnProp, false, nullptr);
        macroTree.appendChild (t, nullptr);
    }
    state.appendChild (macroTree, nullptr);

    if (auto xml = state.createXml())
        copyXmlToBinary (*xml, destData);
}

void DrumStaplerProcessor::setStateInformation (const void* data, int sizeInBytes)
{
    auto xml = getXmlFromBinary (data, sizeInBytes);
    if (xml == nullptr || ! xml->hasTagName (apvts.state.getType()))
        return;

    // A project or a DrumStapler preset has no saved import notes.
    clearImportStatus();

    auto state = juce::ValueTree::fromXml (*xml);
    const auto files = state.getChildWithName (filesTag);
    state.removeChild (files, nullptr);

    // States from before the multi-point envelopes have no such child: all envelopes get their default mode.
    const auto envTree = state.getChildWithName (envelopesTag);
    state.removeChild (envTree, nullptr);
    EnvelopeSet envs;
    for (int ch = 0; ch < numChannels; ++ch)
    {
        envs.amp[(size_t) ch] = envelopeFromTree (envTree.getChildWithName (envelopeTag (false, ch)), false, ch);
        envs.pitch[(size_t) ch] = envelopeFromTree (envTree.getChildWithName (envelopeTag (true, ch)), true, ch);
    }
    envs.noise = noiseEnvelopeFromTree (envTree.getChildWithName (noiseEnvTag));
    for (int k = 0; k < numModEnvelopes; ++k)
    {
        const auto t = envTree.getChildWithName (modEnvelopeTag (k));
        auto& m = envs.mod[(size_t) k];
        static_cast<NoiseEnvelope&> (m) = noiseEnvelopeFromTree (t);
        m.loop = (bool) t.getProperty (envLoopProp, false);
    }
    for (int r = 0; r < numReturns; ++r)
        envs.pump[(size_t) r] = noiseEnvelopeFromTree (envTree.getChildWithName (pumpEnvelopeTag (r)));
    envs.stackerSynthAmp = juce::jlimit (0.0f, 1.0f, (float) envTree.getProperty (stackerSynthAmpProp, 1.0f));
    setEnvelopes (envs);

    // States without macros (older version): default names, no assignments.
    const auto macroTree = state.getChildWithName (macrosTag);
    state.removeChild (macroTree, nullptr);
    ModSlots slots;
    {
        std::array<juce::String, numMacros> names;
        for (int m = 0; m < numMacros; ++m)
            names[(size_t) m] = macroTree.getProperty (macroNameProp (m), "Macro " + juce::String (m + 1)).toString();
        const juce::ScopedLock lock (namesLock);
        macroNames = names;
    }
    for (const auto& t : macroTree)
    {
        if (! t.hasType (slotTag))
            continue;
        ModSlot s;
        s.macro = juce::jlimit (0, numMacros - 1, (int) t.getProperty (slotMacroProp, 0));
        s.channel = juce::jlimit (0, numModChannels - 1, (int) t.getProperty (slotChannelProp, 0));
        s.target = modTargetFromId (t.getProperty (slotTargetProp).toString());
        s.amount = juce::jlimit (-1.0f, 1.0f, (float) t.getProperty (slotAmountProp, 0.0f));
        s.bipolar = (bool) t.getProperty (slotBipolarProp, false);
        const int envelope = (int) t.getProperty (slotEnvelopeProp, 0);
        s.envelope = envelope >= 1 && envelope <= numModEnvelopes ? envelope - 1 : -1;
        s.on = (bool) t.getProperty (slotOnProp, true);
        slots.add (s);
    }
    setModSlots (slots);

    // Parameters that are missing (older version) get their defaults: replaceState() adds them to the
    // new state, and JUCE then sets the default value. testMissingParameters() checks this. The
    // default of a new parameter must therefore keep the sound of older presets.
    apvts.replaceState (state);

    const juce::String lib = files.getProperty (libraryProp).toString();
    if (lib.isNotEmpty())
    {
        const juce::ScopedLock lock (namesLock);
        if (! libraryFolder.isDirectory())
            libraryFolder = juce::File (lib);
    }

    setPresetSelection ({ files.getProperty (presetProp, "Default").toString(),
                          files.getProperty (presetFileProp).toString(),
                          (bool) files.getProperty (factoryPresetProp, false) });

    for (int i = 0; i < numSampleLayers; ++i)
    {
        const auto path = files.getProperty (layerProp (i)).toString();
        bool ambiguous = false;
        if (path.startsWith (factorySamplePrefix))
        {
            setMissingSample (i, {});
            storeSample (i, loadFactorySample (formatManager, path.substring (factorySamplePrefix.length())));
        }
        else if (! loadSampleIntoLayer (i, resolveFile (path, ambiguous)))
        {
            // Keep the reference: saving again must not erase it, and the file may come back.
            clearLayer (i);
            if (path.isNotEmpty())
                setMissingSample (i, { path, ambiguous });
        }
    }

    const auto impulsePath = files.getProperty (impulseProp).toString();
    bool impulseAmbiguous = false;
    if (! loadImpulse (resolveFile (impulsePath, impulseAmbiguous)))
    {
        loadImpulse ({});
        if (impulsePath.isNotEmpty())
            setMissingImpulse ({ impulsePath, impulseAmbiguous });
    }
    updateEchoHistory();
}

bool DrumStaplerProcessor::savePresetFile (const juce::File& file)
{
    juce::MemoryBlock block;
    getStateInformation (block);
    auto xml = getXmlFromBinary (block.getData(), (int) block.getSize());
    if (xml == nullptr)
        return false;

    // A portable preset has a name, but no browser source or preset file path.
    if (auto* files = xml->getChildByName (filesTag))
    {
        files->setAttribute (presetProp, file.getFileNameWithoutExtension());
        files->removeAttribute (presetFileProp);
        files->removeAttribute (factoryPresetProp);
    }
    if (! xml->writeTo (file))
        return false;

    setPresetSelection ({ file.getFileNameWithoutExtension(), file.getFullPathName() });
    sendChangeMessage();
    return true;
}

juce::File DrumStaplerProcessor::getPresetFolder()
{
    auto folder = juce::File::getSpecialLocation (juce::File::userDocumentsDirectory)
                      .getChildFile ("DrumStapler").getChildFile ("Presets");
    folder.createDirectory();
    return folder;
}

juce::StringArray DrumStaplerProcessor::getLastImportNotes() const
{
    const juce::ScopedLock sl (importNotesLock);
    juce::StringArray texts;
    for (const auto& note : lastImportNotes)
        texts.add (note.text);
    return texts;
}

std::vector<ds::ImportNote> DrumStaplerProcessor::getLastImportNoteRecords() const
{
    const juce::ScopedLock sl (importNotesLock);
    return lastImportNotes;
}

bool DrumStaplerProcessor::hasImportStatus() const
{
    const juce::ScopedLock sl (importNotesLock);
    return importStatus;
}

void DrumStaplerProcessor::clearImportStatus()
{
    const juce::ScopedLock sl (importNotesLock);
    lastImportNotes.clear();
    importStatus = false;
}

bool DrumStaplerProcessor::loadPresetFile (const juce::File& file)
{
    auto importStacker = [this, &file]
    {
        std::vector<ds::ImportNote> notes;
        if (! importStackerPreset (file, notes))
            return false;

        const juce::ScopedLock sl (importNotesLock);
        lastImportNotes = std::move (notes);
        importStatus = true;
        return true;
    };
    if (file.hasFileExtension ("sk"))
        return importStacker();

    auto xml = juce::XmlDocument::parse (file);
    if (xml == nullptr)
        return false;

    // Some Stacker presets have no file extension.
    if (xml->hasTagName ("Stacker"))
        return importStacker();

    if (! xml->hasTagName (apvts.state.getType()))
        return false;

    auto* files = xml->getChildByName (filesTag);
    if (files == nullptr)
        files = xml->createNewChildElement (filesTag);
    files->setAttribute (presetProp, file.getFileNameWithoutExtension());
    files->setAttribute (presetFileProp, file.getFullPathName());
    files->removeAttribute (factoryPresetProp);

    juce::MemoryBlock block;
    copyXmlToBinary (*xml, block);
    setStateInformation (block.getData(), (int) block.getSize());
    return true;
}

DrumStaplerProcessor::PresetSelection DrumStaplerProcessor::getPresetSelection() const
{
    const juce::ScopedLock lock (presetSelectionLock);
    return presetSelection;
}

void DrumStaplerProcessor::setPresetSelection (PresetSelection selection)
{
    const juce::ScopedLock lock (presetSelectionLock);
    presetSelection = std::move (selection);
}

juce::StringArray DrumStaplerProcessor::getFactoryPresetNames()
{
    juce::StringArray names;
    for (auto* preset : factoryPresets().getChildIterator())
        names.add (preset->getChildByName (filesTag)->getStringAttribute (presetProp));
    return names;
}

bool DrumStaplerProcessor::loadFactoryPreset (const juce::String& name)
{
    for (auto* preset : factoryPresets().getChildIterator())
    {
        if (preset->getChildByName (filesTag)->getStringAttribute (presetProp) != name)
            continue;

        juce::XmlElement xml (*preset);
        xml.getChildByName (filesTag)->setAttribute (factoryPresetProp, true);
        juce::MemoryBlock state;
        copyXmlToBinary (xml, state);
        setStateInformation (state.getData(), (int) state.getSize());
        return true;
    }
    return false;
}

//==============================================================================
juce::AudioBuffer<float> DrumStaplerProcessor::renderHitOffline (const juce::MemoryBlock& state, double sampleRate,
                                                                std::optional<double> maxSeconds, int velocity, double bpm,
                                                                const DrumStaplerProcessor* source, bool* complete)
{
    constexpr int blockSize = 512;
    constexpr double maxAutomaticSeconds = 120.0; // a user sound can contain a loop or infinite feedback
    DrumStaplerProcessor proc;
    proc.currentBpm = bpm;
    proc.setNonRealtime (true);
    proc.setPlayConfigDetails (0, 2, sampleRate, blockSize);
    proc.prepareToPlay (sampleRate, blockSize);
    proc.setStateInformation (state.getData(), (int) state.getSize());

    // The files may have moved since the source loaded them: render what the source plays from memory.
    if (source != nullptr)
        for (int i = 0; i < numSampleLayers; ++i)
            if (auto data = source->getLayerSample (i); data != nullptr && proc.getLayerSample (i) != data)
            {
                proc.setMissingSample (i, {});
                proc.storeSample (i, std::move (data));
            }
    if (complete != nullptr)
        *complete = ! proc.hasMissingMedia();

    juce::AudioBuffer<float> block (2, blockSize);
    juce::MidiBuffer midi;

    const auto settings = proc.readFxSettings();
    const bool usesImpulse = settings.roomMix > 0.001f && proc.fx.hasImpulse();
    // The convolution loads the impulse on a background thread. Wait only if the return will be heard.
    if (usesImpulse)
    {
        // Until the file is in use the convolution has an impulse of 1 sample; then it fades over 0.05 s.
        for (int tries = 0; tries < 200 && proc.fx.currentImpulseSize() <= 1; ++tries)
        {
            juce::Thread::sleep (10);
            proc.processBlock (block, midi);
        }
        for (int fade = 0; fade < 10; ++fade)
            proc.processBlock (block, midi);
        proc.fx.reset();
    }

    const int total = juce::jmax (1, (int) (maxSeconds.value_or (maxAutomaticSeconds) * sampleRate));
    const float threshold = juce::Decibels::decibelsToGain (-80.0f);
    // An echo or a delayed tap can return after silence. Wait at least one full gap before stopping.
    double quietSeconds = 0.1;
    if (settings.delayMix > 0.001f && settings.delaySeconds > 0.0005)
        quietSeconds = juce::jmax (quietSeconds, settings.delaySeconds + settings.delayModHub);
    if (usesImpulse)
        quietSeconds = juce::jmax (quietSeconds, (proc.fx.currentImpulseSize() + stacker::impulseLatencySamples) / sampleRate);
    const int quietLimit = (int) std::ceil (quietSeconds * sampleRate) + blockSize;
    int quietSamples = 0;
    int rendered = 0;
    juce::AudioBuffer<float> result (2, maxSeconds.has_value() ? total : juce::jmin (total, 4 * (int) sampleRate));

    for (int pos = 0; pos < total; pos += blockSize)
    {
        const int n = juce::jmin (blockSize, total - pos);
        midi.clear();
        if (pos == 0)
            midi.addEvent (juce::MidiMessage::noteOn (1, (int) proc.param (ids::rootNote), (juce::uint8) velocity), 0);

        block.setSize (2, n, false, false, true);
        proc.processBlock (block, midi);
        rendered = pos + n;
        if (rendered > result.getNumSamples())
            result.setSize (2, juce::jmin (total, juce::jmax (rendered, 2 * result.getNumSamples())), true);
        for (int ch = 0; ch < 2; ++ch)
            result.copyFrom (ch, pos, block, ch, 0, n);

        if (! maxSeconds.has_value())
        {
            const bool voicesActive = std::any_of (proc.voices.begin(), proc.voices.end(),
                                                   [] (const DrumVoice& voice) { return voice.isActive(); });
            quietSamples = voicesActive || block.getMagnitude (0, n) > threshold ? 0 : quietSamples + n;
            // A later echo can follow a silent one (Width and pan, a pump): stop only when the delay holds
            // nothing that can still come back (issue #68).
            if (quietSamples >= quietLimit)
            {
                if (! proc.fx.delayHoldsSignal (threshold))
                    break;
                quietSamples = 0;
            }
        }
    }

    // Trim the silent tail (below -80 dB) and add a short fade out.
    int last = 0;
    for (int ch = 0; ch < 2; ++ch)
    {
        const auto* d = result.getReadPointer (ch);
        for (int i = rendered - 1; i > last; --i)
            if (std::abs (d[i]) > threshold) { last = i; break; }
    }
    const int fade = juce::jmin (last + 1, (int) (0.005 * sampleRate));
    const int length = juce::jmax (1, last + 1);
    result.setSize (2, length, true, true, true);
    if (fade > 1)
        result.applyGainRamp (length - fade, fade, 1.0f, 0.0f);

    proc.releaseResources();
    return result;
}

bool DrumStaplerProcessor::writeWavFile (const juce::AudioBuffer<float>& buffer, double sampleRate, const juce::File& file)
{
    if (! std::isfinite (sampleRate) || sampleRate <= 0.0 || buffer.getNumChannels() == 0
        || buffer.getNumSamples() == 0 || file.isDirectory())
        return false;

    juce::TemporaryFile temporary (file);
    auto fileStream = temporary.getFile().createOutputStream();
    auto* statusStream = fileStream.get();
    std::unique_ptr<juce::OutputStream> stream (std::move (fileStream));
    if (stream == nullptr)
        return false;

    juce::WavAudioFormat wav;
    const auto options = juce::AudioFormatWriterOptions{}
                             .withSampleRate (sampleRate)
                             .withNumChannels (buffer.getNumChannels())
                             .withBitsPerSample (24);
    auto writer = wav.createWriterFor (stream, options);   // takes ownership of the stream on success
    if (writer == nullptr)
        return false;

    if (! writer->writeFromAudioSampleBuffer (buffer, 0, buffer.getNumSamples())
        || ! writer->flush() || statusStream->getStatus().failed())
        return false;

    writer.reset();  // Close the WAV before replacing the target, especially on Windows.
    return temporary.overwriteTargetFileWithTemporary();
}

//==============================================================================
juce::AudioProcessorEditor* DrumStaplerProcessor::createEditor()
{
    return new DrumStaplerEditor (*this);
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    auto processor = std::make_unique<DrumStaplerProcessor>();
    processor->loadFactoryPreset ("Punch Kick");
    return processor.release();
}
