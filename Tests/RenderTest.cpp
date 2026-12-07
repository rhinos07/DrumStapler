// Headless test: loads samples, plays notes, checks the output and the state round trip.
// It also writes WAV files and a screenshot of the editor to the output folder.

#include "PluginProcessor.h"
#include "PluginEditor.h"
#include "StackerCalibration.h"
#include "FxChain.h"
#include "Flanger.h"
#include "EnvelopeEditor.h"
#include "DrumVoice.h"
#include "FileNames.h"
#include "ValueText.h"
#include <map>
#include <set>
#include <tuple>
#include <thread>
#include <complex>
#include <iostream>
#include <thread>

using namespace ds;

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter();

namespace
{
// Runs the master chain with the input of the buffer on both sends (delay and room), as before the sends.
void processWithSends (FxChain& chain, juce::AudioBuffer<float>& buffer, int numSamples, const FxSettings& settings)
{
    juce::AudioBuffer<float> sends (4, numSamples);
    for (int ch = 0; ch < 4; ++ch)
        sends.copyFrom (ch, 0, buffer, ch % 2, 0, numSamples);
    chain.process (buffer, sends, numSamples, settings);
}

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

// A MIDI event for renderEvents: velocity 0 is a note-off.
struct NoteEvent
{
    double time = 0.0;   // seconds
    int note = 60;
    int velocity = 0;
};

// Renders 'seconds' of audio with the given note-ons and note-offs (sample-accurate).
juce::AudioBuffer<float> renderEvents (DrumStaplerProcessor& p, double sr, int blockSize, double seconds,
                                       const std::vector<NoteEvent>& events)
{
    const int total = (int) (seconds * sr);
    juce::AudioBuffer<float> out (2, total);
    juce::AudioBuffer<float> block (2, blockSize);
    for (int pos = 0; pos < total; pos += blockSize)
    {
        const int n = juce::jmin (blockSize, total - pos);
        block.setSize (2, n, false, false, true);
        juce::MidiBuffer midi;
        for (const auto& e : events)
        {
            const int s = (int) std::lround (e.time * sr);
            if (s >= pos && s < pos + n)
                midi.addEvent (e.velocity > 0 ? juce::MidiMessage::noteOn (1, e.note, (juce::uint8) e.velocity)
                                              : juce::MidiMessage::noteOff (1, e.note), s - pos);
        }
        p.processBlock (block, midi);
        for (int ch = 0; ch < 2; ++ch)
            out.copyFrom (ch, pos, block, ch, 0, n);
    }
    return out;
}

// Renders 'seconds' of audio with notes at the given times (seconds). With 'noteLength' > 0 each note gets a
// note-off after that many seconds; else there is none.
juce::AudioBuffer<float> renderNotes (DrumStaplerProcessor& p, double sr, int blockSize, double seconds,
                                      std::vector<double> noteTimes, int velocity = 110, int note = 60, double noteLength = -1.0)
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
                midi.addEvent (juce::MidiMessage::noteOn (1, note, (juce::uint8) velocity), s - pos);
            const int off = (int) ((t + noteLength) * sr);
            if (noteLength > 0.0 && off >= pos && off < pos + n)
                midi.addEvent (juce::MidiMessage::noteOff (1, note), off - pos);
        }
        p.processBlock (block, midi);
        for (int ch = 0; ch < 2; ++ch)
            out.copyFrom (ch, pos, block, ch, 0, n);
    }
    return out;
}

void testHitExport (const juce::File& outDir)
{
    constexpr double sr = 48000.0;
    const auto sample = outDir.getChildFile ("export test sample.wav");
    juce::AudioBuffer<float> impulse (1, 200);
    impulse.clear();
    impulse.setSample (0, 0, 0.6f);
    impulse.setSample (0, 40, 0.3f);

    auto p = std::make_unique<DrumStaplerProcessor>();
    const bool ready = DrumStaplerProcessor::writeWavFile (impulse, sr, sample) && p->loadSampleIntoLayer (0, sample);
    check (ready, "hit export: test sample loads");
    if (! ready)
        return;

    setParam (*p, layerId (0, ids::pan), 1.0f);
    setParam (*p, channelId (0, ids::sendDelay), 1.0f);
    setParam (*p, ids::pDelaySyncOn, 1.0f);
    setParam (*p, ids::pDelaySync, 19.0f); // two beats, or two seconds at 60 BPM
    setParam (*p, ids::pDelayMode, 1.0f);
    setParam (*p, ids::pDelayMix, 0.75f);
    setParam (*p, ids::pDelayTone, 20000.0f);
    setParam (*p, ids::pDelayEchoes, 3.0f);
    juce::MemoryBlock state;
    p->getStateInformation (state);

    const auto hit = DrumStaplerProcessor::renderHitOffline (state, sr, std::nullopt, 110, 60.0);
    const int lastEcho = (int) (6.0 * sr);
    check (hit.getNumSamples() > lastEcho && hit.getNumSamples() < 7.0 * sr
           && hit.getMagnitude (1, lastEcho, hit.getNumSamples() - lastEcho) > 0.01f,
           "hit export: a tempo-synced echo after six seconds survives silence between the echoes");

    setParam (*p, ids::pDelayMix, 0.0f);
    p->getStateInformation (state);
    const auto dry = DrumStaplerProcessor::renderHitOffline (state, sr, std::nullopt, 110);
    check (dry.getNumSamples() < (int) (0.1 * sr) && analyse (dry).peak > 0.01f,
           "hit export: a short dry hit is still trimmed");

    const auto target = outDir.getChildFile ("existing export.wav");
    check (target.replaceWithText ("previous export")
           && ! DrumStaplerProcessor::writeWavFile (dry, 0.0, target) && target.loadFileAsString() == "previous export",
           "hit export: a rejected write preserves the previous file");
    juce::WavAudioFormat wav;
    const bool written = DrumStaplerProcessor::writeWavFile (dry, sr, target);
    auto input = target.createInputStream();
    std::unique_ptr<juce::AudioFormatReader> reader (input != nullptr ? wav.createReaderFor (input.release(), true) : nullptr);
    check (written && reader != nullptr && reader->lengthInSamples == dry.getNumSamples(),
           "hit export: a successful replacement is a complete WAV");
}

// Issue #68: the automatic length keeps a later audible echo after a silent one: a Count tap muted by full Width and
// a hard pan, or by a pump on the delay return, in Count and in feedback mode. The automatic render must hold every
// sound of a long reference render and still trim the silence after it.
void testAutoRenderLaterTaps (const juce::File& outDir)
{
    constexpr double sr = 48000.0;
    const auto sample = outDir.getChildFile ("later taps sample.wav");
    juce::AudioBuffer<float> impulse (1, 200);
    impulse.clear();
    impulse.setSample (0, 0, 0.6f);
    impulse.setSample (0, 40, 0.3f);
    if (! DrumStaplerProcessor::writeWavFile (impulse, sr, sample))
    {
        check (false, "auto render later taps: test sample written");
        return;
    }
    const float threshold = juce::Decibels::decibelsToGain (-80.0f);
    auto lastAbove = [] (const juce::AudioBuffer<float>& b, float level)
    {
        int last = -1;
        for (int ch = 0; ch < b.getNumChannels(); ++ch)
            for (int i = b.getNumSamples() - 1; i > last; --i)
                if (std::abs (b.getSample (ch, i)) > level) { last = i; break; }
        return last;
    };
    auto runCase = [&] (const juce::String& name, std::function<void (DrumStaplerProcessor&)> configure, double silentTapSeconds)
    {
        auto p = std::make_unique<DrumStaplerProcessor>();
        if (! p->loadSampleIntoLayer (0, sample))
        {
            check (false, "auto render later taps (" + name + "): sample loads");
            return;
        }
        setParam (*p, channelId (0, ids::sendDelay), 1.0f);
        setParam (*p, ids::pDelaySyncOn, 1.0f);
        setParam (*p, ids::pDelaySync, 19.0f);   // two beats: two seconds at 60 BPM
        setParam (*p, ids::pDelayMix, 0.75f);
        setParam (*p, ids::pDelayTone, 20000.0f);
        configure (*p);
        juce::MemoryBlock state;
        p->getStateInformation (state);
        const auto automatic = DrumStaplerProcessor::renderHitOffline (state, sr, std::nullopt, 110, 60.0);
        const auto reference = DrumStaplerProcessor::renderHitOffline (state, sr, 30.0, 110, 60.0);
        const int refLast = lastAbove (reference, threshold);
        // The tap the case mutes is silent in the reference, so the case really has a silent tap before a loud one.
        const int silentAt = (int) (silentTapSeconds * sr);
        const float silentTap = reference.getMagnitude (silentAt - 2400, 9600);
        const float laterTap = refLast > silentAt ? reference.getMagnitude (silentAt + 4800, refLast - silentAt - 4800 + 1) : 0.0f;
        // Same samples up to the start of the end fades.
        const int fade = (int) (0.005 * sr);
        const int same = juce::jmin (automatic.getNumSamples(), reference.getNumSamples()) - fade;
        double diff = 0.0;
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < same; ++i)
                diff = std::max (diff, (double) std::abs (automatic.getSample (ch, i) - reference.getSample (ch, i)));
        // Both are trimmed after their last sample above -80 dB (then faded), so the lengths are equal and below 30 s.
        check (silentTap < threshold && laterTap > 0.01f && automatic.getNumSamples() == reference.getNumSamples()
                   && reference.getNumSamples() < (int) (29.0 * sr) && diff < 1.0e-6,
               "auto render later taps (" + name + "): the automatic render is as long as a 30 s reference after its trim ("
                   + juce::String (automatic.getNumSamples() / sr, 3) + " s, reference " + juce::String (reference.getNumSamples() / sr, 3)
                   + " s; silent tap " + juce::String (juce::Decibels::gainToDecibels (silentTap), 1) + " dB, later tap "
                   + juce::String (juce::Decibels::gainToDecibels (laterTap), 1) + " dB, difference " + juce::String (diff, 9) + ")");
    };
    // A pump on the delay return that is closed for the first 2.7 s (division 8: 16/3 beats).
    auto closedPump = [] (DrumStaplerProcessor& p)
    {
        auto envelopes = p.getEnvelopes();
        auto& pump = envelopes.pump[0];
        pump.mode = EnvelopeMode::shape;
        pump.division = 8;
        pump.shape.numPoints = 3;
        pump.shape.level = { 0.0f, 0.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f };
        pump.shape.pos   = { 0.0f, 0.5f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f };
        pump.shape.curve = { 0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f };
        p.setEnvelopes (envelopes);
        setParam (p, returnId (0, ids::pumpDepth), 1.0f);
        setParam (p, returnId (0, ids::pumpLoop), 0.0f);
    };
    runCase ("Count, full Width, hard left", [] (DrumStaplerProcessor& p)
    {
        setParam (p, layerId (0, ids::pan), -1.0f);
        setParam (p, ids::pDelayWidth, 1.0f);
        setParam (p, ids::pDelayMode, 1.0f);
        setParam (p, ids::pDelayEchoes, 2.0f);
    }, 2.0);
    runCase ("Count, pump", [&] (DrumStaplerProcessor& p)
    {
        setParam (p, ids::pDelayMode, 1.0f);
        setParam (p, ids::pDelayEchoes, 2.0f);
        closedPump (p);
    }, 2.0);
    runCase ("feedback, pump", [&] (DrumStaplerProcessor& p)
    {
        setParam (p, ids::pDelayMode, 0.0f);
        setParam (p, ids::pDelayFb, 0.3f);
        closedPump (p);
    }, 2.0);
}

juce::Component* findById (juce::Component& parent, const juce::String& id);

void testFactoryPresets (const juce::File& outDir)
{
    const juce::StringArray expected { "Punch Kick", "Deep Kick", "808 Boom", "Hard Kick", "Lo-Fi Kick", "Kick Designer",
                                       "Layered Snare", "Noise Snare", "Arena Snare", "Dub Snare", "Snare Roll", "Rim Shot",
                                       "Clap", "Wide Clap", "Snap",
                                       "Closed Hat", "Open Hat", "Jet Hat", "Shaker Groove",
                                       "Perc Hit", "Tom", "Metal Perc", "Cowbell", "Zap",
                                       "Reverse Swell", "Ping Pong Perc",
                                       "Dub Echo Snare", "Endless Clap", "Dub Rim", "Siren Perc", "Space Kick" };
    const std::array<int, 31> expectedLayers { 1, 0, 0, 1, 1, 0,  1, 0, 1, 1, 1, 2,  3, 3, 2,  1, 1, 1, 1,  0, 0, 1, 0, 0,  2, 1,  1, 2, 1, 0, 1 };
    check (DrumStaplerProcessor::getFactoryPresetNames() == expected, "factory presets: 31 sounds in display order");

    std::unique_ptr<juce::AudioProcessor> instance (createPluginFilter());
    auto& p = static_cast<DrumStaplerProcessor&> (*instance);
    check (p.getPresetName() == "Punch Kick" && p.getLayerSample (0) != nullptr,
           "factory presets: a new plug-in opens with Punch Kick loaded");
    {
        // The EDIT page names the factory sample (it has no file) and an empty layer.
        std::unique_ptr<juce::AudioProcessorEditor> editor (p.createEditor());
        auto text = [&] (const juce::String& pageId)
        {
            auto* page = editor != nullptr ? findById (*editor, pageId) : nullptr;
            auto* label = page != nullptr ? dynamic_cast<juce::Label*> (findById (*page, "sample-file")) : nullptr;
            return label != nullptr ? label->getText() + " | " + label->getTooltip() : juce::String ("(no label)");
        };
        check (text ("edit-S1") == "kick attack | kick attack (factory sample)" && text ("edit-S2") == "No sample | ",
               "factory presets: the EDIT page shows the name of a factory sample (" + text ("edit-S1") + " / " + text ("edit-S2") + ")");
    }

    for (int i = 0; i < expected.size(); ++i)
    {
        const auto& name = expected[i];
        const bool loaded = p.loadFactoryPreset (name) && p.getPresetName() == name;
        if (! loaded)
        {
            check (false, "factory preset loads: " + name);
            continue;
        }

        juce::MemoryBlock state;
        p.getStateInformation (state);
        auto restored = std::make_unique<DrumStaplerProcessor>();
        restored->setStateInformation (state.getData(), (int) state.getSize());

        bool matches = true;
        int samples = 0;
        for (int layer = 0; layer < numSampleLayers; ++layer)
        {
            const auto before = p.getLayerSample (layer);
            const auto after = restored->getLayerSample (layer);
            samples += before != nullptr ? 1 : 0;
            matches = matches && ((before == nullptr && after == nullptr)
                                  || (before != nullptr && after != nullptr && before->factoryId.isNotEmpty()
                                      && after->factoryId == before->factoryId && after->file == juce::File()
                                      && after->numFrames() == before->numFrames()));
        }
        check (matches && samples == expectedLayers[(size_t) i] && restored->getPresetName() == name,
               "factory preset restores its embedded samples and name: " + name);

        const auto hit = analyse (DrumStaplerProcessor::renderHitOffline (state, 48000.0, 0.75, 110));
        check (hit.finite && hit.peak > 0.015f && hit.peak < 1.0f,
               "factory preset renders an audible hit below full scale: " + name + " (peak " + juce::String (hit.peak, 3) + ")");
    }

    auto renderPercussion = [&] (float value)
    {
        setParam (p, macroId (0), value);
        juce::MemoryBlock state;
        p.getStateInformation (state);
        return analyse (DrumStaplerProcessor::renderHitOffline (state, 48000.0, 0.3, 110)).peak;
    };
    p.loadFactoryPreset ("Perc Hit");
    const auto bright = renderPercussion (0.0f);
    const auto dark = renderPercussion (1.0f);
    check (p.getModSlots().num == 1 && std::abs (bright - dark) > 0.01f, "factory presets: Shade changes Perc Hit");

    // Each named macro of a factory preset audibly changes the hit between its two ends.
    juce::StringArray unchanged;
    int namedMacros = 0;
    for (const auto& name : expected)
    {
        if (! p.loadFactoryPreset (name))
            continue;
        juce::MemoryBlock base;
        p.getStateInformation (base);
        for (int m = 0; m < numMacros; ++m)
        {
            if (p.getMacroName (m).startsWith ("Macro "))
                continue;
            ++namedMacros;
            auto renderAt = [&] (float value)
            {
                p.setStateInformation (base.getData(), (int) base.getSize());
                setParam (p, macroId (m), value);
                juce::MemoryBlock state;
                p.getStateInformation (state);
                return DrumStaplerProcessor::renderHitOffline (state, 48000.0, 0.5, 110);
            };
            const auto low = renderAt (0.0f), high = renderAt (1.0f);
            double diff = 0.0, energy = 0.0;
            const int n = juce::jmin (low.getNumSamples(), high.getNumSamples());
            for (int c = 0; c < 2; ++c)
                for (int i = 0; i < n; ++i)
                {
                    const double a = low.getSample (c, i), b = high.getSample (c, i);
                    diff += (a - b) * (a - b);
                    energy += a * a + b * b;
                }
            if (! (diff > 0.01 * energy))
                unchanged.add (name + " / " + p.getMacroName (m));
        }
        p.setStateInformation (base.getData(), (int) base.getSize());
    }
    check (namedMacros == 8 && unchanged.isEmpty(),
           "factory presets: each of the " + juce::String (namedMacros) + " named macros changes its sound ("
               + (unchanged.isEmpty() ? juce::String ("all do") : "no change: " + unchanged.joinIntoString (", ")) + ")");

    check (p.loadFactoryPreset ("Clap") && p.getModSlots().num == 0
           && std::abs (p.apvts.getRawParameterValue (macroId (0))->load()) < 0.001f,
           "factory presets: loading another sound resets omitted macro settings");
    const auto presetFile = outDir.getChildFile ("My factory variation.dspreset");
    check (p.savePresetFile (presetFile) && p.loadFactoryPreset ("Deep Kick") && p.loadPresetFile (presetFile)
           && p.getPresetName() == "My factory variation" && p.getLayerSample (2) != nullptr
           && p.getLayerSample (2)->factoryId == "clap_burst",
           "factory samples survive saving and reopening a user preset");

    auto legacy = std::make_unique<DrumStaplerProcessor>();
    juce::MemoryBlock oldState;
    legacy->getStateInformation (oldState);
    if (auto xml = juce::AudioProcessor::getXmlFromBinary (oldState.getData(), (int) oldState.getSize()))
    {
        xml->removeChildElement (xml->getChildByName ("Files"), true);
        juce::AudioProcessor::copyXmlToBinary (*xml, oldState);
        p.loadFactoryPreset ("Punch Kick");
        p.setStateInformation (oldState.getData(), (int) oldState.getSize());
        check (p.getLayerSample (0) == nullptr && p.getPresetName() == "Default",
               "factory starter sound does not leak into an older project without a Files element");
    }
}

// Parameters that are missing in a state (older version) must get their defaults, also when another
// preset was loaded before. JUCE does this in replaceState(); this test shows when that changes.
// A separate function keeps the stack of main() small.
void testMissingParameters (const juce::File& outDir)
{
    auto p = std::make_unique<DrumStaplerProcessor>();
    const auto& params = p->getParameters();
    const int numParams = params.size();

    auto idOf = [&] (int i) { return dynamic_cast<juce::RangedAudioParameter*> (params[i])->paramID; };
    auto value = [&] (int i) { return p->apvts.getRawParameterValue (idOf (i))->load(); };
    // Default values can differ in the last digits after a conversion to 0..1 and back.
    auto same = [] (float x, float y) { return std::abs (x - y) <= 1.0e-5f * juce::jmax (1.0f, std::abs (x), std::abs (y)); };
    // Sets a parameter to its default or to the end of its range that is far away from it.
    auto setFar = [&] (int i, bool far)
    {
        const float def = params[i]->getDefaultValue();
        params[i]->setValueNotifyingHost (far ? (def < 0.5f ? 1.0f : 0.0f) : def);
    };
    // Copy of a state without the parameters for which 'remove' returns true.
    auto without = [] (const juce::MemoryBlock& state, const std::function<bool (const juce::String&)>& remove, int& removed)
    {
        juce::MemoryBlock result;
        removed = 0;
        if (auto xml = juce::AudioProcessor::getXmlFromBinary (state.getData(), (int) state.getSize()))
        {
            for (int i = xml->getNumChildElements(); --i >= 0;)
                if (auto* e = xml->getChildElement (i); e->hasTagName ("PARAM") && remove (e->getStringAttribute ("id")))
                {
                    xml->removeChildElement (e, true);
                    ++removed;
                }
            juce::AudioProcessor::copyXmlToBinary (*xml, result);
        }
        return result;
    };

    // The saved state has every parameter far away from its default.
    std::vector<float> defaults, saved;
    for (int i = 0; i < numParams; ++i)
        defaults.push_back (value (i));
    int moved = 0;
    for (int i = 0; i < numParams; ++i)
    {
        setFar (i, true);
        saved.push_back (value (i));
        moved += same (saved[(size_t) i], defaults[(size_t) i]) ? 0 : 1;
    }
    juce::MemoryBlock full;
    p->getStateInformation (full);
    check (numParams > 100 && moved == numParams,
           "missing parameters: the saved state moves all " + juce::String (numParams) + " parameters away from their defaults");

    // Loads a state without some parameters. Before that, each value is the opposite of the expected
    // one, so that a value that is not reset and a value that is not loaded both show up.
    auto wrongValues = [&] (const std::function<bool (const juce::String&)>& isMissing,
                            const std::function<bool (const juce::MemoryBlock&)>& load)
    {
        int removed = 0, expected = 0, wrong = 0;
        const auto state = without (full, isMissing, removed);
        for (int i = 0; i < numParams; ++i)
        {
            expected += isMissing (idOf (i)) ? 1 : 0;
            setFar (i, isMissing (idOf (i)));
        }
        if (! load (state) || removed != expected)
            return -1;
        for (int i = 0; i < numParams; ++i)
            wrong += same (value (i), (isMissing (idOf (i)) ? defaults : saved)[(size_t) i]) ? 0 : 1;
        return wrong;
    };
    auto loadState = [&] (const juce::MemoryBlock& state)
    {
        p->setStateInformation (state.getData(), (int) state.getSize());
        return true;
    };

    check (wrongValues ([] (const juce::String&) { return false; }, loadState) == 0,
           "a state with all parameters restores all saved values");
    check (wrongValues ([] (const juce::String&) { return true; }, loadState) == 0,
           "a state without parameters gives all defaults");
    for (int half = 0; half < 2; ++half)
    {
        juce::StringArray missing;
        for (int i = half; i < numParams; i += 2)
            missing.add (idOf (i));
        const int wrong = wrongValues ([&] (const juce::String& id) { return missing.contains (id); }, loadState);
        check (wrong == 0, "every second parameter missing (" + juce::String (half + 1) + "): " + juce::String (wrong) + " wrong values");
    }

    // The next save contains all parameters again, with the values that are in use.
    int removed = 0, stored = 0, wrongAfterSave = 0;
    for (int i = 0; i < numParams; ++i)
        setFar (i, true);
    loadState (without (full, [] (const juce::String&) { return true; }, removed));
    juce::MemoryBlock savedAgain;
    p->getStateInformation (savedAgain);
    without (savedAgain, [] (const juce::String&) { return true; }, stored);
    for (int i = 0; i < numParams; ++i)
        setFar (i, true);
    loadState (savedAgain);
    for (int i = 0; i < numParams; ++i)
        wrongAfterSave += same (value (i), defaults[(size_t) i]) ? 0 : 1;
    check (stored == numParams && wrongAfterSave == 0, "saving after an older state stores the defaults");

    // A preset file from before EQ, Clip Filter, macros, the new synth controls and key tracking
    // per channel, loaded after a preset that uses them
    auto isNew = [] (const juce::String& id)
    {
        for (int ch = 0; ch < numChannels; ++ch)
            for (const auto* name : { &ids::eqOn, &ids::eq1Mode, &ids::eq1Freq, &ids::eq1Gain, &ids::eq1Q, &ids::eq2Mode,
                                      &ids::eq2Freq, &ids::eq2Gain, &ids::eq2Q, &ids::clipOn, &ids::clipDrive, &ids::clipModel,
                                      &ids::clipFilterMode, &ids::clipCutoff, &ids::clipRes, &ids::clipPost, &ids::clipMix,
                                      &ids::channelKeyTrack })
                if (id == channelId (ch, *name))
                    return true;
        return id == macroId (0) || id == macroId (1) || id == macroId (2) || id == macroId (3)
               || id == ids::synNoiseMode || id == ids::synOsc;
    };
    int numNew = 0;
    for (int i = 0; i < numParams; ++i)
        numNew += isNew (idOf (i)) ? 1 : 0;
    const int wrongInFile = wrongValues (isNew, [&] (const juce::MemoryBlock& state)
    {
        const auto file = outDir.getChildFile ("Older Preset.dspreset");
        const auto xml = juce::AudioProcessor::getXmlFromBinary (state.getData(), (int) state.getSize());
        return xml != nullptr && xml->writeTo (file) && p->loadPresetFile (file);
    });
    check (numNew == 18 * numChannels + 6 && wrongInFile == 0,
           "older preset file: " + juce::String (numNew) + " newer parameters get their defaults, the others are loaded");
}

// Key tracking per channel: pitch, switch for all channels, saved and older states.
void testKeyTracking (const juce::File& folder, double sr, int blockSize)
{
    auto p = std::make_unique<DrumStaplerProcessor>();
    p->setPlayConfigDetails (0, 2, sr, blockSize);
    p->prepareToPlay (sr, blockSize);
    const auto tone = writeTestSample (folder, "key_tracking.wav", 220.0f, 1.0f, false);
    for (int i = 0; i < numSampleLayers; ++i)
        p->loadSampleIntoLayer (i, tone);
    for (const auto& [id, v] : std::vector<std::pair<juce::String, float>> {
             { ids::synOn, 1.0f }, { ids::synClick, 0.0f }, { ids::synDrive, 0.0f }, { ids::synNoise, 0.0f },
             { ids::synStartFreq, 110.0f }, { ids::synEndFreq, 110.0f } })
        setParam (*p, id, v);

    auto setSwitches = [&p] (std::array<bool, numChannels> on)
    {
        for (int ch = 0; ch < numChannels; ++ch)
            setParam (*p, channelId (ch, ids::channelKeyTrack), on[(size_t) ch] ? 1.0f : 0.0f);
    };
    auto switchesAre = [] (DrumStaplerProcessor& proc, std::array<bool, numChannels> on)
    {
        bool same = true;
        for (int ch = 0; ch < numChannels; ++ch)
            same = same && (proc.apvts.getRawParameterValue (channelId (ch, ids::channelKeyTrack))->load() > 0.5f) == on[(size_t) ch];
        return same;
    };
    // Plays each channel alone, at the root note and one octave higher. True if exactly the
    // channels in 'follows' have twice the frequency and the others have the same frequency.
    auto octaveFollows = [&] (std::array<bool, numChannels> follows)
    {
        bool ok = true;
        for (int ch = 0; ch < numChannels; ++ch)
        {
            for (int other = 0; other < numChannels; ++other)
                setParam (*p, channelId (other, ids::solo), other == ch ? 1.0f : 0.0f);
            auto crossings = [&] (int note)
            {
                renderNotes (*p, sr, blockSize, 1.5, {});       // let the last hit die away
                const auto b = renderNotes (*p, sr, blockSize, 0.5, { 0.0 }, 110, note);
                int n = 0;
                for (int i = 1; i < (int) (0.2 * sr); ++i)
                    if ((b.getSample (0, i - 1) < 0.0f) != (b.getSample (0, i) < 0.0f))
                        ++n;
                return n;
            };
            const int low = crossings (60), high = crossings (72);
            ok = ok && low > 20 && std::abs (high - (follows[(size_t) ch] ? 2 : 1) * low) <= 2;
        }
        return ok;
    };

    check (octaveFollows ({ false, false, false, false }), "key tracking is off by default for all channels");
    setSwitches ({ true, true, false, true });
    check (octaveFollows ({ true, true, false, true }), "key tracking 1/1/0/1: only these channels follow the note");
    setSwitches ({ false, false, true, false });
    check (octaveFollows ({ false, false, true, false }), "key tracking 0/0/1/0: only layer 3 follows the note");
    setParam (*p, ids::keyTrack, 1.0f);
    check (octaveFollows ({ true, true, true, true }), "the switch for all layers makes every channel follow the note");
    check (switchesAre (*p, { false, false, true, false }), "the switch for all layers keeps the four switches");

    // State round trip
    setParam (*p, ids::keyTrack, 0.0f);
    setSwitches ({ true, true, false, true });
    juce::MemoryBlock state;
    p->getStateInformation (state);
    auto back = std::make_unique<DrumStaplerProcessor>();
    back->setStateInformation (state.getData(), (int) state.getSize());
    check (switchesAre (*back, { true, true, false, true }), "state round trip keeps the key tracking switches");

    // Older states do not have the four switches. They must be off, also after another preset.
    for (const bool all : { false, true })
    {
        setParam (*p, ids::keyTrack, all ? 1.0f : 0.0f);
        p->getStateInformation (state);
        auto xml = juce::AudioProcessor::getXmlFromBinary (state.getData(), (int) state.getSize());
        int removed = 0;
        for (int ch = 0; xml != nullptr && ch < numChannels; ++ch)
            if (auto* e = xml->getChildByAttribute ("id", channelId (ch, ids::channelKeyTrack)))
            {
                xml->removeChildElement (e, true);
                ++removed;
            }
        juce::MemoryBlock oldState;
        if (xml != nullptr)
            juce::AudioProcessor::copyXmlToBinary (*xml, oldState);

        setParam (*p, ids::keyTrack, 0.0f);
        setSwitches ({ true, true, true, true });
        p->setStateInformation (oldState.getData(), (int) oldState.getSize());
        check (removed == numChannels && switchesAre (*p, { false, false, false, false })
                   && octaveFollows ({ all, all, all, all }),
               juce::String ("older state with key tracking ") + (all ? "on" : "off") + " sounds as before");
    }
}

// Import notes for settings that the import does not read. Each setting is tested with and without
// its note. A separate function keeps the stack of main() small.
void testImportNotes (const juce::File& outDir, const juce::File& stackerFolder, const juce::String& samplePath)
{
    DrumStaplerProcessor p;
    p.setPlayConfigDetails (0, 2, 44100.0, 512);
    p.prepareToPlay (44100.0, 512);
    p.setStackerFolder (stackerFolder);
    const auto file = outDir.getChildFile ("Test Notes.sk");

    using Attributes = std::vector<std::pair<juce::String, juce::String>>;
    auto load = [&] (const Attributes& changes)
    {
        // Layer 2 has a sample; the oscillator of the synth is on and the noise is off.
        juce::XmlElement xml ("Stacker");
        xml.setAttribute ("SampleLayerPath2", samplePath);
        xml.setAttribute ("SynthActive", "1");
        for (const auto& [name, value] : changes)
            xml.setAttribute (name, value);
        return xml.writeTo (file) && p.loadPresetFile (file);
    };
    // The items of the note that starts with "<where>: not converted: ", or an empty list.
    auto items = [&] (const juce::String& where)
    {
        const auto prefix = where + ": not converted: ";
        for (const auto& note : p.getLastImportNotes())
            if (note.startsWith (prefix))
                return juce::StringArray::fromTokens (note.substring (prefix.length()).replace (", ", ","), ",", "");
        return juce::StringArray();
    };
    auto expect = [&] (const Attributes& changes, const juce::String& where, const juce::String& item, bool wanted,
                       const juce::String& what)
    {
        const bool ok = load (changes);
        check (ok && items (where).contains (item) == wanted,
               "import note " + where + " / " + item + (wanted ? ": yes, " : ": no, ") + what);
    };
    auto with = [] (Attributes base, const Attributes& more)
    {
        base.insert (base.end(), more.begin(), more.end());
        return base;
    };

    check (load ({}) && ! p.getLastImportNotes().joinIntoString ("|").contains ("not converted:"),
           "import notes: neutral preset has none of the new notes");

    // Noise
    const Attributes noise { { "SynthNoiseActive", "1" }, { "SynthNoiseAmp", "0.5" } };
    // Colour, width and resonance are converted since stage B (B5b): no note.
    for (const auto& [attribute, item] : Attributes { { "SynthNoiseColour", "colour" }, { "SynthNoiseWidth", "width" },
                                                      { "SynthNoiseFilterQ", "filter resonance" } })
        expect (with (noise, { { attribute, "0.2" } }), "Synth noise", item, false, "converted");
    // The noise envelope is converted since stage B (B5a): no note.
    expect (with (noise, { { "FXBPMEnv1Switch", "1" } }), "Synth noise", "own envelope", false, "converted");

    // Oscillator level: converted since calibration step 8, so no note; the import keeps the exact value.
    expect ({ { "SynthAmp", "0.919" } }, "Synth", "oscillator level", false, "0.919 is converted");
    check (load ({ { "SynthAmp", "0.819" } }) && std::abs (p.getEnvelopes().stackerSynthAmp - 0.819f) < 1.0e-6f,
           "import: SynthAmp 0.819 is kept exactly in the sound");
    check (load ({}) && p.getEnvelopes().stackerSynthAmp == 1.0f, "import: without SynthAmp the oscillator level is 1");

    // Envelope warp: converted since calibration step 3, so there is no note any more.
    for (const auto& [env, item] : Attributes { { "AmpEnv", "amp envelope warp" }, { "PitchEnv", "pitch envelope warp" } })
        for (const auto& [n, where] : Attributes { { "2", "Layer 2" }, { "4", "Synth" } })
        {
            const auto e = env + n;
            expect ({ { e + "Switch", "1" }, { e + "Skew", "0.3" } }, where, item, false, "warp 0.3 is converted");
            expect ({ { e + "Switch", "1" }, { e + "Skew", "1" } }, where, item, false, "warp 1 is converted");
        }

    // Filter slope, normalise, Clip Filter option
    // The slope is converted since B7: no note any more.
    expect ({ { "FilterBandSwitch2", "1" }, { "FilterBandSlope2", "0.6667" } }, "Layer 2", "filter slope", false, "slope 0.6667");
    // ERGEBNIS-OFFEN-66: Normalise, Global Length and Global Tune are converted, the Clip Filter option has no effect.
    expect ({ { "SampleNormalize2", "1" } }, "Layer 2", "normalise", false, "converted");
    expect ({ { "DistSwitch2", "1" }, { "DistOption2", "1" } }, "Layer 2", "Clip Filter option", false, "no effect");
    for (const auto& [name, item] : Attributes { { "GlobalLength", "length" }, { "GlobalTune", "tune" } })
        expect ({ { name, "0.45" } }, "Global", item, false, "converted");
    // Global Width is added to the width of each layer since the stereo tools: no note any more.
    expect ({ { "GlobalWidth", "0.45" }, { "WidthSwitch2", "1" } }, "Global", "width", false, "converted");

    // Delay, impulse and sends
    const Attributes delay { { "MixerSendA2", "0.3" }, { "MixerSendA4", "0.3" } };
    const Attributes impulse { { "MixerSendB2", "0.3" }, { "MixerSendB4", "0.3" } };
    // Time, Sync, Length (feedback), Width, the modulation and the shape are converted (ERGEBNIS-OFFEN-66), Triplet
    // and Dotted too (DP5). The delay has no notes any more.
    expect (with (delay, { { "DelayMode", "1" }, { "DelayShape", "0.2" } }), "Delay", "shape", false, "shape is converted");
    expect (with (delay, { { "DelayModDepth", "0.5" }, { "DelayModRate", "0.3" } }), "Delay", "modulation", false, "modulation is converted");
    expect (with (delay, { { "DelayTriplet", "0" }, { "DelayDotted", "0" } }), "Delay", "triplet", false, "Triplet and Dotted are converted");
    expect (with (delay, { { "DelayWidth", "0.5" } }), "Delay", "width", false, "Width is converted");
    expect (with (delay, { { "DelaySync", "0" } }), "Delay", "time", false, "Sync off is converted");
    expect (with (delay, { { "DelayLength", "0.9" } }), "Delay", "length", false, "Length is converted");
    expect (with (delay, { { "DelaySync", "0" }, { "DelayTriplet", "0" } }), "Delay", "triplet", false, "Triplet without Sync");
    // High pass, tune, start and end are converted (ERGEBNIS-OFFEN-64), the sends per channel too (RT30 to RT32).
    for (const auto& [attribute, value, item] : std::vector<std::array<juce::String, 3>> {
             { "ReverbHiPass", "1", "high pass" }, { "ReverbTune", "1", "tune" },
             { "ReverbStartPhase", "0.07", "start and end" }, { "ReverbEndPhase", "0.8", "start and end" } })
        expect (with (impulse, { { attribute, value } }), "Impulse", item, false, attribute + " is converted");
    expect ({ { "MixerSendA2", "0.3" } }, "Sends", "delay level per channel", false, "send per channel is converted");
    expect ({ { "MixerSendB2", "0.3" } }, "Sends", "impulse level per channel", false, "send per channel is converted");
    expect ({}, "Impulse", "reverse", false, "no send");
    expect (with (impulse, { { "MixerMute6", "1" }, { "ReverbReverse", "1" } }), "Impulse", "reverse", false, "return muted");
    for (const auto& [attribute, value, item] : std::vector<std::array<juce::String, 3>> {
             { "ReverbReverse", "1", "reverse" }, { "ReverbWidth", "0.2", "width" } })
    {
        expect (with (impulse, { { attribute, value } }), "Impulse", item, true, attribute + " = " + value);
        expect (impulse, "Impulse", item, false, attribute + " neutral");
    }

    // The notes must not change the sound: the imported state is the same with and without all these settings.
    const auto base = with (with (with (noise, delay), impulse),
                            { { "AmpEnv2Switch", "1" }, { "AmpEnv4Switch", "1" }, { "PitchEnv2Switch", "1" }, { "PitchEnv4Switch", "1" },
                              { "FilterBandSwitch2", "1" }, { "DistSwitch2", "1" } });
    const Attributes unread { { "AmpEnv2Skew", "0.3" }, { "AmpEnv4Skew", "0.3" },
                              { "PitchEnv2Skew", "0.3" }, { "PitchEnv4Skew", "0.3" },
                              { "DistOption2", "1" }, { "DelayTriplet", "0" },
                              { "DelayDotted", "0" }, { "ReverbReverse", "1" }, { "ReverbWidth", "0.2" } };
    juce::MemoryBlock stateWithout, stateWith;
    const bool loadedWithout = load (base);
    const int notesWithout = p.getLastImportNotes().joinIntoString (", ").length();
    p.getStateInformation (stateWithout);
    const bool loadedWith = load (with (base, unread));
    const int notesWith = p.getLastImportNotes().joinIntoString (", ").length();
    p.getStateInformation (stateWith);
    check (loadedWithout && loadedWith && notesWith > notesWithout && stateWith == stateWithout,
           "import notes do not change the imported state");
}

// Imports and renders every Stacker preset below 'stackerFolder/Presets' and writes one CSV row per preset.
// Usage: DrumStaplerTest --scan <stacker folder> <output.csv>
int scanPresets (const juce::File& stackerFolder, const juce::File& csvFile)
{
    const double sr = 44100.0;
    const int blockSize = 512;
    DrumStaplerProcessor p;
    p.setPlayConfigDetails (0, 2, sr, blockSize);
    p.prepareToPlay (sr, blockSize);
    p.setStackerFolder (stackerFolder);

    juce::Array<juce::File> files;
    for (const auto& entry : juce::RangedDirectoryIterator (stackerFolder.getChildFile ("Presets"), true, "*", juce::File::findFiles))
        if (entry.getFile().hasFileExtension ("sk") || entry.getFile().getFileExtension().isEmpty())
            files.add (entry.getFile());
    files.sort();

    juce::String csv = "preset;imported;finite;peak_db;rms_db;last_sound_ms;layers;synth;missing;notes;state_hash\n";
    int failed = 0, notFinite = 0, silent = 0, loud = 0, missing = 0;
    for (const auto& file : files)
    {
        if (file.getFileName().startsWithChar ('.'))
            continue;
        const bool ok = p.loadPresetFile (file);
        const auto notes = p.getLastImportNotes();

        // Hash of the complete state after the import (parameters, envelopes, macros, files). The rendered
        // levels differ between two runs because of the random noise; this value does not.
        // Compare it only between scans with the same saved settings: the state contains folder paths,
        // and a normal test run changes the saved library folder.
        juce::MemoryBlock state;
        p.getStateInformation (state);
        const auto stateHash = juce::String::toHexString (state.toBase64Encoding().hashCode64());

        int missingHere = 0, layers = 0;
        for (const auto& n : notes)
            if (n.contains ("not found"))
                ++missingHere;
        for (int i = 0; i < numSampleLayers; ++i)
            if (p.getLayerSample (i) != nullptr)
                ++layers;

        renderNotes (p, sr, blockSize, 0.3, {});                 // let the last preset die away
        // Note-off after 0.1 s as in the recordings of the original (EINZEL); it acts only with the gate.
        const auto out = renderNotes (p, sr, blockSize, 3.0, { 0.0 }, 110, 60, 0.1);
        const auto s = analyse (out);
        double sum = 0.0;
        int last = 0;
        for (int i = 0; i < out.getNumSamples(); ++i)
        {
            const float v = out.getSample (0, i);
            sum += (double) v * (double) v;
            if (std::abs (v) > 0.001f)
                last = i;
        }
        const float rmsDb = juce::Decibels::gainToDecibels ((float) std::sqrt (sum / out.getNumSamples()), -120.0f);
        const float peakDb = juce::Decibels::gainToDecibels (s.peak, -120.0f);

        failed += ok ? 0 : 1;
        notFinite += s.finite ? 0 : 1;
        silent += (ok && s.finite && peakDb < -40.0f) ? 1 : 0;
        loud += (s.finite && peakDb > 6.0f) ? 1 : 0;
        missing += missingHere;
        csv << file.getRelativePathFrom (stackerFolder).replaceCharacter (';', ',') << ";" << (ok ? 1 : 0) << ";" << (s.finite ? 1 : 0) << ";"
            << juce::String (peakDb, 1) << ";" << juce::String (rmsDb, 1) << ";" << juce::String (last * 1000.0 / sr, 0) << ";"
            << layers << ";" << (p.apvts.getRawParameterValue (ids::synOn)->load() > 0.5f ? 1 : 0) << ";" << missingHere << ";"
            << notes.joinIntoString (" | ").replaceCharacter (';', ',') << ";" << stateHash << "\n";
        if (! s.finite)
        {
            // A broken filter state must not spoil the next presets.
            p.prepareToPlay (sr, blockSize);
        }
    }
    csvFile.replaceWithText (csv);
    std::cout << "presets " << files.size() << ", import failed " << failed << ", not finite " << notFinite
              << ", silent (< -40 dB) " << silent << ", peak above +6 dB " << loud << ", missing files " << missing << std::endl;
    return failed + notFinite;
}
// Envelope modes SIMPLE, SHAPE and OFF: allowed modes, saved and older states, sound, import, ENV page.
void testEnvelopeModes (const juce::File& outDir, const juce::File& stackerFolder, const juce::String& samplePath)
{
    using Mode = EnvelopeMode;
    const double sr = 44100.0;
    const int blockSize = 512;
    const auto modes = { Mode::simple, Mode::shape, Mode::off };
    auto newProcessor = [&]
    {
        auto p = std::make_unique<DrumStaplerProcessor>();
        p->setPlayConfigDetails (0, 2, sr, blockSize);
        p->prepareToPlay (sr, blockSize);
        return p;
    };
    auto modeOf = [] (DrumStaplerProcessor& p, bool pitch, int ch)
    {
        const auto e = p.getEnvelopes();
        return (pitch ? e.pitch : e.amp)[(size_t) ch].mode;
    };
    auto setMode = [] (DrumStaplerProcessor& p, bool pitch, int ch, Mode mode)
    {
        auto e = p.getEnvelopes();
        (pitch ? e.pitch : e.amp)[(size_t) ch].mode = mode;
        p.setEnvelopes (e);
    };
    auto defaultMode = [] (bool pitch, int ch) { return pitch && ch < numSampleLayers ? Mode::off : Mode::simple; };
    // The table of the allowed modes, written again here on purpose
    auto allowed = [] (bool pitch, int ch, Mode m)
    {
        const bool synth = ch == synthChannel;
        if (pitch)
            return m == Mode::shape || m == (synth ? Mode::simple : Mode::off);
        return m != Mode::off || ! synth;
    };

    // Data model, state round trip and the 'on' flag for older versions
    bool defaultsOk = true, modelOk = true, roundTripOk = true, flagOk = true;
    auto p = newProcessor();
    auto q = newProcessor();
    for (const bool pitch : { false, true })
        for (int ch = 0; ch < numChannels; ++ch)
        {
            defaultsOk = defaultsOk && modeOf (*newProcessor(), pitch, ch) == defaultMode (pitch, ch);
            for (const auto m : modes)
            {
                const auto expected = allowed (pitch, ch, m) ? m : defaultMode (pitch, ch);
                setMode (*p, pitch, ch, m);
                modelOk = modelOk && modeOf (*p, pitch, ch) == expected;

                juce::MemoryBlock state;
                p->getStateInformation (state);
                setMode (*q, pitch, ch, expected == Mode::shape ? defaultMode (pitch, ch) : Mode::shape);
                q->setStateInformation (state.getData(), (int) state.getSize());
                roundTripOk = roundTripOk && modeOf (*q, pitch, ch) == expected;

                const auto xml = juce::AudioProcessor::getXmlFromBinary (state.getData(), (int) state.getSize());
                const auto* envs = xml != nullptr ? xml->getChildByName ("Envelopes") : nullptr;
                const auto* e = envs != nullptr ? envs->getChildByName ((pitch ? "Pitch" : "Amp") + juce::String (ch + 1)) : nullptr;
                flagOk = flagOk && e != nullptr && e->getBoolAttribute ("on") == (expected == Mode::shape)
                         && e->getStringAttribute ("mode") == (expected == Mode::shape ? "shape" : expected == Mode::off ? "off" : "simple");
            }
        }
    check (defaultsOk, "envelope modes: defaults of a new processor");
    check (modelOk, "envelope modes: modes that are not allowed are replaced by the default mode");
    check (roundTripOk, "envelope modes: state round trip of all modes");
    check (flagOk, "envelope modes: 'mode' is saved as text, and 'on' is true only for SHAPE");

    // Older, incomplete and invalid states: loads a state whose envelopes were changed by 'edit', after
    // a sound with other modes, and compares all modes.
    auto loadsAs = [&] (const std::function<void (juce::XmlElement& root, juce::XmlElement& envs)>& edit,
                        const std::function<Mode (bool pitch, int ch)>& expected)
    {
        auto source = newProcessor();
        juce::MemoryBlock state, changed;
        source->getStateInformation (state);
        auto xml = juce::AudioProcessor::getXmlFromBinary (state.getData(), (int) state.getSize());
        auto* envs = xml != nullptr ? xml->getChildByName ("Envelopes") : nullptr;
        if (envs == nullptr)
            return false;
        edit (*xml, *envs);
        juce::AudioProcessor::copyXmlToBinary (*xml, changed);

        bool ok = true;
        for (const bool shapesBefore : { false, true })
        {
            auto target = newProcessor();
            for (const bool pitch : { false, true })
                for (int ch = 0; ch < numChannels; ++ch)
                    setMode (*target, pitch, ch, shapesBefore ? Mode::shape : Mode::off);
            target->setStateInformation (changed.getData(), (int) changed.getSize());
            for (const bool pitch : { false, true })
                for (int ch = 0; ch < numChannels; ++ch)
                    ok = ok && modeOf (*target, pitch, ch) == expected (pitch, ch);
        }
        return ok;
    };
    auto setAll = [] (const juce::String& mode, bool on)
    {
        return [mode, on] (juce::XmlElement&, juce::XmlElement& envs)
        {
            for (auto* e : envs.getChildIterator())
            {
                if (mode.isEmpty())
                    e->removeAttribute ("mode");
                else
                    e->setAttribute ("mode", mode);
                e->setAttribute ("on", on ? 1 : 0);
            }
        };
    };
    auto allShape = [] (bool, int) { return Mode::shape; };
    check (loadsAs (setAll ({}, true), allShape), "older state with 'on' = true: SHAPE");
    check (loadsAs (setAll ({}, false), defaultMode), "older state with 'on' = false: SIMPLE, or OFF for the pitch of the sample layers");
    check (loadsAs ([] (juce::XmlElement& root, juce::XmlElement& envs) { root.removeChildElement (&envs, true); }, defaultMode),
           "older state without envelopes: default modes");
    check (loadsAs ([] (juce::XmlElement&, juce::XmlElement& envs) { envs.deleteAllChildElements(); }, defaultMode),
           "state with an empty list of envelopes: default modes");
    check (loadsAs (setAll ("other", true), allShape) && loadsAs (setAll ("other", false), defaultMode),
           "unknown mode: same rule as for older states");
    check (loadsAs (setAll ("off", false), [&] (bool pitch, int ch) { return allowed (pitch, ch, Mode::off) ? Mode::off : defaultMode (pitch, ch); })
               && loadsAs (setAll ("off", true), [&] (bool pitch, int ch) { return allowed (pitch, ch, Mode::off) ? Mode::off : Mode::shape; })
               && loadsAs (setAll ("simple", true), [&] (bool pitch, int ch) { return allowed (pitch, ch, Mode::simple) ? Mode::simple : Mode::shape; }),
           "mode that is not allowed: same rule as for older states");

    // Sound of OFF: a sample of 6 s. The left side has its level in steps of 1 s (0.1 to 0.6).
    const auto longFile = outDir.getChildFile ("off_6s.wav");
    {
        juce::AudioBuffer<float> b (1, (int) (6.0 * sr));
        for (int i = 0; i < b.getNumSamples(); ++i)
            b.setSample (0, i, 0.1f * (float) (1 + i / (int) sr) * std::sin (juce::MathConstants<float>::twoPi * 441.0f * (float) i / (float) sr));
        check (DrumStaplerProcessor::writeWavFile (b, sr, longFile), "write the 6 s test sample");
    }
    auto peakBetween = [&] (const juce::AudioBuffer<float>& b, double from, double to)
    {
        float peak = 0.0f;
        for (int i = (int) (from * sr); i < juce::jmin (b.getNumSamples(), (int) (to * sr)); ++i)
            peak = juce::jmax (peak, std::abs (b.getSample (0, i)));
        return peak;
    };
    auto longSound = [&] (Mode mode)
    {
        auto s = newProcessor();
        s->loadSampleIntoLayer (0, longFile);
        // Values that would end the sound early in the mode SIMPLE
        setParam (*s, layerId (0, ids::attack), 50.0f);
        setParam (*s, layerId (0, ids::hold), 100.0f);
        setParam (*s, layerId (0, ids::decay), 100.0f);
        setParam (*s, layerId (0, ids::gain), -12.0f);
        setParam (*s, layerId (0, ids::velSens), 0.0f);
        setMode (*s, false, 0, mode);
        return s;
    };
    const float gain = juce::Decibels::decibelsToGain (-12.0f);
    {
        auto s = longSound (Mode::off);
        const auto out = renderNotes (*s, sr, blockSize, 7.0, { 0.0 });
        bool levels = true;
        for (int second = 0; second < 6; ++second)
            levels = levels && std::abs (peakBetween (out, second + 0.2, second + 0.8) / (0.1f * (float) (second + 1) * gain) - 1.0f) < 0.02f;
        check (levels && peakBetween (out, 5.9, 5.99) > 0.5f * gain && peakBetween (out, 6.01, 7.0) == 0.0f,
               "OFF: the 6 s sample keeps its level and stops at its end");
        check (peakBetween (out, 0.0, 0.002) > 0.08f * gain, "OFF: attack, hold and decay have no effect");

        auto simple = longSound (Mode::simple);
        check (peakBetween (renderNotes (*simple, sr, blockSize, 1.0, { 0.0 }), 0.3, 1.0) == 0.0f, "SIMPLE: the same controls end the sound early");
    }
    {
        // Start at 0.4006 s: 5.5994 s remain. Here the wave is at 84 % of its peak, so a missing fade shows up.
        auto s = longSound (Mode::off);
        setParam (*s, layerId (0, ids::start), 400.6f);
        const auto out = renderNotes (*s, sr, blockSize, 7.0, { 0.0 });
        check (std::abs (out.getSample (0, 0)) < 0.1f * 0.1f * gain && peakBetween (out, 0.001, 0.01) > 0.09f * gain
                   && peakBetween (out, 5.3, 5.58) > 0.5f * gain && peakBetween (out, 5.61, 7.0) == 0.0f,
               "OFF with a start position: short fade at the start, plays to the sample end");
    }
    {
        auto s = longSound (Mode::off);
        setParam (*s, layerId (0, ids::reverse), 1.0f);
        const auto out = renderNotes (*s, sr, blockSize, 7.0, { 0.0 });
        check (std::abs (peakBetween (out, 0.2, 0.8) / (0.6f * gain) - 1.0f) < 0.02f
                   && std::abs (peakBetween (out, 5.2, 5.8) / (0.1f * gain) - 1.0f) < 0.02f && peakBetween (out, 6.01, 7.0) == 0.0f,
               "OFF with reverse: plays backwards over the full length");
    }
    {
        // Choke: the second hit plays another layer alone, so only the fade of the first hit remains.
        auto s = longSound (Mode::off);
        renderNotes (*s, sr, blockSize, 1.0, { 0.0 });
        setParam (*s, layerId (0, ids::mute), 1.0f);
        const auto out = renderNotes (*s, sr, blockSize, 1.0, { 0.1 });
        check (peakBetween (out, 0.0, 0.09) > 0.1f * gain && peakBetween (out, 0.12, 1.0) == 0.0f, "OFF: choke stops the sound");

        // Without choke: more hits than voices (voice stealing)
        auto many = longSound (Mode::off);
        setParam (*many, ids::choke, 0.0f);
        std::vector<double> times;
        for (int i = 0; i < 3 * maxVoices; ++i)
            times.push_back (0.02 * i);
        const auto stolen = analyse (renderNotes (*many, sr, blockSize, 2.0, times));
        check (stolen.finite && stolen.peak > 0.0f && stolen.peak < 2.0f * (float) maxVoices, "OFF: voice stealing works");
    }

    // Import: switches on and off, sample layer and synth
    auto r = newProcessor();
    if (r->getStackerFolder() != stackerFolder)
        r->setStackerFolder (stackerFolder);
    const auto preset = outDir.getChildFile ("Test Modes.sk");
    auto import = [&] (bool ampOn, bool pitchOn, const juce::String& synth, const juce::String& mute)
    {
        juce::XmlElement xml ("Stacker");
        xml.setAttribute ("SampleLayerPath2", samplePath);
        xml.setAttribute ("SynthActive", synth);
        xml.setAttribute ("MixerMute4", mute);
        for (const auto* n : { "2", "4" })
        {
            xml.setAttribute ("AmpEnv" + juce::String (n) + "Switch", ampOn ? "1" : "0");
            xml.setAttribute ("PitchEnv" + juce::String (n) + "Switch", pitchOn ? "1" : "0");
            xml.setAttribute ("PitchEnv" + juce::String (n) + "Level1", "0.9");
        }
        return xml.writeTo (preset) && r->loadPresetFile (preset);
    };
    auto hasNote = [&r] { return r->getLastImportNotes().joinIntoString ("|").contains ("Synth: amp envelope is off; its length is approximated"); };
    auto value = [&r] (const juce::String& id) { return r->apvts.getRawParameterValue (id)->load(); };
    auto modesAre = [&] (Mode amp2, Mode pitch2, Mode amp4, Mode pitch4)
    {
        return modeOf (*r, false, 1) == amp2 && modeOf (*r, true, 1) == pitch2 && modeOf (*r, false, 3) == amp4 && modeOf (*r, true, 3) == pitch4;
    };
    check (import (true, true, "1", "0") && modesAre (Mode::shape, Mode::shape, Mode::shape, Mode::shape) && ! hasNote(),
           "import with all envelopes on: SHAPE, no note");
    // The switches of the synth envelopes have no effect in Stacker: the synth always uses SHAPE (step 3).
    check (import (false, true, "1", "0") && modesAre (Mode::off, Mode::shape, Mode::shape, Mode::shape) && ! hasNote()
               && std::abs (value (layerId (1, ids::hold)) - 3000.0f) < 1.0f && std::abs (value (layerId (1, ids::decay)) - 1000.0f) < 1.0f,
           "import with amp off: OFF for the sample, SHAPE without a note for the synth; the old values stay for older versions");
    check (import (true, false, "1", "0") && modesAre (Mode::shape, Mode::off, Mode::shape, Mode::shape) && ! hasNote(),
           "import with pitch off: OFF for the sample, SHAPE for the synth");
    check (import (false, false, "0", "0") && ! hasNote() && import (false, false, "1", "1") && ! hasNote(),
           "import with amp off: no note when the synth is off or muted");

    // ENV page: only the allowed modes are visible, and a click changes the mode of this envelope alone.
    auto u = newProcessor();
    ds::ui::EnvelopePage page (*u);
    page.setBounds (0, 0, 740, 200);
    const std::array<juce::String, 3> buttonIds { "env-mode-simple", "env-mode-shape", "env-mode-off" };
    auto button = [&] (Mode m) { return dynamic_cast<juce::TextButton*> (page.findChildWithID (buttonIds[(size_t) m])); };
    bool visibleOk = true, clickOk = true, layoutOk = true;
    for (const bool pitch : { false, true })
        for (int ch = 0; ch < numChannels; ++ch)
        {
            page.select (ch, pitch);
            for (const auto m : modes)
            {
                auto* b = button (m);
                visibleOk = visibleOk && b != nullptr && b->isVisible() == allowed (pitch, ch, m);
                if (b == nullptr || ! b->isVisible())
                    continue;
                layoutOk = layoutOk && b->getWidth() >= 40 && page.getLocalBounds().contains (b->getBounds());
                for (const auto other : modes)
                    if (other != m && button (other)->isVisible())
                        layoutOk = layoutOk && ! b->getBounds().intersects (button (other)->getBounds());

                const auto before = u->getEnvelopes();
                b->onClick();
                clickOk = clickOk && modeOf (*u, pitch, ch) == m && b->getToggleState();
                for (const bool pitch2 : { false, true })
                    for (int ch2 = 0; ch2 < numChannels; ++ch2)
                        if (pitch2 != pitch || ch2 != ch)
                            clickOk = clickOk && modeOf (*u, pitch2, ch2) == (pitch2 ? before.pitch : before.amp)[(size_t) ch2].mode;
            }
        }
    check (visibleOk, "ENV page: only the allowed modes are visible");
    check (layoutOk, "ENV page: the mode buttons have enough space and do not overlap");
    check (clickOk, "ENV page: a click changes only the mode of the selected envelope");

    // MOD ENV: LOOP sits in the row of SHAPE / OFF for mod envelopes 1..4 only, and switches only the shown one.
    {
        auto* loop = dynamic_cast<juce::TextButton*> (page.findChildWithID ("env-loop"));
        bool loopVisible = loop != nullptr, loopClick = loop != nullptr, loopLayout = loop != nullptr;
        for (int k = 0; loop != nullptr && k < ds::ui::numEnvelopePageSlots; ++k)
        {
            page.select (0, false, false, k);
            const bool modEnv = k < numModEnvelopes;
            loopVisible = loopVisible && loop->isVisible() == modEnv;
            if (! modEnv)
                continue;
            for (const auto m : { Mode::shape, Mode::off })
                loopLayout = loopLayout && button (m)->isVisible() && loop->getWidth() >= 40
                             && ! loop->getBounds().intersects (button (m)->getBounds()) && page.getLocalBounds().contains (loop->getBounds());
            loop->onClick();
            const auto envs = u->getEnvelopes();
            for (int j = 0; j < numModEnvelopes; ++j)
                loopClick = loopClick && envs.mod[(size_t) j].loop == (j == k);
            loopClick = loopClick && loop->getToggleState();
            loop->onClick();
            loopClick = loopClick && ! u->getEnvelopes().mod[(size_t) k].loop && ! loop->getToggleState();
        }
        page.select (0, false);
        loopVisible = loopVisible && loop != nullptr && ! loop->isVisible();
        check (loopVisible && loopLayout && loopClick,
               "MOD ENV page: LOOP only for mod envelopes 1..4, next to SHAPE / OFF, switches only the shown envelope");
    }

    // Screenshots of the three modes of a sample layer
    ds::ui::DrumLookAndFeel lookAndFeel;
    page.setLookAndFeel (&lookAndFeel);
    page.select (0, false);
    bool shotsOk = true;
    for (const auto m : modes)
    {
        button (m)->onClick();
        const auto file = outDir.getChildFile (buttonIds[(size_t) m] + ".png");
        file.deleteFile();
        juce::FileOutputStream stream (file);
        juce::PNGImageFormat png;
        shotsOk = shotsOk && stream.openedOk()
                  && png.writeImageToStream (page.createComponentSnapshot (page.getLocalBounds(), true, 2.0f), stream);
    }
    page.setLookAndFeel (nullptr);
    check (shotsOk, "ENV page: screenshots of the three modes");
}

// Finds a component by its ID, also inside other components.
juce::Component* findById (juce::Component& parent, const juce::String& id)
{
    if (auto* c = parent.findChildWithID (id))
        return c;
    for (auto* child : parent.getChildren())
        if (auto* c = findById (*child, id))
            return c;
    return nullptr;
}

void clickButton (juce::Component& parent, const juce::String& id)
{
    auto* b = dynamic_cast<juce::Button*> (findById (parent, id));
    if (b != nullptr && b->isEnabled() && b->onClick != nullptr)
        b->onClick();
}

// All parts of the editor are inside one root component of 1200 x 800 (stage A, step 8).
juce::Component& rootOf (juce::Component& editor)
{
    auto* root = findById (editor, "root");
    jassert (root != nullptr);
    return root != nullptr ? *root : editor;
}

// Presses and releases a mouse button in the middle of a component.
void clickWithMouse (juce::Component& c, juce::ModifierKeys mods)
{
    const auto pos = c.getLocalBounds().getCentre().toFloat();
    const auto now = juce::Time::getCurrentTime();
    const juce::MouseEvent e (juce::Desktop::getInstance().getMainMouseSource(), pos, mods, juce::MouseInputSource::defaultPressure,
                              juce::MouseInputSource::defaultOrientation, juce::MouseInputSource::defaultRotation,
                              juce::MouseInputSource::defaultTiltX, juce::MouseInputSource::defaultTiltY, &c, &c, now, pos, now, 1, false);
    c.mouseDown (e);
    c.mouseUp (e);
}

bool writeScreenshot (juce::Component& c, const juce::File& file)
{
    file.deleteFile();
    juce::FileOutputStream stream (file);
    juce::PNGImageFormat png;
    return stream.openedOk() && png.writeImageToStream (c.createComponentSnapshot (c.getLocalBounds(), true, 1.0f), stream);
}

// Navigation of the editor (stage A, step 2): rules, clicks, window closed and opened again, channel
// menu, dropping files, and that no function is lost and no change of the view changes the sound.
void testNavigation (const juce::File& outDir, const juce::File& sample)
{
    using View = EditorViewState;
    using Page = View::Page;
    using Tab = View::Tab;
    const int master = View::master;

    //--- Rules without a window. Each line is one row of the table in the work order.
    auto is = [] (const View& v, int selected, int lastSound, Page page, Tab tab)
    {
        return v.selected == selected && v.lastSound == lastSound && v.page == page && v.tab == tab;
    };
    {
        View v;
        check (is (v, 0, 0, Page::edit, Tab::amp) && v.right == View::RightPanel::presets, "view: starts with S1, EDIT, AMP and PRESETS");

        v.clickPage (Page::fx);
        v.clickChannel (1);
        check (is (v, 1, 1, Page::edit, Tab::amp), "view: another channel opens in EDIT");
        v.clickChannel (1);
        const bool toFx = is (v, 1, 1, Page::fx, Tab::amp);
        v.clickChannel (1);
        check (toFx && is (v, 1, 1, Page::edit, Tab::amp), "view: the same channel changes between EDIT and FX");
        v.clickPage (Page::fx);
        const bool fx = v.page == Page::fx;
        v.clickPage (Page::fx);
        const bool stays = v.page == Page::fx;
        v.clickPage (Page::edit);
        check (fx && stays && v.page == Page::edit, "view: EDIT and FX open their page");

        v.clickTab (Tab::scatter);
        v.clickChannel (2);
        check (is (v, 2, 2, Page::edit, Tab::scatter), "view: a channel keeps the SCATTER tab");
    }
    for (const auto tab : { Tab::scatter, Tab::amp, Tab::pitch })
    {
        View v;
        v.clickChannel (3);
        v.clickPage (Page::fx);
        v.clickTab (tab);
        v.clickChannel (master);
        const bool opened = is (v, master, 3, Page::fx, Tab::scatter) && v.isMaster();
        v.clickChannel (master);
        check (opened && is (v, master, 3, Page::fx, Tab::scatter), "view: MASTER opens with SCATTER; a second click changes nothing (tab "
                                                                        + juce::String ((int) tab) + ")");
        v.clickPage (Page::edit);
        v.clickTab (Tab::amp);
        v.clickTab (Tab::pitch);
        const bool masterEdit = is (v, master, 3, Page::fx, Tab::scatter) && ! v.isTabEnabled (Tab::amp) && ! v.isTabEnabled (Tab::pitch)
                                && v.isTabEnabled (Tab::scatter) && v.isTabEnabled (Tab::global) && v.isPageEnabled (Page::fx)
                                && ! v.isPageEnabled (Page::mod) && v.isPageActive (Page::edit) && ! v.isPageActive (Page::fx);
        // FX of MASTER (the returns) has its own page; the page of the sound channel stays.
        v.clickPage (Page::fx);
        const bool masterFx = v.masterPage == Page::fx && v.isPageActive (Page::fx) && v.page == Page::fx;
        v.clickPage (Page::mod);
        const bool noMod = v.masterPage == Page::fx;
        v.clickPage (Page::edit);
        check (masterEdit && masterFx && noMod && v.masterPage == Page::edit && is (v, master, 3, Page::fx, Tab::scatter),
               "view: MASTER has EDIT and FX (returns), no AMP, PITCH and MOD; EDIT is active first; the page of S3 stays");
        v.clickChannel (3);
        check (is (v, 3, 3, Page::edit, Tab::scatter), "view: a channel name leads back from MASTER");
    }
    {
        // NOISE belongs to SY: only there it can be clicked; another channel goes back to AMP.
        View v;
        v.clickTab (Tab::noise);
        const bool notOnS1 = v.tab == Tab::amp && ! v.isTabEnabled (Tab::noise);
        v.clickChannel (3);
        v.clickTab (Tab::noise);
        const bool onSy = v.tab == Tab::noise && v.isTabEnabled (Tab::noise);
        v.clickChannel (3);
        const bool fx = is (v, 3, 3, Page::fx, Tab::noise);
        v.clickChannel (1);
        const bool back = is (v, 1, 1, Page::edit, Tab::amp);
        v.clickChannel (3);
        v.clickTab (Tab::noise);
        v.clickChannel (master);
        check (notOnS1 && onSy && fx && back && is (v, master, 3, Page::edit, Tab::scatter) && ! v.isTabEnabled (Tab::noise),
               "view: NOISE only for SY; another channel shows AMP, MASTER shows SCATTER");
    }
    for (const bool fromMaster : { false, true })
        for (const auto page : { Page::edit, Page::fx })
        {
            auto global = [&]
            {
                View v;
                v.clickChannel (2);
                v.clickPage (page);
                if (fromMaster)
                    v.clickChannel (master);
                v.clickTab (Tab::global);
                return v;
            };
            auto v = global();
            bool none = true;
            for (int ch = 0; ch <= master; ++ch)
                none = none && ! v.isSelected (ch);
            v.clickPage (page == Page::edit ? Page::fx : Page::edit);
            bool ok = none && v.isGlobal() && ! v.isMaster() && v.page == page && ! v.isPageEnabled (Page::edit) && ! v.isPageEnabled (Page::fx)
                      && ! v.isPageActive (Page::edit) && ! v.isPageActive (Page::fx) && v.isTabEnabled (Tab::amp) && v.isTabEnabled (Tab::pitch);
            v.clickTab (Tab::global);
            ok = ok && v.isGlobal();
            for (int ch = 0; ch < View::numSoundChannels; ++ch)
            {
                auto c = global();
                c.clickChannel (ch);
                ok = ok && is (c, ch, ch, Page::edit, Tab::amp);
            }
            for (const auto tab : { Tab::scatter, Tab::amp, Tab::pitch })
            {
                auto t = global();
                t.clickTab (tab);
                ok = ok && is (t, 2, 2, page, tab);
            }
            auto m = global();
            m.clickChannel (master);
            ok = ok && is (m, master, 2, page, Tab::scatter);
            check (ok, "view: all rules of GLOBAL (from " + juce::String (fromMaster ? "MASTER" : "S3") + ", " + (page == Page::fx ? "FX)" : "EDIT)"));
        }
    {
        // All sequences of up to four clicks: the state is always valid.
        std::vector<std::function<void (View&)>> clicks;
        for (int ch = -1; ch <= master + 1; ++ch)
            clicks.push_back ([ch] (View& v) { v.clickChannel (ch); });
        for (const auto tab : { Tab::scatter, Tab::global, Tab::amp, Tab::pitch, Tab::noise })
            clicks.push_back ([tab] (View& v) { v.clickTab (tab); });
        clicks.push_back ([] (View& v) { v.clickPage (Page::edit); });
        clicks.push_back ([] (View& v) { v.clickPage (Page::fx); });
        int sequences = 0;
        bool valid = true;
        std::function<void (View, int)> walk = [&] (View v, int depth)
        {
            ++sequences;
            valid = valid && v.selected >= 0 && v.selected <= master && v.lastSound >= 0 && v.lastSound < View::numSoundChannels
                    && (v.selected == master || v.selected == v.lastSound) && v.isTabEnabled (v.tab);
            if (depth < 4)
                for (const auto& click : clicks)
                {
                    auto next = v;
                    click (next);
                    walk (next, depth + 1);
                }
        };
        walk ({}, 0);
        check (valid && sequences > 10000, "view: " + juce::String (sequences) + " click sequences give valid states");
    }

    //--- The editor
    auto p = std::make_unique<DrumStaplerProcessor>();
    p->setPlayConfigDetails (0, 2, 44100.0, 512);
    p->prepareToPlay (44100.0, 512);
    for (int i = 0; i < numSampleLayers; ++i)
        p->loadSampleIntoLayer (i, sample);
    EnvelopeSet envelopes;
    envelopes.amp[1].mode = EnvelopeMode::off;
    envelopes.pitch[3].mode = EnvelopeMode::shape;
    p->setEnvelopes (envelopes);

    struct ChangeCounter : juce::AudioProcessorListener
    {
        void audioProcessorParameterChanged (juce::AudioProcessor*, int, float) override { ++changes; }
        void audioProcessorChanged (juce::AudioProcessor*, const ChangeDetails&) override { ++changes; }
        void audioProcessorParameterChangeGestureBegin (juce::AudioProcessor*, int) override { ++changes; }
        int changes = 0;
    } counter;
    juce::MemoryBlock before, after;
    p->getStateInformation (before);
    p->addListener (&counter);

    std::unique_ptr<juce::AudioProcessorEditor> editor (p->createEditor());
    auto& view = p->getEditorViewState();
    auto visible = [&] (const juce::String& id)
    {
        auto* c = findById (*editor, id);
        return c != nullptr && c->isVisible();
    };
    auto button = [&] (const juce::String& id) { return dynamic_cast<juce::Button*> (findById (*editor, id)); };
    auto nameButton = [&] (int ch) { return dynamic_cast<ds::ui::ChannelNameButton*> (findById (*editor, "channel-" + ds::ui::channelShortName (ch))); };
    auto headingText = [&]
    {
        auto* l = dynamic_cast<juce::Label*> (findById (*editor, "heading"));
        return l != nullptr ? l->getText() : juce::String();
    };
    auto* pages = findById (*editor, "master-page");
    const juce::StringArray tabIds { "tab-scatter", "tab-global", "tab-amp", "tab-pitch", "tab-noise" };
    const juce::StringArray allIds { "channel-S1", "channel-S2", "channel-S3", "channel-SY", "channel-MASTER", "tab-scatter", "tab-global",
                                     "tab-amp", "tab-pitch", "tab-noise", "page-edit", "page-fx", "right-assignments", "right-presets", "master-page",
                                     "lower-scatter", "lower-global", "lower-envelope", "macros", "right-assignment-list", "filter-S1", "filter-S2",
                                     "filter-S3", "filter-SY", "edit-S1", "edit-S2", "edit-S3", "edit-SY",
                                     "fx-S1", "fx-S2", "fx-S3", "fx-SY", "channel-menu-S1", "channel-menu-S2", "channel-menu-S3", "heading" };
    juce::StringArray missing;
    for (const auto& id : allIds)
        if (findById (*editor, id) == nullptr)
            missing.add (id);
    check (missing.isEmpty() && pages != nullptr, "editor has all parts of the navigation" + (missing.isEmpty() ? juce::String() : ": missing " + missing.joinIntoString (", ")));
    if (! missing.isEmpty() || pages == nullptr)
        return;

    // The window shows exactly what the view state says.
    auto matches = [&]
    {
        bool ok = true;
        for (int ch = 0; ch <= master; ++ch)
            ok = ok && nameButton (ch)->isSelected() == (ch == master ? view.isMaster() : view.isSelected (ch));
        for (int ch = 0; ch < numChannels; ++ch)
        {
            const auto name = ds::ui::channelShortName (ch);
            ok = ok && visible ("filter-" + name) == (view.isGlobal() || view.isSelected (ch))
                 && visible ("edit-" + name) == (view.isSelected (ch) && view.page == Page::edit)
                 && visible ("fx-" + name) == (view.isSelected (ch) && view.page == Page::fx);
        }
        for (int i = 0; i < tabIds.size(); ++i)
        {
            auto* b = button (tabIds[i]);
            ok = ok && b->getToggleState() == (i == (int) view.tab) && b->isEnabled() == view.isTabEnabled ((Tab) i)
                 && b->getTooltip().isEmpty() == b->isEnabled();
        }
        for (const auto page : { Page::edit, Page::fx })
        {
            auto* b = button (page == Page::edit ? "page-edit" : "page-fx");
            ok = ok && b->getToggleState() == view.isPageActive (page) && b->isEnabled() == view.isPageEnabled (page)
                 && b->getTooltip().isEmpty() == b->isEnabled();
        }
        const bool envelope = view.tab == Tab::amp || view.tab == Tab::pitch || view.tab == Tab::noise;
        const bool presets = view.right == View::RightPanel::presets;
        const auto shortName = ds::ui::channelShortName (view.lastSound);
        ok = ok && pages->isVisible() == (view.isMaster() && view.masterPage != Page::fx)
             && visible ("master-returns") == (view.isMaster() && view.masterPage == Page::fx) && visible ("lower-scatter") == (view.tab == Tab::scatter)
             && visible ("lower-global") == view.isGlobal() && visible ("lower-envelope") == envelope
             && visible ("macros") && visible ("right-assignment-list") == ! presets && visible ("right-preset-tree") == presets
             && button ("tab-amp")->getButtonText().endsWith (shortName) && button ("tab-pitch")->getButtonText().endsWith (shortName);
        if (envelope)
        {
            auto* page = dynamic_cast<ds::ui::EnvelopePage*> (findById (*editor, "lower-envelope"));
            ok = ok && page != nullptr && page->getChannel() == view.lastSound && page->isPitch() == (view.tab == Tab::pitch)
                 && page->isNoise() == (view.tab == Tab::noise) && (view.tab != Tab::noise || view.lastSound == 3);
        }
        const auto heading = headingText();
        if (view.isGlobal())      ok = ok && heading.startsWith ("GLOBAL");
        else if (view.isMaster()) ok = ok && heading.startsWith ("MASTER");
        else                      ok = ok && heading.startsWith (ds::ui::channelShortName (view.selected) + " ") && heading.endsWith (view.page == Page::fx ? "FX" : "EDIT");
        return ok;
    };
    // Visible parts are inside the window and do not cover each other.
    auto layoutIsClean = [&]
    {
        std::vector<juce::Component*> shown;
        auto& root = rootOf (*editor);
        for (auto* c : root.getChildren())
            if (c->isVisible() && c->getComponentID() != "help-page")
                shown.push_back (c);
        for (size_t i = 0; i < shown.size(); ++i)
        {
            if (shown[i]->getBounds().isEmpty() || ! root.getLocalBounds().contains (shown[i]->getBounds()))
                return false;
            for (size_t j = i + 1; j < shown.size(); ++j)
                if (shown[i]->getBounds().intersects (shown[j]->getBounds()))
                {
                    std::cout << "    overlap: '" << shown[i]->getComponentID() << "' " << shown[i]->getBounds().toString() << " and '"
                              << shown[j]->getComponentID() << "' " << shown[j]->getBounds().toString() << std::endl;
                    return false;
                }
        }
        return true;
    };
    check (editor->getWidth() == 1200 && editor->getHeight() == 800 && matches() && layoutIsClean(), "editor opens with 1200 x 800 and the start view");

    // Clicks in the window, with real mouse events for the channel names
    const juce::ModifierKeys left (juce::ModifierKeys::leftButtonModifier), right (juce::ModifierKeys::rightButtonModifier),
                             middle (juce::ModifierKeys::middleButtonModifier);
    bool windowOk = true, cleanOk = true;
    int steps = 0;
    for (int first = 0; first <= master; ++first)
        for (const auto& tab : tabIds)
            for (int second = 0; second <= master; ++second)
                for (const auto& then : { juce::String ("page-fx"), juce::String ("page-edit"), juce::String ("right-assignments"), juce::String ("right-presets") })
                {
                    clickWithMouse (*nameButton (first), left);
                    windowOk = windowOk && matches();
                    cleanOk = cleanOk && layoutIsClean();
                    clickButton (*editor, tab);
                    windowOk = windowOk && matches();
                    cleanOk = cleanOk && layoutIsClean();
                    clickWithMouse (*nameButton (second), left);
                    clickButton (*editor, then);
                    windowOk = windowOk && matches();
                    cleanOk = cleanOk && layoutIsClean();
                    ++steps;
                }
    check (windowOk, "editor: the window matches the view state after " + juce::String (steps) + " click sequences");
    check (cleanOk, "editor: the visible parts are inside the window and do not overlap");

    // Only the left mouse button changes the selection.
    view = {};
    clickWithMouse (*nameButton (3), left);
    clickButton (*editor, "tab-pitch");
    const View start = view;
    bool onlyLeft = true;
    for (int ch = 0; ch <= master; ++ch)
    {
        if (auto* strip = dynamic_cast<ds::ui::ChannelStrip*> (nameButton (ch)->getParentComponent()))
            strip->showMenu = [] (juce::PopupMenu) {};
        for (const auto mods : { right, middle, juce::ModifierKeys (juce::ModifierKeys::leftButtonModifier | juce::ModifierKeys::popupMenuClickModifier) })
            clickWithMouse (*nameButton (ch), mods);
        onlyLeft = onlyLeft && view.selected == start.selected && view.page == start.page && view.tab == start.tab;
    }
    bool samplesKept = true;
    for (int i = 0; i < numSampleLayers; ++i)
        samplesKept = samplesKept && p->getLayerSample (i) != nullptr;
    check (onlyLeft, "channel names: only the left mouse button changes the selection");
    check (samplesKept, "channel names: a right-click does not remove the sample");

    // Nothing above may change the sound.
    p->getStateInformation (after);
    check (before == after && counter.changes == 0,
           "navigation changes no parameter and no envelope (" + juce::String (counter.changes) + " changes reported)");

    // Closed and opened again: the same view. The view is not in the saved state, and a new plugin starts with the start view.
    clickWithMouse (*nameButton (2), left);
    clickButton (*editor, "page-fx");
    clickButton (*editor, "tab-scatter");
    clickButton (*editor, "right-assignments");
    const View closed = view;
    editor.reset();
    editor.reset (p->createEditor());
    pages = findById (*editor, "master-page");
    check (is (closed, 2, 2, Page::fx, Tab::scatter) && is (view, 2, 2, Page::fx, Tab::scatter)
               && view.right == View::RightPanel::assignments && pages != nullptr && matches(),
           "editor: the view stays the same when the window closes and opens again");
    p->getStateInformation (after);
    auto fresh = std::make_unique<DrumStaplerProcessor>();
    fresh->setStateInformation (after.getData(), (int) after.getSize());
    p->setStateInformation (after.getData(), (int) after.getSize());
    check (before == after && is (fresh->getEditorViewState(), 0, 0, Page::edit, Tab::amp) && is (view, 2, 2, Page::fx, Tab::scatter),
           "the view is not saved, and loading a state does not change it");
    p->removeListener (&counter);

    // Every parameter moves at least one control. MASTER shows its page in the middle.
    view = {};
    clickWithMouse (*nameButton (master), left);
    check (pages->isVisible() && pages->getHeight() > 150 && findById (*editor, "middle-pages") == nullptr,
           "MASTER shows the master page, the former tabs are gone");

    std::function<void (juce::Component&, juce::StringArray&)> readControls = [&] (juce::Component& c, juce::StringArray& values)
    {
        if (auto* slider = dynamic_cast<juce::Slider*> (&c))      values.add (juce::String (slider->getValue(), 6));
        else if (auto* box = dynamic_cast<juce::ComboBox*> (&c))  values.add (juce::String (box->getSelectedId()));
        else if (auto* b = dynamic_cast<juce::Button*> (&c))      values.add (b->getToggleState() ? "1" : "0");
        if (auto* tabbed = dynamic_cast<juce::TabbedComponent*> (&c))
            for (int i = 0; i < tabbed->getNumTabs(); ++i)        // the hidden pages are not child components
                if (i != tabbed->getCurrentTabIndex())
                    readControls (*tabbed->getTabContentComponent (i), values);
        for (auto* child : c.getChildren())
            readControls (*child, values);
    };
    juce::StringArray withoutControl;
    for (auto* param : p->getParameters())
    {
        juce::StringArray a, b;
        readControls (*editor, a);
        const float old = param->getValue();
        param->setValueNotifyingHost (old < 0.5f ? 1.0f : 0.0f);
        readControls (*editor, b);
        param->setValueNotifyingHost (old);
        if (a == b)
            withoutControl.add (dynamic_cast<juce::RangedAudioParameter*> (param)->paramID);
    }
    check (withoutControl.isEmpty() && p->getParameters().size() > 100,
           "each of the " + juce::String (p->getParameters().size()) + " parameters has a control"
               + (withoutControl.isEmpty() ? juce::String() : "; missing: " + withoutControl.joinIntoString (", ")));

    // Channel menu: the same entry with a right-click and with the button, for the right channel.
    bool menuOk = true;
    for (int ch = 0; ch < numSampleLayers; ++ch)
        for (const bool withButton : { false, true })
        {
            p->loadSampleIntoLayer (ch, sample);
            auto* strip = dynamic_cast<ds::ui::ChannelStrip*> (nameButton (ch)->getParentComponent());
            juce::PopupMenu shown;
            int opened = 0;
            strip->showMenu = [&] (juce::PopupMenu m) { shown = m; ++opened; };
            if (withButton) clickButton (*editor, "channel-menu-" + ds::ui::channelShortName (ch));
            else            clickWithMouse (*nameButton (ch), right);

            juce::StringArray items;
            const bool sampleBefore = p->getLayerSample (ch) != nullptr;
            for (juce::PopupMenu::MenuItemIterator it (shown); it.next();)
            {
                if (it.getItem().isSeparator)
                    continue;
                items.add (it.getItem().text);
                menuOk = menuOk && it.getItem().isEnabled && it.getItem().action != nullptr;
                if (it.getItem().text == "Remove Sample")
                    it.getItem().action();
            }
            menuOk = menuOk && opened == 1 && items == juce::StringArray { "Load Sample...", "Remove Sample" } && sampleBefore
                     && p->getLayerSample (ch) == nullptr;
            for (int other = 0; other < numSampleLayers; ++other)
                menuOk = menuOk && (other == ch || p->getLayerSample (other) != nullptr);

            auto empty = strip->createChannelMenu();
            for (juce::PopupMenu::MenuItemIterator it (empty); it.next();)
                if (! it.getItem().isSeparator)
                    menuOk = menuOk && it.getItem().isEnabled == (it.getItem().text == "Load Sample...");
            p->loadSampleIntoLayer (ch, sample);
        }
    check (menuOk, "channel menu: 'Load Sample...' and 'Remove Sample' with right-click and button, only for this channel; "
                   "'Remove Sample' is disabled without a sample");

    // A file that is dropped on the name reaches the strip (JUCE looks for the target in the parents).
    bool dropOk = true;
    for (int ch = 0; ch < numChannels; ++ch)
    {
        juce::FileDragAndDropTarget* target = nullptr;
        for (juce::Component* c = nameButton (ch); c != nullptr && target == nullptr; c = c->getParentComponent())
            target = dynamic_cast<juce::FileDragAndDropTarget*> (c);
        const juce::StringArray files { sample.getFullPathName() };
        dropOk = dropOk && target != nullptr && target->isInterestedInFileDrag (files) == (ch != synthChannel);
        if (ch == synthChannel || target == nullptr)
            continue;
        p->clearLayer (ch);
        target->filesDropped (files, 10, 10);
        dropOk = dropOk && p->getLayerSample (ch) != nullptr && p->getLayerSample (ch)->file == sample;
    }
    check (dropOk, "a sample file can be dropped on the name of S1, S2 and S3");

    bool tooltips = false;
    for (auto* child : editor->getChildren())
        tooltips = tooltips || dynamic_cast<juce::TooltipWindow*> (child) != nullptr;
    check (tooltips, "editor: the window for tooltips exists");

    // Screenshots
    struct Shot { const char* name; int channel; const char* id1; const char* id2; };
    bool shots = true;
    for (const auto& shot : { Shot { "view_s1_edit", 0, "tab-amp", "right-presets" }, Shot { "view_s2_fx", 1, "page-fx", "right-assignments" },
                              Shot { "view_sy_edit_pitch", 3, "tab-pitch", "right-assignments" }, Shot { "view_master", master, "tab-scatter", "right-presets" },
                              Shot { "view_global", 0, "tab-global", "right-presets" }, Shot { "view_sy_noise", 3, "tab-noise", "right-assignments" },
                              Shot { "view_s1_mod", 0, "page-mod", "right-presets" } })
    {
        if (juce::String (shot.name) == "view_sy_noise")
        {
            auto envs = p->getEnvelopes();
            envs.noise.mode = EnvelopeMode::shape;
            envs.noise.shape.curve[0] = 0.3f;
            p->setEnvelopes (envs);
        }
        view = {};
        view.selected = view.lastSound = shot.channel == 0 ? 1 : 0;
        clickWithMouse (*nameButton (shot.channel), left);
        clickButton (*editor, shot.id1);
        clickButton (*editor, shot.id2);
        shots = shots && writeScreenshot (*editor, outDir.getChildFile (juce::String (shot.name) + ".png"));
    }
    check (shots, "screenshots of the views");
}

// EDIT, FX, AMP and PITCH (stage A, step 3). The expected controls are written here again on purpose;
// they do not come from the code of the editor.
void testChannelPages (const juce::File& outDir, const juce::File& sample, const juce::File& otherSample)
{
    using Mode = EnvelopeMode;
    auto p = std::make_unique<DrumStaplerProcessor>();
    p->setPlayConfigDetails (0, 2, 44100.0, 512);
    p->prepareToPlay (44100.0, 512);
    p->loadSampleIntoLayer (0, sample);
    std::unique_ptr<juce::AudioProcessorEditor> editor (p->createEditor());
    auto& view = p->getEditorViewState();
    auto& params = p->getParameters();
    auto idOf = [] (juce::AudioProcessorParameter* q) { return dynamic_cast<juce::RangedAudioParameter*> (q)->paramID; };
    auto shortName = [] (int ch) { return ds::ui::channelShortName (ch); };
    const juce::ModifierKeys left (juce::ModifierKeys::leftButtonModifier);
    auto clickName = [&] (int ch) { clickWithMouse (*findById (*editor, "channel-" + shortName (ch)), left); };
    auto show = [&] (int ch, bool fx)
    {
        view = {};
        view.selected = view.lastSound = ch == 0 ? 1 : 0;
        clickName (ch);
        clickButton (*editor, fx ? "page-fx" : "page-edit");
    };
    auto* envelopePage = dynamic_cast<ds::ui::EnvelopePage*> (findById (*editor, "lower-envelope"));
    check (envelopePage != nullptr, "channel pages: the envelope page exists");
    if (envelopePage == nullptr)
        return;

    // Values of the visible controls inside a component
    std::function<void (juce::Component&, juce::StringArray&)> readVisible = [&] (juce::Component& c, juce::StringArray& values)
    {
        if (! c.isVisible() || dynamic_cast<ds::ui::UnitTitle*> (&c) != nullptr)      // titles have no value
            return;
        if (auto* slider = dynamic_cast<juce::Slider*> (&c))      values.add (juce::String (slider->getValue(), 6));
        else if (auto* box = dynamic_cast<juce::ComboBox*> (&c))  values.add (juce::String (box->getSelectedId()));
        else if (auto* b = dynamic_cast<juce::Button*> (&c))      values.add (b->getToggleState() ? "1" : "0");
        for (auto* child : c.getChildren())
            readVisible (*child, values);
    };
    // Parameters that move a visible control inside a component
    auto reacting = [&] (juce::Component& area)
    {
        juce::StringArray result;
        for (auto* q : params)
        {
            juce::StringArray a, b;
            readVisible (area, a);
            const float old = q->getValue();
            q->setValueNotifyingHost (old < 0.5f ? 1.0f : 0.0f);
            readVisible (area, b);
            q->setValueNotifyingHost (old);
            if (a != b)
                result.add (idOf (q));
        }
        result.sort (false);
        return result;
    };
    // Other direction: moves each visible control with an ID ("ctl-...") and returns the parameters that
    // changed. 'ok' is false if a control changes another parameter than its own, or more than one.
    std::function<juce::Component* (juce::Component&)> findInput = [&] (juce::Component& c) -> juce::Component*
    {
        if (dynamic_cast<juce::Slider*> (&c) != nullptr || dynamic_cast<juce::ComboBox*> (&c) != nullptr
            || dynamic_cast<juce::Button*> (&c) != nullptr)
            return &c;
        for (auto* child : c.getChildren())
            if (auto* found = findInput (*child))
                return found;
        return nullptr;
    };
    std::function<void (juce::Component&, juce::StringArray&, bool&)> operate = [&] (juce::Component& c, juce::StringArray& changed, bool& ok)
    {
        if (! c.isVisible())
            return;
        if (c.getComponentID().startsWith ("ctl-"))
        {
            std::vector<float> before;
            for (auto* q : params)
                before.push_back (q->getValue());
            auto* input = findInput (c);
            if (auto* slider = dynamic_cast<juce::Slider*> (input))
                slider->setValue (slider->getValue() - slider->getMinimum() > slider->getMaximum() - slider->getValue()
                                      ? slider->getMinimum() : slider->getMaximum(), juce::sendNotificationSync);
            else if (auto* box = dynamic_cast<juce::ComboBox*> (input))
                box->setSelectedId (box->getSelectedId() == 1 ? 2 : 1, juce::sendNotificationSync);
            else if (auto* b = dynamic_cast<juce::Button*> (input))
                b->setToggleState (! b->getToggleState(), juce::sendNotificationSync);
            else
                ok = false;

            juce::StringArray mine;
            for (int i = 0; i < params.size(); ++i)
                if (params[i]->getValue() != before[(size_t) i])
                {
                    mine.add (idOf (params[i]));
                    params[i]->setValueNotifyingHost (before[(size_t) i]);
                }
            ok = ok && mine.size() == 1 && "ctl-" + mine[0] == c.getComponentID();
            changed.addArray (mine);
            return;
        }
        for (auto* child : c.getChildren())
            operate (*child, changed, ok);
    };
    // Visible children are inside their parent and do not cover each other.
    std::function<bool (juce::Component&)> cleanLayout = [&] (juce::Component& c)
    {
        if (dynamic_cast<juce::Slider*> (&c) != nullptr || dynamic_cast<juce::ComboBox*> (&c) != nullptr
            || dynamic_cast<juce::Button*> (&c) != nullptr || dynamic_cast<juce::Label*> (&c) != nullptr)
            return true;
        std::vector<juce::Component*> shown;
        for (auto* child : c.getChildren())
            if (child->isVisible())
                shown.push_back (child);
        for (size_t i = 0; i < shown.size(); ++i)
        {
            const auto r = shown[i]->getBounds();
            // The sample bar lies on the header area of its section, so labels and buttons may be inside a section.
            if (r.isEmpty() || ! c.getLocalBounds().contains (r) || ! cleanLayout (*shown[i]))
            {
                std::cout << "    layout: '" << shown[i]->getComponentID() << "' " << r.toString() << " in '" << c.getComponentID() << "' "
                          << c.getLocalBounds().toString() << std::endl;
                return false;
            }
            for (size_t j = i + 1; j < shown.size(); ++j)
                if (r.intersects (shown[j]->getBounds())
                    && ! (dynamic_cast<ds::ui::ControlSection*> (shown[i]) != nullptr && dynamic_cast<ds::ui::ControlSection*> (shown[j]) == nullptr))
                {
                    std::cout << "    overlap in '" << c.getComponentID() << "': '" << shown[i]->getComponentID() << "' and '"
                              << shown[j]->getComponentID() << "'" << std::endl;
                    return false;
                }
        }
        return true;
    };
    auto sorted = [] (juce::StringArray list) { list.sort (false); return list; };

    // Expected controls
    auto expectedEdit = [&] (int ch)
    {
        if (ch == 3)
            return sorted ({ "S_on", "S_wavepos", "S_osc", "S_drive", "S_click", "S_noise", "S_ndecay", "S_nmode", "S_ntone",
                             "S_nres", "S_ncolour", "S_nwidth", "S_pan", "S_tune", "S_keytrack", "S_vel", "S_senda", "S_sendb" });
        juce::StringArray list;
        for (const auto* name : { "start", "reverse", "keytrack", "vel", "pan", "tune", "fine", "senda", "sendb", "normalise",
                                  "end", "loop", "loopend", "repeats", "ston", "stmode", "phl", "phr", "won", "width", "monof", "sdelay" })
            list.add ("L" + juce::String (ch + 1) + "_" + name);
        return sorted (list);
    };
    auto expectedFx = [&] (int ch)
    {
        juce::StringArray list;
        for (const auto* name : { "clon", "cldrive", "clmodel", "clfmode", "clf", "clres", "clpost", "clmix",
                                  "eqon", "eq1mode", "eq1f", "eq1g", "eq1q", "eq2mode", "eq2f", "eq2g", "eq2q" })
            list.add ((ch == 3 ? juce::String ("S") : "L" + juce::String (ch + 1)) + "_" + name);
        return sorted (list);
    };
    auto expectedSimple = [&] (bool pitch, int ch)
    {
        if (pitch)
            return ch == 3 ? sorted ({ "S_fstart", "S_fend", "S_pdecay" }) : juce::StringArray();
        const juce::String l = "L" + juce::String (ch + 1) + "_";
        return ch == 3 ? sorted ({ "S_attack", "S_decay" }) : sorted ({ l + "attack", l + "hold", l + "decay" });
    };

    //--- EDIT and FX: exactly the expected controls, in both directions
    bool editOk = true, fxOk = true, reverseOk = true, layoutOk = true;
    auto checkPage = [&] (int ch, bool fx)
    {
        auto* page = findById (*editor, (fx ? "fx-" : "edit-") + shortName (ch));
        const auto expected = fx ? expectedFx (ch) : expectedEdit (ch);
        if (page == nullptr || ! page->isVisible())
            return false;
        const auto found = reacting (*page);
        if (found != expected)
            std::cout << "    " << page->getComponentID() << " has " << found.joinIntoString (",") << std::endl;
        juce::StringArray changed;
        bool ok = true;
        operate (*page, changed, ok);
        reverseOk = reverseOk && ok && sorted (changed) == expected;
        layoutOk = layoutOk && cleanLayout (*page);
        return found == expected;
    };
    for (int ch = 0; ch < numChannels; ++ch)
    {
        show (ch, false);
        editOk = checkPage (ch, false) && editOk;
        show (ch, true);
        fxOk = checkPage (ch, true) && fxOk;
    }
    check (editOk, "EDIT: each channel has exactly the expected controls");
    check (fxOk, "FX: each channel has exactly the expected controls");
    check (reverseOk, "EDIT and FX: each control changes only its own parameter");

    // After many fast changes, the visible page still belongs to the selected channel.
    juce::Random random (99);
    bool fastOk = true;
    for (int round = 0; round < 8; ++round)
    {
        for (int i = 0; i < 60; ++i)
        {
            const int n = random.nextInt (8);
            if (n < 5)
                clickName (n);
            else
                clickButton (*editor, n == 5 ? "page-edit" : n == 6 ? "page-fx" : "tab-pitch");
        }
        clickName (round % numChannels);
        fastOk = fastOk && view.selected == round % numChannels && checkPage (view.selected, view.page == EditorViewState::Page::fx);
    }
    check (fastOk && reverseOk, "EDIT and FX: the right channel after fast changes");

    //--- Filters: the same values in EDIT, FX and GLOBAL
    bool filtersOk = true;
    for (int ch = 0; ch < numChannels; ++ch)
    {
        auto* filter = findById (*editor, "filter-" + shortName (ch));
        juce::StringArray filterIds;
        for (const auto* name : { "fon", "hp", "hpres", "lp", "lpres", "fslope" })
            filterIds.add ((ch == 3 ? juce::String ("S") : "L" + juce::String (ch + 1)) + "_" + name);
        std::vector<juce::StringArray> shown;
        for (int where = 0; where < 3; ++where)
        {
            show (ch, where == 1);
            if (where == 0)
                for (const auto& id : filterIds)
                    p->apvts.getParameter (id)->setValueNotifyingHost (0.7f);
            if (where == 2)
                clickButton (*editor, "tab-global");
            juce::StringArray values;
            readVisible (*filter, values);
            shown.push_back (values);
            filtersOk = filtersOk && filter->isVisible() && reacting (*filter) == sorted (filterIds) && cleanLayout (*filter);
        }
        filtersOk = filtersOk && shown[0].size() == 6 && shown[0] == shown[1] && shown[1] == shown[2];
    }
    check (filtersOk, "filters: EDIT, FX and GLOBAL show the same values");

    //--- AMP and PITCH: each mode shows only what belongs to it
    bool modesOk = true, modeReverseOk = true, keepOk = true, textOk = true;
    EnvelopeSet shapes;
    for (size_t ch = 0; ch < (size_t) numChannels; ++ch)
        for (auto* e : { &shapes.amp[ch], &shapes.pitch[ch] })
        {
            e->lengthMs = 321.0f + (float) ch;
            e->shape.numPoints = 4;
            e->shape.level = { 0.1f, 0.9f, 0.4f, 0.2f, 0.0f, 0.0f, 0.0f, 0.0f };
            e->shape.pos   = { 0.0f, 0.2f, 0.6f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f };
            e->shape.curve[1] = 0.3f;
        }
    p->setEnvelopes (shapes);
    for (const bool pitch : { false, true })
        for (int ch = 0; ch < numChannels; ++ch)
        {
            show (ch, false);
            clickButton (*editor, pitch ? "tab-pitch" : "tab-amp");
            for (const auto& id : expectedSimple (pitch, ch))
                p->apvts.getParameter (id)->setValueNotifyingHost (0.37f);
            juce::StringArray valuesBefore;
            for (const auto& id : expectedSimple (pitch, ch))
                valuesBefore.add (juce::String (p->apvts.getParameter (id)->getValue(), 6));

            for (const auto mode : { Mode::shape, Mode::simple, Mode::off, Mode::shape })
            {
                if (! isEnvelopeModeAllowed (pitch, ch, mode))
                    continue;
                clickButton (*envelopePage, mode == Mode::shape ? "env-mode-shape" : mode == Mode::off ? "env-mode-off" : "env-mode-simple");

                const auto expected = mode == Mode::simple ? expectedSimple (pitch, ch)
                                      : mode == Mode::shape && pitch && ch == 3 ? juce::StringArray ("S_fend") : juce::StringArray();
                auto isShown = [&] (const juce::String& id)
                {
                    auto* c = findById (*envelopePage, id);
                    return c != nullptr && c->isVisible();
                };
                bool partsOk = reacting (*envelopePage) == expected && cleanLayout (*envelopePage);
                for (const auto* id : { "env-graph", "env-length", "env-reset" })
                    partsOk = partsOk && isShown (id) == (mode == Mode::shape);
                partsOk = partsOk && isShown ("env-off-text") == (mode == Mode::off);
                modesOk = modesOk && partsOk;
                if (! partsOk)
                    std::cout << "    " << (pitch ? "pitch " : "amp ") << ch << " mode " << (int) mode << ": "
                              << reacting (*envelopePage).joinIntoString (",") << std::endl;

                juce::StringArray changed;
                bool ok = true;
                operate (*envelopePage, changed, ok);
                modeReverseOk = modeReverseOk && ok && sorted (changed) == expected;

                if (mode == Mode::off)
                    if (auto* label = dynamic_cast<juce::Label*> (findById (*envelopePage, "env-off-text")))
                        textOk = textOk && label->getText() == juce::String::fromUTF8 (pitch ? "OFF \xc2\xb7 No pitch envelope"
                                                                                             : "OFF \xc2\xb7 Sample plays to its end");

                // The shape and the simple values stay the same.
                const auto set = p->getEnvelopes();
                const auto& e = (pitch ? set.pitch : set.amp)[(size_t) ch];
                const auto& original = (pitch ? shapes.pitch : shapes.amp)[(size_t) ch];
                keepOk = keepOk && e.mode == mode && e.lengthMs == original.lengthMs && e.shape.numPoints == original.shape.numPoints
                         && e.shape.level == original.shape.level && e.shape.pos == original.shape.pos && e.shape.curve == original.shape.curve;
                juce::StringArray valuesNow;
                for (const auto& id : expectedSimple (pitch, ch))
                    valuesNow.add (juce::String (p->apvts.getParameter (id)->getValue(), 6));
                keepOk = keepOk && valuesNow == valuesBefore;
            }
        }
    check (modesOk, "AMP and PITCH: each mode shows only its own controls");
    check (modeReverseOk, "AMP and PITCH: each control changes only its own parameter");
    check (textOk, "AMP and PITCH: text of the mode OFF");
    check (keepOk, "AMP and PITCH: a change of the mode keeps the shape, the length and the simple values");

    //--- Every entry of every drop-down list is readable, and no value is shown as "-0.00".
    juce::StringArray tooNarrow, negativeZero;
    int numBoxes = 0;
    std::function<void (juce::Component&, const juce::String&)> checkTexts = [&] (juce::Component& c, const juce::String& where)
    {
        if (! c.isVisible())
            return;
        if (auto* box = dynamic_cast<juce::ComboBox*> (&c))
        {
            ++numBoxes;
            const auto font = box->getLookAndFeel().getComboBoxFont (*box);
            for (int i = 0; i < box->getNumItems(); ++i)
                if (juce::GlyphArrangement::getStringWidth (font, box->getItemText (i)) > (float) (box->getWidth() - 40))     // arrow and borders
                    tooNarrow.addIfNotAlreadyThere (where + ": " + box->getItemText (i));
        }
        if (auto* slider = dynamic_cast<juce::Slider*> (&c))
            if (slider->getTextFromValue (slider->getValue()).startsWith ("-0.00"))
                negativeZero.addIfNotAlreadyThere (where + ": " + slider->getTooltip());
        for (auto* child : c.getChildren())
            checkTexts (*child, where);
    };
    for (int ch = 0; ch < numChannels; ++ch)
        for (const bool fx : { false, true })
        {
            show (ch, fx);
            p->apvts.getParameter (channelId (ch, ids::pan))->setValueNotifyingHost (0.4999999f);
            const auto id = (fx ? "fx-" : "edit-") + shortName (ch);
            checkTexts (*findById (*editor, id), id);
        }
    check (tooNarrow.isEmpty() && numBoxes == 1 + 4 * numChannels + numSampleLayers,
           "all entries of the drop-down lists are readable" + (tooNarrow.isEmpty() ? juce::String() : ": too narrow for " + tooNarrow.joinIntoString ("; ")));
    check (negativeZero.isEmpty(), "no value is shown as -0.00" + (negativeZero.isEmpty() ? juce::String() : ": " + negativeZero.joinIntoString ("; ")));

    //--- Noise Decay is disabled only when the amp envelope of the synth is a shape.
    bool noiseOk = true;
    show (3, false);
    auto* decayKnob = findById (*editor, "ctl-S_ndecay");
    auto* decay = decayKnob != nullptr ? dynamic_cast<juce::Slider*> (findInput (*decayKnob)) : nullptr;
    const float decayValue = p->apvts.getParameter ("S_ndecay")->getValue();
    const juce::String reason ("Noise follows the AMP envelope in SHAPE mode");
    for (const auto synthMode : { Mode::simple, Mode::shape, Mode::simple })
        for (const auto otherMode : { Mode::shape, Mode::simple })
        {
            auto set = p->getEnvelopes();
            set.amp[3].mode = synthMode;
            set.pitch[3].mode = otherMode;
            for (size_t ch = 0; ch < (size_t) numSampleLayers; ++ch)
                set.amp[ch].mode = otherMode;
            p->setEnvelopes (set);
            p->dispatchPendingMessages();       // the editor gets changes later, as a message
            noiseOk = noiseOk && decay != nullptr && decay->isEnabled() == (synthMode == Mode::simple)
                      && (decay->getTooltip() == reason) == (synthMode == Mode::shape) && decay->getTooltip().isNotEmpty()
                      && p->apvts.getParameter ("S_ndecay")->getValue() == decayValue;
        }
    check (noiseOk, "Noise Decay is disabled only with the amp mode SHAPE of the synth, and keeps its value");

    //--- Sample bar on the EDIT page
    bool barOk = true;
    const auto folder = outDir.getChildFile ("bar");
    folder.deleteRecursively();
    folder.createDirectory();
    const auto first = folder.getChildFile ("a.wav"), second = folder.getChildFile ("b.wav");
    barOk = sample.copyFileTo (first) && otherSample.copyFileTo (second);
    for (int ch = 0; ch < numSampleLayers; ++ch)
    {
        for (int i = 0; i < numSampleLayers; ++i)
            p->loadSampleIntoLayer (i, first);
        show (ch, false);
        auto* page = dynamic_cast<ds::ui::SampleEditPage*> (findById (*editor, "edit-" + shortName (ch)));
        auto fileOf = [&] (int i) { return p->getLayerSample (i) != nullptr ? p->getLayerSample (i)->file : juce::File(); };
        barOk = barOk && page != nullptr && page->onMenu != nullptr;
        if (page == nullptr)
            continue;
        clickButton (*page, "sample-next");
        barOk = barOk && fileOf (ch) == second;
        clickButton (*page, "sample-previous");
        barOk = barOk && fileOf (ch) == first;
        clickButton (*page, "sample-random");
        barOk = barOk && fileOf (ch).getParentDirectory() == folder;
        clickButton (*page, "sample-next");
        for (int i = 0; i < numSampleLayers; ++i)
            barOk = barOk && (i == ch || fileOf (i) == first);
        int menus = 0;
        const auto realMenu = page->onMenu;
        page->onMenu = [&menus] { ++menus; };
        clickButton (*page, "sample-menu");
        page->onMenu = realMenu;
        barOk = barOk && menus == 1;
    }
    check (barOk, "EDIT: previous, next, random and the menu act on the right layer");
    check (layoutOk, "EDIT and FX: the controls have enough space and do not overlap");

    //--- Screenshots
    EnvelopeSet set = shapes;
    set.amp[0].mode = Mode::simple;
    set.amp[1].mode = Mode::off;
    set.amp[3].mode = Mode::shape;
    set.pitch[3].mode = Mode::shape;
    for (const auto& id : { "S_on", "L1_clon", "L1_eqon" })
        p->apvts.getParameter (id)->setValueNotifyingHost (1.0f);
    p->setEnvelopes (set);
    p->dispatchPendingMessages();
    struct Shot { const char* name; int channel; bool fx; bool pitch; };
    bool shots = true;
    for (const auto& s : { Shot { "step3_s1_edit_amp_simple", 0, false, false }, Shot { "step3_s1_fx", 0, true, false },
                           Shot { "step3_s2_edit_amp_off", 1, false, false }, Shot { "step3_sy_edit_pitch_shape", 3, false, true },
                           Shot { "step3_sy_fx", 3, true, false } })
    {
        show (s.channel, s.fx);
        clickButton (*editor, s.pitch ? "tab-pitch" : "tab-amp");
        shots = shots && writeScreenshot (*editor, outDir.getChildFile (juce::String (s.name) + ".png"));
    }
    set.pitch[3].mode = Mode::simple;
    set.amp[3].mode = Mode::simple;
    p->setEnvelopes (set);
    p->dispatchPendingMessages();
    show (3, false);
    clickButton (*editor, "tab-pitch");
    shots = shots && writeScreenshot (*editor, outDir.getChildFile ("step3_sy_edit_pitch_simple.png"));
    check (shots, "screenshots of EDIT, FX, AMP and PITCH");
}

// Moving a control switches its unit on (stage A, step 4), but only with direct input that changes the
// value. The list of units and controls is written here again on purpose.
void testAutoSwitchOn (const juce::File& outDir, const juce::File& sample)
{
    struct Unit { juce::String power, page; int channel; bool fx; juce::StringArray controls; };
    std::vector<Unit> units;
    for (int ch = 0; ch < numChannels; ++ch)
    {
        const juce::String n = (ch == 3 ? juce::String ("S") : "L" + juce::String (ch + 1)) + "_";
        const juce::String name = ds::ui::channelShortName (ch);
        auto ids = [&n] (std::initializer_list<const char*> list)
        {
            juce::StringArray result;
            for (const auto* id : list)
                result.add (n + id);
            return result;
        };
        units.push_back ({ n + "fon", "filter-" + name, ch, false, ids ({ "hp", "hpres", "lp", "lpres", "fslope" }) });
        units.push_back ({ n + "eqon", "fx-" + name, ch, true, ids ({ "eq1mode", "eq1f", "eq1g", "eq1q", "eq2mode", "eq2f", "eq2g", "eq2q" }) });
        units.push_back ({ n + "clon", "fx-" + name, ch, true, ids ({ "cldrive", "clmodel", "clfmode", "clf", "clres", "clpost", "clmix" }) });
    }
    units.push_back ({ "S_on", "edit-SY", 3, false, { "S_wavepos", "S_osc", "S_drive", "S_click", "S_noise", "S_ndecay", "S_nmode", "S_ntone", "S_nres", "S_ncolour", "S_nwidth" } });

    auto p = std::make_unique<DrumStaplerProcessor>();
    p->setPlayConfigDetails (0, 2, 44100.0, 512);
    p->prepareToPlay (44100.0, 512);
    p->loadSampleIntoLayer (0, sample);
    std::unique_ptr<juce::AudioProcessorEditor> editor (p->createEditor());
    auto& view = p->getEditorViewState();
    auto param = [&] (const juce::String& id) { return p->apvts.getParameter (id); };
    auto isOn = [&] (const juce::String& id) { return param (id)->getValue() >= 0.5f; };
    auto set = [&] (const juce::String& id, float v) { param (id)->setValueNotifyingHost (v); };
    auto allOff = [&]
    {
        for (const auto& u : units)
            set (u.power, 0.0f);
        // 12 dB again: with 24 and 48 dB the resonance knobs are greyed out and take no input.
        for (int ch = 0; ch < numChannels; ++ch)
            set (channelId (ch, ids::filterSlope), 0.0f);
    };
    auto onlyOn = [&] (const juce::String& power)         // "" = all units are off
    {
        for (const auto& u : units)
            if (isOn (u.power) != (u.power == power))
                return false;
        return true;
    };
    auto show = [&] (const Unit& u)
    {
        view = {};
        view.selected = view.lastSound = u.channel == 0 ? 1 : 0;
        clickWithMouse (*findById (*editor, "channel-" + ds::ui::channelShortName (u.channel)), juce::ModifierKeys (juce::ModifierKeys::leftButtonModifier));
        clickButton (*editor, u.fx ? "page-fx" : "page-edit");
    };
    std::function<juce::Component* (juce::Component&)> findInput = [&] (juce::Component& c) -> juce::Component*
    {
        if (dynamic_cast<juce::Slider*> (&c) != nullptr || dynamic_cast<juce::ComboBox*> (&c) != nullptr
            || dynamic_cast<juce::Button*> (&c) != nullptr)
            return &c;
        for (auto* child : c.getChildren())
            if (auto* found = findInput (*child))
                return found;
        return nullptr;
    };
    auto inputOf = [&] (const juce::String& page, const juce::String& id) -> juce::Component*
    {
        auto* area = findById (*editor, page);
        auto* c = area != nullptr ? findById (*area, "ctl-" + id) : nullptr;
        auto* input = c != nullptr ? findInput (*c) : nullptr;
        if (auto* slider = dynamic_cast<juce::Slider*> (input))
            slider->setPopupDisplayEnabled (false, false, nullptr);     // the popup would need a window
        return input;
    };

    //--- Input as JUCE sends it
    const juce::ModifierKeys left (juce::ModifierKeys::leftButtonModifier);
    juce::int64 clock = 0;                                              // wheel events need different times
    auto event = [&] (juce::Component& c, float dy, juce::ModifierKeys mods, int clicks)
    {
        const auto down = c.getLocalBounds().getCentre().toFloat();
        const auto time = juce::Time (1000000 + 50 * ++clock);
        return juce::MouseEvent (juce::Desktop::getInstance().getMainMouseSource(), down.translated (0.0f, dy), mods,
                                 juce::MouseInputSource::defaultPressure, juce::MouseInputSource::defaultOrientation,
                                 juce::MouseInputSource::defaultRotation, juce::MouseInputSource::defaultTiltX,
                                 juce::MouseInputSource::defaultTiltY, &c, &c, time, down, time, clicks, dy != 0.0f);
    };
    auto drag = [&] (juce::Component& c, std::initializer_list<float> path)
    {
        c.mouseDown (event (c, 0.0f, left, 1));
        for (const float dy : path)
            c.mouseDrag (event (c, dy, left, 1));
        c.mouseUp (event (c, 0.0f, left, 1));
    };
    auto wheel = [&] (juce::Component& c, bool inertial)
    {
        juce::MouseWheelDetails w;
        w.deltaX = 0.0f;
        w.deltaY = 0.2f;
        w.isReversed = false;
        w.isSmooth = true;
        w.isInertial = inertial;
        c.mouseWheelMove (event (c, 0.0f, {}, 0), w);
    };
    auto textBox = [] (juce::Component& slider)
    {
        for (auto* child : slider.getChildren())
            if (auto* label = dynamic_cast<juce::Label*> (child))
                return label;
        return (juce::Label*) nullptr;
    };
    // static: a lambda may use it without a capture. MSVC requires a capture for a local constexpr (C3493).
    static constexpr int clickMessage = 0x2f3f4f99;                     // Button::triggerClick() sends this

    // All kinds of direct input for a control. Each one changes the value.
    struct Input { juce::String name; std::function<void()> act; };
    auto directInputs = [&] (juce::Component& c)
    {
        std::vector<Input> list;
        if (auto* slider = dynamic_cast<juce::Slider*> (&c))
        {
            list.push_back ({ "drag", [&, slider] { drag (*slider, { -10.0f, -30.0f }); } });
            list.push_back ({ "wheel", [&, slider] { wheel (*slider, false); } });
            list.push_back ({ "key", [slider] { slider->keyPressed (juce::KeyPress (juce::KeyPress::upKey)); } });
            if (auto* label = textBox (*slider))
                list.push_back ({ "text", [slider, label]
                {
                    label->setText (juce::String (slider->getMinimum() + 0.3 * (slider->getMaximum() - slider->getMinimum()), 3), juce::sendNotificationSync);
                } });
        }
        else if (auto* box = dynamic_cast<ds::ui::UnitComboBox*> (&c))
        {
            list.push_back ({ "menu", [box] { box->userSelect (box->getSelectedId() == 1 ? 2 : 1); } });
            list.push_back ({ "key", [box] { box->keyPressed (juce::KeyPress (box->getSelectedId() == 1 ? juce::KeyPress::downKey : juce::KeyPress::upKey)); } });
        }
        else if (auto* b = dynamic_cast<juce::Button*> (&c))
        {
            list.push_back ({ "click", [b, left] { clickWithMouse (*b, left); } });
            list.push_back ({ "key", [b] { static_cast<juce::Component*> (b)->handleCommandMessage (clickMessage); } });
        }
        return list;
    };
    auto shownValue = [] (juce::Component& c)
    {
        if (auto* slider = dynamic_cast<juce::Slider*> (&c))  return slider->getValue();
        if (auto* box = dynamic_cast<juce::ComboBox*> (&c))   return (double) box->getSelectedId();
        if (auto* b = dynamic_cast<juce::Button*> (&c))       return b->getToggleState() ? 1.0 : 0.0;
        return -1.0;
    };

    // Counts the gestures that the host gets for each parameter.
    struct GestureCounter : juce::AudioProcessorListener
    {
        explicit GestureCounter (int n) : begins ((size_t) n), ends ((size_t) n) {}
        void audioProcessorParameterChanged (juce::AudioProcessor*, int, float) override {}
        void audioProcessorChanged (juce::AudioProcessor*, const ChangeDetails&) override {}
        void audioProcessorParameterChangeGestureBegin (juce::AudioProcessor*, int i) override { ++begins[(size_t) i]; }
        void audioProcessorParameterChangeGestureEnd (juce::AudioProcessor*, int i) override { ++ends[(size_t) i]; }
        void clear() { std::fill (begins.begin(), begins.end(), 0); std::fill (ends.begin(), ends.end(), 0); }
        std::vector<int> begins, ends;
    } gestures (p->getParameters().size());
    p->addListener (&gestures);

    //--- Every control with every kind of direct input
    juce::StringArray problems, gestureProblems, stayOff;
    int numControls = 0;
    std::map<juce::String, int> kinds;
    for (const auto& u : units)
    {
        show (u);
        for (const auto& id : u.controls)
        {
            ++numControls;
            auto* c = inputOf (u.page, id);
            if (c == nullptr)
            {
                problems.add (id + " not found");
                continue;
            }
            for (const auto& input : directInputs (*c))
            {
                ++kinds[input.name];
                allOff();
                set (id, 0.5f);
                gestures.clear();
                const double before = shownValue (*c);
                input.act();
                if (juce::exactlyEqual (shownValue (*c), before))
                    problems.add (id + " " + input.name + ": the value did not change");
                if (! onlyOn (u.power))
                    problems.add (id + " " + input.name + ": wrong units are on");
                const auto power = (size_t) param (u.power)->getParameterIndex();
                for (size_t i = 0; i < gestures.begins.size(); ++i)
                    if (gestures.begins[i] != gestures.ends[i] || gestures.begins[i] > 1 || (i == power && gestures.begins[i] != 1))
                        gestureProblems.addIfNotAlreadyThere (id + " " + input.name);

                // A unit that is on stays on, and nothing else changes.
                set (u.power, 1.0f);
                set (id, 0.5f);
                gestures.clear();
                input.act();
                if (! onlyOn (u.power) || gestures.begins[power] != 0)
                    problems.add (id + " " + input.name + ": unit that is on");
            }
        }
    }
    check (problems.isEmpty() && numControls == 4 * 20 + 11,     // 8 synth controls + resonance, colour, width of the noise
           "direct input: " + juce::String (numControls) + " controls switch on exactly their unit"
               + (problems.isEmpty() ? juce::String() : "; " + problems.joinIntoString (", ").substring (0, 400)));
    juce::StringArray kindText;
    for (const auto& [name, count] : kinds)
        kindText.add (name + " " + juce::String (count));
    check (kinds.size() == 6, "direct input: tested kinds: " + kindText.joinIntoString (", "));
    check (gestureProblems.isEmpty(), "direct input: the host gets one complete gesture for the power parameter, and all gestures end"
                                          + (gestureProblems.isEmpty() ? juce::String() : "; " + gestureProblems.joinIntoString (", ").substring (0, 300)));

    //--- What must not switch a unit on. 'reached' makes sure that the input really arrives.
    int defaults = 0, altDefaults = 0, inertialMoves = 0, hostMoves = 0;
    for (const auto& u : units)
    {
        show (u);
        for (const auto& id : u.controls)
        {
            auto* c = inputOf (u.page, id);
            if (c == nullptr)
                continue;
            auto expectOff = [&] (const juce::String& what)
            {
                if (! onlyOn ({}))
                    stayOff.add (id + " " + what);
                allOff();
            };
            allOff();
            if (auto* slider = dynamic_cast<juce::Slider*> (c))
            {
                const double def = slider->getDoubleClickReturnValue();
                auto moveAway = [&] { set (id, param (id)->getDefaultValue() < 0.5f ? 0.8f : 0.2f); };
                auto isDefault = [&] { return std::abs (slider->getValue() - def) <= 1.0e-3 * juce::jmax (1.0, std::abs (def)); };

                // Click without a change, also next to the thumb
                moveAway();
                const double before = slider->getValue();
                drag (*slider, {});
                for (const float y : { 0.1f, 0.9f })
                {
                    const auto e = event (*slider, 0.0f, left, 1)
                                       .withNewPosition (juce::Point<float> ((float) slider->getWidth() * 0.5f, (float) slider->getHeight() * y));
                    slider->mouseDown (e);
                    slider->mouseUp (e);
                }
                if (! juce::exactlyEqual (slider->getValue(), before))
                    stayOff.add (id + ": a click changes the value");
                expectOff ("click");

                // Double-click in the order of JUCE (juce_Component.cpp: the double-click comes after the
                // release of the second press), with a small movement during the second press. The movement
                // is a drag for JUCE, but it must not switch the unit on.
                moveAway();
                slider->mouseDown (event (*slider, 0.0f, left, 1));
                slider->mouseUp (event (*slider, 0.0f, left, 1));
                slider->mouseDown (event (*slider, 0.0f, left, 2));
                slider->mouseDrag (event (*slider, -2.0f, left, 2));
                slider->mouseDrag (event (*slider, -4.0f, left, 2));
                slider->mouseUp (event (*slider, -4.0f, left, 2));
                static_cast<juce::Component*> (slider)->mouseDoubleClick (event (*slider, -4.0f, left, 2));
                defaults += isDefault() ? 1 : 0;
                expectOff ("double-click");

                // Alt-click sets the default value too.
                moveAway();
                const juce::ModifierKeys alt (juce::ModifierKeys::leftButtonModifier | juce::ModifierKeys::altModifier);
                slider->mouseDown (event (*slider, 0.0f, alt, 1));
                altDefaults += isDefault() ? 1 : 0;
                slider->mouseUp (event (*slider, 0.0f, alt, 1));
                expectOff ("alt-click");

                // Events after the fingers left the trackpad
                set (id, 0.5f);
                const double beforeWheel = slider->getValue();
                wheel (*slider, true);
                inertialMoves += juce::exactlyEqual (slider->getValue(), beforeWheel) ? 0 : 1;
                expectOff ("inertial wheel");

                // The same text again, and a drag back to the same value
                if (auto* label = textBox (*slider))
                {
                    set (id, param (id)->getDefaultValue());
                    const auto text = label->getText();
                    label->setText ("x", juce::dontSendNotification);
                    label->setText (text, juce::sendNotificationSync);
                    if (juce::exactlyEqual (slider->getValue(), def) || isDefault())
                        expectOff ("same text");
                    allOff();
                }
            }
            if (auto* box = dynamic_cast<ds::ui::UnitComboBox*> (c))
            {
                box->userSelect (box->getSelectedId());
                box->keyPressed (juce::KeyPress (juce::KeyPress::tabKey));
                expectOff ("same entry");
            }
            if (auto* b = dynamic_cast<juce::Button*> (c))
            {
                static_cast<juce::Component*> (b)->handleCommandMessage (1);
                expectOff ("other message");
            }

            // Automation, also while the mouse button is down
            for (const bool mouseDown : { false, true })
            {
                set (id, 0.5f);
                const double beforeHost = shownValue (*c);
                if (mouseDown)
                    c->mouseDown (event (*c, 0.0f, left, 1));
                set (id, 0.0f);
                const bool movedDown = ! juce::exactlyEqual (shownValue (*c), beforeHost);
                set (id, 1.0f);
                hostMoves += movedDown || ! juce::exactlyEqual (shownValue (*c), beforeHost) ? 1 : 0;
                if (! onlyOn ({}))
                    stayOff.add (id + " automation");
                if (mouseDown && dynamic_cast<juce::Slider*> (c) != nullptr)
                    c->mouseUp (event (*c, 0.0f, left, 1));
                expectOff (mouseDown ? "automation with the button down" : "automation");
            }
        }
    }
    const int numSliders = kinds["drag"];
    check (stayOff.isEmpty(), "no switch-on: click, double-click, Alt-click, inertial wheel, same value and automation"
                                  + (stayOff.isEmpty() ? juce::String() : "; " + stayOff.joinIntoString (", ").substring (0, 400)));
    check (defaults == numSliders && altDefaults == numSliders && inertialMoves == numSliders && hostMoves == 2 * numControls,
           "no switch-on: the excluded input really arrives (" + juce::String (defaults) + " double-clicks, " + juce::String (altDefaults)
               + " Alt-clicks, " + juce::String (inertialMoves) + " wheel events, " + juce::String (hostMoves) + " changes by the host)");

    //--- A unit that is switched off during a drag stays off until the next gesture.
    bool midDragOk = true;
    int midDrags = 0;
    for (const auto& u : units)
    {
        show (u);
        for (const auto& id : u.controls)
            if (auto* slider = dynamic_cast<juce::Slider*> (inputOf (u.page, id)))
                for (const bool onAtStart : { false, true })
                {
                    ++midDrags;
                    allOff();
                    set (id, 0.5f);
                    set (u.power, onAtStart ? 1.0f : 0.0f);
                    slider->mouseDown (event (*slider, 0.0f, left, 1));
                    slider->mouseDrag (event (*slider, -10.0f, left, 1));
                    midDragOk = midDragOk && onlyOn (u.power);
                    for (int i = 2; i < 8; ++i)
                    {
                        set (u.power, 0.0f);                              // for example automation of the power parameter
                        const double before = slider->getValue();
                        slider->mouseDrag (event (*slider, -10.0f * (float) i, left, 1));
                        midDragOk = midDragOk && onlyOn ({}) && ! juce::exactlyEqual (slider->getValue(), before);
                    }
                    slider->mouseUp (event (*slider, -70.0f, left, 1));
                    midDragOk = midDragOk && onlyOn ({});
                    set (id, 0.5f);
                    drag (*slider, { -20.0f });
                    midDragOk = midDragOk && onlyOn (u.power);
                }
    }
    check (midDragOk && midDrags == 2 * numSliders, "a unit that is switched off during a drag stays off; the next drag switches it on ("
                                                        + juce::String (midDrags) + " drags)");

    //--- Other controls do not switch anything on.
    allOff();
    juce::StringArray unitControls;
    for (const auto& u : units)
        unitControls.addArray (u.controls);
    int others = 0;
    bool othersOk = true;
    std::function<void (juce::Component&)> moveOthers = [&] (juce::Component& c)
    {
        if (! c.isVisible())
            return;
        if (c.getComponentID().startsWith ("ctl-"))
        {
            const auto id = c.getComponentID().substring (4);
            bool isPower = false;
            for (const auto& u : units)
                isPower = isPower || u.power == id;
            auto* input = findInput (c);
            if (! isPower && ! unitControls.contains (id) && input != nullptr)
            {
                if (auto* slider = dynamic_cast<juce::Slider*> (input))
                    slider->setPopupDisplayEnabled (false, false, nullptr);
                for (const auto& act : directInputs (*input))
                {
                    ++others;
                    set (id, 0.5f);
                    act.act();
                    othersOk = othersOk && onlyOn ({});
                }
            }
            return;
        }
        for (auto* child : c.getChildren())
            moveOthers (*child);
    };
    for (int ch = 0; ch < numChannels; ++ch)
        for (const auto* tab : { "tab-amp", "tab-pitch" })
        {
            show ({ {}, {}, ch, false, {} });
            clickButton (*editor, tab);
            for (auto* child : editor->getChildren())       // the editor itself is not visible in the test
                moveOthers (*child);
        }
    check (othersOk && others > 100, "pan, tuning, velocity, key track, offset, start, reverse and envelopes switch nothing on ("
                                         + juce::String (others) + " inputs)");

    //--- Macros, loading, projects, import and the view
    auto changeControls = [&] (DrumStaplerProcessor& proc, float v)
    {
        for (const auto& id : unitControls)
            proc.apvts.getParameter (id)->setValueNotifyingHost (v);
    };
    bool otherWaysOk = true;
    allOff();
    ModSlots slots;
    slots.add ({ 0, 0, ModTarget::eq1Gain, 1.0f, false });
    slots.add ({ 0, 1, ModTarget::clipDrive, 1.0f, false });
    slots.add ({ 0, 2, ModTarget::lowCut, 1.0f, false });
    slots.add ({ 0, synthChannel, ModTarget::synthDrive, 1.0f, false });
    p->setModSlots (slots);
    set (macroId (0), 1.0f);
    renderNotes (*p, 44100.0, 512, 0.1, { 0.0 });
    p->dispatchPendingMessages();
    otherWaysOk = otherWaysOk && onlyOn ({});

    auto other = std::make_unique<DrumStaplerProcessor>();
    changeControls (*other, 0.9f);
    for (const auto& u : units)
        other->apvts.getParameter (u.power)->setValueNotifyingHost (0.0f);
    juce::MemoryBlock state, own;
    other->getStateInformation (state);
    const auto presetFile = outDir.getChildFile ("Units Off.dspreset");
    otherWaysOk = otherWaysOk && other->savePresetFile (presetFile);
    p->getStateInformation (own);
    bool moved = true;
    auto controlsAre = [&] (float v) { return std::abs (param ("L1_eq1g")->getValue() - v) < 0.02f && std::abs (param ("S_drive")->getValue() - v) < 0.02f; };
    for (int round = 0; round < 2; ++round)
    {
        changeControls (*p, 0.2f);
        allOff();
        if (round == 0) p->setStateInformation (state.getData(), (int) state.getSize());        // project, also undo by the host
        else            otherWaysOk = otherWaysOk && p->loadPresetFile (presetFile);
        p->dispatchPendingMessages();
        moved = moved && controlsAre (0.9f);
        otherWaysOk = otherWaysOk && onlyOn ({});
    }

    // Import of a preset with changed controls whose units are off
    juce::XmlElement sk ("Stacker");
    for (int ch = 1; ch <= numChannels; ++ch)
    {
        const juce::String n (ch);
        for (const auto* name : { "FilterBandSwitch", "EQSwitch", "DistSwitch" })
            sk.setAttribute (name + n, "0");
        for (const auto* name : { "FilterBandLo", "DistDrive", "DistFilter", "DistMode" })
            sk.setAttribute (name + n, "0.7");
        sk.setAttribute ("EQGain1" + n, "0.9");
    }
    sk.setAttribute ("SynthActive", "0");
    sk.setAttribute ("SynthDrive", "0.8");
    const auto skFile = outDir.getChildFile ("Units Off.sk");
    changeControls (*p, 0.2f);
    allOff();
    otherWaysOk = otherWaysOk && sk.writeTo (skFile) && p->loadPresetFile (skFile)
                  && std::abs (p->apvts.getRawParameterValue ("L1_eq1g")->load() - 13.979f) < 0.02f;     // measured curve: 0.9 gives 20 log10 (5) dB
    p->dispatchPendingMessages();
    otherWaysOk = otherWaysOk && onlyOn ({});

    for (const auto& u : units)
    {
        show (u);
        clickButton (*editor, "tab-global");
        clickButton (*editor, "tab-scatter");
    }
    editor.reset();
    editor.reset (p->createEditor());
    otherWaysOk = otherWaysOk && onlyOn ({});
    check (otherWaysOk && moved, "macros, project, preset, import, other views and a new window switch nothing on");

    //--- Filters in GLOBAL, titles and power buttons
    bool globalOk = true, titleOk = true;
    for (const auto& u : units)
    {
        if (! u.page.startsWith ("filter-"))
            continue;
        show (u);
        clickButton (*editor, "tab-global");
        for (const auto& id : u.controls)
        {
            allOff();
            set (id, 0.5f);
            auto* c = inputOf (u.page, id);
            globalOk = globalOk && c != nullptr && view.isGlobal() && findById (*editor, u.page)->isVisible();
            if (auto* box = dynamic_cast<ds::ui::UnitComboBox*> (c))
                box->userSelect (box->getSelectedId() == 1 ? 2 : 1);
            else if (c != nullptr)
                drag (*c, { -20.0f });
            globalOk = globalOk && onlyOn (u.power);
        }
    }
    check (globalOk, "the filters in GLOBAL switch on too");
    for (const auto& u : units)
    {
        show (u);
        allOff();
        auto* area = findById (*editor, u.page);
        auto* title = area != nullptr ? findById (*area, "title-" + u.power) : nullptr;
        auto* power = area != nullptr ? findById (*area, "ctl-" + u.power) : nullptr;
        if (title == nullptr || power == nullptr || ! title->isVisible())
        {
            titleOk = false;
            continue;
        }
        for (auto* b : { title, power })
        {
            gestures.clear();
            clickWithMouse (*b, left);
            titleOk = titleOk && onlyOn (u.power);
            clickWithMouse (*b, left);
            const auto i = (size_t) param (u.power)->getParameterIndex();
            titleOk = titleOk && onlyOn ({}) && gestures.begins[i] == 2 && gestures.ends[i] == 2;
        }
        clickWithMouse (*title, juce::ModifierKeys (juce::ModifierKeys::rightButtonModifier));
        titleOk = titleOk && onlyOn ({}) && title->getWidth() > 10 && title->getHeight() >= 24;
    }
    check (titleOk, "a click on the title or the power button switches each unit on and off; a right-click on the title does not");
    p->removeListener (&gestures);

    // Screenshots: S1 FX with all units off, and after moving one control of the Clip Filter
    const Unit shot { "L1_clon", "fx-S1", 0, true, {} };
    allOff();
    show (shot);
    bool shots = writeScreenshot (*editor, outDir.getChildFile ("step4_off.png"));
    set ("L1_cldrive", 0.3f);
    if (auto* c = inputOf ("fx-S1", "L1_cldrive"))
        drag (*c, { -60.0f });
    shots = shots && onlyOn ("L1_clon") && writeScreenshot (*editor, outDir.getChildFile ("step4_clip_on.png"));
    check (shots, "screenshots before and after switching on");
}

void testPresetNavigation (const juce::File& outDir)
{
    const auto folder = outDir.getChildFile ("preset navigation");
    folder.createDirectory();
    const auto own = folder.getChildFile ("Punch Kick.dspreset");
    const auto invalid = folder.getChildFile ("A Unreadable.dspreset");
    auto p = std::make_unique<DrumStaplerProcessor>();
    const bool ready = p->loadFactoryPreset ("Punch Kick");
    setParam (*p, ids::synGain, -19.0f);
    if (! ready || ! p->savePresetFile (own) || ! invalid.replaceWithText ("<OtherInstrument/>"))
    {
        check (false, "preset navigation: fixtures created");
        return;
    }

    std::unique_ptr<juce::AudioProcessorEditor> editor (p->createEditor());
    static_cast<DrumStaplerEditor&> (*editor).userPresetFolder = [folder] { return folder; };
    auto next = [&] { clickButton (*editor, "preset-next"); };
    auto previous = [&] { clickButton (*editor, "preset-previous"); };
    auto factory = [&] (const juce::String& name)
    {
        const auto selection = p->getPresetSelection();
        return selection.name == name && selection.factory && selection.filePath.isEmpty();
    };
    auto userPunch = [&]
    {
        const auto selection = p->getPresetSelection();
        return selection.name == "Punch Kick" && ! selection.factory && selection.filePath == own.getFullPathName()
               && std::abs (p->apvts.getRawParameterValue (ids::synGain)->load() + 19.0f) < 0.01f;
    };

    p->loadFactoryPreset ("Punch Kick");
    next();
    const bool factoryNext = factory ("Deep Kick");
    previous();
    const bool factoryPrevious = factory ("Punch Kick");
    previous();
    const bool selectsUser = userPunch();

    juce::MemoryBlock project, afterReject;
    p->getStateInformation (project);
    const bool rejected = ! p->loadPresetFile (invalid);
    p->getStateInformation (afterReject);
    check (rejected && afterReject == project && userPunch(), "preset navigation: invalid native XML keeps the loaded sound and name");

    next();
    const bool userNext = factory ("Punch Kick");
    p->setStateInformation (project.getData(), (int) project.getSize());
    const bool restored = userPunch();
    previous();
    const auto factoryNames = DrumStaplerProcessor::getFactoryPresetNames();
    const bool skipsBadFile = factory (factoryNames[factoryNames.size() - 1]);
    check (factoryNext && factoryPrevious && selectsUser && userNext && restored && skipsBadFile,
           "preset navigation: both Punch Kicks cycle independently, restore their source and skip an unreadable file");

    const auto xml = juce::XmlDocument::parse (own);
    const auto* files = xml != nullptr ? xml->getChildByName ("Files") : nullptr;
    check (files != nullptr && ! files->hasAttribute ("presetFile") && ! files->hasAttribute ("factoryPreset"),
           "preset navigation: a saved preset does not embed its browser location");
}

// Macros, assignments and the preset area (stage A, step 5). The expected texts are written here again
// on purpose; they do not come from the code of the editor.
void testMacrosAndPresets (const juce::File& outDir, const juce::File& sample)
{
    using View = EditorViewState;
    const juce::ModifierKeys left (juce::ModifierKeys::leftButtonModifier), right (juce::ModifierKeys::rightButtonModifier);
    const juce::ModifierKeys ctrlClick (juce::ModifierKeys::leftButtonModifier | juce::ModifierKeys::popupMenuClickModifier);

    auto makeEvent = [] (juce::Component& c, juce::ModifierKeys mods, juce::Point<float> pos, juce::Point<float> down, int clicks, bool dragged)
    {
        const auto now = juce::Time::getCurrentTime();
        return juce::MouseEvent (juce::Desktop::getInstance().getMainMouseSource(), pos, mods, juce::MouseInputSource::defaultPressure,
                                 juce::MouseInputSource::defaultOrientation, juce::MouseInputSource::defaultRotation,
                                 juce::MouseInputSource::defaultTiltX, juce::MouseInputSource::defaultTiltY, &c, &c, now, down, now, clicks, dragged);
    };

    // Enter and Esc in a text editor: JUCE sends these messages to the editor (juce_TextEditor.cpp) and
    // handles them later in the message loop. The test has no message loop and delivers them directly.
    static constexpr int returnKeyMessage = 0x10003002, escapeKeyMessage = 0x10003003;
    auto pressKey = [] (juce::TextEditor& t, int message) { static_cast<juce::Component&> (t).handleCommandMessage (message); };

    // Two presets with different names and assignments. B has more rows than fit into the panel.
    auto folder = outDir.getChildFile ("macro-presets");
    folder.deleteRecursively();
    folder.createDirectory();
    const auto fileA = folder.getChildFile ("Macro A.dspreset"), fileB = folder.getChildFile ("Macro B.dspreset");
    {
        DrumStaplerProcessor a;
        a.loadSampleIntoLayer (0, sample);
        a.setMacroName (0, "TONE");
        a.setMacroName (1, "BODY DIGITZE");
        ModSlots slots;
        slots.add ({ 1, 3, ModTarget::clipMix, 1.0f, false });
        slots.add ({ 0, 0, ModTarget::tune, 0.5f, true });
        slots.add ({ 0, 2, ModTarget::highCut, -0.25f, false });
        slots.add ({ 0, 1, ModTarget::clipResonance, -1.0f, true });
        a.setModSlots (slots);
        DrumStaplerProcessor b;
        b.setMacroName (0, "SNAP");
        ModSlots many;
        for (int i = 0; i < maxModSlots; ++i)
            many.add ({ i % numMacros, i % numChannels, (ModTarget) (1 + i % ((int) ModTarget::count - 1)), 0.1f, false });
        b.setModSlots (many);
        check (a.savePresetFile (fileA) && b.savePresetFile (fileB), "macro presets: two test presets saved");
    }

    auto p = std::make_unique<DrumStaplerProcessor>();
    p->setPlayConfigDetails (0, 2, 44100.0, 512);
    p->prepareToPlay (44100.0, 512);
    std::unique_ptr<juce::AudioProcessorEditor> editor (p->createEditor());
    auto* own = dynamic_cast<DrumStaplerEditor*> (editor.get());
    auto& view = p->getEditorViewState();

    auto name   = [&] (int m) { return dynamic_cast<juce::Label*> (findById (*editor, "macro-name-" + juce::String (m + 1))); };
    auto knob   = [&] (int m) { return dynamic_cast<juce::Slider*> (findById (*editor, "macro-knob-" + juce::String (m + 1))); };
    auto menu   = [&] (int m) { return dynamic_cast<juce::Button*> (findById (*editor, "macro-menu-" + juce::String (m + 1))); };
    auto control = [&] (int m) { return dynamic_cast<ds::ui::MacroControl*> (knob (m)->getParentComponent()); };
    auto load = [&] (const juce::File& f)
    {
        const bool ok = p->loadPresetFile (f);
        p->dispatchPendingMessages();
        return ok;
    };
    auto shownIn = [&] (const juce::Component* c)
    {
        for (; c != nullptr && c != editor.get(); c = c->getParentComponent())
            if (! c->isVisible())
                return false;
        return c != nullptr;
    };
    auto visible = [&] (const juce::String& id) { return shownIn (findById (*editor, id)); };

    bool found = own != nullptr;
    for (int m = 0; m < numMacros; ++m)
        found = found && name (m) != nullptr && knob (m) != nullptr && menu (m) != nullptr && control (m) != nullptr;
    check (found, "macros: four knobs with name and menu");
    if (! found)
        return;

    //--- The macros are visible in each view, at the bottom and at the same position.
    const auto macroBounds = editor->getLocalArea (knob (0), knob (0)->getLocalBounds());
    bool always = macroBounds.getY() > editor->getHeight() / 2;
    int views = 0;
    for (int selected = 0; selected <= View::master; ++selected)
        for (const auto& tab : { "tab-scatter", "tab-global", "tab-amp", "tab-pitch" })
            for (const auto& page : { "page-edit", "page-fx" })
                for (const auto& panel : { "right-assignments", "right-presets" })
                {
                    view = {};
                    view.clickChannel (View::master);
                    clickButton (*editor, "tab-scatter");
                    clickWithMouse (*findById (*editor, "channel-" + ds::ui::channelShortName (selected)), left);
                    clickButton (*editor, tab);
                    clickButton (*editor, page);
                    clickButton (*editor, panel);
                    for (int m = 0; m < numMacros; ++m)
                        always = always && shownIn (knob (m)) && shownIn (name (m)) && shownIn (menu (m));
                    always = always && editor->getLocalArea (knob (0), knob (0)->getLocalBounds()) == macroBounds
                             && visible ("right-assignment-list") == (view.right == View::RightPanel::assignments);
                    ++views;
                }
    check (always, "macros: visible at the same position in " + juce::String (views) + " views");

    //--- Three ways to rename a macro
    view = {};
    clickButton (*editor, "right-assignments");
    bool renameOk = true, valueKept = true;
    int renames = 0;
    for (int m = 0; m < numMacros; ++m)
    {
        setParam (*p, macroId (m), 0.4f);
        for (const auto& way : { "menu", "knob right", "knob ctrl", "name right", "name double" })
        {
            int opened = 0;
            juce::PopupMenu shown;
            control (m)->showMenu = [&] (juce::PopupMenu popup) { shown = popup; ++opened; };
            const juce::String w (way);
            auto* target = w.startsWith ("knob") ? static_cast<juce::Component*> (knob (m)) : name (m);
            if (w == "menu")
                clickButton (*editor, "macro-menu-" + juce::String (m + 1));
            else if (w == "name double")
                static_cast<juce::Component*> (name (m))->mouseDoubleClick (makeEvent (*name (m), left, { 5.0f, 5.0f }, { 5.0f, 5.0f }, 2, false));
            else
            {
                // JUCE also calls the mouse listeners of a component. The control is the listener here.
                const auto mods = w.endsWith ("ctrl") ? ctrlClick : right;
                const auto down = target->getLocalBounds().getCentre().toFloat();
                const auto e = makeEvent (*target, mods, down, down, 1, false);
                const auto drag = makeEvent (*target, mods, down.translated (0.0f, -60.0f), down, 1, true);
                target->mouseDown (e);
                control (m)->mouseDown (e.getEventRelativeTo (control (m)));
                target->mouseDrag (drag);
                target->mouseUp (drag);
                if (target == knob (m))
                    target->mouseDoubleClick (makeEvent (*target, mods, down, down, 2, false));
            }
            valueKept = valueKept && std::abs (p->apvts.getRawParameterValue (macroId (m))->load() - 0.4f) < 1.0e-6f
                        && std::abs (knob (m)->getValue() - 0.4) < 1.0e-6;

            if (w != "name double")
            {
                int items = 0;
                renameOk = renameOk && opened == 1 && ! name (m)->isBeingEdited();
                for (juce::PopupMenu::MenuItemIterator it (shown); it.next();)
                {
                    ++items;
                    renameOk = renameOk && it.getItem().text == "Rename..." && it.getItem().isEnabled && it.getItem().action != nullptr;
                    if (it.getItem().action != nullptr)
                        it.getItem().action();
                }
                renameOk = renameOk && items == 1;
            }
            else
                renameOk = renameOk && opened == 0;

            auto* text = name (m)->getCurrentTextEditor();
            renameOk = renameOk && text != nullptr;
            if (text == nullptr)
                continue;
            const auto newName = juce::String ("N") + juce::String (++renames);
            text->setText (newName, false);

            // The text editor has its own menu with a right click.
            opened = 0;
            control (m)->mouseDown (makeEvent (*text, right, { 2.0f, 2.0f }, { 2.0f, 2.0f }, 1, false));
            renameOk = renameOk && opened == 0;

            // Enter saves the name.
            pressKey (*text, returnKeyMessage);
            renameOk = renameOk && p->getMacroName (m) == newName && name (m)->getText() == newName && ! name (m)->isBeingEdited();
            p->dispatchPendingMessages();
            renameOk = renameOk && name (m)->getText() == newName && knob (m)->getTitle() == newName;
            for (int other = 0; other < numMacros; ++other)
                renameOk = renameOk && (other == m || p->getMacroName (other) != newName);
        }
    }
    check (renameOk && renames == 5 * numMacros, "macros: rename with the menu button, right click, Ctrl-click and double-click ("
                                                     + juce::String (renames) + " times)");
    check (valueKept, "macros: the right mouse button does not change the value, not with a drag or a double-click");

    // The left mouse button still moves the knob.
    {
        setParam (*p, macroId (2), 0.4f);
        auto& k = *knob (2);
        const auto down = k.getLocalBounds().getCentre().toFloat();
        k.mouseDown (makeEvent (k, left, down, down, 1, false));
        k.mouseDrag (makeEvent (k, left, down.translated (0.0f, -60.0f), down, 1, true));
        k.mouseUp (makeEvent (k, left, down.translated (0.0f, -60.0f), down, 1, true));
        check (p->apvts.getRawParameterValue (macroId (2))->load() > 0.45f, "macros: the left mouse button moves the knob");
    }

    //--- Names in the state and in presets
    {
        for (int m = 0; m < numMacros; ++m)
            p->setMacroName (m, "Keep " + juce::String (m));
        juce::MemoryBlock state;
        p->getStateInformation (state);
        const auto file = folder.getChildFile ("Names.dspreset");
        const bool saved = p->savePresetFile (file);
        DrumStaplerProcessor fromState, fromFile;
        fromState.setStateInformation (state.getData(), (int) state.getSize());
        bool kept = saved && fromFile.loadPresetFile (file);
        for (int m = 0; m < numMacros; ++m)
            kept = kept && fromState.getMacroName (m) == "Keep " + juce::String (m) && fromFile.getMacroName (m) == "Keep " + juce::String (m);
        check (kept, "macros: the names stay the same in a project and in a preset");
        file.deleteFile();
    }

    //--- Assignments after a change of the preset
    auto* list = findById (*editor, "right-assignment-list");
    auto* rows = findById (*editor, "assignments-rows");
    check (list != nullptr && rows != nullptr, "assignments: the list exists");
    if (list == nullptr || rows == nullptr)
        return;
    auto rowTitles = [&]
    {
        juce::StringArray titles;
        for (auto* row : rows->getChildren())
            titles.add (row->getTitle());
        return titles;
    };
    const juce::StringArray expectedA { "TONE", "S1 Tune +50 %  (both directions)", "S3 High Cut -25 %", "S2 Clip Resonance -100 %  (both directions)",
                                        "BODY DIGITZE", "SY Clip Mix +100 %" };
    check (load (fileA) && rowTitles() == expectedA && ! visible ("assignments-empty") && name (0)->getText() == "TONE"
               && name (1)->getText() == "BODY DIGITZE" && name (2)->getText() == "Macro 3",
           "assignments: preset A shows its names and rows with S1, S2, S3 and SY (" + rowTitles().joinIntoString (" | ") + ")");

    // Each row shows the colour of its channel, and only this colour.
    bool coloursOk = true;
    int colouredRows = 0;
    const std::vector<int> rowChannels { -1, 0, 2, 1, -1, 3 };
    for (int i = 0; i < juce::jmin (rows->getNumChildComponents(), (int) rowChannels.size()); ++i)
    {
        auto* row = rows->getChildComponent (i);
        const auto image = row->createComponentSnapshot (row->getLocalBounds(), true, 1.0f);
        std::array<int, numChannels> pixels {};
        for (int y = 0; y < image.getHeight(); ++y)
            for (int x = 0; x < image.getWidth(); ++x)
                for (int ch = 0; ch < numChannels; ++ch)
                    pixels[(size_t) ch] += image.getPixelAt (x, y) == ds::ui::channelColour (ch) ? 1 : 0;
        for (int ch = 0; ch < numChannels; ++ch)
            coloursOk = coloursOk && (pixels[(size_t) ch] > 100) == (ch == rowChannels[(size_t) i]);
        ++colouredRows;
    }
    check (coloursOk && colouredRows == 6, "assignments: each row has the colour of its channel");
    const bool shotA = writeScreenshot (*editor, outDir.getChildFile ("step5_assignments.png"));

    // A list that is too long scrolls, and a refresh keeps the position.
    auto* viewport = rows->findParentComponentOfClass<juce::Viewport>();
    check (load (fileB) && rows->getNumChildComponents() == maxModSlots + numMacros && rowTitles()[0] == "SNAP"
               && viewport != nullptr && rows->getHeight() > viewport->getHeight() && rows->getWidth() <= viewport->getMaximumVisibleWidth(),
           "assignments: preset B replaces all rows, and a long list scrolls (" + juce::String (rows->getNumChildComponents()) + " rows)");
    if (viewport != nullptr)
    {
        viewport->setViewPosition (0, 60);
        p->sendChangeMessage();
        p->dispatchPendingMessages();
        check (viewport->getViewPositionY() == 60, "assignments: a refresh keeps the scroll position");
    }
    const bool shotB = writeScreenshot (*editor, outDir.getChildFile ("step5_assignments_long.png"));
    p->setMacroName (0, "OTHER");
    p->dispatchPendingMessages();
    check (rowTitles()[0] == "OTHER", "assignments: the list shows a new macro name");
    p->setModSlots ({});
    p->dispatchPendingMessages();
    check (rows->getNumChildComponents() == 0 && visible ("assignments-empty"), "assignments: without assignments, the list shows a text");

    //--- A preset change during a rename
    auto startEdit = [&] (const juce::String& text)
    {
        name (0)->showEditor();
        if (auto* t = name (0)->getCurrentTextEditor())
        {
            if (text.isNotEmpty())
                t->setText (text, false);
            return t;
        }
        return (juce::TextEditor*) nullptr;
    };
    {
        load (fileA);
        auto* t = startEdit ("MINE");
        load (fileB);
        setParam (*p, macroId (0), 0.9f);
        clickButton (*editor, "tab-scatter");
        clickButton (*editor, "right-presets");
        const bool running = t != nullptr && name (0)->getCurrentTextEditor() == t && t->getText() == "MINE" && p->getMacroName (0) == "SNAP";
        if (running)
            pressKey (*t, returnKeyMessage);
        p->dispatchPendingMessages();
        check (running && p->getMacroName (0) == "MINE" && name (0)->getText() == "MINE",
               "rename: a preset change does not replace the text, and Enter saves it");
    }
    for (const bool escape : { true, false })
    {
        load (fileA);
        auto* t = startEdit (escape ? "MINE" : "");
        load (fileB);
        const bool running = t != nullptr && name (0)->getCurrentTextEditor() == t;
        if (running && escape)
            pressKey (*t, escapeKeyMessage);
        else if (running)
            pressKey (*t, returnKeyMessage);
        check (running && p->getMacroName (0) == "SNAP" && name (0)->getText() == "SNAP",
               juce::String ("rename: after a preset change, ") + (escape ? "Esc" : "Enter without a new name") + " shows the name of the new preset");
    }
    {
        name (0)->showEditor();
        if (auto* t = name (0)->getCurrentTextEditor())
        {
            t->setText ("  ", false);
            pressKey (*t, returnKeyMessage);
        }
        p->dispatchPendingMessages();
        check (p->getMacroName (0) == "Macro 1" && name (0)->getText() == "Macro 1", "rename: an empty name becomes 'Macro 1'");
    }

    //--- Presets: the button for the Stacker folder
    auto* source = dynamic_cast<juce::ComboBox*> (findById (*editor, "right-preset-source"));
    auto* hint = dynamic_cast<juce::Label*> (findById (*editor, "right-stacker-hint"));
    auto* button = dynamic_cast<juce::Button*> (findById (*editor, "right-stacker-folder"));
    auto* tree = dynamic_cast<juce::FileTreeComponent*> (findById (*editor, "right-preset-tree"));
    check (source != nullptr && hint != nullptr && button != nullptr && tree != nullptr, "presets: source, button, text and list exist");
    if (source == nullptr || hint == nullptr || button == nullptr || tree == nullptr)
        return;

    const auto stacker = folder.getChildFile ("Stacker"), wrong = folder.getChildFile ("Wrong"), gone = folder.getChildFile ("Gone");
    stacker.getChildFile ("Presets").createDirectory();
    wrong.createDirectory();
    fileA.copyFileTo (stacker.getChildFile ("Presets").getChildFile ("Only one.dspreset"));

    int asked = 0;
    juce::File answer;
    own->askForFolder = [&] (const juce::String&, const juce::File&, DrumStaplerEditor::FolderCallback callback) { ++asked; callback (answer); };
    // Either the tree or the button with its text is visible.
    auto shows = [&] (bool needsFolder)
    {
        return visible ("right-stacker-folder") == needsFolder && visible ("right-stacker-hint") == needsFolder
               && visible ("right-preset-tree") == ! needsFolder && visible ("right-preset-source");
    };

    p->setStackerFolder ({});
    p->dispatchPendingMessages();
    clickButton (*editor, "right-presets");
    const bool own1 = shows (false);
    source->setSelectedId (2, juce::sendNotificationSync);
    check (own1 && shows (true) && asked == 0 && source->getSelectedId() == 2 && ! hint->getText().contains ("No Presets")
               && button->getButtonText() == juce::String::fromUTF8 ("Choose Stacker folder\xe2\x80\xa6"),
           "presets: with the source Stacker and no folder, only the button appears and no window opens");
    const bool shotC = writeScreenshot (*editor, outDir.getChildFile ("step5_choose_folder.png"));

    clickButton (*editor, "right-assignments");
    const bool hidden = ! visible ("right-stacker-folder") && ! visible ("right-stacker-hint") && ! visible ("right-preset-tree");
    clickButton (*editor, "right-presets");
    source->setSelectedId (1, juce::sendNotificationSync);
    const bool ownAgain = shows (false);
    source->setSelectedId (2, juce::sendNotificationSync);
    check (hidden && ownAgain && shows (true), "presets: the button belongs to PRESETS and the source Stacker only");

    // Without a folder, the arrows must not load anything.
    load (fileA);
    const bool arrowsFound = findById (*editor, "preset-previous") != nullptr && findById (*editor, "preset-next") != nullptr;
    clickButton (*editor, "preset-previous");
    clickButton (*editor, "preset-next");
    check (arrowsFound && p->getPresetName() == "Macro A", "presets: without a Stacker folder, the arrows load nothing");

    clickButton (*editor, "right-stacker-folder");
    check (asked == 1 && shows (true) && source->getSelectedId() == 2 && p->getStackerFolder() == juce::File(),
           "presets: after 'cancel', the button stays");

    p->setStackerFolder (gone);
    p->dispatchPendingMessages();
    const bool goneShown = shows (true) && hint->getText().contains (gone.getFullPathName());
    answer = wrong;
    clickButton (*editor, "right-stacker-folder");
    check (goneShown && asked == 2 && shows (true) && hint->getText().contains (wrong.getFullPathName()) && p->getStackerFolder() == gone,
           "presets: a folder without presets is not saved, and the text names it");
    const bool shotD = writeScreenshot (*editor, outDir.getChildFile ("step5_wrong_folder.png"));

    answer = stacker;
    clickButton (*editor, "right-stacker-folder");
    check (asked == 3 && shows (false) && p->getStackerFolder() == stacker, "presets: a folder with presets is saved, and the list appears");
    clickButton (*editor, "preset-next");
    check (p->getPresetName() == "Only one", "presets: the arrows use the new folder");

    // The folder can also change in GLOBAL or be removed.
    p->setStackerFolder (wrong);
    p->dispatchPendingMessages();
    const bool lost = shows (true);
    p->setStackerFolder (stacker);
    p->dispatchPendingMessages();
    check (lost && shows (false), "presets: the area follows a change of the folder in GLOBAL");

    //--- Other screenshots
    load (fileA);
    bool shots = shotA && shotB && shotC && shotD;
    struct Shot { const char* name; const char* channel; const char* tab; };
    for (const auto& shot : { Shot { "step5_s1", "channel-S1", "tab-amp" }, Shot { "step5_sy_pitch", "channel-SY", "tab-pitch" },
                              Shot { "step5_master", "channel-MASTER", "tab-scatter" }, Shot { "step5_global", "channel-S2", "tab-global" } })
    {
        view = {};
        view.clickTab (View::Tab::global);
        clickWithMouse (*findById (*editor, shot.channel), left);
        clickButton (*editor, shot.tab);
        clickButton (*editor, "right-assignments");
        shots = shots && writeScreenshot (*editor, outDir.getChildFile (juce::String (shot.name) + ".png"));
    }
    name (0)->showEditor();
    shots = shots && writeScreenshot (*editor, outDir.getChildFile ("step5_rename.png"));
    name (0)->hideEditor (true);
    check (shots, "macros and presets: screenshots");
}

// MASTER, SCATTER and GLOBAL (stage A, step 6). The expected places are written here again on purpose;
// they do not come from the code of the editor.
// Editable assignments: ADD, the editor of a slot and the targets it offers. The expected target lists are
// written here again on purpose; they do not come from the code of the editor.
void testAssignmentEditor (const juce::File& outDir, const juce::File& sample)
{
    std::cout << "\n--- Assignment editor ---\n";

    //--- Targets per channel and source
    {
        bool samplesOk = true, synthOk = true, delayOk = true;
        for (int t = 1; t < (int) ModTarget::count; ++t)
        {
            const auto target = (ModTarget) t;
            const bool synthOnly = target == ModTarget::synthWave || target == ModTarget::synthDrive || target == ModTarget::synthClick
                                   || target == ModTarget::noiseColour || target == ModTarget::noiseTone || target == ModTarget::noiseWidth;
            const bool delay = target == ModTarget::delayTime || target == ModTarget::delayLength;
            for (int ch = 0; ch < 3; ++ch)
                samplesOk = samplesOk && isChannelTarget (ch, target) == (! synthOnly && ! delay);
            synthOk = synthOk && isChannelTarget (3, target) == (! delay && target != ModTarget::sampleStart && target != ModTarget::sampleLoop
                                                                  && target != ModTarget::samplePan);
            delayOk = delayOk && isChannelTarget (delayModChannel, target) == delay;
        }
        check (samplesOk && synthOk && delayOk && ! isChannelTarget (0, ModTarget::none) && ! isChannelTarget (5, ModTarget::tune),
               "assignment targets: S1-S3 without the synth and delay targets, SY without Start, Loop End and Pan, DL only Delay Time and Length");
        int envelopeTargets = 0;
        for (const auto t : editorModTargets)
            envelopeTargets += isValidSlot (0, t, true) ? 1 : 0;
        check (envelopeTargets == 5 && isValidSlot (0, ModTarget::samplePan, true) && isValidSlot (0, ModTarget::clipDrive, true) && ! isValidSlot (0, ModTarget::tune, true)
                   && isValidSlot (3, ModTarget::synthWave, true) && ! isValidSlot (delayModChannel, ModTarget::delayTime, true)
                   && isValidSlot (delayModChannel, ModTarget::delayTime, false),
               "assignment targets: a mod envelope only on Pan, Low/High Cut, Clip Drive/Cutoff (and the synth's Wave, Drive, Noise), never on DL");
        std::set<int> listed;
        for (const auto t : editorModTargets)
            listed.insert ((int) t);
        check (listed.size() == (size_t) ModTarget::count - 1 && listed.count (0) == 0, "assignment targets: the editor lists each target once");
    }

    //--- A slot that is off
    {
        ModSlots slots;
        slots.add ({ 0, 0, ModTarget::tune, 0.5f, false });
        slots.slots[0].on = false;
        const auto off = evaluateMacros (slots, { 1.0f, 0.0f, 0.0f, 0.0f });
        slots.slots[0].on = true;
        const auto on = evaluateMacros (slots, { 1.0f, 0.0f, 0.0f, 0.0f });
        check (off.get (0, ModTarget::tune) == 0.0f && on.get (0, ModTarget::tune) == 0.5f, "assignment off: the macro moves nothing");

        slots.slots[0].on = false;
        DrumStaplerProcessor a;
        a.setModSlots (slots);
        juce::MemoryBlock state;
        a.getStateInformation (state);
        DrumStaplerProcessor b;
        b.setStateInformation (state.getData(), (int) state.getSize());
        const auto loaded = b.getModSlots();
        check (loaded.num == 1 && ! loaded.slots[0].on && loaded.slots[0].amount == 0.5f, "assignment off: kept in the state");
    }

    auto p = std::make_unique<DrumStaplerProcessor>();
    p->setPlayConfigDetails (0, 2, 44100.0, 512);
    p->prepareToPlay (44100.0, 512);
    p->loadSampleIntoLayer (0, sample);
    p->setMacroName (0, "PUNCH");
    std::unique_ptr<juce::AudioProcessorEditor> editor (p->createEditor());
    clickButton (*editor, "right-assignments");
    p->dispatchPendingMessages();
    auto* list = dynamic_cast<ds::ui::AssignmentList*> (findById (*editor, "right-assignment-list"));
    auto combo = [&] (const char* id) { return dynamic_cast<juce::ComboBox*> (findById (*editor, id)); };
    auto* source = combo ("assignment-source");
    auto* channel = combo ("assignment-channel");
    auto* target = combo ("assignment-target");
    auto* depth = dynamic_cast<juce::Slider*> (findById (*editor, "assignment-depth"));
    auto* add = dynamic_cast<juce::Button*> (findById (*editor, "assignments-add"));
    auto* editorPanel = findById (*editor, "assignment-editor");
    check (list != nullptr && source != nullptr && channel != nullptr && target != nullptr && depth != nullptr && add != nullptr
               && editorPanel != nullptr,
           "assignment editor: the parts exist");
    if (list == nullptr || source == nullptr || channel == nullptr || target == nullptr || depth == nullptr || add == nullptr
        || editorPanel == nullptr)
        return;
    auto items = [] (juce::ComboBox& c, bool enabledOnly = false)
    {
        juce::StringArray texts;
        for (juce::PopupMenu::MenuItemIterator it (*c.getRootMenu()); it.next();)
            if (it.getItem().itemID != 0 && (! enabledOnly || it.getItem().isEnabled))
                texts.add (it.getItem().text);
        return texts;
    };
    auto choose = [] (juce::ComboBox& c, const juce::String& text)
    {
        for (int i = 0; i < c.getNumItems(); ++i)
            if (c.getItemText (i) == text)
            {
                c.setSelectedItemIndex (i, juce::dontSendNotification);
                if (c.onChange != nullptr)
                    c.onChange();
                return true;
            }
        return false;
    };
    auto slot = [&] { return p->getModSlots().slots[0]; };

    //--- ADD
    clickButton (*editor, "assignments-add");
    check (p->getModSlots().num == 1 && list->getEditedSlot() == 0 && editorPanel->isVisible() && slot().macro == 0
               && slot().envelope < 0 && slot().channel == 0 && slot().target == ModTarget::tune && slot().amount == 0.25f && ! slot().bipolar
               && slot().on && source->getText() == "PUNCH" && channel->getText() == "S1" && target->getText() == "Tune"
               && juce::roundToInt (depth->getValue()) == 25,
           "assignment editor: ADD creates PUNCH -> S1 Tune +25 % and opens its editor");
    const juce::StringArray sampleTargets { "Tune", "Start", "Loop End", "Pan", "Low Cut", "High Cut", "EQ 1 Freq", "EQ 1 Gain", "EQ 2 Freq", "EQ 2 Gain",
                                            "Clip Drive", "Clip Cutoff", "Clip Resonance", "Clip Mix", "Flanger Delay", "Flanger Depth",
                                            "Flanger Feedback", "Flanger Mix", "Digitize Bits", "Digitize Rate", "Digitize Mix" };
    check (items (*target) == sampleTargets && items (*source) == juce::StringArray { "PUNCH", "Macro 2", "Macro 3", "Macro 4", "Mod Env 1",
                                                                                       "Mod Env 2", "Mod Env 3", "Mod Env 4" }
               && items (*channel) == juce::StringArray { "S1", "S2", "S3", "SY", "DL" },
           "assignment editor: sources, channels and the targets of a sample layer (" + items (*target).joinIntoString (", ") + ")");

    //--- Channel: the target follows
    const bool toSynth = choose (*channel, "SY");
    const auto synthTargets = items (*target);
    const bool wave = choose (*target, "Wave");
    check (toSynth && wave && slot().channel == 3 && slot().target == ModTarget::synthWave && synthTargets.contains ("Noise Width")
               && ! synthTargets.contains ("Start") && ! synthTargets.contains ("Delay Time"),
           "assignment editor: SY offers the synth targets without Start");
    choose (*channel, "S2");
    check (slot().channel == 1 && slot().target == ModTarget::tune && target->getText() == "Tune",
           "assignment editor: a target the new channel does not have becomes Tune");
    choose (*channel, "DL");
    check (slot().channel == delayModChannel && slot().target == ModTarget::delayTime
               && items (*target) == juce::StringArray { "Delay Time", "Delay Length" }
               && ! items (*source, true).contains ("Mod Env 1") && items (*source, true).contains ("Macro 3"),
           "assignment editor: DL has Delay Time and Length; mod envelopes cannot move it");

    //--- Source: a mod envelope
    choose (*channel, "S3");
    choose (*target, "Flanger Mix");
    choose (*source, "Mod Env 2");
    check (slot().envelope == 1 && slot().channel == 2 && slot().target == ModTarget::samplePan
               && items (*target) == juce::StringArray { "Pan", "Low Cut", "High Cut", "Clip Drive", "Clip Cutoff" }
               && ! items (*channel, true).contains ("DL"),
           "assignment editor: Mod Env 2 offers only its targets (" + items (*target).joinIntoString (", ") + ") and not DL");
    choose (*source, "Macro 3");
    check (slot().envelope < 0 && slot().macro == 2 && slot().target == ModTarget::samplePan, "assignment editor: back to a macro, the target stays");

    //--- Depth, UNI/BI, on/off
    depth->setValue (-60.0, juce::sendNotificationSync);
    clickButton (*editor, "assignment-polarity");
    clickButton (*editor, "assignment-on");
    const auto s = slot();
    check (std::abs (s.amount + 0.6f) < 1e-6f && s.bipolar && ! s.on
               && dynamic_cast<juce::Button*> (findById (*editor, "assignment-polarity"))->getButtonText() == "BI",
           "assignment editor: depth -60 %, BI and off are written to the slot");

    //--- Back to the list: the row shows the slot; a click opens it again
    clickButton (*editor, "assignment-back");
    p->dispatchPendingMessages();
    auto* rows = findById (*editor, "assignments-rows");
    check (! editorPanel->isVisible() && rows != nullptr && rows->getNumChildComponents() == 2
               && rows->getChildComponent (1)->getTitle() == "S3 Pan -60 %  (both directions)  (off)",
           "assignment editor: LIST shows the row (" + (rows != nullptr && rows->getNumChildComponents() > 1 ? rows->getChildComponent (1)->getTitle() : juce::String()) + ")");
    clickButton (*editor, "assignment-row-1");
    check (list->getEditedSlot() == 0 && editorPanel->isVisible(), "assignment editor: a click on a row opens its editor");

    //--- Another change (a preset) closes the editor
    {
        ModSlots other;
        other.add ({ 1, 0, ModTarget::highCut, 0.3f, false });
        p->setModSlots (other);
        p->dispatchPendingMessages();
        check (list->getEditedSlot() == -1 && ! editorPanel->isVisible() && p->getModSlots().slots[0].target == ModTarget::highCut,
               "assignment editor: a preset closes the editor and keeps its slots");
    }

    //--- DELETE
    clickButton (*editor, "assignment-row-1");
    clickButton (*editor, "assignment-delete");
    p->dispatchPendingMessages();
    check (p->getModSlots().num == 0 && list->getEditedSlot() == -1 && findById (*editor, "assignments-empty")->isVisible(),
           "assignment editor: DELETE removes the slot");

    //--- At most 9
    for (int i = 0; i < 12; ++i)
    {
        clickButton (*editor, "assignments-add");
        clickButton (*editor, "assignment-back");
    }
    p->dispatchPendingMessages();
    auto* count = dynamic_cast<juce::Label*> (findById (*editor, "assignments-count"));
    check (p->getModSlots().num == maxEditableModSlots && ! add->isEnabled() && count != nullptr && count->getText() == "9 / 9",
           "assignment editor: ADD stops at 9 assignments");
    clickButton (*editor, "assignment-row-4");
    const bool shot = writeScreenshot (*editor, outDir.getChildFile ("assignment_editor.png"));
    check (shot && list->getEditedSlot() == 3, "assignment editor: screenshot");
}

void testMasterScatterGlobal (const juce::File& outDir, const juce::File& sample, const juce::File& ir)
{
    using View = EditorViewState;
    const juce::ModifierKeys left (juce::ModifierKeys::leftButtonModifier);

    //--- FX ACTIVE uses the thresholds of FxChain. The signal has parts at full scale (for the compressor)
    // and at half scale (Drive keeps +/-1 exactly, because its curve is normalised).
    {
        auto changes = [] (const ds::FxSettings& s)
        {
            auto run = [] (const ds::FxSettings& settings)
            {
                ds::FxChain chain;
                chain.prepare (48000.0, 512);
                juce::AudioBuffer<float> b (2, 4800);
                for (int i = 0; i < b.getNumSamples(); ++i)
                    for (int ch = 0; ch < 2; ++ch)
                        b.setSample (ch, i, ((i / 40) % 2 == 0 ? 1.0f : -1.0f) * ((i / 400) % 2 == 0 ? 1.0f : 0.5f));
                processWithSends (chain, b, b.getNumSamples(), settings);
                return b;
            };
            const auto a = run ({}), b = run (s);
            for (int ch = 0; ch < 2; ++ch)
                for (int i = 0; i < a.getNumSamples(); ++i)
                    if (! juce::exactlyEqual (a.getSample (ch, i), b.getSample (ch, i)))
                        return true;
            return false;
        };
        struct Case { const char* name; std::function<void (ds::FxSettings&)> set; bool expected; };
        const std::vector<Case> cases {
            { "neutral",                  [] (ds::FxSettings&) {}, false },
            { "drive 0.001",              [] (ds::FxSettings& s) { s.drive = 0.001f; }, false },
            { "drive 0.0011",             [] (ds::FxSettings& s) { s.drive = 0.0011f; }, true },
            { "drive 0.5, mix 0",         [] (ds::FxSettings& s) { s.drive = 0.5f; s.driveMix = 0.0f; }, false },
            { "drive 0.5, mix 0.001",     [] (ds::FxSettings& s) { s.drive = 0.5f; s.driveMix = 0.001f; }, true },
            { "low 0.01 dB",              [] (ds::FxSettings& s) { s.lowDb = 0.01f; }, false },
            { "low 0.011 dB",             [] (ds::FxSettings& s) { s.lowDb = 0.011f; }, true },
            { "mid -0.011 dB",            [] (ds::FxSettings& s) { s.midDb = -0.011f; }, true },
            { "high 0.011 dB",            [] (ds::FxSettings& s) { s.highDb = 0.011f; }, true },
            { "threshold -0.05 dB",       [] (ds::FxSettings& s) { s.compThreshold = -0.05f; }, false },
            { "threshold -0.06 dB",       [] (ds::FxSettings& s) { s.compThreshold = -0.06f; }, true },
            { "threshold -20 dB, mix 0",  [] (ds::FxSettings& s) { s.compThreshold = -20.0f; s.compMix = 0.0f; }, false },
            { "makeup 0.05 dB",           [] (ds::FxSettings& s) { s.compMakeupDb = 0.05f; }, false },
            { "makeup 0.06 dB",           [] (ds::FxSettings& s) { s.compMakeupDb = 0.06f; }, true },
            { "makeup 6 dB, mix 0",       [] (ds::FxSettings& s) { s.compMakeupDb = 6.0f; s.compMix = 0.0f; }, false },
            { "delay and room",           [] (ds::FxSettings& s) { s.delayMix = 0.5f; s.roomMix = 0.5f; s.duck = 0.0f; }, false },
        };
        juce::StringArray wrong;
        for (const auto& c : cases)
        {
            ds::FxSettings settings;
            c.set (settings);
            const bool sound = juce::String (c.name) == "delay and room" ? c.expected : changes (settings);
            if (ds::masterFxChangesSound (settings) != c.expected || sound != c.expected)
                wrong.add (juce::String (c.name) + (sound != c.expected ? " (sound)" : " (display)"));
        }
        check (wrong.isEmpty(), "FX ACTIVE: just below and above each threshold, the display and the sound of FxChain agree ("
                                    + juce::String ((int) cases.size()) + " cases)" + (wrong.isEmpty() ? juce::String() : ": " + wrong.joinIntoString (", ")));
    }

    auto p = std::make_unique<DrumStaplerProcessor>();
    p->setPlayConfigDetails (0, 2, 44100.0, 512);
    p->prepareToPlay (44100.0, 512);
    p->loadSampleIntoLayer (0, sample);
    std::unique_ptr<juce::AudioProcessorEditor> editor (p->createEditor());
    auto* own = dynamic_cast<DrumStaplerEditor*> (editor.get());
    auto& view = p->getEditorViewState();
    auto refresh = [&] { p->sendChangeMessage(); p->dispatchPendingMessages(); };
    auto resetAll = [&]
    {
        for (auto* q : p->getParameters())
            q->setValueNotifyingHost (q->getDefaultValue());
    };
    auto shownIn = [&] (const juce::Component* c)
    {
        for (; c != nullptr && c != editor.get(); c = c->getParentComponent())
            if (! c->isVisible())
                return false;
        return c != nullptr;
    };
    auto visible = [&] (const juce::String& id) { return shownIn (findById (*editor, id)); };
    auto* masterPage = dynamic_cast<ds::ui::MasterPage*> (findById (*editor, "master-page"));
    check (own != nullptr && masterPage != nullptr && findById (*editor, "lower-scatter") != nullptr && findById (*editor, "gear") != nullptr,
           "MASTER, SCATTER, GLOBAL and the gear menu exist");
    if (own == nullptr || masterPage == nullptr)
        return;

    //--- Each control has exactly the planned places (table "Wohin jede heutige Funktion kommt")
    {
        std::map<juce::String, juce::StringArray> places;
        std::function<void (juce::Component&, const juce::String&)> collect = [&] (juce::Component& c, const juce::String& page)
        {
            if (c.getComponentID().startsWith ("ctl-"))
                places[c.getComponentID().substring (4)].addIfNotAlreadyThere (page);
            for (auto* child : c.getChildren())
                collect (*child, page);
        };
        for (auto* child : rootOf (*editor).getChildren())
            collect (*child, child->getComponentID());

        std::map<juce::String, juce::StringArray> expected;
        for (const auto& id : { ids::fxDrive, ids::fxDriveMix, ids::fxLow, ids::fxMid, ids::fxMidFreq, ids::fxHigh, ids::fxCompThr,
                                ids::fxCompRatio, ids::fxCompAtk, ids::fxCompRel, ids::fxCompMakeup, ids::fxCompMix, ids::pDelaySync,
                                ids::pDelayFb, ids::pDelayWidth, ids::pDelayTone, ids::pDelayMix, ids::pDuck, ids::pDuckRel, ids::pRoomSize,
                                ids::pRoomDamp, ids::pRoomMix })
            expected[id] = { "master-page" };
        for (const auto& id : { ids::scTime, ids::scSpread, ids::scGain, ids::scPitch, ids::synOffset })
            expected[id] = { "lower-scatter" };
        for (const auto& id : { ids::choke, ids::keyTrack, ids::rootNote })
            expected[id] = { "lower-global" };
        for (int ch = 0; ch < numChannels; ++ch)
        {
            const auto name = ds::ui::channelShortName (ch);
            if (ch != synthChannel)
                expected[layerId (ch, ids::offset)] = { "lower-scatter" };
            expected[ch == synthChannel ? ids::synVelSens : layerId (ch, ids::velSens)] = { "edit-" + name, "lower-global" };
            expected[channelId (ch, ids::channelKeyTrack)] = { "edit-" + name, "lower-global" };
        }
        juce::StringArray wrong;
        for (auto& [id, pages] : expected)
        {
            auto found = places[id];
            found.sort (false);
            pages.sort (false);
            if (found != pages)
                wrong.add (id + " in " + found.joinIntoString ("/") + " instead of " + pages.joinIntoString ("/"));
        }
        check (wrong.isEmpty(), "places: " + juce::String ((int) expected.size()) + " controls are exactly at their planned places"
                                    + (wrong.isEmpty() ? juce::String() : ": " + wrong.joinIntoString (", ")));
    }

    //--- The controls of the new pages fit and do not cover each other
    {
        juce::StringArray bad;
        int controls = 0;
        for (const auto& [pageId, tab, channel] : std::vector<std::tuple<juce::String, juce::String, int>> {
                 { "master-page", "tab-scatter", View::master }, { "lower-scatter", "tab-scatter", 0 }, { "lower-global", "tab-global", 0 } })
        {
            view = {};
            clickWithMouse (*findById (*editor, "channel-" + ds::ui::channelShortName (channel)), left);
            clickButton (*editor, tab);
            auto* page = findById (*editor, pageId);
            std::vector<juce::Component*> shown;
            std::function<void (juce::Component&)> walk = [&] (juce::Component& c)
            {
                for (auto* child : c.getChildren())
                {
                    if (! child->isVisible())
                        continue;
                    if (child->getComponentID().startsWith ("ctl-") || child->getComponentID().startsWith ("master-"))
                        shown.push_back (child);
                    else
                        walk (*child);
                }
            };
            walk (*page);
            for (size_t i = 0; i < shown.size(); ++i)
            {
                const auto r = page->getLocalArea (shown[i], shown[i]->getLocalBounds());
                ++controls;
                if (! visible (pageId) || ! page->getLocalBounds().contains (r) || r.getWidth() < 40 || r.getHeight() < 20)
                    bad.add (shown[i]->getComponentID() + " " + r.toString());
                for (size_t j = i + 1; j < shown.size(); ++j)
                    if (r.intersects (page->getLocalArea (shown[j], shown[j]->getLocalBounds())))
                        bad.add (shown[i]->getComponentID() + " / " + shown[j]->getComponentID());
            }
        }
        check (bad.isEmpty() && controls > 40, "MASTER, SCATTER and GLOBAL: " + juce::String (controls) + " controls are inside their page and do not overlap"
                                                   + (bad.isEmpty() ? juce::String() : ": " + bad.joinIntoString (", ")));
    }

    //--- FX ACTIVE in the window: the smallest step above neutral of each control, and back
    {
        auto shows = [&] { refresh(); return visible ("master-fx-active"); };
        struct Step { juce::String id; float value; bool active; float second = 0.0f; juce::String secondId; };
        const std::vector<Step> steps {
            { ids::fxDrive, 0.01f, true }, { ids::fxDrive, 0.01f, false, 0.0f, ids::fxDriveMix },
            { ids::fxLow, 0.1f, true }, { ids::fxMid, -0.1f, true }, { ids::fxHigh, 0.1f, true },
            { ids::fxCompThr, -0.1f, true }, { ids::fxCompThr, -0.1f, false, 0.0f, ids::fxCompMix },
            { ids::fxCompMakeup, 0.1f, true }, { ids::fxCompMakeup, 0.1f, false, 0.0f, ids::fxCompMix },
            { ids::pDelayMix, 0.5f, false }, { ids::pRoomMix, 0.5f, false }, { ids::pDuck, 0.0f, false },
            { ids::scTime, 50.0f, false }, { ids::fxMidFreq, 300.0f, false }, { ids::fxCompRatio, 10.0f, false } };
        juce::StringArray wrong;
        const bool startHidden = ! shows();
        for (const auto& st : steps)
        {
            resetAll();
            setParam (*p, st.id, st.value);
            if (st.secondId.isNotEmpty())
                setParam (*p, st.secondId, st.second);
            if (shows() != st.active)
                wrong.add (st.id + (st.secondId.isNotEmpty() ? " with " + st.secondId + " 0" : juce::String()));
            resetAll();
            if (shows())
                wrong.add (st.id + " (not hidden again)");
        }
        check (startHidden && wrong.isEmpty(), "FX ACTIVE: appears for Drive, EQ and Compressor, not for Mix 0, SPACE or HUMANIZE ("
                                                   + juce::String ((int) steps.size()) + " cases)" + (wrong.isEmpty() ? juce::String() : ": " + wrong.joinIntoString (", ")));

        setParam (*p, ids::fxLow, 3.0f);
        view = {};
        refresh();
        clickButton (*editor, "master-fx-active");
        check (view.isMaster() && visible ("master-page"), "FX ACTIVE: a click opens MASTER");
        check (writeScreenshot (*editor, outDir.getChildFile ("step6_master.png")), "MASTER screenshot");
        resetAll();
        refresh();
    }

    //--- Impulse response and export on the master page
    {
        int asked = 0, exported = 0;
        juce::File answer;
        masterPage->chooseImpulse = [&] (ds::ui::MasterPage::FileCallback callback) { ++asked; callback (answer); };
        masterPage->onExport = [&] { ++exported; };
        auto label = [&] { auto* l = dynamic_cast<juce::Label*> (findById (*editor, "master-ir-name")); return l != nullptr ? l->getText() : juce::String(); };
        auto removeEnabled = [&] { auto* b = dynamic_cast<juce::Button*> (findById (*editor, "master-ir-remove")); return b != nullptr && b->isEnabled(); };

        clickButton (*editor, "master-ir-load");
        refresh();
        const bool cancelled = asked == 1 && p->getImpulseFile() == juce::File() && ! removeEnabled() && label().startsWith ("No IR");
        answer = ir;
        clickButton (*editor, "master-ir-load");
        refresh();
        const bool loaded = asked == 2 && p->getImpulseFile() == ir && removeEnabled() && label() == ir.getFileNameWithoutExtension();
        clickButton (*editor, "master-ir-remove");
        refresh();
        const bool removed = p->getImpulseFile() == juce::File() && ! removeEnabled() && label().startsWith ("No IR");
        check (cancelled && loaded && removed, "MASTER: load an impulse response, cancel and remove it");
        clickButton (*editor, "master-export");
        check (exported == 1, "MASTER: the button Export WAV calls the export");
    }

    //--- Gear menu with the folders
    {
        auto folder = outDir.getChildFile ("gear-folders");
        folder.deleteRecursively();
        const auto library = folder.getChildFile ("Library"), stacker = folder.getChildFile ("Stacker"), wrongFolder = folder.getChildFile ("Wrong");
        library.createDirectory();
        stacker.getChildFile ("Presets").createDirectory();
        wrongFolder.createDirectory();
        p->setStackerFolder ({});
        p->setLibraryFolder ({});
        refresh();

        juce::PopupMenu shown;
        int opened = 0, asked = 0, messages = 0;
        juce::File answer;
        juce::String message;
        own->showGearMenu = [&] (juce::PopupMenu m) { shown = m; ++opened; };
        own->askForFolder = [&] (const juce::String&, const juce::File&, DrumStaplerEditor::FolderCallback callback) { ++asked; callback (answer); };
        own->showMessage = [&] (const juce::String& text) { ++messages; message = text; };
        auto items = [&]
        {
            clickButton (*editor, "gear");
            juce::StringArray texts;
            for (juce::PopupMenu::MenuItemIterator it (shown); it.next();)
                texts.add ((it.getItem().isSectionHeader ? "# " : it.getItem().isEnabled ? "+ " : "- ") + it.getItem().text);
            return texts;
        };
        auto run = [&] (const juce::String& text)
        {
            for (juce::PopupMenu::MenuItemIterator it (shown); it.next();)
                if (it.getItem().text == text && it.getItem().action != nullptr)
                    it.getItem().action();
            refresh();
        };
        const juce::StringArray sizes { "# Window size", "+ 75 %", "+ 100 %", "+ 125 %", "+ 150 %", "+ 200 %" };
        juce::StringArray empty { "# Sample library", "- No folder set", "+ Choose Sample Library...",
                                  "# Stacker installation", "- No folder set", "+ Choose Stacker Folder..." };
        empty.addArray (sizes);
        const bool emptyOk = items() == empty;

        answer = library;
        run ("Choose Sample Library...");
        answer = wrongFolder;
        items();
        run ("Choose Stacker Folder...");
        const bool wrongOk = p->getStackerFolder() == juce::File() && messages == 1 && message.contains (wrongFolder.getFullPathName());
        answer = stacker;
        items();
        run ("Choose Stacker Folder...");
        juce::StringArray set { "# Sample library", "- " + library.getFullPathName(), "+ Choose Sample Library...",
                                "# Stacker installation", "- " + stacker.getFullPathName(), "+ Choose Stacker Folder..." };
        set.addArray (sizes);
        check (emptyOk && wrongOk && p->getLibraryFolder() == library && p->getStackerFolder() == stacker && items() == set
                   && asked == 3 && messages == 1 && opened == 4,
               "gear menu: shows both folders and chooses them; a Stacker folder without presets is not saved and gets a message");
        p->setStackerFolder ({});
        p->setLibraryFolder ({});
    }

    //--- Screenshots of SCATTER and GLOBAL
    {
        view = {};
        clickButton (*editor, "tab-scatter");
        bool shots = writeScreenshot (*editor, outDir.getChildFile ("step6_scatter.png"));
        clickButton (*editor, "tab-global");
        shots = shots && writeScreenshot (*editor, outDir.getChildFile ("step6_global.png"));
        check (shots, "SCATTER and GLOBAL screenshots");
    }

    //--- After a Stacker import, the master effects and HUMANIZE are neutral, also after they were on before
    {
        const auto skFile = outDir.getChildFile ("Neutral Import.sk");
        skFile.replaceWithText (R"(<?xml version="1.0" encoding="UTF-8"?>
<Stacker SynthActive="1" MixerFader4="0.76" MixerMasterFader="0.76" MixerSendA4="0.3" MixerSendB4="0.3" MixerFader5="0.76" MixerFader6="0.76"/>
)");
        DrumStaplerProcessor fresh;
        const bool freshOk = fresh.loadPresetFile (skFile);
        auto freshValue = [&fresh] (const juce::String& id) { return fresh.apvts.getRawParameterValue (id)->load(); };
        bool allOk = freshOk;
        for (const float duckBefore : { 0.0f, 0.9f })
        {
            DrumStaplerProcessor used;
            for (const auto& [id, v] : std::vector<std::pair<juce::String, float>> {
                     { ids::fxDrive, 0.8f }, { ids::fxDriveMix, 0.5f }, { ids::fxLow, 6.0f }, { ids::fxMid, -4.0f }, { ids::fxMidFreq, 3000.0f },
                     { ids::fxHigh, 3.0f }, { ids::fxCompThr, -20.0f }, { ids::fxCompRatio, 10.0f }, { ids::fxCompMakeup, 6.0f }, { ids::fxCompMix, 0.5f },
                     { ids::scTime, 60.0f }, { ids::scSpread, 0.7f }, { ids::scGain, 6.0f }, { ids::scPitch, 50.0f },
                     { ids::pDuck, duckBefore }, { ids::pDelayMix, 0.8f }, { ids::pRoomMix, 0.8f } })
                setParam (used, id, v);
            const bool wasActive = ds::masterFxChangesSound (used.readFxSettings());
            const bool usedOk = used.loadPresetFile (skFile);

            juce::StringArray differ;
            for (int i = 0; i < used.getParameters().size(); ++i)
                if (! juce::exactlyEqual (used.getParameters()[i]->getValue(), fresh.getParameters()[i]->getValue()))
                    differ.add (dynamic_cast<juce::RangedAudioParameter*> (used.getParameters()[i])->paramID);
            auto value = [&used] (const juce::String& id) { return used.apvts.getRawParameterValue (id)->load(); };
            const bool humanizeOff = juce::exactlyEqual (value (ids::scTime), 0.0f) && juce::exactlyEqual (value (ids::scSpread), 0.0f)
                                     && juce::exactlyEqual (value (ids::scGain), 0.0f) && juce::exactlyEqual (value (ids::scPitch), 0.0f);
            const bool ok = usedOk && wasActive && differ.isEmpty() && ! ds::masterFxChangesSound (used.readFxSettings()) && humanizeOff
                            && juce::exactlyEqual (value (ids::pDuck), freshValue (ids::pDuck));
            if (! ok)
                std::cout << "    duck before " << duckBefore << ": differ " << differ.joinIntoString (", ") << std::endl;
            allOk = allOk && ok;
        }
        check (allOk, "import: after a Stacker import, master effects and HUMANIZE are neutral, Duck (0 or 0.9 before) is replaced, and all "
                      "parameters are the same as after an import into a new plugin");
        check (freshValue (ids::pDelayMix) > 0.0f || freshValue (ids::pRoomMix) > 0.0f,
               "import: the import may use delay or room (delay mix " + juce::String (freshValue (ids::pDelayMix), 2) + ", room mix "
                   + juce::String (freshValue (ids::pRoomMix), 2) + ", duck " + juce::String (freshValue (ids::pDuck), 2) + ")");
    }
}

// Scope, menus, import status, help and tooltips (stage A, step 7). The expected texts are written here
// again on purpose; they do not come from the code of the editor.
void testScopeMenusStatus (const juce::File& outDir, const juce::File& sample, const juce::File& otherSample)
{
    using Kind = ds::ImportNote::Kind;
    using View = EditorViewState;
    const juce::ModifierKeys left (juce::ModifierKeys::leftButtonModifier), right (juce::ModifierKeys::rightButtonModifier);

    //--- Notes with channel and kind. The test derives the expected channel from the text; the import does not.
    const auto folder = outDir.getChildFile ("step7");
    folder.createDirectory();
    const auto skFile = folder.getChildFile ("Status Test.sk");
    skFile.replaceWithText (R"(<?xml version="1.0" encoding="UTF-8"?>
<Stacker SampleLayerPath1="C:\Nowhere\Missing Kick 01.wav" MixerFader1="0.76" SampleLoopMode1="1"
  SynthActive="1" AmpEnv4EndPoint="0" MixerFader4="0.76" AmpEnv4Switch="0" GlobalGate="1"
  MixerSendA4="0.5" MixerFader5="0.76" EQSwitch5="1" EQFrequency15="1" EQGain15="0.8"
  ScatterTimeBPMSwitch="1" ScatterDivision="0.3" ScatterPos4="0.2"
  MixerSendB4="0.4" MixerFader6="0.76" ReverbReverse="1" ReverbImpulsePath="C:\Nowhere\Missing IR.wav"/>
)");
    const auto emptySk = folder.getChildFile ("Nothing.sk");
    emptySk.replaceWithText (R"(<?xml version="1.0" encoding="UTF-8"?>
<Stacker SynthActive="0" SynthNoiseActive="0"/>
)");
    {
        DrumStaplerProcessor q;
        std::vector<ds::ImportNote> records;
        juce::StringArray texts;
        const bool ok = q.importStackerPreset (skFile, records) && q.importStackerPreset (skFile, texts);
        auto expectedChannel = [] (const juce::String& t)
        {
            for (int n = 1; n <= 3; ++n)
                if (t.startsWith ("Layer " + juce::String (n)) || t.startsWith ("Channel " + juce::String (n)))
                    return n - 1;
            if (t.startsWith ("Synth") || t.startsWith ("Channel 4")) return (int) synthChannel;
            if (t.startsWith ("Delay")) return ds::ImportNote::delay;
            if (t.startsWith ("Impulse")) return ds::ImportNote::impulse;
            return ds::ImportNote::general;
        };
        auto expectedKind = [] (const juce::String& t)
        {
            if (t.contains ("not found")) return Kind::missingFile;
            if (t.contains ("approximated") || t.contains ("read as semitones") || t.contains ("is limited") || t.contains ("is estimated"))
                return Kind::approximated;
            return Kind::notConverted;
        };
        juce::StringArray wrong, seenKinds, seenChannels;
        for (const auto& r : records)
        {
            if (r.channel != expectedChannel (r.text) || r.kind != expectedKind (r.text))
                wrong.add (r.text);
            seenKinds.addIfNotAlreadyThere (juce::String ((int) r.kind));
            seenChannels.addIfNotAlreadyThere (juce::String (r.channel));
        }
        juce::StringArray recordTexts;
        for (const auto& r : records)
            recordTexts.add (r.text);
        check (ok && wrong.isEmpty() && recordTexts == texts && seenKinds.size() == 3 && seenChannels.size() >= 5,
               "import notes: " + juce::String ((int) records.size()) + " notes with the right channel and kind (" + juce::String (seenChannels.size())
                   + " channels, 3 kinds), the same texts as before" + (wrong.isEmpty() ? juce::String() : ": " + wrong.joinIntoString (" | ")));
    }

    auto p = std::make_unique<DrumStaplerProcessor>();
    p->setPlayConfigDetails (0, 2, 44100.0, 512);
    p->prepareToPlay (44100.0, 512);
    std::unique_ptr<juce::AudioProcessorEditor> editor (p->createEditor());
    auto* own = dynamic_cast<DrumStaplerEditor*> (editor.get());
    auto& view = p->getEditorViewState();
    auto refresh = [&] { p->dispatchPendingMessages(); };
    auto shownIn = [&] (const juce::Component* c)
    {
        for (; c != nullptr && c != editor.get(); c = c->getParentComponent())
            if (! c->isVisible())
                return false;
        return c != nullptr;
    };
    auto visible = [&] (const juce::String& id) { return shownIn (findById (*editor, id)); };
    auto* status = dynamic_cast<juce::Button*> (findById (*editor, "import-status"));
    check (own != nullptr && status != nullptr && findById (*editor, "scope") != nullptr && findById (*editor, "help-button") != nullptr
               && findById (*editor, "preset-menu") != nullptr, "step 7: status, scope, help and preset menu exist");
    if (own == nullptr || status == nullptr)
        return;

    //--- Import status
    {
        const bool hiddenAtStart = ! visible ("import-status");
        p->loadPresetFile (skFile);
        refresh();
        const auto n = (int) p->getLastImportNoteRecords().size();
        const auto dot = juce::String::fromUTF8 (" \xc2\xb7 ");
        const bool shown = visible ("import-status") && status->getButtonText() == "Stacker import" + dot + juce::String (n) + " notes";
        const auto statusText = status->getButtonText();

        const auto preset = folder.getChildFile ("Own.dspreset");
        p->savePresetFile (preset);
        p->loadPresetFile (preset);
        refresh();
        const bool goneAfterPreset = ! visible ("import-status") && p->getLastImportNoteRecords().empty();

        p->loadPresetFile (skFile);
        refresh();
        juce::MemoryBlock project;
        DrumStaplerProcessor other;
        other.getStateInformation (project);
        p->setStateInformation (project.getData(), (int) project.getSize());
        refresh();
        const bool goneAfterProject = ! visible ("import-status") && ! p->hasImportStatus();

        p->loadPresetFile (emptySk);
        refresh();
        const bool approximate = visible ("import-status") && p->getLastImportNoteRecords().empty()
                                 && status->getButtonText() == "Stacker import" + dot + "approximate";
        bool neverExact = true;
        for (const auto& t : { statusText, status->getButtonText(), status->getTooltip() })
            neverExact = neverExact && ! t.containsIgnoreCase ("exact") && ! t.contains ("1:1") && ! t.containsIgnoreCase ("no known");
        check (hiddenAtStart && n > 4 && shown && goneAfterPreset && goneAfterProject && approximate && neverExact,
               "import status: '" + statusText + "'; cleared after a DrumStapler preset and after a project; 'approximate' without notes; never 'exact'");
    }

    //--- The list of the notes: sorted by channel, kind with symbol and text, a click opens the channel or MASTER
    {
        p->loadPresetFile (skFile);
        refresh();
        juce::PopupMenu shown;
        int opened = 0;
        own->showImportMenu = [&] (juce::PopupMenu m) { shown = m; ++opened; };
        clickButton (*editor, "import-status");
        juce::StringArray headers;
        int items = 0, withIcon = 0, kindText = 0;
        std::vector<std::pair<juce::String, std::function<void()>>> actions;
        for (juce::PopupMenu::MenuItemIterator it (shown); it.next();)
        {
            const auto& item = it.getItem();
            if (item.isSectionHeader) { headers.add (item.text); continue; }
            if (item.isSeparator) continue;
            ++items;
            withIcon += item.image != nullptr ? 1 : 0;
            kindText += (item.text.startsWith ("Not converted: ") || item.text.startsWith ("Approximated: ") || item.text.startsWith ("Missing file: ")) ? 1 : 0;
            actions.push_back ({ headers[headers.size() - 1], item.action });
        }
        const auto dot = juce::String::fromUTF8 (" \xc2\xb7 ");
        const juce::StringArray expectedHeaders { "S1", "SY", "Delay" + dot + "MASTER, SPACE", "Impulse" + dot + "MASTER, SPACE", "General" };
        bool actionsOk = true;
        for (const auto& [header, action] : actions)
        {
            view = {};
            view.clickTab (View::Tab::global);
            if (header == "General")
            {
                actionsOk = actionsOk && action == nullptr;
                continue;
            }
            actionsOk = actionsOk && action != nullptr;
            if (action != nullptr)
                action();
            if (header == "S1")      actionsOk = actionsOk && view.isSelected (0) && ! view.isGlobal();
            else if (header == "SY") actionsOk = actionsOk && view.isSelected (synthChannel);
            else                     actionsOk = actionsOk && view.isMaster();
        }
        // A note does not change between EDIT and FX when its channel is open already.
        view = {};
        clickWithMouse (*findById (*editor, "channel-S1"), left);
        clickButton (*editor, "page-fx");
        for (const auto& [header, action] : actions)
            if (header == "S1" && action != nullptr)
                action();
        actionsOk = actionsOk && view.isSelected (0) && view.page == View::Page::fx;
        check (opened == 1 && headers == expectedHeaders && items == (int) p->getLastImportNoteRecords().size() && withIcon == items && kindText == items && actionsOk,
               "import list: sorted by channel (" + headers.joinIntoString (", ") + "), each note with symbol and kind; "
               "a click opens the channel or MASTER, general notes have no action");
        view = {};
        refresh();
        check (writeScreenshot (*editor, outDir.getChildFile ("step7_status.png")), "import status screenshot");
    }

    //--- Channel bar: the same symbols in the strip and in EDIT; the menu loads and removes
    {
        bool same = true, noOldText = true;
        std::function<void (juce::Component&)> walk = [&] (juce::Component& c)
        {
            if (auto* b = dynamic_cast<juce::TextButton*> (&c))
                for (const auto* old : { "MENU", "...", "<", ">", "RND", "LOAD", "EXPORT" })
                    noOldText = noOldText && b->getButtonText() != old;
            for (auto* child : c.getChildren())
                walk (*child);
        };
        walk (*editor);
        for (int ch = 0; ch < numSampleLayers; ++ch)
        {
            const auto n = ds::ui::channelShortName (ch);
            auto* page = findById (*editor, "edit-" + n);
            for (const auto& [stripId, pageId] : std::vector<std::pair<juce::String, juce::String>> {
                     { "channel-menu-", "sample-menu" }, { "channel-previous-", "sample-previous" }, { "channel-next-", "sample-next" }, { "channel-random-", "sample-random" } })
            {
                auto* a = dynamic_cast<ds::ui::IconButton*> (findById (*editor, stripId + n));
                auto* b = page != nullptr ? dynamic_cast<ds::ui::IconButton*> (findById (*page, pageId)) : nullptr;
                same = same && a != nullptr && b != nullptr && a->getTooltip() == b->getTooltip() && a->getTooltip().isNotEmpty()
                       && a->getTitle().startsWith (n) && b->getTitle().startsWith (n);
            }
        }
        check (same && noOldText && findById (*editor, "channel-menu-SY") == nullptr,
               "channel bar: menu, previous, next and dice with the same symbols, tooltips and names in the strip and in EDIT; SY has none; no old text buttons");

        auto* strip = dynamic_cast<ds::ui::ChannelStrip*> (findById (*editor, "channel-S2")->getParentComponent());
        juce::PopupMenu shown;
        juce::File answer = otherSample;
        int asked = 0;
        strip->showMenu = [&] (juce::PopupMenu m) { shown = m; };
        strip->askForSample = [&] (std::function<void (const juce::File&)> callback) { ++asked; callback (answer); };
        p->clearLayer (1);
        view = {};
        clickWithMouse (*findById (*editor, "channel-S2"), left);
        clickButton (*findById (*editor, "edit-S2"), "sample-menu");       // EDIT of S2 opens the same menu
        for (juce::PopupMenu::MenuItemIterator it (shown); it.next();)
            if (it.getItem().text == "Load Sample..." && it.getItem().action != nullptr)
                it.getItem().action();
        const bool loaded = asked == 1 && p->getLayerSample (1) != nullptr && p->getLayerSample (1)->file == otherSample
                            && p->getLayerSample (0) == nullptr && p->getLayerSample (2) == nullptr;
        answer = juce::File();
        clickButton (*editor, "channel-menu-S2");
        for (juce::PopupMenu::MenuItemIterator it (shown); it.next();)
            if (it.getItem().text == "Load Sample..." && it.getItem().action != nullptr)
                it.getItem().action();
        check (loaded && asked == 2 && p->getLayerSample (1) != nullptr && p->getLayerSample (1)->file == otherSample,
               "channel menu: 'Load Sample...' loads into the right channel, also from EDIT; cancel keeps the sample");
    }

    //--- Preset menu
    {
        juce::PopupMenu shown;
        int saves = 0, exports = 0;
        own->showPresetMenu = [&] (juce::PopupMenu m) { shown = m; };
        own->saveAction = [&] { ++saves; };
        own->exportAction = [&] { ++exports; };
        clickButton (*editor, "preset-menu");
        juce::StringArray items;
        for (juce::PopupMenu::MenuItemIterator it (shown); it.next();)
            if (! it.getItem().isSeparator)
            {
                items.add (it.getItem().text);
                if (it.getItem().action != nullptr)
                    it.getItem().action();
            }
        const bool panel = view.right == View::RightPanel::presets;
        clickButton (*editor, "master-export");
        check (items == juce::StringArray { "Save Preset...", "Export WAV...", "Show Preset List" } && saves == 1 && exports == 2 && panel,
               "preset menu: Save Preset..., Export WAV..., Show Preset List; MASTER exports the same way; no random preset");
        // The functions refer to variables of this block: remove them before the block ends.
        own->showPresetMenu = [] (juce::PopupMenu) {};
        own->saveAction = [] {};
        own->exportAction = [] {};
    }

    //--- A click on the scope plays the sound, like PLAY
    {
        auto peakAfter = [&] { const auto b = renderNotes (*p, 44100.0, 512, 0.3, {}); return b.getMagnitude (0, b.getNumSamples()); };
        p->loadSampleIntoLayer (0, sample);
        peakAfter();                                       // let earlier hits end
        const float silent = peakAfter();
        auto* scope = findById (*editor, "scope");
        clickWithMouse (*scope, right);
        const float afterRight = peakAfter();
        clickWithMouse (*scope, left);
        const float afterLeft = peakAfter();
        check (silent < 1.0e-4f && afterRight < 1.0e-4f && afterLeft > 0.05f && scope->getMouseCursor() == juce::MouseCursor::PointingHandCursor
                   && dynamic_cast<juce::TooltipClient*> (scope) != nullptr && dynamic_cast<juce::TooltipClient*> (scope)->getTooltip().isNotEmpty(),
               "scope: a left click plays the sound (peak " + juce::String (afterLeft, 3) + "), a right click does not; hand cursor and tooltip");
    }

    //--- Help page
    {
        auto* help = findById (*editor, "help-page");
        auto* text = dynamic_cast<juce::TextEditor*> (findById (*editor, "help-text"));
        clickButton (*editor, "help-button");
        bool contentOk = text != nullptr;
        for (const auto* word : { "Coming from Stacker", "MASTER", "SPACE", "HUMANIZE", "SIMPLE", "SHAPE", "OFF", "SWITCHES ITS UNIT ON",
                                  "STACKER IMPORT", "NOT THERE YET", "approximation" })
            contentOk = contentOk && (juce::String (word) == "Coming from Stacker" ? true : text->getText().contains (word));
        auto& root = rootOf (*editor);
        const bool open = help != nullptr && visible ("help-page") && help->getBounds() == root.getLocalBounds()
                          && root.getIndexOfChildComponent (help) == root.getNumChildComponents() - 1;
        const bool shot = writeScreenshot (*editor, outDir.getChildFile ("step7_help.png"));
        clickButton (*editor, "help-close");
        const bool closed = ! visible ("help-page");
        clickButton (*editor, "help-button");
        help->keyPressed (juce::KeyPress (juce::KeyPress::escapeKey));
        check (open && contentOk && shot && closed && ! visible ("help-page"), "help: '?' opens 'Coming from Stacker' over the window with all topics; Close and Esc close it");
    }

    //--- Tooltips of the controls name the function and the current value
    {
        auto tipOf = [&] (const juce::String& id)
        {
            auto* c = findById (*editor, id);
            if (c == nullptr)
                return juce::String();
            if (auto* t = dynamic_cast<juce::TooltipClient*> (c))
                return t->getTooltip();
            for (auto* child : c->getChildren())
                if (auto* t = dynamic_cast<juce::TooltipClient*> (child))
                    return t->getTooltip();
            return juce::String();
        };
        setParam (*p, ids::fxDrive, 0.25f);
        const auto driveA = tipOf ("ctl-" + ids::fxDrive);
        setParam (*p, ids::fxDrive, 0.5f);
        const auto driveB = tipOf ("ctl-" + ids::fxDrive);
        setParam (*p, channelId (0, ids::lowCut), 200.0f);
        const auto low = tipOf ("ctl-" + channelId (0, ids::lowCut));
        const auto fader = tipOf ("ctl-" + channelId (0, ids::gain));
        const auto master = tipOf ("ctl-" + ids::outGain);
        const auto humanize = tipOf ("ctl-" + ids::scTime);
        check (driveA == "Drive: 0.25" && driveB == "Drive: 0.50" && low.startsWith ("Low cut: ") && low.contains ("200")
                   && fader.startsWith ("S1 level: ") && master.startsWith ("Master level: ") && humanize.startsWith ("Time: ") && humanize.contains ("HUMANIZE: variation per hit"),
               "tooltips: function and current value ('" + driveB + "', '" + low + "', '" + fader + "')");
    }
}

// Look, logo, sizes and scaling (stage A, step 8)
void testLookAndScale (const juce::File& outDir, const juce::File& sample)
{
    namespace theme = ds::theme;
    using View = EditorViewState;
    const juce::ModifierKeys left (juce::ModifierKeys::leftButtonModifier);

    //--- Contrast of the theme (WCAG): text 4.5:1 on all surfaces that carry text
    {
        juce::StringArray low;
        auto need = [&] (const char* what, juce::Colour fg, juce::Colour bg)
        {
            if (theme::contrast (fg, bg) < 4.5f)
                low.add (juce::String (what) + " " + juce::String (theme::contrast (fg, bg), 2));
        };
        for (const auto& [name, bg] : std::vector<std::pair<const char*, juce::Colour>> {
                 { "background", theme::background }, { "panel", theme::panel }, { "section", theme::section }, { "control", theme::control } })
        {
            need ((juce::String ("text on ") + name).toRawUTF8(), theme::text, bg);
            need ((juce::String ("dim on ") + name).toRawUTF8(), theme::dimText, bg);
            need ((juce::String ("accent on ") + name).toRawUTF8(), theme::accent, bg);
        }
        for (int ch = 0; ch < numChannels; ++ch)
        {
            for (const auto& bg : { theme::background, theme::panel, theme::section })
                need (("channel " + ds::ui::channelShortName (ch)).toRawUTF8(), theme::channel (ch), bg);
            need (("dark text on channel " + ds::ui::channelShortName (ch)).toRawUTF8(), theme::darkText, theme::channel (ch));
        }
        need ("dark text on accent", theme::darkText, theme::accent);
        need ("dark text on text (selected tab)", theme::darkText, theme::text);
        check (low.isEmpty() && juce::exactlyEqual (theme::font (8.0f).getHeight(), theme::minTextSize),
               "theme: text, dim text, accent and channel colours reach 4.5:1 where they are used; fonts are at least 11"
                   + (low.isEmpty() ? juce::String() : ": " + low.joinIntoString (", ")));
    }

    auto p = std::make_unique<DrumStaplerProcessor>();
    p->setPlayConfigDetails (0, 2, 44100.0, 512);
    p->prepareToPlay (44100.0, 512);
    p->loadSampleIntoLayer (0, sample);
    std::unique_ptr<juce::AudioProcessorEditor> editor (p->createEditor());
    auto* own = dynamic_cast<DrumStaplerEditor*> (editor.get());
    auto& view = p->getEditorViewState();
    auto& root = rootOf (*editor);
    if (own == nullptr)
        return;

    //--- Logo
    {
        const auto* logo = own->getLogo();
        const auto bounds = logo != nullptr ? logo->getDrawableBounds() : juce::Rectangle<float>();
        check (logo != nullptr && ! bounds.isEmpty() && std::abs (bounds.getWidth() / bounds.getHeight() / (585.0f / 78.0f) - 1.0f) < 0.02f,
               "logo: the embedded SVG loads (" + bounds.toString() + "), with the aspect ratio of the file");
    }

    //--- Sizes at 100 %: clickable parts at least 24 x 24, text at least 11 px, focus outline
    {
        struct Case { int channel; const char* tab; const char* page; const char* panel; };
        juce::StringArray small, smallText, noOutline;
        int parts = 0;
        std::function<void (juce::Component&)> walk = [&] (juce::Component& c)
        {
            if (! c.isVisible() || dynamic_cast<juce::ScrollBar*> (&c) != nullptr)
                return;
            const bool clickable = dynamic_cast<juce::Button*> (&c) != nullptr || dynamic_cast<juce::ComboBox*> (&c) != nullptr
                                   || dynamic_cast<juce::Slider*> (&c) != nullptr;
            if (clickable && c.getParentComponent() != nullptr && dynamic_cast<juce::Slider*> (c.getParentComponent()) == nullptr)
            {
                ++parts;
                if (c.getWidth() < theme::minClickSize || c.getHeight() < theme::minClickSize)
                    small.addIfNotAlreadyThere (c.getComponentID().isNotEmpty() ? c.getComponentID() + " " + c.getBounds().toString()
                                                                                : c.getTitle() + " " + c.getBounds().toString());
                if (c.getWantsKeyboardFocus() && ! c.hasFocusOutline())
                    noOutline.addIfNotAlreadyThere (c.getComponentID().isNotEmpty() ? c.getComponentID() : c.getTitle());
            }
            if (auto* l = dynamic_cast<juce::Label*> (&c))
                if (l->getText().isNotEmpty() && l->getFont().getHeight() < theme::minTextSize - 0.01f)
                    smallText.addIfNotAlreadyThere (l->getText() + " " + juce::String (l->getFont().getHeight(), 1));
            if (auto* b = dynamic_cast<juce::TextButton*> (&c))
                if (b->getLookAndFeel().getTextButtonFont (*b, b->getHeight()).getHeight() < theme::minTextSize - 0.01f)
                    smallText.addIfNotAlreadyThere (b->getButtonText());
            if (dynamic_cast<juce::Slider*> (&c) != nullptr || dynamic_cast<juce::ComboBox*> (&c) != nullptr)
                return;            // their own parts (text box, arrows) belong to them
            for (auto* child : c.getChildren())
                walk (*child);
        };
        for (const auto& cs : { Case { 0, "tab-amp", "page-edit", "right-presets" }, Case { 0, "tab-pitch", "page-fx", "right-assignments" },
                                Case { 3, "tab-amp", "page-edit", "right-assignments" }, Case { 3, "tab-pitch", "page-fx", "right-presets" },
                                Case { View::master, "tab-scatter", "page-edit", "right-presets" }, Case { 1, "tab-global", "page-edit", "right-presets" } })
        {
            view = {};
            clickWithMouse (*findById (*editor, "channel-" + ds::ui::channelShortName (cs.channel)), left);
            clickButton (*editor, cs.tab);
            clickButton (*editor, cs.page);
            clickButton (*editor, cs.panel);
            walk (root);
        }
        check (small.isEmpty() && parts > 150, "sizes: " + juce::String (parts) + " clickable parts in six views are at least 24 x 24"
                                                   + (small.isEmpty() ? juce::String() : ": " + small.joinIntoString (", ")));
        check (smallText.isEmpty(), "sizes: all labels and buttons use text of at least 11 px" + (smallText.isEmpty() ? juce::String() : ": " + smallText.joinIntoString (", ")));
        check (noOutline.isEmpty(), "focus: every part that takes the keyboard focus shows an outline" + (noOutline.isEmpty() ? juce::String() : ": " + noOutline.joinIntoString (", ")));
    }

    //--- The selected channel can be seen in grey scale (not only by colour)
    {
        view = {};
        clickWithMouse (*findById (*editor, "channel-S2"), left);
        const auto image = editor->createComponentSnapshot (editor->getLocalBounds(), true, 1.0f);
        auto meanGrey = [&] (const juce::String& id)
        {
            auto* c = findById (*editor, id);
            const auto r = editor->getLocalArea (c, c->getLocalBounds()).reduced (2);
            double sum = 0.0;
            int n = 0;
            for (int y = r.getY(); y < r.getBottom(); ++y)
                for (int x = r.getX(); x < r.getRight(); ++x)
                {
                    sum += image.getPixelAt (x, y).getPerceivedBrightness();
                    ++n;
                }
            return n > 0 ? sum / n : 0.0;
        };
        const double selected = meanGrey ("channel-S2"), other = meanGrey ("channel-S1");
        check (selected - other > 0.25, "grey scale: the selected channel name is clearly brighter (" + juce::String (selected, 2) + " against "
                                            + juce::String (other, 2) + ")");
    }

    //--- Shift + drag: five times finer, and no jump when Shift is released during the drag
    {
        view = {};
        clickWithMouse (*findById (*editor, "channel-MASTER"), left);
        juce::Slider* drive = nullptr;
        std::function<void (juce::Component&)> find = [&] (juce::Component& c)
        {
            if (auto* sl = dynamic_cast<juce::Slider*> (&c); sl != nullptr && drive == nullptr)
                drive = sl;
            for (auto* child : c.getChildren())
                find (*child);
        };
        find (*findById (*editor, "ctl-" + ids::fxDrive));
        auto drag = [&] (juce::ModifierKeys firstHalf, juce::ModifierKeys secondHalf)
        {
            setParam (*p, ids::fxDrive, 0.2f);
            const double start = drive->getValue();
            const auto now = juce::Time::getCurrentTime();
            auto event = [&] (juce::ModifierKeys mods, juce::Point<float> pos, int clicks)
            {
                return juce::MouseEvent (juce::Desktop::getInstance().getMainMouseSource(), pos, mods, juce::MouseInputSource::defaultPressure,
                                         juce::MouseInputSource::defaultOrientation, juce::MouseInputSource::defaultRotation,
                                         juce::MouseInputSource::defaultTiltX, juce::MouseInputSource::defaultTiltY, drive, drive, now,
                                         drive->getLocalBounds().getCentre().toFloat(), now, clicks, pos != drive->getLocalBounds().getCentre().toFloat());
            };
            const auto c = drive->getLocalBounds().getCentre().toFloat();
            drive->mouseDown (event (firstHalf, c, 1));
            for (int i = 1; i <= 60; ++i)
                drive->mouseDrag (event (i <= 30 ? firstHalf : secondHalf, c.translated (0.0f, (float) -i), 1));
            drive->mouseUp (event (secondHalf, c.translated (0.0f, -60.0f), 1));
            return drive->getValue() - start;
        };
        const juce::ModifierKeys shift (juce::ModifierKeys::leftButtonModifier | juce::ModifierKeys::shiftModifier);
        const double normal = drag (left, left), fine = drag (shift, shift), released = drag (shift, left);
        check (drive != nullptr && normal > 0.15 && fine > 0.0 && std::abs (fine * ds::ui::UnitSlider::fineFactor - normal) < 0.03
                   && std::abs (released - fine) < 0.011,
               "Shift + drag: 60 px move Drive by " + juce::String (fine, 3) + " instead of " + juce::String (normal, 3)
                   + "; releasing Shift during the drag does not jump (" + juce::String (released, 3) + ")");
    }

    //--- Scaling 75 to 200 %: one root, sharp logo, nothing cut off, the size stays only in memory
    {
        juce::PopupMenu shown;
        own->showGearMenu = [&] (juce::PopupMenu m) { shown = m; };
        auto choose = [&] (const juce::String& text)
        {
            clickButton (*editor, "gear");
            for (juce::PopupMenu::MenuItemIterator it (shown); it.next();)
                if (it.getItem().text == text && it.getItem().action != nullptr)
                    it.getItem().action();
        };
        bool scaled = true;
        for (const int percent : { 75, 100, 125, 150, 200 })
        {
            choose (juce::String (percent) + " %");
            const float scale = (float) percent / 100.0f;
            const auto area = editor->getLocalArea (&root, root.getLocalBounds());
            scaled = scaled && editor->getWidth() == juce::roundToInt (1200 * scale) && editor->getHeight() == juce::roundToInt (800 * scale)
                     && root.getWidth() == 1200 && root.getHeight() == 800 && area == editor->getLocalBounds()
                     && std::abs (view.scale - scale) < 0.001f;
            if (percent == 75 || percent == 100 || percent == 200)
            {
                view = {};
                view.scale = scale;
                clickWithMouse (*findById (*editor, "channel-S1"), left);
                scaled = scaled && writeScreenshot (*editor, outDir.getChildFile ("step8_" + juce::String (percent) + ".png"));
            }
        }
        auto* constrainer = editor->getConstrainer();
        const bool limits = constrainer != nullptr && constrainer->getMinimumWidth() == 900 && constrainer->getMaximumWidth() == 2400
                            && std::abs (constrainer->getFixedAspectRatio() - 1.5) < 0.001 && editor->isResizable();
        own->setScale (5.0f);
        const bool clamped = editor->getWidth() == 2400;
        own->setScale (1.5f);
        editor.reset();
        editor.reset (p->createEditor());
        const bool kept = editor->getWidth() == 1800;
        DrumStaplerProcessor fresh;
        std::unique_ptr<juce::AudioProcessorEditor> freshEditor (fresh.createEditor());
        check (scaled && limits && clamped && kept && freshEditor->getWidth() == 1200,
               "scaling: 75 to 200 % from the gear menu scale one root of 1200 x 800; limits and aspect ratio for resizing; "
               "the size stays while the plugin is open, a new plugin starts with 100 %");
        p->getEditorViewState().scale = 1.0f;
    }
}

// Screenshots for the end of stage A (step 9): every view with synthetic content.
void testFinalScreenshots (const juce::File& outDir, const juce::File& sample, const juce::File& otherSample)
{
    using View = EditorViewState;
    const juce::ModifierKeys left (juce::ModifierKeys::leftButtonModifier);
    const auto folder = outDir.getChildFile ("final");
    folder.createDirectory();

    auto p = std::make_unique<DrumStaplerProcessor>();
    p->setPlayConfigDetails (0, 2, 44100.0, 512);
    p->prepareToPlay (44100.0, 512);

    // A synthetic Stacker preset gives an import status with notes; afterwards the test sets its own content.
    const auto sk = folder.getChildFile ("Final Import.sk");
    sk.replaceWithText (R"(<?xml version="1.0" encoding="UTF-8"?>
<Stacker SampleLayerPath1="C:\Nowhere\Missing Kick 01.wav" MixerFader1="0.76" SynthActive="1" SynthWaveform="0.3"
  MixerFader4="0.76" GlobalGate="1" MixerSendA4="0.5" MixerFader5="0.76" EQSwitch5="1"/>
)");
    const bool imported = p->loadPresetFile (sk);
    p->loadSampleIntoLayer (0, sample);
    p->loadSampleIntoLayer (1, otherSample);
    p->loadSampleIntoLayer (2, sample);
    p->setMacroName (0, "PUNCH");
    p->setMacroName (1, "BODY");
    ModSlots slots;
    slots.add ({ 0, 0, ModTarget::tune, 0.25f, false });
    slots.add ({ 0, 3, ModTarget::clipMix, 0.5f, false });
    slots.add ({ 1, 1, ModTarget::highCut, -0.4f, true });
    p->setModSlots (slots);

    EnvelopeSet envelopes;
    auto shape = [] (EnvelopeMode mode)
    {
        LayerEnvelope e;
        e.mode = mode;
        e.lengthMs = 800.0f;
        e.shape.numPoints = 4;
        e.shape.level = { 1.0f, 0.55f, 0.3f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f };
        e.shape.pos   = { 0.0f, 0.15f, 0.45f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f };
        e.shape.curve = { 0.3f, 0.6f, 0.7f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f };
        return e;
    };
    envelopes.amp[0].mode = EnvelopeMode::simple;
    envelopes.amp[1] = shape (EnvelopeMode::shape);
    envelopes.amp[2].mode = EnvelopeMode::off;
    envelopes.pitch[0].mode = EnvelopeMode::off;
    envelopes.pitch[1] = shape (EnvelopeMode::shape);
    envelopes.pitch[1].shape.level = { 6.0f, 0.0f, -3.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f };
    envelopes.pitch[3].mode = EnvelopeMode::simple;
    p->setEnvelopes (envelopes);
    setParam (*p, ids::fxLow, 2.0f);                 // so that FX ACTIVE is visible on MASTER
    p->dispatchPendingMessages();

    std::unique_ptr<juce::AudioProcessorEditor> editor (p->createEditor());
    auto& view = p->getEditorViewState();
    struct Shot { const char* name; int channel; const char* tab; const char* page; const char* panel; };
    const std::vector<Shot> shots {
        { "final_s1_edit",         0, "tab-amp",     "page-edit", "right-presets" },
        { "final_s1_fx",           0, "tab-amp",     "page-fx",   "right-assignments" },
        { "final_sy_edit",         3, "tab-amp",     "page-edit", "right-assignments" },
        { "final_sy_fx",           3, "tab-pitch",   "page-fx",   "right-assignments" },
        { "final_amp_simple_s1",   0, "tab-amp",     "page-edit", "right-assignments" },
        { "final_amp_shape_s2",    1, "tab-amp",     "page-edit", "right-assignments" },
        { "final_amp_off_s3",      2, "tab-amp",     "page-edit", "right-assignments" },
        { "final_pitch_off_s1",    0, "tab-pitch",   "page-edit", "right-assignments" },
        { "final_pitch_shape_s2",  1, "tab-pitch",   "page-edit", "right-assignments" },
        { "final_pitch_simple_sy", 3, "tab-pitch",   "page-edit", "right-assignments" },
        { "final_master",          View::master, "tab-scatter", "page-edit", "right-assignments" },
        { "final_scatter",         0, "tab-scatter", "page-edit", "right-assignments" },
        { "final_global",          0, "tab-global",  "page-edit", "right-presets" },
        { "final_assignments",     1, "tab-amp",     "page-fx",   "right-assignments" },
        { "final_presets",         0, "tab-amp",     "page-edit", "right-presets" } };
    bool ok = imported && p->hasImportStatus();
    for (const auto& shot : shots)
    {
        view = {};
        view.selected = view.lastSound = shot.channel == 0 ? 1 : 0;
        clickWithMouse (*findById (*editor, "channel-" + ds::ui::channelShortName (shot.channel)), left);
        clickButton (*editor, shot.tab);
        clickButton (*editor, shot.page);
        clickButton (*editor, shot.panel);
        p->dispatchPendingMessages();
        ok = ok && writeScreenshot (*editor, folder.getChildFile (juce::String (shot.name) + ".png"));
    }
    clickButton (*editor, "help-button");
    ok = ok && writeScreenshot (*editor, folder.getChildFile ("final_help.png"));
    check (ok, "final screenshots: " + juce::String ((int) shots.size() + 1) + " views with synthetic content, import status visible");
}

// Screenshots for the documentation (docs/screenshots): one image per main view with fixed names and synthetic
// content only (test tones, an example import with a missing file). Run with --docs-screenshots <folder>.
int writeDocsScreenshots (const juce::File& folder)
{
    using View = EditorViewState;
    const juce::ModifierKeys left (juce::ModifierKeys::leftButtonModifier);
    folder.createDirectory();
    const auto work = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("DrumStaplerDocs");
    work.createDirectory();
    const auto kick  = writeTestSample (work, "Kick.wav", 60.0f, 0.15f, false);
    const auto snare = writeTestSample (work, "Snare.wav", 200.0f, 0.08f, true);

    auto p = std::make_unique<DrumStaplerProcessor>();
    p->setPlayConfigDetails (0, 2, 44100.0, 512);
    p->prepareToPlay (44100.0, 512);

    // An example import (not a Stacker preset): the status line shows a note for the missing sample.
    const auto sk = work.getChildFile ("Example Import.sk");
    sk.replaceWithText (R"(<?xml version="1.0" encoding="UTF-8"?>
<Stacker SampleLayerPath1="C:\Nowhere\Missing Kick.wav" MixerFader1="0.76" SynthActive="1" SynthWaveform="0.3"
  MixerFader4="0.76" SynthNoiseActive="1" SynthNoiseAmp="0.4" MixerSendA4="0.5" MixerFader5="0.76" EQSwitch5="1"/>
)");
    bool ok = p->loadPresetFile (sk);
    p->loadSampleIntoLayer (0, kick);
    p->loadSampleIntoLayer (1, snare);
    p->loadSampleIntoLayer (2, kick);
    p->setMacroName (0, "PUNCH");
    p->setMacroName (1, "BODY");
    p->setMacroName (2, "SPACE");
    ModSlots slots;
    slots.add ({ 0, 0, ModTarget::tune, 0.25f, false });
    slots.add ({ 0, 3, ModTarget::clipMix, 0.5f, false });
    slots.add ({ 1, 1, ModTarget::highCut, -0.4f, true });
    slots.add ({ 1, 0, ModTarget::flangerDepth, 0.3f, false });
    slots.add ({ 2, delayModChannel, ModTarget::delayTime, 0.5f, false });
    slots.add ({ 0, 2, ModTarget::highCut, 0.6f, false, 0 });     // Mod Env 1
    p->setModSlots (slots);

    EnvelopeSet envelopes;
    envelopes.mod[0].mode = EnvelopeMode::shape;
    envelopes.mod[0].division = 6;
    envelopes.mod[0].shape.numPoints = 3;
    envelopes.mod[0].shape.level = { 0.0f, 1.0f, 0.4f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f };
    envelopes.mod[0].shape.pos   = { 0.0f, 0.2f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f };
    envelopes.mod[0].shape.curve = { 0.3f, 0.7f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f };
    LayerEnvelope shaped;
    shaped.mode = EnvelopeMode::shape;
    shaped.lengthMs = 800.0f;
    shaped.shape.numPoints = 4;
    shaped.shape.level = { 1.0f, 0.55f, 0.3f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f };
    shaped.shape.pos   = { 0.0f, 0.15f, 0.45f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f };
    shaped.shape.curve = { 0.3f, 0.6f, 0.7f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f };
    envelopes.amp[0].mode = EnvelopeMode::simple;
    envelopes.amp[1] = shaped;
    envelopes.pitch[1] = shaped;
    envelopes.pitch[1].shape.level = { 6.0f, 0.0f, -3.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f };
    envelopes.pitch[3].mode = EnvelopeMode::simple;
    envelopes.noise.mode = EnvelopeMode::shape;
    envelopes.noise.shape.curve[0] = 0.3f;
    envelopes.pump[1].mode = EnvelopeMode::shape;
    envelopes.pump[1].division = 5;
    envelopes.pump[1].shape.numPoints = 2;
    envelopes.pump[1].shape.level = { 0.1f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f };
    envelopes.pump[1].shape.pos   = { 0.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f };
    envelopes.pump[1].shape.curve = { 0.25f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f };
    p->setEnvelopes (envelopes);
    setParam (*p, returnId (0, ids::eq1Freq), 3000.0f);
    setParam (*p, returnId (0, ids::eq1Gain), 4.0f);
    setParam (*p, returnId (1, ids::filterOn), 1.0f);
    setParam (*p, returnId (1, ids::lowCut), 300.0f);
    setParam (*p, returnId (1, ids::highCut), 8000.0f);
    setParam (*p, returnId (1, ids::pumpDepth), 0.8f);
    setParam (*p, returnId (1, ids::pumpLoop), 1.0f);
    setParam (*p, channelId (0, ids::flOn), 1.0f);
    setParam (*p, channelId (0, ids::flDepth), 0.4f);
    setParam (*p, channelId (0, ids::flMix), 0.5f);
    setParam (*p, channelId (0, ids::msOn), 1.0f);
    setParam (*p, channelId (0, ids::msMix), 0.3f);
    setParam (*p, ids::fxLow, 2.0f);
    setParam (*p, ids::pDelayMix, 0.3f);
    p->dispatchPendingMessages();

    std::unique_ptr<juce::AudioProcessorEditor> editor (p->createEditor());
    auto& view = p->getEditorViewState();
    struct Shot { const char* name; int channel; const char* tab; const char* page; const char* panel; };
    const std::vector<Shot> shots {
        { "s1-edit",        0, "tab-amp",     "page-edit", "right-presets" },
        { "s1-fx",          0, "tab-amp",     "page-fx",   "right-assignments" },
        { "s1-mod",         0, "tab-amp",     "page-mod",  "right-assignments" },
        { "s2-amp-shape",   1, "tab-amp",     "page-edit", "right-assignments" },
        { "s2-pitch-shape", 1, "tab-pitch",   "page-edit", "right-assignments" },
        { "synth-edit",     3, "tab-amp",     "page-edit", "right-assignments" },
        { "synth-noise",    3, "tab-noise",   "page-edit", "right-assignments" },
        { "mod-env",        2, "tab-modenv",  "page-edit", "right-assignments" },
        { "master",         View::master, "tab-scatter", "page-edit", "right-assignments" },
        { "master-returns", View::master, "tab-scatter", "page-fx",   "right-assignments" },
        { "scatter",        0, "tab-scatter", "page-edit", "right-assignments" },
        { "assignment-edit", 2, "tab-modenv", "page-edit", "right-assignments" },
        { "global",         0, "tab-global",  "page-edit", "right-presets" } };
    for (const auto& shot : shots)
    {
        view = {};
        view.selected = view.lastSound = shot.channel == 0 ? 1 : 0;
        clickWithMouse (*findById (*editor, "channel-" + ds::ui::channelShortName (shot.channel)), left);
        clickButton (*editor, shot.tab);
        clickButton (*editor, shot.page);
        clickButton (*editor, shot.panel);
        if (juce::String (shot.name) == "master-returns")
            clickButton (*editor, "returns-pump-room");     // the pump envelope in MOD ENV
        if (juce::String (shot.name) == "assignment-edit")
            clickButton (*editor, "assignment-row-6");      // the editor of the Mod Env 1 slot
        p->dispatchPendingMessages();
        const auto file = folder.getChildFile (juce::String (shot.name) + ".png");
        ok = ok && writeScreenshot (*editor, file);
        std::cout << (ok ? "wrote " : "FAILED ") << file.getFullPathName() << std::endl;
        clickButton (*editor, "assignment-back");
    }
    clickButton (*editor, "help-button");
    ok = ok && writeScreenshot (*editor, folder.getChildFile ("help.png"));
    editor.reset();
    work.deleteRecursively();
    return ok ? 0 : 1;
}

// Calibration, step 1: the measured conversions of the import. The expected values are copied from
// KALIBRIERUNG-AUFTRAG-MAC.md (tolerance 0.1 %, dB values 0.01 dB); they do not come from the code.
void testCalibrationImport (const juce::File& outDir)
{
    namespace sc = ds::stacker;
    auto near = [] (double got, double want, bool db)
    {
        return db ? std::abs (got - want) <= 0.01 : std::abs (got - want) <= std::abs (want) * 0.001 + 1.0e-6;
    };
    juce::StringArray wrong;
    auto expect = [&] (const char* what, double x, double got, double want, bool db = false)
    {
        if (! near (got, want, db))
            wrong.add (juce::String (what) + " (" + juce::String (x, 6) + ") = " + juce::String (got, 4) + " instead of " + juce::String (want, 4));
    };
    for (const auto& [u, k, want] : std::vector<std::tuple<double, double, double>> { { 0.25, 6, 0.008652 }, { 0.5, 6, 0.047426 }, { 0.5, 4, 0.119203 }, { 0.5, -4, 0.880797 } })
        if (std::abs (ds::expShape (u, k) - want) > 2.0e-6)
            wrong.add ("S(" + juce::String (u) + ", " + juce::String (k) + ") = " + juce::String (ds::expShape (u, k), 6));
    for (const auto& [x, want] : std::vector<std::pair<float, double>> { { 0.0f, 20.0 }, { 0.25f, 192.86 }, { 0.5f, 967.57 }, { 0.75f, 4439.57 }, { 1.0f, 20000.0 } })
        expect ("filterFrequencyHz", x, sc::filterFrequencyHz (x), want);
    for (const auto& [x, want] : std::vector<std::pair<float, double>> { { 0.0f, 20.0 }, { 0.25f, 210.16 }, { 0.5f, 1062.42 }, { 0.75f, 4881.97 }, { 1.0f, 22000.0 } })
        expect ("eqFrequencyHz", x, sc::eqFrequencyHz (x), want);
    for (const auto& [x, want] : std::vector<std::pair<float, double>> { { 0.0f, 0.7071 }, { 0.25f, 1.1336 }, { 0.5f, 3.0449 }, { 0.75f, 11.611 }, { 1.0f, 50.0 } })
        expect ("filterResonanceQ", x, sc::filterResonanceQ (x), want);
    for (const auto& [x, want] : std::vector<std::pair<float, double>> { { 0.0f, -60.0 }, { 0.04f, -60.0 }, { 0.25f, -32.5 }, { 0.5f, -11.667 }, { 0.687f, -3.042 }, { 0.76f, 0.0 }, { 1.0f, 10.0 } })
        expect ("channelFaderDb", x, sc::channelFaderDb (x), want, true);
    for (const auto& [x, want] : std::vector<std::pair<float, double>> { { 0.25f, -29.881 }, { 0.5f, -18.474 }, { 0.76f, -8.604 }, { 1.0f, 0.0 } })
        expect ("masterFaderDb", x, sc::masterFaderDb (x), want, true);
    for (const auto& [x, want] : std::vector<std::pair<float, double>> { { 0.0f, 10.0 }, { 0.25f, 33.14 }, { 0.378664f, 60.0 }, { 0.5f, 104.4 }, { 1.0f, 1000.0 } })
        expect ("scatterRangeMs", x, sc::scatterRangeMs (x), want);
    for (const auto& [x, want] : std::vector<std::pair<float, int>> { { 0.4f, 0 }, { 0.5f, 1 }, { 0.6f, 2 }, { 0.7f, 3 }, { 0.0f, -1 }, { 1.0f / 6.0f, -1 },
                                                                    { 1.0f / 3.0f, -1 }, { 0.8f, -1 }, { 0.9f, -1 }, { 1.0f, -1 } })
        if (sc::modMacroIndex (x) != want)
            wrong.add ("modMacroIndex (" + juce::String (x, 4) + ") = " + juce::String (sc::modMacroIndex (x)));
    // Macros on EQ gain (step 9), values of ERGEBNIS-OFFEN-1 and -2: base value, sum of depth x source -> dB.
    for (const auto& [baseX, shift, want] : std::vector<std::tuple<float, float, double>> {
             { 0.5f, 0.5f, 10.881 }, { 0.5f, 0.25f, 7.044 }, { 0.5f, 0.125f, 4.217 }, { 0.5f, 1.0f, 15.563 }, { 0.5f, -0.5f, -4.682 },
             { 0.25f, 0.5f, 0.0 }, { 0.75f, 0.5f, 15.563 }, { 0.5f, -1.0f + 0.5f, -4.682 }, { 0.75f, 1.0f - 0.5f, 15.563 }, { 0.0f, -1.0f, -15.563 } })
        expect ("modulatedEqGainDb", shift, sc::modulatedEqGainDb (sc::eqGainDb (baseX), shift), want, true);
    for (const float db : { -15.563f, -4.68f, 0.0f, 3.0f, 10.88f, 15.563f })
        if (sc::modulatedEqGainDb (db, 0.0f) != db || std::abs (sc::eqGainDb ((float) sc::eqGainPosition (db)) - db) > 1.0e-3f)
            wrong.add ("eqGainPosition (" + juce::String (db) + ")");
    check (wrong.isEmpty(), "calibration: the measured conversions give the values of the work order" + (wrong.isEmpty() ? juce::String() : ": " + wrong.joinIntoString (", ")));

    //--- Import of synthetic presets
    const auto folder = outDir.getChildFile ("calibration");
    folder.createDirectory();
    auto import = [&] (const juce::String& name, const juce::String& attributes, std::vector<ds::ImportNote>& notes)
    {
        const auto file = folder.getChildFile (name + ".sk");
        file.replaceWithText ("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<Stacker " + attributes + "/>\n");
        auto p = std::make_unique<DrumStaplerProcessor>();
        if (! p->importStackerPreset (file, notes))
            return std::unique_ptr<DrumStaplerProcessor>();
        return p;
    };
    auto value = [] (DrumStaplerProcessor& p, const juce::String& id) { return p.apvts.getRawParameterValue (id)->load(); };
    auto hasNote = [] (const std::vector<ds::ImportNote>& notes, const juce::String& text)
    {
        for (const auto& n : notes)
            if (n.text == text)
                return true;
        return false;
    };
    const juce::String sample1 = "SampleLayerPath1=\"C:\\Nowhere\\Kick 01.wav\" MixerFader1=\"0.76\" ";

    // Tune macro on S1: depth +50 %, UNI, macro 1 gives +12 semitones (Stacker: 24 x depth x macro).
    {
        std::vector<ds::ImportNote> notes;
        auto p = import ("tune macro", sample1 + "Mod1Switch=\"1\" Mod1Source=\"0.4\" Mod1Layer=\"0\" Mod1Target=\"0\" Mod1Depth=\"0.75\" Mod1Polarity=\"0\" "
                                       "Mod2Switch=\"1\" Mod2Source=\"0.5\" Mod2Layer=\"0.2\" Mod2Target=\"0.888889\" Mod2Depth=\"0.75\" Mod2Polarity=\"0\"", notes);
        const auto slots = p != nullptr ? p->getModSlots() : ModSlots();
        ds::ModValues mv;
        if (slots.num > 0)
            mv.v[0][(size_t) ModTarget::tune] = slots.slots[0].amount * 1.0f;      // macro 1 at 1, UNI
        check (p != nullptr && slots.num == 2 && slots.slots[0].target == ModTarget::tune && std::abs (mv.semitones (0, 0.0f) - 12.0f) < 1.0e-4f
                   && slots.slots[1].target == ModTarget::eq2Gain && std::abs (slots.slots[1].amount - 0.5f) < 1.0e-6f,
               "calibration: a tune macro with depth +50 % gives +12 semitones; other targets keep their amount");
    }

    // Synth targets 4 (noise colour) and 6 (noise width) are imported; 9 and 16 have no effect in Stacker
    // and are skipped without a note.
    {
        std::vector<ds::ImportNote> notes;
        auto slot = [] (int n, int target)
        {
            const auto m = "Mod" + juce::String (n);
            return m + "Switch=\"1\" " + m + "Source=\"0.4\" " + m + "Layer=\"0.6\" " + m + "Target=\""
                   + juce::String (target / 27.0, 6) + "\" " + m + "Depth=\"0.75\" " + m + "Polarity=\"0\" ";
        };
        auto p = import ("noise macros", "SynthActive=\"1\" SynthNoiseActive=\"1\" MixerFader4=\"0.76\" "
                                         + slot (1, 4) + slot (2, 6) + slot (3, 9) + slot (4, 16), notes);
        const auto slots = p != nullptr ? p->getModSlots() : ModSlots();
        bool otherNote = false;
        for (const auto& n : notes)
            otherNote = otherNote || n.text.contains ("not supported yet");
        check (p != nullptr && slots.num == 2 && slots.slots[0].target == ModTarget::noiseColour
                   && slots.slots[1].target == ModTarget::noiseWidth && slots.slots[0].channel == 3 && ! otherNote,
               "calibration macro import: noise colour and width are targets, 9 and 16 are skipped without a note");
    }

    // Flanger targets 14, 15, 17, 18 on a layer; on the master delay (mod layer 4) target 0 is the time and 1 the
    // length, the other delay targets stay unsupported (ERGEBNIS-OFFEN-21/23/24/25/52/53).
    {
        std::vector<ds::ImportNote> notes;
        auto slot = [] (int n, float layer, int target)
        {
            const auto m = "Mod" + juce::String (n);
            return m + "Switch=\"1\" " + m + "Source=\"0.4\" " + m + "Layer=\"" + juce::String (layer) + "\" " + m + "Target=\""
                   + juce::String (target / 27.0, 6) + "\" " + m + "Depth=\"0.75\" " + m + "Polarity=\"0\" ";
        };
        auto p = import ("flanger and delay macros", sample1 + slot (1, 0.0f, 14) + slot (2, 0.0f, 15) + slot (3, 0.0f, 17)
                                                     + slot (4, 0.0f, 18) + slot (5, 0.8f, 0) + slot (6, 0.8f, 1) + slot (7, 0.8f, 2), notes);
        const auto slots = p != nullptr ? p->getModSlots() : ModSlots();
        int otherNotes = 0;
        for (const auto& n : notes)
            otherNotes += n.text.contains ("1 macro slot(s) with a target that is not supported yet") ? 1 : 0;
        check (p != nullptr && slots.num == 6 && slots.slots[0].target == ModTarget::flangerDelay
                   && slots.slots[1].target == ModTarget::flangerFeedback && slots.slots[2].target == ModTarget::flangerDepth
                   && slots.slots[3].target == ModTarget::flangerMix && slots.slots[4].target == ModTarget::delayTime
                   && slots.slots[5].target == ModTarget::delayLength && slots.slots[4].channel == ds::delayModChannel
                   && std::abs (slots.slots[4].amount - 0.5f) < 1.0e-6f && otherNotes == 1,
               "calibration macro import: flanger targets 14/15/17/18 and delay time and length (mod layer 4); delay width stays a note");

        // Saved and loaded with the delay channel
        if (p != nullptr)
        {
            juce::MemoryBlock state;
            p->getStateInformation (state);
            DrumStaplerProcessor q;
            q.setStateInformation (state.getData(), (int) state.getSize());
            const auto back = q.getModSlots();
            check (back.num == 6 && back.slots[4].channel == ds::delayModChannel && back.slots[5].target == ModTarget::delayLength,
                   "a delay macro slot keeps its channel through save and load");
        }
    }

    // Delay macros in the processor: time +250 ms per unit (capped at 4 s, below 0 the full 4 s), length moves the
    // Fade feedback along its control and the Count echo number.
    {
        DrumStaplerProcessor d;
        auto setRaw = [&d] (const juce::String& id, float v)
        {
            auto* prm = d.apvts.getParameter (id);
            prm->setValueNotifyingHost (prm->convertTo0to1 (v));
        };
        setRaw (ids::pDelaySyncOn, 0.0f);
        setRaw (ids::pDelayFree, 500.0f);
        setRaw (ids::pDelayMode, 0.0f);
        setRaw (ids::pDelayFb, sc::delayFeedback (0.5f));
        setRaw (ids::pDelayMix, 0.4f);
        ModSlots ms;
        ms.add ({ 0, ds::delayModChannel, ModTarget::delayTime, 1.0f, false });
        ms.add ({ 1, ds::delayModChannel, ModTarget::delayLength, 0.25f, false });
        d.setModSlots (ms);
        setRaw (macroId (0), 0.5f);
        setRaw (macroId (1), 1.0f);
        auto fx = d.readFxSettings();
        const float g = (float) std::pow (0.999 * 0.5 + 0.25, 0.42);     // the sum comes after the scaling (FBM1)
        const bool fadeOk = std::abs (fx.delaySeconds - 0.625) < 1.0e-4 && std::abs (fx.delayFeedback - g) < 1.0e-5f
                            && std::abs (sc::modulatedDelayFeedback (0.25f, 1.0f) - (float) std::pow (0.9999, 0.42)) < 1.0e-7f
                            && sc::modulatedDelayFeedback (0.25f, -1.0f) == 0.0f
                            && std::abs (fx.delayMix - 0.4f * g / sc::delayFeedback (0.5f)) < 1.0e-3f;
        setRaw (macroId (0), 1.0f);
        ms = {};
        ms.add ({ 0, ds::delayModChannel, ModTarget::delayTime, 1.0f, false });
        ms.add ({ 0, ds::delayModChannel, ModTarget::delayTime, 1.0f, false });
        ms.add ({ 0, ds::delayModChannel, ModTarget::delayTime, 1.0f, false });
        ms.add ({ 0, ds::delayModChannel, ModTarget::delayTime, 1.0f, false });
        d.setModSlots (ms);
        setRaw (ids::pDelayFree, 1000.0f);     // the end of the control; 1 s + 4 x 250 ms = 2 s
        const bool capOk = std::abs (d.readFxSettings().delaySeconds - 2.0) < 1.0e-4
                           && sc::modulatedDelaySeconds (3.9, 1.0f) == 4.0 && sc::modulatedDelaySeconds (0.1, -0.5f) == 4.0
                           && sc::modulatedDelaySeconds (0.0, 0.0f) == 4.0 && sc::modulatedDelaySeconds (0.5, 0.0f) == 0.5;   // DT0
        ms = {};
        ms.add ({ 0, ds::delayModChannel, ModTarget::delayTime, -1.0f, false });
        d.setModSlots (ms);
        setRaw (ids::pDelayFree, 200.0f);
        const bool zeroOk = d.readFxSettings().delaySeconds == 4.0;    // below 0: the full 4 s (DTM6)
        setRaw (ids::pDelayMode, 1.0f);
        setRaw (ids::pDelayEchoes, 5.0f);
        ms = {};
        ms.add ({ 0, ds::delayModChannel, ModTarget::delayLength, 0.5f, false });
        d.setModSlots (ms);
        const int echoes = d.readFxSettings().delayEchoes;   // length 4/19 + 0.5 -> 1 + floor (19 * 0.7105) = 14
        check (fadeOk && capOk && zeroOk && echoes == sc::delayEchoCount (4.0f / 19.0f + 0.5f) && echoes == 14,
               "calibration: delay time macro +250 ms per unit (cap 4 s, below 0 the full 4 s), length macro on feedback and echo count ("
                   + juce::String (echoes) + " echoes)");
    }

    // Flanger conversions: the delay grows by 99.8 ms per unit, the depth by 25.1 ms; the inverse of the feedback law
    {
        bool inverseOk = true;
        for (float l : { 0.0f, 0.1f, 0.5f, 0.9f, 1.0f })
            inverseOk = inverseOk && std::abs (sc::delayLengthFromFeedback (sc::delayFeedback (l)) - l) < 1.0e-5f;
        check (inverseOk && sc::modFlangerDelayMs == 99.8 && sc::modFlangerDepthMs == 25.1 && ds::Flanger::maxDelayMs >= 124.8,
               "calibration: delay length is the inverse of the feedback law; flanger macro reaches 25 + 99.8 ms");
    }

    // Targets 21 and 23 are the EQ frequencies (package 36); a macro moves the control position with s = 1.
    {
        std::vector<ds::ImportNote> notes;
        auto slot = [] (int n, int target)
        {
            const auto m = "Mod" + juce::String (n);
            return m + "Switch=\"1\" " + m + "Source=\"0.4\" " + m + "Layer=\"0\" " + m + "Target=\""
                   + juce::String (target / 27.0, 6) + "\" " + m + "Depth=\"0.75\" " + m + "Polarity=\"0\" ";
        };
        auto p = import ("eq freq macros", slot (1, 21) + slot (2, 23), notes);
        const auto slots = p != nullptr ? p->getModSlots() : ModSlots();
        namespace sc = ds::stacker;
        const float moved = sc::modulatedEqFrequencyHz (sc::eqFrequencyHz (0.25f), 0.5f);
        const float limited = sc::modulatedEqFrequencyHz (sc::eqFrequencyHz (0.75f), 0.5f);
        check (p != nullptr && slots.num == 2 && slots.slots[0].target == ModTarget::eq1Freq && slots.slots[1].target == ModTarget::eq2Freq
                   && slots.slots[0].channel == 0 && std::abs (moved / sc::eqFrequencyHz (0.75f) - 1.0f) < 1.0e-4f
                   && std::abs (limited - sc::eqFrequencyHz (1.0f)) < 0.5f
                   && juce::exactlyEqual (sc::modulatedEqFrequencyHz (1234.5f, 0.0f), 1234.5f),
               "calibration macro import: targets 21 and 23 move the EQ frequencies with s = 1 (0.25 + 0.5 = "
                   + juce::String (moved, 1) + " Hz), limited at the top");
    }

    // Noise filter: Off, LP, HP, BP
    {
        bool ok = true;
        const std::array<int, 4> mode { 0, 1, 3, 2 };       // index of noiseModeNames(): Off, LP, BP, HP
        for (int step = 0; step < 4; ++step)
        {
            std::vector<ds::ImportNote> notes;
            auto p = import ("noise " + juce::String (step), "SynthActive=\"0\" SynthNoiseActive=\"1\" SynthNoiseAmp=\"0.8\" MixerFader4=\"0.76\" "
                                                             "SynthNoiseFilterFreq=\"0.5\" SynthNoiseFilterMode=\"" + juce::String (step / 3.0, 6) + "\"", notes);
            ok = ok && p != nullptr && (int) value (*p, ids::synNoiseMode) == mode[(size_t) step]
                 && ! hasNote (notes, "Synth: noise filter off is approximated")
                 && std::abs (value (*p, ids::synNoiseTone) - sc::noiseFilterHz (0.5f)) < 1.0f;
        }
        // Off on a muted synth: the same setting, but no note.
        std::vector<ds::ImportNote> muted;
        auto m = import ("noise off muted", "SynthActive=\"0\" SynthNoiseActive=\"1\" SynthNoiseAmp=\"0.8\" MixerMute4=\"1\" SynthNoiseFilterMode=\"0\"", muted);
        ok = ok && m != nullptr && (int) value (*m, ids::synNoiseMode) == 0 && ! hasNote (muted, "Synth: noise filter off is approximated");
        check (ok, "calibration: noise filter Off, LP, HP and BP are imported as they are, without a note");
    }

    // Limits of the controls, with notes only when the setting is audible
    {
        std::vector<ds::ImportNote> notes, quiet;
        auto p = import ("limits", sample1 + "FilterBandSwitch1=\"1\" FilterBandLoQ1=\"1\" EQSwitch1=\"1\" EQFrequency11=\"1\" EQGain11=\"0.75\" "
                                   "ScatterTimeRange=\"1\" ScatterPos1=\"0.2\" MixerMasterFader=\"0\"", notes);
        auto q = import ("limits not audible", "SampleLayerPath1=\"C:\\Nowhere\\Kick 01.wav\" MixerMute1=\"1\" FilterBandSwitch1=\"1\" FilterBandLoQ1=\"1\" "
                                               "EQSwitch1=\"1\" EQFrequency11=\"1\" EQGain11=\"0.5\" ScatterTimeRange=\"1\" ScatterPos1=\"0.2\"", quiet);
        check (p != nullptr && q != nullptr && std::abs (value (*p, channelId (0, ids::lowRes)) - 10.0f) < 0.01f
                   && std::abs (value (*p, channelId (0, ids::eq1Freq)) - 20000.0f) < 1.0f && std::abs (value (*p, channelId (0, ids::offset)) - 100.0f) < 0.01f
                   && std::abs (value (*p, ids::outGain) + 36.0f) < 0.01f
                   && hasNote (notes, "Layer 1: filter resonance above Q 10 is limited") && hasNote (notes, "Layer 1: EQ frequency above 20 kHz is limited")
                   && hasNote (notes, "Scatter: offsets above 100 ms are limited") && hasNote (notes, "Master fader below -36 dB is limited")
                   && ! hasNote (quiet, "Layer 1: filter resonance above Q 10 is limited") && ! hasNote (quiet, "Layer 1: EQ frequency above 20 kHz is limited")
                   && ! hasNote (quiet, "Scatter: offsets above 100 ms are limited") && ! hasNote (quiet, "Master fader below -36 dB is limited"),
               "calibration: resonance, EQ frequency, scatter offset and master are limited to their controls, with a note only when audible");
    }

    // Faders, scatter within the range, and the conversions that stay as they were
    {
        std::vector<ds::ImportNote> notes;
        auto p = import ("faders", sample1 + "MixerFader2=\"0.5\" SampleLayerPath2=\"C:\\Nowhere\\Snare.wav\" MixerMasterFader=\"0.76\" "
                                   "ScatterTimeRange=\"0.378664\" ScatterPos1=\"0.5\" DistSwitch1=\"1\" DistFilter1=\"0.4\" DistBandwidth1=\"0.3\" "
                                   "SynthNoiseActive=\"1\" SynthNoiseAmp=\"0.5\" SynthNoiseFilterMode=\"0.3333\" SynthNoiseFilterFreq=\"0.7\" "
                                   "MixerFader4=\"0.76\" MixerSendA1=\"0.5\" MixerFader5=\"0.6\" DelayLowPass=\"0.8\"", notes);
        check (p != nullptr && std::abs (value (*p, channelId (0, ids::gain))) < 0.01f && std::abs (value (*p, channelId (1, ids::gain)) + 11.667f) < 0.05f
                   && std::abs (value (*p, ids::outGain) + 8.6f) < 0.051f && std::abs (value (*p, channelId (0, ids::offset)) - 30.0f) < 0.05f
                   && std::abs (value (*p, channelId (0, ids::clipCutoff)) - sc::frequencyHz (0.4f)) < 1.0f
                   && std::abs (value (*p, channelId (0, ids::clipRes)) - sc::resonanceQ (0.3f)) < 0.01f
                   && std::abs (value (*p, ids::synNoiseTone) - sc::noiseFilterHz (0.7f)) < 1.0f
                   && std::abs (value (*p, ids::pDelayTone) - sc::frequencyHz (0.8f)) < 2.0f
                   && std::abs (value (*p, ids::pDelayMix) - juce::Decibels::decibelsToGain (sc::channelFaderDb (0.6f)) * sc::delayFeedback (0.5f) * sc::delayEchoLevel) < 0.01f
                   && std::abs (value (*p, channelId (0, ids::sendDelay)) - 0.5f) < 0.001f,
               "calibration: channel and master fader as measured, scatter range 60 ms, noise frequency as measured (step 10); Clip Filter, delay and returns; the send of S1 is its own parameter");
    }

    // Pumps: 2 = delay, 3 = impulse; 1 is the noise envelope. They are converted, so there is no note.
    {
        std::vector<ds::ImportNote> env1, env2, env3;
        const juce::String sends = sample1 + "MixerSendA1=\"0.5\" MixerSendB1=\"0.5\" MixerFader5=\"0.76\" MixerFader6=\"0.76\" ";
        auto p1 = import ("pump 1", sends + "FXBPMEnv1Switch=\"1\" FXBPMEnv2Switch=\"0\"", env1);
        auto p2 = import ("pump 2", sends + "FXBPMEnv2Switch=\"1\"", env2);
        auto p3 = import ("pump 3", sends + "FXBPMEnv2Switch=\"0\" FXBPMEnv3Switch=\"1\"", env3);
        auto pumpOn = [] (const std::unique_ptr<DrumStaplerProcessor>& q, int r) { return q != nullptr && q->getEnvelopes().pump[(size_t) r].usesShape(); };
        auto returnNote = [] (const std::vector<ds::ImportNote>& n)
        {
            for (const auto& x : n)
                if (x.text.contains ("return"))
                    return true;
            return false;
        };
        check (! pumpOn (p1, 0) && ! pumpOn (p1, 1) && pumpOn (p2, 0) && ! pumpOn (p2, 1) && ! pumpOn (p3, 0) && pumpOn (p3, 1)
                   && ! returnNote (env1) && ! returnNote (env2) && ! returnNote (env3),
               "calibration: the pumps use FXBPMEnv2 for the delay and FXBPMEnv3 for the impulse, without a note");
    }
}

// Calibration, step 2: EQ gain and Q of Stacker (decision E1). The expected values are copied from
// KALIBRIERUNG-AUFTRAG-MAC.md; they do not come from the code.
void testCalibrationEq()
{
    namespace sc = ds::stacker;
    juce::StringArray wrong;
    for (const auto& [x, want] : std::vector<std::pair<float, double>> { { 0.0f, -15.563 }, { 0.25f, -4.682 }, { 0.5f, 0.0 }, { 0.55f, 3.522 },
                                                                         { 0.75f, 10.881 }, { 1.0f, 15.563 } })
        if (std::abs (sc::eqGainDb (x) - want) > 0.01)
            wrong.add ("eqGainDb (" + juce::String (x) + ") = " + juce::String (sc::eqGainDb (x), 3));
    // Table of the work order (0.1 %) and the measured values (0.5 %)
    for (const auto& [x, want, measured] : std::vector<std::tuple<float, double, double>> { { 0.0f, 0.0313, 0.0312 }, { 0.25f, 0.0731, 0.0730 }, { 0.5f, 0.1743, 0.1740 },
                                                                                          { 0.75f, 0.4664, 0.4655 }, { 1.0f, 5.7636, 5.746 } })
        if (std::abs (sc::eqQ (x) / want - 1.0) > 0.001 || std::abs (sc::eqQ (x) / measured - 1.0) > 0.005)
            wrong.add ("eqQ (" + juce::String (x) + ") = " + juce::String (sc::eqQ (x), 4));
    check (wrong.isEmpty(), "calibration EQ: gain and Q curves give the values of the work order and of the measurement"
                                + (wrong.isEmpty() ? juce::String() : ": " + wrong.joinIntoString (", ")));

    // The ranges of the controls; defaults and the centre of Q stay the same.
    {
        DrumStaplerProcessor p;
        bool ok = true;
        for (int ch = 0; ch < numChannels; ++ch)
            for (const auto& [gainId, qId] : { std::pair (ids::eq1Gain, ids::eq1Q), std::pair (ids::eq2Gain, ids::eq2Q) })
            {
                const auto gain = p.apvts.getParameterRange (channelId (ch, gainId));
                const auto q = p.apvts.getParameterRange (channelId (ch, qId));
                ok = ok && juce::approximatelyEqual (gain.start, -15.6f) && juce::approximatelyEqual (gain.end, 15.6f)
                     && juce::approximatelyEqual (gain.interval, 0.01f) && juce::approximatelyEqual (q.start, 0.03f)
                     && juce::approximatelyEqual (q.end, 8.0f) && std::abs (q.convertFrom0to1 (0.5f) - 1.0f) < 1.0e-4f
                     && std::abs (p.apvts.getRawParameterValue (channelId (ch, gainId))->load()) < 1.0e-6f
                     && std::abs (p.apvts.getRawParameterValue (channelId (ch, qId))->load() - 1.0f) < 1.0e-6f;
            }
        check (ok, "calibration EQ: gain +/-15.6 dB in steps of 0.01 dB, Q 0.03 to 8 with the centre 1; defaults 0 dB and Q 1");
    }

    // Old states load the same values (within float rounding of the new range): also values of the old
    // 0.1 dB grid and Q at the old lower end 0.25.
    {
        DrumStaplerProcessor source;
        const std::vector<std::pair<juce::String, float>> values {
            { channelId (0, ids::eq1Gain), 8.0f }, { channelId (0, ids::eq2Gain), -6.0f }, { channelId (1, ids::eq1Gain), 10.0f },
            { channelId (1, ids::eq2Gain), 7.3f }, { channelId (2, ids::eq1Gain), -11.9f }, { channelId (2, ids::eq2Gain), 12.0f },
            { channelId (0, ids::eq1Q), 4.0f }, { channelId (0, ids::eq2Q), 0.25f }, { channelId (1, ids::eq1Q), 8.0f }, { channelId (1, ids::eq2Q), 0.7f } };
        // An old state stores the values as text; build it here without the new ranges.
        juce::MemoryBlock block;
        source.getStateInformation (block);
        auto xml = juce::AudioProcessor::getXmlFromBinary (block.getData(), (int) block.getSize());
        for (auto* child : xml->getChildIterator())
            for (const auto& [id, v] : values)
                if (child->getStringAttribute ("id") == id)
                    child->setAttribute ("value", (double) v);
        juce::MemoryBlock old;
        juce::AudioProcessor::copyXmlToBinary (*xml, old);
        DrumStaplerProcessor loaded;
        loaded.setStateInformation (old.getData(), (int) old.getSize());
        juce::StringArray moved;
        for (const auto& [id, v] : values)
            if (std::abs (loaded.apvts.getRawParameterValue (id)->load() - v) > 1.0e-5f)
                moved.add (id + " " + juce::String (loaded.apvts.getRawParameterValue (id)->load(), 7));
        check (moved.isEmpty(), "calibration EQ: old states load the same gain and Q values (within 0.00001)"
                                    + (moved.isEmpty() ? juce::String() : ": " + moved.joinIntoString (", ")));
    }

    // Frequency response of the peak at Q 0.174 (x = 0.5) and +10.88 dB, 1062 Hz: RBJ cookbook, at the
    // centre the full gain, at the band edges (2.55 octaves away) half the gain in dB.
    {
        const double sr = 48000.0;
        auto gainAt = [&] (double hz, float qx = 0.5f)
        {
            ds::EqBand band;
            ds::EqBandSetup setup;
            setup.mode = ds::EqMode::peak;
            setup.freq = 1062.42f;
            setup.gainDb = sc::eqGainDb (0.75f);
            setup.q = sc::eqQ (qx);
            band.set (setup, sr);
            double in = 0.0, out = 0.0;
            for (int i = 0; i < (int) sr; ++i)
            {
                const float x = (float) std::sin (juce::MathConstants<double>::twoPi * hz * i / sr);
                const float y = band.process (x, 0);
                if (i > (int) sr / 2) { in += x * x; out += (double) y * y; }
            }
            return 10.0 * std::log10 (out / in);
        };
        const double centre = gainAt (1062.42), upper = gainAt (1062.42 * std::exp2 (2.55)), lower = gainAt (1062.42 / std::exp2 (2.55));
        check (std::abs (centre - 10.881) < 0.1 && std::abs (upper - 10.881 / 2) < 0.5 && std::abs (lower - 10.881 / 2) < 0.5,
               "calibration EQ: peak at Q 0.174 gives " + juce::String (centre, 2) + " dB at the centre and " + juce::String (lower, 2) + " / "
                   + juce::String (upper, 2) + " dB at the band edges");

        // The widest Q (0.031, 10 octaves) must reach the filter unclamped: half the gain 5 octaves below.
        const double wideCentre = gainAt (1062.42, 0.0f), wideEdge = gainAt (1062.42 / 32.0, 0.0f);
        check (std::abs (wideCentre - 10.881) < 0.1 && std::abs (wideEdge - 10.881 / 2) < 0.7,
               "calibration EQ: peak at Q 0.031 gives " + juce::String (wideCentre, 2) + " dB at the centre and " + juce::String (wideEdge, 2)
                   + " dB five octaves below");
    }

    // Shelf form (B7): measured points of QS1, QS5, QS6 (low shelf at 2986 Hz) and QS7, QS11, QS12 (high shelf
    // at 100 Hz), gain 1, Q 0.5 / 0 / 1. Steady state of a sine through the band, 48 kHz.
    {
        const double sr = 48000.0;
        auto shelfAt = [&] (ds::EqMode mode, float freq, float gainX, float qx, double hz)
        {
            ds::EqBand band;
            ds::EqBandSetup setup;
            setup.mode = mode;
            setup.freq = freq;
            setup.gainDb = sc::eqGainDb (gainX);
            setup.q = sc::eqQ (qx);
            band.set (setup, sr);
            double in = 0.0, out = 0.0;
            for (int i = 0; i < (int) sr; ++i)
            {
                const float x = (float) std::sin (juce::MathConstants<double>::twoPi * hz * i / sr);
                const float y = band.process (x, 0);
                if (i > (int) sr / 2) { in += x * x; out += (double) y * y; }
            }
            return 10.0 * std::log10 (out / in);
        };
        juce::StringArray off;
        struct Point { const char* name; ds::EqMode mode; float freq, gainX, qx; double hz, db; };
        const auto ls = ds::EqMode::lowShelf, hs = ds::EqMode::highShelf;
        for (const auto& t : std::vector<Point> {
                 { "QS1", ls, 2986.0f, 1.0f, 0.5f, 200.0, 15.12 }, { "QS1", ls, 2986.0f, 1.0f, 0.5f, 1000.0, 11.06 },
                 { "QS1", ls, 2986.0f, 1.0f, 0.5f, 2986.0, 7.78 }, { "QS1", ls, 2986.0f, 1.0f, 0.5f, 10000.0, 3.61 },
                 { "QS4", ls, 2986.0f, 0.0f, 0.5f, 1000.0, -11.06 }, { "QS3", ls, 2986.0f, 0.25f, 0.5f, 100.0, -4.66 },
                 { "QS5", ls, 2986.0f, 1.0f, 0.0f, 200.0, 12.03 }, { "QS5", ls, 2986.0f, 1.0f, 0.0f, 2000.0, 7.87 },
                 { "QS5", ls, 2986.0f, 1.0f, 0.0f, 14500.0, 6.09 }, { "QS6", ls, 2986.0f, 1.0f, 1.0f, 1000.0, 17.65 },
                 { "QS6", ls, 2986.0f, 1.0f, 1.0f, 4561.0, -7.98 }, { "QS6", ls, 2986.0f, 1.0f, 1.0f, 10000.0, -1.22 },
                 { "QS7", hs, 100.0f, 1.0f, 0.5f, 20.0, 2.64 }, { "QS7", hs, 100.0f, 1.0f, 0.5f, 500.0, 12.88 },
                 { "QS11", hs, 100.0f, 1.0f, 0.0f, 200.0, 7.95 }, { "QS11", hs, 100.0f, 1.0f, 0.0f, 1000.0, 10.54 },
                 { "QS12", hs, 100.0f, 1.0f, 1.0f, 50.0, -5.70 }, { "QS12", hs, 100.0f, 1.0f, 1.0f, 200.0, 21.32 } })
        {
            const double got = shelfAt (t.mode, t.freq, t.gainX, t.qx, t.hz);
            if (std::abs (got - t.db) > 0.1)
                off.add (juce::String (t.name) + " " + juce::String (t.hz, 0) + " Hz: " + juce::String (got, 2) + " dB, measured "
                         + juce::String (t.db, 2));
        }
        check (off.isEmpty(), "calibration EQ: low and high shelf match QS1 to QS12 within 0.1 dB (Q 0, 0.5, 1)"
                                  + (off.isEmpty() ? juce::String() : ": " + off.joinIntoString (", ")));
    }
}

// Delay (packages 25, 39, 40): time with and without Sync, feedback from Length, import and echo spacing.
void testDelay (const juce::File& outDir)
{
    namespace sc = ds::stacker;
    // Steps and times
    juce::StringArray wrong;
    for (const auto& [x, step] : std::vector<std::pair<float, int>> { { 0.0f, 0 }, { 0.047f, 0 }, { 0.048f, 1 }, { 0.5f, 10 }, { 0.75f, 15 },
                                                                       { 0.99f, 20 }, { 1.0f, 21 } })
        if (sc::delaySyncStep (x) != step)
            wrong.add ("step (" + juce::String (x) + ") = " + juce::String (sc::delaySyncStep (x)));
    for (const auto& [step, ms] : std::vector<std::pair<int, double>> { { 0, 10.42 }, { 2, 23.44 }, { 10, 125.0 }, { 15, 333.33 }, { 21, 1333.33 } })
        if (std::abs (sc::delaySyncQuarters (step) * 500.0 - ms) > 0.01)
            wrong.add ("step " + juce::String (step) + " at 120 BPM");
    // Triplet / Dotted off (DP5: 0.3 plays 62.5 ms = 1/8 at 120 BPM; straight steps stay, DP1 to DP4).
    if (std::abs (sc::delaySyncQuarters (sc::delaySyncStepWithFlags (sc::delaySyncStep (0.3f), false, false)) * 500.0 - 62.5) > 0.01
        || sc::delaySyncStepWithFlags (sc::delaySyncStep (0.635f), false, false) != 13
        || sc::delaySyncStepWithFlags (6, true, true) != 6 || sc::delaySyncStepWithFlags (5, true, false) != 4
        || sc::delaySyncStepWithFlags (5, false, true) != 5 || sc::delaySyncStepWithFlags (0, false, true) != 1
        || sc::delaySyncStepWithFlags (21, false, false) != 21)
        wrong.add ("triplet / dotted");
    for (const auto& [x, ms] : std::vector<std::pair<float, double>> { { 0.0f, 0.0 }, { 0.0625f, 5.29 }, { 0.5f, 119.20 }, { 0.625f, 208.64 },
                                                                        { 0.9375f, 774.67 }, { 1.0f, 1000.0 } })
        if (std::abs (sc::delayFreeMs (x) - ms) > 0.01)
            wrong.add ("free (" + juce::String (x) + ") = " + juce::String (sc::delayFreeMs (x), 2));
    // ERGEBNIS-OFFEN-49: (0.999 x)^0.42 at 0.02, 0.5 and 1.
    if (sc::delayFeedback (0.0f) != 0.0f || std::abs (sc::delayFeedback (0.02f) - 0.1933081f) > 2.0e-7f
        || std::abs (sc::delayFeedback (0.5f) - 0.7471106f) > 2.0e-7f || std::abs (sc::delayFeedback (1.0f) - 0.9995799f) > 2.0e-7f)
        wrong.add ("feedback");
    // ERGEBNIS-OFFEN-48: echoes in DelayMode 1.
    for (const auto& [x, n] : std::vector<std::pair<float, int>> { { 0.0f, 1 }, { 0.03f, 1 }, { 0.07f, 2 }, { 0.1f, 2 }, { 0.11f, 3 },
                                                                    { 0.15f, 3 }, { 0.26f, 5 }, { 0.3f, 6 }, { 0.35f, 7 }, { 0.375f, 8 },
                                                                    { 0.545f, 11 }, { 0.663f, 13 }, { 1.0f, 20 } })
        if (sc::delayEchoCount (x) != n)
            wrong.add ("echoes (" + juce::String (x) + ") = " + juce::String (sc::delayEchoCount (x)));
    check (wrong.isEmpty() && delaySyncNames().size() == 22 && delaySyncNames()[10] == "1/16",
           "delay: 22 note values, free time and feedback as measured" + (wrong.isEmpty() ? juce::String() : ": " + wrong.joinIntoString (", ")));

    // Import
    const auto folder = outDir.getChildFile ("delay");
    folder.createDirectory();
    auto import = [&] (const juce::String& name, const juce::String& attributes)
    {
        const auto file = folder.getChildFile (name + ".sk");
        file.replaceWithText ("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<Stacker " + attributes + "/>\n");
        auto p = std::make_unique<DrumStaplerProcessor>();
        std::vector<ds::ImportNote> notes;
        return p->importStackerPreset (file, notes) ? std::move (p) : std::unique_ptr<DrumStaplerProcessor>();
    };
    auto value = [] (DrumStaplerProcessor& p, const juce::String& id) { return p.apvts.getRawParameterValue (id)->load(); };
    const juce::String send = "SampleLayerPath1=\"C:\\Nowhere\\Kick 01.wav\" MixerFader1=\"0.76\" MixerSendA1=\"1\" MixerFader5=\"0.76\" ";
    auto synced = import ("sync", send + "DelaySync=\"1\" DelayTime=\"0.75\" DelayLength=\"0.25\"");
    auto free = import ("free", send + "DelaySync=\"0\" DelayTime=\"0.625\" DelayLength=\"1\" DelayWidth=\"0.625\"");
    check (synced != nullptr && free != nullptr && value (*synced, ids::pDelaySyncOn) > 0.5f && (int) value (*synced, ids::pDelaySync) == 15
               && std::abs (value (*synced, ids::pDelayFb) - 0.5584089f) < 1.0e-6f && std::abs (value (*synced, ids::pDelayMix) - 0.5584089f) < 1.0e-4f
               && value (*free, ids::pDelaySyncOn) < 0.5f && std::abs (value (*free, ids::pDelayFree) - 208.64f) < 0.01f
               && std::abs (value (*free, ids::pDelayFb) - 0.9995799f) < 1.0e-6f && value (*synced, ids::pDelayWidth) == 0.0f
               && (int) value (*synced, ids::pDelayMode) == 0
               && std::abs (value (*free, ids::pDelayWidth) - 0.625f) < 1.0e-6f,
           "delay import: Sync, note value, free time, feedback, width; the mix carries the feedback of the first echo"
               + (synced == nullptr || free == nullptr ? juce::String()
                  : " (fb " + juce::String (value (*synced, ids::pDelayFb), 7) + " / " + juce::String (value (*free, ids::pDelayFb), 7)
                        + ", mix " + juce::String (value (*synced, ids::pDelayMix), 7) + ", step " + juce::String (value (*synced, ids::pDelaySync))
                        + ", free " + juce::String (value (*free, ids::pDelayFree), 3) + ")"));

    // Echo spacing of the master delay: an impulse, the first echo after the set time (read with a 4-point
    // Catmull-Rom interpolation, so it is spread over 4 samples around 5721.6); time 0 gives no echo.
    auto firstEcho = [] (double seconds, float feedback = 0.5f, float mix = 0.5f)
    {
        const double sr = 48000.0;
        ds::FxChain chain;
        chain.prepare (sr, 512);
        ds::FxSettings settings;
        settings.delaySeconds = seconds;
        settings.delayFeedback = feedback;
        settings.delayTone = 20000.0f;
        settings.delayMix = mix;
        settings.duck = 0.0f;
        juce::AudioBuffer<float> buffer (2, 512);
        double sum = 0.0, moment = 0.0;
        for (int block = 0; block < 16; ++block)    // 8192 samples: only the first echo
        {
            buffer.clear();
            if (block == 0)
                buffer.setSample (0, 0, 1.0f), buffer.setSample (1, 0, 1.0f);
            processWithSends (chain, buffer, 512, settings);
            for (int i = 0; i < 512; ++i)
                if (block * 512 + i > 0)
                    sum += buffer.getSample (0, i), moment += (double) (block * 512 + i) * buffer.getSample (0, i);
        }
        return std::pair (std::abs (sum) > 1.0e-6 ? moment / sum : -1.0, sum);
    };
    const auto [at, level] = firstEcho (0.11920);
    const auto [none, noneLevel] = firstEcho (0.0);
    check (std::abs (at - 0.11920 * 48000.0) < 0.01 && std::abs (level - 0.5) < 1.0e-4 && none < 0.0 && noneLevel == 0.0,
           "delay: the first echo comes after " + juce::String (at, 3) + " samples (119.2 ms) with the mix level, without loss; time 0 gives no echo");

    auto enableLengthMacro = [] (DrumStaplerProcessor& p)
    {
        ModSlots slots;
        slots.add ({ 0, ds::delayModChannel, ModTarget::delayLength, 0.25f, false });
        p.setModSlots (slots);
        setParam (p, macroId (0), 1.0f);
    };
    auto renderMacroEcho = [&] (const DrumStaplerProcessor& p)
    {
        const auto settings = p.readFxSettings();
        return firstEcho (settings.delaySeconds, settings.delayFeedback, settings.delayMix).second;
    };

    DrumStaplerProcessor native;
    setParam (native, ids::pDelaySyncOn, 0.0f);
    setParam (native, ids::pDelayFree, 119.2f);
    setParam (native, ids::pDelayMix, 0.4f);
    enableLengthMacro (native);
    setParam (native, ids::pDelayFb, 0.0f);
    const double zeroFeedbackEcho = renderMacroEcho (native);
    bool lowFeedbackOk = std::abs (zeroFeedbackEcho - 0.4) < 1.0e-4;
    for (const float feedback : { 0.000001f, 0.000002f, 0.001f })
    {
        setParam (native, ids::pDelayFb, feedback);
        lowFeedbackOk = lowFeedbackOk && std::abs (renderMacroEcho (native) - zeroFeedbackEcho) < 0.005;
    }
    setParam (native, ids::pDelayFb, 0.25f);
    setParam (native, ids::pDelayMix, 1.0f);
    const double fullMixEcho = renderMacroEcho (native);
    check (lowFeedbackOk && std::abs (fullMixEcho - 1.0) < 1.0e-4,
           "delay length macro: first echo stays continuous near zero feedback and within the mix range");

    auto macroImport = import ("feedback macro", send + "DelaySync=\"0\" DelayTime=\"0.5\" DelayLength=\"0.5\"");
    bool importMacroOk = false;
    if (macroImport != nullptr)
    {
        const double baseEcho = renderMacroEcho (*macroImport);
        enableLengthMacro (*macroImport);
        const double expected = std::pow (0.999 * 0.5 + 0.25, 0.42);
        importMacroOk = std::abs (baseEcho - sc::delayFeedback (0.5f)) < 1.0e-4
                        && std::abs (renderMacroEcho (*macroImport) - expected) < 1.0e-4;
    }
    check (importMacroOk, "delay length macro: a legacy import keeps its calibrated first echo level");

    // Width (FB0, VW1 to VW3): echo k is L = M (1 - w c), R = M (1 + w c), c = +1, -1, +1 ...; the first echo is
    // louder on the right. Width 0 leaves both sides equal.
    juce::StringArray widthWrong;
    for (const float width : { 0.0f, 0.25f, 0.625f, 1.0f })
    {
        const double sr = 48000.0;
        const int spacing = 4800;           // after the glide of the delay time (50 ms)
        ds::FxChain chain;
        chain.prepare (sr, 512);
        ds::FxSettings settings;
        settings.delaySeconds = spacing / sr;
        settings.delayFeedback = 0.54f;
        settings.delayTone = 20000.0f;
        settings.delayMix = 0.5f;
        settings.delayWidth = width;
        settings.duck = 0.0f;
        juce::AudioBuffer<float> all (2, 40 * 512), buffer (2, 512);
        for (int block = 0; block < 40; ++block)
        {
            buffer.clear();
            if (block == 0)
                buffer.setSample (0, 0, 1.0f), buffer.setSample (1, 0, 1.0f);
            processWithSends (chain, buffer, 512, settings);
            for (int ch = 0; ch < 2; ++ch)
                all.copyFrom (ch, block * 512, buffer, ch, 0, 512);
        }
        for (int k = 1; k <= 4; ++k)
        {
            const float l = all.getSample (0, k * spacing), r = all.getSample (1, k * spacing);
            const float mid = 0.5f * std::pow (0.54f, (float) (k - 1));
            const float c = (k % 2 == 1) ? 1.0f : -1.0f;
            if (std::abs (l - mid * (1.0f - width * c)) > 1.0e-5f || std::abs (r - mid * (1.0f + width * c)) > 1.0e-5f)
                widthWrong.add ("w " + juce::String (width) + " echo " + juce::String (k) + ": " + juce::String (l, 4) + " / " + juce::String (r, 4));
        }
    }
    check (widthWrong.isEmpty(), "delay width: echos alternate right / left by (1 + w) / (1 - w), the middle stays"
                                     + (widthWrong.isEmpty() ? juce::String() : ": " + widthWrong.joinIntoString (", ")));
}

// Modulation of the delay time (ERGEBNIS-OFFEN-66). The expected values are written here again on purpose.
void testDelayModulation()
{
    std::cout << "\n--- Delay modulation ---\n";
    namespace sc = stacker;
    // The measured rates (MD2 to MD8) within 0.01 %.
    bool ratesOk = true;
    for (const auto& [r, hz] : { std::pair (0.0f, 0.0100), std::pair (0.055f, 0.10390), std::pair (0.25f, 0.59467), std::pair (0.323f, 0.86590),
                                 std::pair (0.5f, 1.83237), std::pair (0.75f, 4.45254), std::pair (1.0f, 10.00046) })
        ratesOk = ratesOk && std::abs (sc::delayModRateHz (r) / hz - 1.0) < 1e-4;
    check (ratesOk, "delay modulation: the rate meets the 7 measured values within 0.01 % (0.01 to 10 Hz, MD2 to MD8)");
    check (std::abs (sc::delayModHubSeconds (1.0f, true) - 0.025) < 1e-12 && std::abs (sc::delayModHubSeconds (0.25f, true) - 0.00625) < 1e-12
               && std::abs (sc::delayModHubSeconds (0.25f, false) - 0.015625) < 1e-12 && sc::delayModHubSeconds (0.0f, false) == 0.0,
           "delay modulation: swing 25 ms x depth in the echo count mode, 62.5 ms x depth in the fade mode (MD9 to MD12, MD19)");

    // Impulses every 0.25 s; echo 1 comes at t1 with t1 - tau (t1) = n0, echo 2 at t2 with t2 - tau (t2) = t1, where
    // tau (t) = tau0 + H / 2 (1 + sin (2 pi f t)) and t counts from prepare(). The delay is off for the first 0.3 s:
    // the sine runs on.
    const double sr = 48000.0, tau0 = 2400.0, rateHz = 1.8324;
    auto run = [&] (int echoes, double hubSeconds)
    {
        ds::FxChain chain;
        chain.prepare (sr, 512);
        if (echoes > 0)
            chain.ensureEchoHistory();
        ds::FxSettings st;
        st.delaySeconds = tau0 / sr;
        st.delayFeedback = 0.0f;
        st.delayEchoes = echoes;
        st.delayTone = 20000.0f;
        st.delayWidth = 0.0f;
        st.duck = 0.0f;
        st.delayModHub = (float) hubSeconds;
        st.delayModRateHz = (float) rateHz;
        const int total = (int) (3.0 * sr);
        std::vector<float> out ((size_t) total, 0.0f);
        juce::AudioBuffer<float> buffer (2, 512);
        for (int pos = 0; pos < total; pos += 512)
        {
            st.delayMix = pos < (int) (0.3 * sr) ? 0.0f : 1.0f;
            buffer.clear();
            for (int i = 0; i < 512; ++i)
                if (pos + i >= (int) (0.5 * sr) && (pos + i) % 12000 == 0)
                    buffer.setSample (0, i, 1.0f), buffer.setSample (1, i, 1.0f);
            processWithSends (chain, buffer, 512, st);
            for (int i = 0; i < 512 && pos + i < total; ++i)
                out[(size_t) (pos + i)] = buffer.getSample (0, i);
        }
        return out;
    };
    const auto tau = [&] (double t, double hub) { return tau0 + 0.5 * hub * sr * (1.0 + std::sin (juce::MathConstants<double>::twoPi * rateHz * t / sr)); };
    auto arrival = [&] (double from, double hub)
    {
        double t = from + tau0;
        for (int i = 0; i < 50; ++i)
            t = from + tau (t, hub);
        return t;
    };
    auto centroid = [] (const std::vector<float>& x, double a, double b)
    {
        double sum = 0.0, moment = 0.0;
        for (int i = (int) a; i <= (int) b; ++i)
            sum += x[(size_t) i], moment += (double) i * x[(size_t) i];
        return std::abs (sum) > 1e-6 ? moment / sum : -1.0;
    };
    for (const auto& [echoes, hubSeconds, name] : { std::tuple (0, 0.0625 * 0.4, "fade mode"), std::tuple (2, 0.025, "echo count mode") })
    {
        const auto out = run (echoes, hubSeconds);
        const double hub = hubSeconds;
        double worst1 = 0.0, worst2 = 0.0, low = 1e9, high = 0.0;
        for (int n0 = 24000; n0 + 12000 < (int) out.size(); n0 += 12000)
        {
            const double t1 = arrival (n0, hub);
            const double c1 = centroid (out, n0 + tau0 - 8, n0 + tau0 + hub * sr + 8);
            worst1 = std::max (worst1, std::abs (c1 - t1));
            low = std::min (low, c1 - n0);
            high = std::max (high, c1 - n0);
            if (echoes == 2)
            {
                const double t2 = arrival (t1, hub);
                worst2 = std::max (worst2, std::abs (centroid (out, n0 + 2 * tau0 - 8, n0 + 2 * tau0 + 2 * hub * sr + 8) - t2));
            }
        }
        check (worst1 < 0.2 && worst2 < 0.3 && high - low > 0.7 * hub * sr,
               juce::String ("delay modulation, ") + name + ": the echoes follow tau0 + H/2 (1 + sin) from the start of the plugin (echo 1 within "
                   + juce::String (worst1, 3) + " samples" + (echoes == 2 ? ", echo 2 modulated again within " + juce::String (worst2, 3) : juce::String())
                   + "; delay " + juce::String (low / sr * 1000.0, 2) + " to " + juce::String (high / sr * 1000.0, 2) + " ms)");
    }

    // Import: depth and rate as the controls of Stacker; the rate shows in Hz.
    {
        const auto sk = juce::File::createTempFile (".sk");
        sk.replaceWithText (R"(<?xml version="1.0" encoding="UTF-8"?>
<Stacker SynthActive="1" MixerSendA4="0.5" MixerFader5="0.76" DelayModDepth="0.25" DelayModRate="0.5"/>
)");
        DrumStaplerProcessor p;
        std::vector<ds::ImportNote> notes;
        const bool ok = p.importStackerPreset (sk, notes);
        auto* depth = p.apvts.getParameter (ids::pDelayModDepth);
        auto* rate = p.apvts.getParameter (ids::pDelayModRate);
        bool noted = false;
        for (const auto& n : notes)
            noted = noted || n.text.contains ("modulation");
        check (ok && std::abs (p.apvts.getRawParameterValue (ids::pDelayModDepth)->load() - 0.25f) < 1e-6f
                   && std::abs (p.apvts.getRawParameterValue (ids::pDelayModRate)->load() - 0.5f) < 1e-6f && ! noted
                   && depth != nullptr && rate != nullptr && rate->getText (0.5f, 20) == "1.83 Hz" && rate->getText (0.0f, 20) == "0.01 Hz"
                   && rate->getText (1.0f, 20) == "10.0 Hz",
               "delay modulation: the import reads depth and rate without a note; the rate shows " + (rate != nullptr ? rate->getText (0.5f, 20) : juce::String()));
        sk.deleteFile();
    }
}

// Small rest of the import (ERGEBNIS-OFFEN-66): DelayShape in the count mode, Global Length, Global Tune, Normalise
// and Scatter with tempo sync. The measured values are written here again on purpose.
void testImportRest (const juce::File& outDir, const juce::File& sample)
{
    std::cout << "\n--- Import rest: shape, global length and tune, normalise, scatter sync ---\n";
    namespace sc = stacker;
    using View = EditorViewState;
    const juce::ModifierKeys left (juce::ModifierKeys::leftButtonModifier);

    //--- The formulas
    {
        const bool middle = sc::delayShapeFactor (0.5f, 1, 12) == 1.0f && sc::delayShapeFactor (0.5f, 12, 12) == 1.0f;
        const bool ends = std::abs (sc::delayShapeFactor (0.0f, 12, 12)) < 1e-6f && std::abs (sc::delayShapeFactor (1.0f, 1, 12) - 1.0f / 12.0f) < 1e-6f
                          && sc::delayShapeFactor (0.0f, 1, 12) > 0.9f && std::abs (sc::delayShapeFactor (1.0f, 12, 12) - 1.0f) < 1e-6f;
        const double c25 = (1.0 - sc::delayShapeFactor (0.25f, 12, 12));
        const double c723 = (1.0 - sc::delayShapeFactor (0.723f, 0, 12));
        check (middle && ends && std::abs (c25 - 0.881) < 0.002 && std::abs (c723 - 0.847) < 0.002,
               "delay shape: 0.5 keeps all echoes, 0 ends at 0, 1 starts at 1/N; c (0.25) = " + juce::String (c25, 3) + ", c (0.723) = " + juce::String (c723, 3));
        check (std::abs (sc::globalLengthFactor (0.0f) - 0.1) < 1e-6 && std::abs (sc::globalLengthFactor (0.25f) - 0.55) < 1e-6
                   && std::abs (sc::globalLengthFactor (0.44f) - 0.892) < 1e-6 && std::abs (sc::globalLengthFactor (0.5f) - 1.0) < 1e-6
                   && std::abs (sc::globalLengthFactor (0.75f) - 5.5) < 1e-6 && std::abs (sc::globalLengthFactor (1.0f) - 10.0) < 1e-6,
               "global length: factor 0.1 / 0.55 / 0.892 / 1 / 5.5 / 10 at 0 / 0.25 / 0.44 / 0.5 / 0.75 / 1");
        check (sc::globalTuneSemitones (1.0f) == 12 && sc::globalTuneSemitones (0.0f) == -12 && sc::globalTuneSemitones (0.75f) == 6
                   && sc::globalTuneSemitones (0.483f) == 0 && sc::globalTuneSemitones (0.505f) == 0,
               "global tune: +12 / -12 / +6 semitones, 0.483 and 0.505 give 0");
        check (std::abs (sc::scatterSyncRangeBeats (0.025f) - 0.5) < 1e-6 && std::abs (sc::scatterSyncRangeBeats (0.5f) - 2.0) < 1e-6
                   && std::abs (sc::scatterSyncRangeBeats (1.0f) - 4.0) < 1e-6 && std::abs (sc::scatterSyncRangeBeats (0.0f) - 0.5) < 1e-6,
               "scatter sync: range 0.5 / 2 / 4 beats at division 0.025 / 0.5 / 1");
    }

    //--- DelayShape in the count mode: the level of each echo, in the kernel path and in the modulated path
    for (const bool modulated : { false, true })
    {
        ds::FxChain chain;
        chain.prepare (48000.0, 512);
        chain.ensureEchoHistory();
        ds::FxSettings s;
        s.delaySeconds = 0.01;
        s.delayEchoes = 4;
        s.delayMix = 1.0f;
        s.delayTone = 20000.0f;
        s.delayWidth = 0.0f;
        s.duck = 0.0f;
        s.delayShape = 0.25f;
        s.delayModHub = modulated ? 0.00005f : 0.0f;
        s.delayModRateHz = 0.01f;
        juce::AudioBuffer<float> lead (2, 4800);
        lead.clear();
        processWithSends (chain, lead, lead.getNumSamples(), s);
        juce::AudioBuffer<float> b (2, 3000);
        b.clear();
        b.setSample (0, 0, 1.0f);
        b.setSample (1, 0, 1.0f);
        processWithSends (chain, b, b.getNumSamples(), s);
        bool ok = true;
        juce::String got;
        for (int k = 1; k <= 5; ++k)
        {
            double sum = 0.0;
            for (int i = 480 * k - 12; i <= 480 * k + 12; ++i)
                sum += b.getSample (0, i);
            const double want = k > 4 ? 0.0 : (double) sc::delayShapeFactor (0.25f, k, 4);
            ok = ok && std::abs (sum - want) < (modulated ? 0.01 : 1e-5);
            got << juce::String (sum, 3) << " ";
        }
        check (ok, juce::String ("delay shape, count mode") + (modulated ? " with modulation" : "") + ": echo levels 1 - c k / N (" + got.trim() + ")");
    }

    //--- Import
    const auto folder = outDir.getChildFile ("importrest");
    folder.createDirectory();
    auto import = [&] (DrumStaplerProcessor& p, const juce::String& attributes, std::vector<ds::ImportNote>* notesOut = nullptr)
    {
        const auto file = folder.getChildFile ("rest.sk");
        file.replaceWithText ("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<Stacker SynthActive=\"1\" MixerFader4=\"0.76\" " + attributes + "/>\n");
        std::vector<ds::ImportNote> notes;
        const bool ok = p.importStackerPreset (file, notes);
        if (notesOut != nullptr)
            *notesOut = notes;
        return ok;
    };
    auto value = [] (DrumStaplerProcessor& p, const juce::String& id) { return p.apvts.getRawParameterValue (id)->load(); };
    {
        DrumStaplerProcessor a, b, off;
        const juce::String amp = "AmpEnv4Switch=\"1\" ";
        const bool ok = import (a, amp) && import (b, amp + "GlobalLength=\"0.25\"") && import (off, amp + "GlobalLength=\"0.25\" GlobalLength4=\"0\"");
        const auto la = a.getEnvelopes().amp[synthChannel], lb = b.getEnvelopes().amp[synthChannel], lo = off.getEnvelopes().amp[synthChannel];
        check (ok && la.usesShape() && std::abs (lb.lengthMs / la.lengthMs - 0.55f) < 1e-4f && lo.lengthMs == la.lengthMs,
               "global length: the synth amp envelope " + juce::String (la.lengthMs, 1) + " ms -> " + juce::String (lb.lengthMs, 1)
                   + " ms at 0.25; the channel switch off keeps it");
    }
    {
        DrumStaplerProcessor up, down, offTune;
        const bool ok = import (up, "GlobalTune=\"1\"") && import (down, "GlobalTune=\"0\"") && import (offTune, "GlobalTune=\"1\" GlobalTune4=\"0\"");
        DrumStaplerProcessor plain;
        import (plain, "");
        const float base = value (plain, ids::synTune);
        check (ok && value (up, ids::synTune) == base + 12.0f && value (down, ids::synTune) == base - 12.0f && value (offTune, ids::synTune) == base,
               "global tune: the synth tune +12 / -12 semitones, the channel switch off keeps it");
    }
    {
        DrumStaplerProcessor p;
        std::vector<ds::ImportNote> notes;
        const bool ok = import (p, "SampleNormalize1=\"1\" DelayShape=\"0.3\" DelayMode=\"1\" ScatterTimeBPMSwitch=\"1\" ScatterDivision=\"0.5\" "
                                   "ScatterPos4=\"0.25\" ScatterPos1=\"0.5\"", &notes);
        bool estimated = false;
        for (const auto& n : notes)
            estimated = estimated || n.text.contains ("is estimated");
        check (ok && value (p, layerId (0, ids::normalise)) > 0.5f && value (p, layerId (1, ids::normalise)) < 0.5f
                   && std::abs (value (p, ids::pDelayShape) - 0.3f) < 1e-6f && value (p, ids::scSync) > 0.5f
                   && std::abs (value (p, ids::synOffsetBeats) - 0.5f) < 1e-5f && std::abs (value (p, layerId (0, ids::offsetBeats)) - 1.0f) < 1e-5f
                   && ! estimated,
               "import: normalise, delay shape, scatter sync with offsets in beats (division 0.5 = 2 beats) without a note");
        DrumStaplerProcessor q;
        import (q, "ScatterTimeBPMSwitch=\"1\" ScatterDivision=\"0.3\" ScatterPos4=\"0.25\"", &notes);
        estimated = false;
        for (const auto& n : notes)
            estimated = estimated || (n.text.contains ("is estimated") && n.kind == ds::ImportNote::Kind::approximated);
        check (estimated && std::abs (value (q, ids::synOffsetBeats) - 0.25f * (float) sc::scatterSyncRangeBeats (0.3f)) < 1e-5f,
               "import: scatter sync with an unmeasured division gives an approximated note");
    }

    //--- Sound: Normalise brings the file peak to 1; the sync offset follows the tempo
    auto quiet = [&]
    {
        const double sr = 44100.0;
        juce::AudioBuffer<float> b (1, (int) sr / 2);
        b.clear();
        for (int i = 0; i < 200; ++i)
            b.setSample (0, 100 + i, 0.25f * std::sin (juce::MathConstants<float>::twoPi * (float) i / 50.0f));
        auto f = folder.getChildFile ("quiet.wav");
        DrumStaplerProcessor::writeWavFile (b, sr, f);
        return f;
    }();
    auto render = [&] (bool normalise, bool sync, double bpm)
    {
        const double sr = 44100.0;
        auto p = std::make_unique<DrumStaplerProcessor>();
        p->setPlayConfigDetails (0, 2, sr, 512);
        p->loadSampleIntoLayer (0, quiet);
        for (const int ch : { 1, 2 })
            setParam (*p, channelId (ch, ids::mute), 1.0f);
        setParam (*p, layerId (0, ids::normalise), normalise ? 1.0f : 0.0f);
        setParam (*p, ids::scSync, sync ? 1.0f : 0.0f);
        setParam (*p, layerId (0, ids::offsetBeats), 0.5f);
        p->setTestBpm (bpm);
        p->prepareToPlay (sr, 512);
        return renderNotes (*p, sr, 512, 1.0, { 0.0 }, 127);
    };
    auto onset = [] (const juce::AudioBuffer<float>& b)
    {
        for (int i = 0; i < b.getNumSamples(); ++i)
            if (std::abs (b.getSample (0, i)) > 1e-4f)
                return i;
        return -1;
    };
    {
        const auto plainBuf = render (false, false, 120.0), normBuf = render (true, false, 120.0);
        const float ratio = normBuf.getMagnitude (0, 0, normBuf.getNumSamples()) / plainBuf.getMagnitude (0, 0, plainBuf.getNumSamples());
        check (std::abs (ratio - 4.0f) < 0.01f, "normalise: a file with peak 0.25 plays " + juce::String (ratio, 3) + " times louder");
        const int at120 = onset (render (false, true, 120.0)), at90 = onset (render (false, true, 90.0)), free = onset (plainBuf);
        check (free >= 0 && std::abs ((at120 - free) - 11025) <= 2 && std::abs ((at90 - free) - 14700) <= 2,
               "scatter sync: half a beat starts " + juce::String ((at120 - free) / 44.1, 1) + " ms later at 120 BPM, "
                   + juce::String ((at90 - free) / 44.1, 1) + " ms at 90 BPM");
    }

    //--- Editor: SHAPE takes the place of FEEDBACK in the count mode; SYNC shows the knobs in beats
    {
        auto p = std::make_unique<DrumStaplerProcessor>();
        p->setPlayConfigDetails (0, 2, 44100.0, 512);
        p->prepareToPlay (44100.0, 512);
        p->loadSampleIntoLayer (0, sample);
        std::unique_ptr<juce::AudioProcessorEditor> editor (p->createEditor());
        auto& view = p->getEditorViewState();
        auto refresh = [&] { p->sendChangeMessage(); p->dispatchPendingMessages(); };
        auto shownIn = [&] (const juce::Component* c)
        {
            for (; c != nullptr && c != editor.get(); c = c->getParentComponent())
                if (! c->isVisible())
                    return false;
            return c != nullptr;
        };
        auto visible = [&] (const juce::String& id) { return shownIn (findById (*editor, id)); };
        auto bounds = [&] (const juce::String& id)
        {
            auto* c = findById (*editor, id);
            return c == nullptr ? juce::Rectangle<int>() : editor->getLocalArea (c, c->getLocalBounds());
        };
        view = {};
        clickWithMouse (*findById (*editor, "channel-" + ds::ui::channelShortName (View::master)), left);
        clickButton (*editor, "tab-scatter");
        refresh();
        const bool fade = visible ("ctl-" + ids::pDelayFb) && ! visible ("ctl-" + ids::pDelayShape);
        setParam (*p, ids::pDelayMode, 1.0f);
        refresh();
        const bool count = ! visible ("ctl-" + ids::pDelayFb) && visible ("ctl-" + ids::pDelayShape)
                           && bounds ("ctl-" + ids::pDelayShape) == bounds ("ctl-" + ids::pDelayFb) && ! bounds ("ctl-" + ids::pDelayShape).isEmpty();
        check (fade && count, "editor: SHAPE takes the place of FEEDBACK in the count mode");
        setParam (*p, ids::pDelayMode, 0.0f);

        view = {};
        clickWithMouse (*findById (*editor, "channel-S1"), left);
        clickButton (*editor, "tab-scatter");
        refresh();
        const bool msShown = visible ("ctl-" + layerId (0, ids::offset)) && ! visible ("ctl-" + layerId (0, ids::offsetBeats))
                             && visible ("ctl-" + ids::scSync);
        setParam (*p, ids::scSync, 1.0f);
        refresh();
        bool beatsShown = true;
        for (int ch = 0; ch < numChannels; ++ch)
        {
            const auto ms = ch == synthChannel ? ids::synOffset : layerId (ch, ids::offset);
            const auto beats = ch == synthChannel ? ids::synOffsetBeats : layerId (ch, ids::offsetBeats);
            beatsShown = beatsShown && ! visible ("ctl-" + ms) && visible ("ctl-" + beats) && bounds ("ctl-" + ms) == bounds ("ctl-" + beats);
        }
        check (msShown && beatsShown, "editor: SYNC swaps the 4 offsets in ms for the offsets in beats, in the same places");
        setParam (*p, ids::scSync, 0.0f);
        refresh();
        check (writeScreenshot (*editor, outDir.getChildFile ("importrest_scatter.png")), "import rest screenshot");
    }
}

// End point and loop of the sample layers (ERGEBNIS-OFFEN-10 to -12). The measured cases are written here again
// on purpose: a ramp file of 1 s shows where in the file each output sample comes from.
void testSampleLoop (const juce::File& outDir)
{
    std::cout << "\n--- Sample end point and loop ---\n";
    namespace sc = stacker;
    bool macroOk = true;
    for (const auto& [start, end, m, want] : { std::tuple (0.0, 0.5, 0.5f, 1.0), std::tuple (0.0, 0.5, 1.0f, 1.5), std::tuple (0.0, 0.5, -0.5f, 0.25),
                                              std::tuple (0.0, 0.2, -0.5f, 0.1), std::tuple (0.0, 0.75, 0.5f, 1.25), std::tuple (0.25, 0.5, -0.5f, 0.375),
                                              std::tuple (0.25, 0.5, 0.5f, 0.875) })
        macroOk = macroOk && std::abs (sc::modulatedLoopEnd (end, start, m) - want) < 1e-9;
    check (macroOk, "loop macro: the loop end moves by m (1 - start) upwards and m (end - start) downwards (LM1 to LM6, LX11, LX12)");

    const double sr = 44100.0;
    const auto folder = outDir.getChildFile ("sampleloop");
    folder.createDirectory();
    const int frames = (int) sr;
    const auto ramp = folder.getChildFile ("ramp.wav");
    {
        juce::AudioBuffer<float> b (1, frames);
        for (int i = 0; i < frames; ++i)
            b.setSample (0, i, 0.1f + 0.8f * (float) i / (float) frames);
        DrumStaplerProcessor::writeWavFile (b, sr, ramp);
    }
    struct Case { float startPct, endPct; bool loop; float loopEndPct; int repeats; float macro; bool reverse; };
    // Returns the times (s) of the jumps back and the end of the sound.
    auto run = [&] (const Case& c, double seconds, std::vector<double>& jumps)
    {
        auto p = std::make_unique<DrumStaplerProcessor>();
        p->setPlayConfigDetails (0, 2, sr, 512);
        p->loadSampleIntoLayer (0, ramp);
        for (const int ch : { 1, 2 })
            setParam (*p, channelId (ch, ids::mute), 1.0f);
        auto envs = p->getEnvelopes();
        envs.amp[0].mode = ds::EnvelopeMode::off;
        p->setEnvelopes (envs);
        setParam (*p, layerId (0, ids::start), c.startPct * 10.0f);   // 1 s file: % -> ms x 10
        setParam (*p, layerId (0, ids::end), c.endPct);
        setParam (*p, layerId (0, ids::loopOn), c.loop ? 1.0f : 0.0f);
        setParam (*p, layerId (0, ids::loopEnd), c.loopEndPct);
        setParam (*p, layerId (0, ids::loopRepeats), (float) c.repeats);
        setParam (*p, layerId (0, ids::reverse), c.reverse ? 1.0f : 0.0f);
        if (c.macro != 0.0f)
        {
            ds::ModSlots slots;
            slots.add ({ 0, 0, ModTarget::sampleLoop, c.macro, false });
            p->setModSlots (slots);
            setParam (*p, macroId (0), 1.0f);
        }
        p->prepareToPlay (sr, 512);
        const auto out = renderNotes (*p, sr, 512, seconds, { 0.0 }, 127);
        jumps.clear();
        int last = -1;
        for (int i = 1; i < out.getNumSamples(); ++i)
        {
            const float a = out.getSample (0, i - 1), b = out.getSample (0, i);
            if (std::abs (b) > 1e-6f)
                last = i;
            if (std::abs (b) > 1e-6f && (std::abs (a) <= 1e-6f ? i > 1000 : (c.reverse ? b > a + 0.05f * std::abs (a) : b < a - 0.05f * std::abs (a))))
                jumps.push_back (i / sr);   // a jump back, or the restart after silence
        }
        return (last + 1) / sr;
    };
    auto near = [] (double a, double b) { return std::abs (a - b) < 0.002; };
    auto text = [] (const std::vector<double>& jumps, double end)
    {
        juce::String t;
        for (const double j : jumps)
            t << juce::String (j, 3) << " ";
        return "jumps " + (jumps.empty() ? juce::String ("none ") : t) + "end " + juce::String (end, 3) + " s";
    };
    std::vector<double> j;
    {
        const double e = run ({ 0, 75, false, 50, 0, 0, false }, 1.5, j);
        check (j.empty() && near (e, 0.75), "end point: without loop the sample ends at 75 % (LX8; " + text (j, e) + ")");
    }
    {
        const double e = run ({ 0, 75, true, 50, 1, 0, false }, 2.0, j);
        check (j.size() == 1 && near (j[0], 0.5) && near (e, 1.25), "loop: one jump at the loop end, then on to the end point (LR1; " + text (j, e) + ")");
    }
    {
        const double e = run ({ 0, 25, true, 50, 1, 0, false }, 2.0, j);
        check (j.size() == 1 && near (j[0], 0.5) && near (e, 0.75), "loop: the end point is passed over while the loop runs, then holds (LR2; " + text (j, e) + ")");
    }
    {
        const double e = run ({ 0, 75, true, 50, 2, 0, false }, 2.5, j);
        check (j.size() == 2 && near (j[0], 0.5) && near (j[1], 1.0) && near (e, 1.75), "loop: repeats count the jumps (LR3; " + text (j, e) + ")");
    }
    {
        const double e = run ({ 25, 75, true, 50, 1, 0, false }, 2.0, j);
        check (j.size() == 1 && near (j[0], 0.25) && near (e, 0.75), "loop: the jump goes back to the start (LR4; " + text (j, e) + ")");
    }
    {
        const double e = run ({ 0, 100, true, 50, 0, 0, false }, 2.2, j);
        check (j.size() == 4 && near (j[3], 2.0) && near (e, 2.2), "loop: 0 repeats loop endlessly (LB1; " + text (j, e) + ")");
    }
    {
        const double eUp = run ({ 0, 100, true, 50, 0, 0.5f, false }, 2.2, j);
        const bool up = j.size() == 2 && near (j[0], 1.0);
        const double eDown = run ({ 0, 100, true, 50, 0, -0.5f, false }, 1.1, j);
        const bool down = j.size() == 4 && near (j[0], 0.25);
        check (up && down && near (eUp, 2.2) && near (eDown, 1.1), "loop macro: +50 % moves the loop end to 100 %, -50 % to 25 % (LM1, LM2)");
    }
    {
        // Loop end 150 %: the file plays to its end, 0.5 s of silence, then the jump.
        run ({ 0, 100, true, 50, 0, 1.0f, false }, 3.2, j);
        const auto beyond = j;
        const double e = run ({ 0, 100, false, 50, 0, 0, false }, 3.2, j);
        check (near (e, 1.0) && beyond.size() == 2 && near (beyond[0], 1.5) && near (beyond[1], 3.0),
               "loop macro: a loop end beyond the file is silent until the jump (LM3; " + text (beyond, e) + ", without loop the end of the file)");
    }
    {
        const double e = run ({ 50, 100, true, 25, 0, 0, false }, 1.5, j);
        check (j.empty() && e == 0.0, "loop: an endless loop with its end before the start is silent (estimate, LX6; " + text (j, e) + ")");
    }
    {
        const double e = run ({ 0, 100, true, 50, 0, -1.0f, false }, 1.5, j);
        check (j.empty() && e == 0.0, "loop macro: -100 % moves the loop end to the start, silent (LM4; " + text (j, e) + ")");
    }
    {
        const double e = run ({ 50, 100, true, 25, 2, 0, false }, 1.5, j);
        check (j.empty() && near (e, 0.5), "loop: with repeats a loop end before the start plays as no loop (estimate; " + text (j, e) + ")");
    }
    {
        const double e = run ({ 0, 75, true, 50, 1, 0, true }, 2.0, j);
        check (j.size() == 1 && near (j[0], 0.5) && near (e, 1.25), "loop with reverse: the positions count in the playing direction (estimate; " + text (j, e) + ")");
    }

    // Import
    {
        const auto sk = folder.getChildFile ("loop.sk");
        sk.replaceWithText (R"(<?xml version="1.0" encoding="UTF-8"?>
<Stacker SampleLayerPath1="C:\Nowhere\Missing Kick 01.wav" MixerFader1="0.76" SampleLoopMode1="1" SampleLoopEndPhase1="0.6"
  SampleLoopRepeats1="0.02" SampleEndPhase1="0.8" SampleLoopStartPhase1="0.3"
  Mod1Switch="1" Mod1Source="0.4" Mod1Layer="0" Mod1Target="0.111111" Mod1Depth="0.75"/>
)");
        DrumStaplerProcessor p;
        std::vector<ds::ImportNote> notes;
        const bool ok = p.importStackerPreset (sk, notes);
        auto value = [&] (const juce::String& id) { return p.apvts.getRawParameterValue (id)->load(); };
        bool noted = false;
        for (const auto& n : notes)
            noted = noted || n.text.containsIgnoreCase ("loop") || n.text.containsIgnoreCase ("end point") || n.text.containsIgnoreCase ("target");
        const auto slots = p.getModSlots();
        const bool slotOk = slots.num >= 1 && slots.slots[0].target == ModTarget::sampleLoop && slots.slots[0].channel == 0;
        auto* repeats = p.apvts.getParameter (layerId (0, ids::loopRepeats));
        check (ok && value (layerId (0, ids::loopOn)) > 0.5f && std::abs (value (layerId (0, ids::loopEnd)) - 60.0f) < 1e-3f
                   && value (layerId (1, ids::loopOn)) < 0.5f && value (layerId (0, ids::loopRepeats)) == 2.0f
                   && std::abs (value (layerId (0, ids::end)) - 80.0f) < 1e-3f && slotOk && ! noted
                   && repeats != nullptr && repeats->getText (0.0f, 20) == "Endless",
               "import: loop mode, loop end, repeats (stored / 100), end point and the macro on the loop end, without a note");
    }
}

// Order of the insert effects (packages 41, 42, RF1/RF3): the EQ is behind the Clip Filter. A 1 kHz peak of
// -15.6 dB behind a tube clip lowers the fundamental only, so H3/H1 rises by the EQ's own difference of 3 kHz to
// 1 kHz (about +15.5 dB). In front of the clip it would only drive the clip less (fewer harmonics).
void testInsertOrder()
{
    const double sr = 48000.0;
    auto harmonics = [&] (bool withEq)
    {
        ds::LayerFxSetup setup;
        setup.clipOn = true;
        setup.drive = 0.5f;
        setup.model = ds::ClipModel::tube;
        setup.eqOn = withEq;
        setup.bands[0] = { ds::EqMode::peak, 1000.0f, -15.6f, 5.746f };
        setup.bands[1] = { ds::EqMode::peak, 1000.0f, 0.0f, 1.0f };
        ds::LayerFx fx;
        fx.prepare ({ sr, 512, 2 });
        fx.start (setup, sr);
        const int n = 48000, skip = 4800;
        double re1 = 0, im1 = 0, re3 = 0, im3 = 0;
        for (int i = 0; i < n; ++i)
        {
            float l = 0.25f * (float) std::sin (juce::MathConstants<double>::twoPi * 1000.0 * i / sr), r = l;
            fx.process (l, r);
            if (i < skip)
                continue;
            const double w = juce::MathConstants<double>::twoPi * 1000.0 * i / sr;
            re1 += l * std::cos (w);     im1 += l * std::sin (w);
            re3 += l * std::cos (3 * w); im3 += l * std::sin (3 * w);
        }
        return 20.0 * std::log10 (std::hypot (re3, im3) / std::hypot (re1, im1));
    };
    auto eqGainDb = [&] (double hz)
    {
        ds::LayerFxSetup setup;
        setup.eqOn = true;
        setup.bands[0] = { ds::EqMode::peak, 1000.0f, -15.6f, 5.746f };
        setup.bands[1] = { ds::EqMode::peak, 1000.0f, 0.0f, 1.0f };
        ds::LayerFx fx;
        fx.prepare ({ sr, 512, 2 });
        fx.start (setup, sr);
        double in = 0, out = 0;
        for (int i = 0; i < 48000; ++i)
        {
            const float x = (float) std::sin (juce::MathConstants<double>::twoPi * hz * i / sr);
            float l = x, r = x;
            fx.process (l, r);
            if (i >= 4800) { in += x * x; out += l * l; }
        }
        return 10.0 * std::log10 (out / in);
    };
    const double clipOnly = harmonics (false), clipEq = harmonics (true);
    const double expected = eqGainDb (3000.0) - eqGainDb (1000.0);
    check (std::abs ((clipEq - clipOnly) - expected) < 0.2 && expected > 10.0,
           "insert order: the EQ is behind the Clip Filter (H3/H1 " + juce::String (clipOnly, 1) + " -> " + juce::String (clipEq, 1)
               + " dB, change " + juce::String (clipEq - clipOnly, 2) + " dB, EQ 3 kHz - 1 kHz " + juce::String (expected, 2) + " dB)");
}

// Stereo tools of a sample layer (ERGEBNIS-OFFEN-29/30): Matrix -> Phase -> Width with mono limit -> Sample Delay,
// and pan as a linear balance.
void testStereoTools (const juce::File& outDir)
{
    const double sr = 48000.0;
    auto run = [&] (const ds::StereoSetup& setup, float inL, float inR, int n)
    {
        ds::StereoTools t;
        t.prepare();
        t.start (setup, sr);
        float l = 0, r = 0;
        for (int i = 0; i < n; ++i) { l = inL; r = inR; t.process (l, r); }
        return std::pair<float, float> { l, r };
    };
    auto near = [] (std::pair<float, float> a, float l, float r) { return std::abs (a.first - l) < 1e-6f && std::abs (a.second - r) < 1e-6f; };

    ds::StereoSetup m;
    m.stereoOn = true;
    m.mode = ds::StereoMode::swapped;    const auto sw = run (m, 0.3f, -0.2f, 4);
    m.mode = ds::StereoMode::monoLeft;   const auto ml = run (m, 0.3f, -0.2f, 4);
    m.mode = ds::StereoMode::monoRight;  const auto mr = run (m, 0.3f, -0.2f, 4);
    m.mode = ds::StereoMode::swapped; m.phaseLeft = true; const auto sp = run (m, 0.3f, -0.2f, 4);
    m.stereoOn = false;                  const auto off = run (m, 0.3f, -0.2f, 4);
    check (near (sw, -0.2f, 0.3f) && near (ml, 0.3f, 0.3f) && near (mr, -0.2f, -0.2f) && near (sp, 0.2f, 0.3f) && near (off, 0.3f, -0.2f),
           "stereo tools: matrix swaps or copies a side, phase inverts after the matrix, both only with the stereo switch");

    // Width over mid and side, far above the mono limit (9001 Hz, limit 20 Hz).
    auto widthGains = [&] (float w)
    {
        ds::StereoSetup s;
        s.widthOn = true; s.width = w; s.monoHz = 20.0f;
        ds::StereoTools t; t.prepare(); t.start (s, sr);
        double mm = 0, ss = 0, ref = 0;
        for (int i = 0; i < 48000; ++i)
        {
            const float x = (float) std::sin (juce::MathConstants<double>::twoPi * 9001.0 * i / sr);
            float l = x, r = 0.0f;
            t.process (l, r);
            if (i < 4800) continue;
            mm += (l + r) * (l + r); ss += (l - r) * (l - r); ref += x * x;
        }
        return std::pair<double, double> { std::sqrt (mm / ref), std::sqrt (ss / ref) };    // M and S gain (input M = S = x / 2)
    };
    bool widthOk = true;
    juce::String widthText;
    for (float w : { 0.0f, 0.25f, 0.5f, 0.75f, 1.0f })
    {
        const auto g = widthGains (w);
        const double em = ds::stacker::stereoWidthMid (w), es = ds::stacker::stereoWidthSide (w);
        widthOk = widthOk && std::abs (g.first - em) < 2e-3 && std::abs (g.second - es) < 2e-3;
        widthText << " " << juce::String (w, 2) << ": M " << juce::String (g.first, 3) << " S " << juce::String (g.second, 3);
    }
    check (widthOk && std::abs (ds::stacker::stereoWidthSide (1.0f) - 2.99526f) < 2e-5f && std::abs (ds::stacker::stereoWidthSide (0.75f) - 1.99763f) < 2e-5f
               && std::abs (ds::stacker::stereoWidthSide (0.51f) - 1.03991f) < 2e-5f,
           "stereo tools: width M x 1 / 2 (1 - w), S x 2w / 1 + (2w - 1) 10^(6/20)" + widthText);

    // Mono limit at 20 kHz, width 0.5: a 101 Hz tone on the left is mono with M x 1.5, each side 0.75 x.
    {
        ds::StereoSetup s;
        s.widthOn = true; s.width = 0.5f; s.monoHz = ds::stacker::monoFrequencyHz (1.0f);
        ds::StereoTools t; t.prepare(); t.start (s, sr);
        double ll = 0, rr = 0, ref = 0;
        for (int i = 0; i < 96000; ++i)
        {
            const float x = (float) std::sin (juce::MathConstants<double>::twoPi * 101.0 * i / sr);
            float l = x, r = 0.0f;
            t.process (l, r);
            if (i < 48000) continue;
            ll += l * l; rr += r * r; ref += x * x;
        }
        const double gl = std::sqrt (ll / ref), gr = std::sqrt (rr / ref);
        check (std::abs (gl - 0.75) < 0.01 && std::abs (gr - 0.75) < 0.01 && std::abs (s.monoHz - 20000.0f) < 0.5f
                   && std::abs (ds::stacker::monoFrequencyHz (0.5f) - 605.658f) < 0.05f,
               "stereo tools: below the mono limit the layer is mono with M x 1.5 (L " + juce::String (gl, 3) + ", R " + juce::String (gr, 3) + ")");
    }

    // Sample delay in samples: negative delays the left side.
    auto onsets = [&] (int d)
    {
        ds::StereoSetup s; s.delaySamples = d;
        ds::StereoTools t; t.prepare(); t.start (s, sr);
        int ol = -1, or_ = -1;
        for (int i = 0; i < 20; ++i)
        {
            float l = i == 0 ? 1.0f : 0.0f, r = l;
            t.process (l, r);
            if (ol < 0 && l != 0.0f) ol = i;
            if (or_ < 0 && r != 0.0f) or_ = i;
        }
        return std::pair<int, int> { ol, or_ };
    };
    const auto dl = onsets (-5), dr = onsets (7);
    check (dl == std::pair<int, int> { 5, 0 } && dr == std::pair<int, int> { 0, 7 }
               && ds::stacker::sampleDelaySamples (0.0f) == -10000 && ds::stacker::sampleDelaySamples (1.0f) == 10000
               && ds::stacker::sampleDelaySamples (0.5f) == 0,
           "stereo tools: sample delay in samples, left for negative values, up to 10000");

    check (ds::stacker::panGainLeft (0.0f) == 1.0f && ds::stacker::panGainRight (0.0f) == 1.0f
               && ds::stacker::panGainLeft (-1.0f) == 1.0f && ds::stacker::panGainRight (-1.0f) == 0.0f
               && std::abs (ds::stacker::panGainLeft (0.5f) - 0.5f) < 1e-6f && ds::stacker::panGainRight (0.5f) == 1.0f,
           "stereo tools: pan is a linear balance, 0 dB on both sides in the centre");

    // Import: all stereo controls of the layer; Global Width moves the layer width when its width switch is on.
    const auto folder = outDir.getChildFile ("stereo");
    folder.createDirectory();
    auto import = [&] (const juce::String& name, const juce::String& attributes)
    {
        const auto file = folder.getChildFile (name + ".sk");
        file.replaceWithText ("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<Stacker SampleLayerPath1=\"C:\\Nowhere\\Kick 01.wav\" "
                              + attributes + "/>\n");
        auto p = std::make_unique<DrumStaplerProcessor>();
        std::vector<ds::ImportNote> notes;
        return p->importStackerPreset (file, notes) ? std::move (p) : std::unique_ptr<DrumStaplerProcessor>();
    };
    auto value = [] (DrumStaplerProcessor& p, const juce::String& id) { return p.apvts.getRawParameterValue (layerId (0, id))->load(); };
    auto all = import ("all", "StereoSwitch1=\"1\" StereoMode1=\"0.3333\" PhaseInvertL1=\"1\" PhaseInvertR1=\"0\" WidthSwitch1=\"1\" "
                              "StereoWidth1=\"0.25\" GlobalWidth=\"0.75\" MonoFrequency1=\"0.5\" SampleDelay1=\"0.25\"");
    auto noGlobal = import ("noglobal", "WidthSwitch1=\"1\" StereoWidth1=\"0.25\" GlobalWidth=\"0.75\" GlobalWidth1=\"0\"");
    check (all != nullptr && noGlobal != nullptr && value (*all, ids::stereoOn) > 0.5f && (int) value (*all, ids::stereoMode) == 1
               && value (*all, ids::phaseLeft) > 0.5f && value (*all, ids::phaseRight) < 0.5f && value (*all, ids::widthOn) > 0.5f
               && std::abs (value (*all, ids::width) - 0.75f) < 1e-6f && std::abs (value (*all, ids::monoFreq) - 605.66f) < 0.1f
               && (int) value (*all, ids::sampleDelay) == -1192 && std::abs (value (*noGlobal, ids::width) - 0.25f) < 1e-6f,
           "stereo tools: import of matrix, phase, width with Global Width, mono limit and sample delay");
}

// Flanger (ERGEBNIS-OFFEN-31, -33 to -41): echoes, negative feedback, through-zero, shapes, conversions, import.
void testFlanger (const juce::File& outDir)
{
    const double sr = 48000.0;
    namespace sc = ds::stacker;
    auto impulse = [&] (const ds::FlangerSetup& setup, int n)
    {
        ds::Flanger f;
        f.prepare (sr);
        f.start (setup, sr);
        std::vector<float> out ((size_t) n);
        for (int i = 0; i < n; ++i)
        {
            float l = i == 0 ? 1.0f : 0.0f, r = l;
            f.process (l, r);
            out[(size_t) i] = l;
        }
        return out;
    };

    // FW1 / FW2: depth 0, D = 1 ms (48 samples), feedback 0.5 (displayed 0.4995), mix 0.5.
    ds::FlangerSetup s;
    s.on = true; s.depth = 0.0f; s.delayMs = 1.0f; s.mix = 0.5f;
    s.feedback = sc::flangerFeedbackGain (0.4995f, false);
    const auto pos = impulse (s, 200);
    s.feedback = sc::flangerFeedbackGain (0.4995f, true);
    const auto neg = impulse (s, 200);
    const bool echoes = std::abs (pos[0] - 0.5f) < 1e-6f && std::abs (pos[48] - 0.5f) < 1e-6f && std::abs (pos[96] - 0.3736f) < 0.001f
                        && std::abs (pos[144] - 0.2791f) < 0.001f && std::abs (pos[47]) < 1e-6f && std::abs (neg[96] + pos[96]) < 1e-6f
                        && std::abs (neg[144] - pos[144]) < 1e-6f;
    check (echoes, "flanger: echoes every D with g = f^0.42 per round trip, the negative switch turns the sign (96: "
                       + juce::String (pos[96], 4) + " / " + juce::String (neg[96], 4) + ", 144: " + juce::String (pos[144], 4) + ")");

    // FX5B: through-zero delays the dry signal by D as well; with depth 0 both arrive at 48.
    s.throughZero = true; s.feedback = 0.0f;
    const auto tz = impulse (s, 100);
    s.throughZero = false;
    const auto normal = impulse (s, 100);
    check (std::abs (tz[0]) < 1e-6f && std::abs (tz[48] - 1.0f) < 1e-6f && std::abs (normal[0] - 0.5f) < 1e-6f && std::abs (normal[48] - 0.5f) < 1e-6f,
           "flanger: Normal keeps the dry signal, Through-Zero delays it by D");

    // Shapes at the start of a period (FZ1 to FZ6) and in the middle.
    using Sh = ds::FlangerShape;
    auto mv = [] (Sh sh, double p) { return ds::Flanger::movement (sh, p, 0.8f); };
    const bool shapes = std::abs (mv (Sh::sine, 0.0) - 0.5f) < 1e-6f && mv (Sh::sine, 0.01) > 0.5f && std::abs (mv (Sh::sine, 0.25) - 1.0f) < 1e-6f
                        && std::abs (mv (Sh::triangle, 0.0) - 0.5f) < 1e-6f && std::abs (mv (Sh::triangle, 0.25) - 1.0f) < 1e-6f
                        && std::abs (mv (Sh::triangle, 0.75)) < 1e-6f && mv (Sh::sawUp, 0.0) == 0.0f && std::abs (mv (Sh::sawUp, 0.5) - 0.5f) < 1e-6f
                        && mv (Sh::sawDown, 0.0) == 1.0f && mv (Sh::square, 0.25) == 0.0f && mv (Sh::square, 0.75) == 1.0f
                        && mv (Sh::random, 0.3) == 0.8f;
    float lo = 1.0f, hi = 0.0f;
    for (std::uint32_t i = 0; i < 1000; ++i)
    {
        lo = std::min (lo, ds::Flanger::randomStep (i));
        hi = std::max (hi, ds::Flanger::randomStep (i));
    }
    check (shapes && lo >= 0.5f && lo < 0.51f && hi <= 1.0f && hi > 0.99f && ds::Flanger::randomStep (7) == ds::Flanger::randomStep (7),
           "flanger: six shapes start as measured; random steps from a fixed sequence between 0.5 and 1");

    // Movement in Normal mode: delay from D to D + 25 ms * depth (FY1: 48 to 89.58 samples).
    {
        ds::FlangerSetup m;
        m.on = true; m.delayMs = 1.0f; m.depth = sc::flangerDepth (0.1f); m.mix = 1.0f; m.periodSeconds = 0.05;
        ds::Flanger f; f.prepare (sr); f.start (m, sr);
        // A ramp shows the delay: out = in (t - d) for a slope of 1 per sample.
        double dMin = 1e9, dMax = -1e9;
        for (int i = 0; i < 9600; ++i)
        {
            float l = (float) i, r = l;
            f.process (l, r);
            if (i > 200) { dMin = std::min (dMin, i - (double) l); dMax = std::max (dMax, i - (double) l); }
        }
        check (std::abs (dMin - 48.0) < 0.01 && std::abs (dMax - 89.58) < 0.02,
               "flanger: Normal moves from D to D + 1200 a samples (" + juce::String (dMin, 2) + " to " + juce::String (dMax, 2) + ")");
    }

    // Conversions of the stored values.
    juce::StringArray wrong;
    if (std::abs (sc::flangerDelayMs (0.28636807f) - 1.0f) > 1e-5f || std::abs (sc::flangerDelayMs (0.5f) - 2.98007f) > 1e-4f) wrong.add ("delay");
    if (std::abs (sc::flangerDepth (0.1f) - 0.0346534f) > 1e-6f || std::abs (sc::flangerDepth (0.5f) - 0.268941f) > 1e-6f) wrong.add ("depth");
    if (std::abs (sc::flangerPeriodSeconds (0.0f) - 0.05) > 1e-9 || std::abs (sc::flangerPeriodSeconds (0.5f) - 1.1283) > 1e-4
        || std::abs (sc::flangerPeriodSeconds (1.0f) - 60.0) > 1e-9) wrong.add ("period");
    if (sc::flangerSyncStep (0.45f) != 4 || sc::flangerSyncStep (0.59f) != 5 || sc::flangerSyncStep (0.99f) != 9 || sc::flangerSyncStep (1.0f) != 10
        || sc::flangerSyncQuarters (5) != 1.0 || sc::flangerSyncQuarters (10) != 16.0) wrong.add ("sync");
    if (std::abs (sc::flangerFeedbackGain (0.24975f, false) - 0.5584f) > 3e-4f || std::abs (sc::flangerFeedbackGain (0.8991f, true) + 0.9563f) > 3e-4f) wrong.add ("feedback");
    if (sc::flangerShapeIndex (0.2f) != 1 || sc::flangerShapeIndex (1.0f) != 5) wrong.add ("shape");
    check (wrong.isEmpty(), "flanger: delay, depth, period, sync, feedback and shape as measured" + (wrong.isEmpty() ? juce::String() : ": " + wrong.joinIntoString (", ")));

    // Import
    const auto folder = outDir.getChildFile ("flanger");
    folder.createDirectory();
    auto import = [&] (const juce::String& name, const juce::String& attributes, std::vector<ds::ImportNote>& notes)
    {
        const auto file = folder.getChildFile (name + ".sk");
        file.replaceWithText ("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<Stacker SampleLayerPath1=\"C:\\Nowhere\\Kick 01.wav\" " + attributes + "/>\n");
        auto p = std::make_unique<DrumStaplerProcessor>();
        return p->importStackerPreset (file, notes) ? std::move (p) : std::unique_ptr<DrumStaplerProcessor>();
    };
    auto value = [] (DrumStaplerProcessor& p, const juce::String& id) { return p.apvts.getRawParameterValue (channelId (0, id))->load(); };
    std::vector<ds::ImportNote> notes, defaultNotes, lowPassNotes;
    auto all = import ("all", "FlangerSwitch1=\"1\" FlangerMode1=\"1\" FlangerDelay1=\"0.5\" FlangerModRate1=\"0.5\" FlangerModSource1=\"0.4\" "
                              "FlangerModSpeed1=\"0.55\" FlangerSync1=\"1\" FlangerTriplet1=\"1\" FlangerOscRetrigger1=\"1\" FlangerModPhase1=\"0.25\" "
                              "FlangerFeedback1=\"0.9\" FlangerFeedbackMode1=\"1\" FlangerMix1=\"0.26\"", notes);
    auto defaults = import ("defaults", "FlangerSwitch1=\"1\"", defaultNotes);
    auto lowPass = import ("lowpass", "FlangerSwitch1=\"1\" FlangerLowPass1=\"0.5\"", lowPassNotes);
    auto hasNote = [] (const std::vector<ds::ImportNote>& n, const juce::String& text)
    {
        for (const auto& note : n)
            if (note.text.contains (text))
                return true;
        return false;
    };
    const bool ok = all != nullptr && defaults != nullptr && lowPass != nullptr && value (*all, ids::flOn) > 0.5f && (int) value (*all, ids::flMode) == 1
                    && std::abs (value (*all, ids::flDelay) - 2.98007f) < 1e-4f && std::abs (value (*all, ids::flDepth) - 0.268941f) < 1e-5f
                    && (int) value (*all, ids::flShape) == 2 && (int) value (*all, ids::flNote) == 5 && value (*all, ids::flSync) > 0.5f
                    && value (*all, ids::flTriplet) > 0.5f && value (*all, ids::flRetrig) > 0.5f && std::abs (value (*all, ids::flPhase) - 0.25f) < 1e-6f
                    && std::abs (value (*all, ids::flFeedback) - 0.8991f) < 1e-5f && value (*all, ids::flNegative) > 0.5f
                    && std::abs (value (*all, ids::flMix) - 0.26f) < 1e-6f
                    && value (*defaults, ids::flDelay) == 1.0f && std::abs (value (*defaults, ids::flDepth) - 0.1f) < 1e-7f
                    && value (*defaults, ids::flRetrig) < 0.5f && std::abs (value (*defaults, ids::flPeriod) - 1.128273f) < 1e-6f
                    && ! hasNote (notes, "Flanger") && ! hasNote (defaultNotes, "low pass") && ! hasNote (lowPassNotes, "low pass");
    check (ok, "flanger: import of all controls; defaults of Stacker give the defaults of DrumStapler; the low pass (no effect in Stacker) gives no note");
}

// Echo count mode of the delay (ERGEBNIS-OFFEN-46, -48, -49): N echoes at full level, width, import.
// Digitize (ERGEBNIS-OFFEN-55, -57): hold length, grid, free-running hold grid, Rate 1, noise, mix, import.
void testDigitize (const juce::File& outDir)
{
    using ds::Digitize;
    // Hold length at 48 and 44.1 kHz (DZ, DY, DQ).
    const bool hold48 = Digitize::holdSamples (0.0f, 48000.0) == 1 && Digitize::holdSamples (0.25f, 48000.0) == 6
                        && Digitize::holdSamples (0.5f, 48000.0) == 17 && Digitize::holdSamples (0.75f, 48000.0) == 59
                        && Digitize::holdSamples (0.875f, 48000.0) == 131 && Digitize::holdSamples (31.0f / 32.0f, 48000.0) == 310
                        && Digitize::holdSamples (0.999f, 48000.0) == 472 && Digitize::holdSamples (1.0f, 48000.0) == 0;
    const bool hold44 = Digitize::holdSamples (0.25f, 44100.0) == 5 && Digitize::holdSamples (0.5f, 44100.0) == 16
                        && Digitize::holdSamples (0.75f, 44100.0) == 54 && Digitize::holdSamples (0.875f, 44100.0) == 120
                        && Digitize::holdSamples (0.999f, 44100.0) == 433;
    // Grid: 0.5 (e^(2b) - 1) / (e^2 - 1); at Bits 0.75 the output step 0.10119 with the layer level 0.371379.
    const bool grid = Digitize::gridStep (0.0f) == 0.0f && std::abs (Digitize::gridStep (1.0f) - 0.5f) < 1e-6f
                      && std::abs (Digitize::gridStep (0.75f) * 0.371379f - 0.10119f) < 2e-5f;
    check (hold48 && hold44 && grid, "digitize: hold length as measured at 48 and 44.1 kHz, grid of the bits");

    auto run = [] (ds::DigitizeSetup setup, int length, auto input)
    {
        Digitize d;
        d.start (setup, 48000.0);
        std::vector<float> out;
        for (int i = 0; i < length; ++i)
        {
            float l = input (i), r = l;
            d.process (l, r);
            out.push_back (l);
        }
        return out;
    };
    auto sine = [] (int i) { return (float) std::sin (2.0 * juce::MathConstants<double>::pi * 1000.0 * i / 48000.0); };

    // Hold: every 17 samples a new value at multiples of 17 since the start of processing; before the first, 0.
    {
        ds::DigitizeSetup s;
        s.on = true; s.rate = 0.5f; s.clock = 5;
        const auto out = run (s, 100, sine);
        auto near = [] (float a, float b) { return std::abs (a - b) < 1e-6f; };
        bool ok = out[0] == 0.0f && out[11] == 0.0f && near (out[12], sine (12)) && near (out[28], sine (12)) && near (out[29], sine (29));
        check (ok, "digitize: hold grid runs from the start of processing (new values at 12, 29, ... for a note at sample 5)");
    }
    // Rate 1: one value, taken 32 samples after the note.
    {
        ds::DigitizeSetup s;
        s.on = true; s.rate = 1.0f;
        const auto out = run (s, 400, sine);
        check (out[31] == 0.0f && std::abs (out[32] - sine (32)) < 1e-6f && std::abs (out[399] - sine (32)) < 1e-6f, "digitize: Rate 1 holds the value 32 samples after the note");
    }
    // Bits and mix: the output lies on the grid; mix 0.5 gives the middle.
    {
        ds::DigitizeSetup s;
        s.on = true; s.bits = 0.75f;
        const auto out = run (s, 200, sine);
        const float q = Digitize::gridStep (0.75f);
        bool onGrid = true;
        for (auto v : out)
            onGrid = onGrid && std::abs (v / q - std::round (v / q)) < 1e-4f;
        s.mix = 0.5f;
        const auto half = run (s, 200, sine);
        check (onGrid && std::abs (half[37] - 0.5f * (out[37] + sine (37))) < 1e-6f, "digitize: bits round to the grid, mix is linear");
    }
    // Noise follows the level of the input: silent without input, about 0.25 x mean |x| at Noise 1, half at mix 0.5.
    {
        ds::DigitizeSetup s;
        s.on = true; s.noise = 1.0f;
        const auto silent = run (s, 4800, [] (int) { return 0.0f; });
        const auto noisy = run (s, 48000, sine);
        double peak = 0.0;
        for (int i = 24000; i < 48000; ++i)
            peak = std::max (peak, (double) std::abs (noisy[(size_t) i] - sine (i)));
        s.mix = 0.5f;
        const auto halfNoise = run (s, 48000, sine);
        const double ratio = (halfNoise[30001] - 0.5 * (noisy[30001] + sine (30001)) == 0.0) ? 1.0 : 0.0;
        const bool silentOk = std::all_of (silent.begin(), silent.end(), [] (float v) { return v == 0.0f; });
        check (silentOk && peak > 0.14 && peak < 0.1715 && ratio == 1.0,
               "digitize: noise follows the input (silent without it, peak " + juce::String (peak, 4) + " at mean |x| 0.637), only in the wet part");
    }
    // Import: the controls as stored, no note.
    {
        const auto folder = outDir.getChildFile ("digitize");
        folder.createDirectory();
        const auto file = folder.getChildFile ("digitize.sk");
        file.replaceWithText ("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<Stacker SampleLayerPath1=\"C:\\Nowhere\\Kick 01.wav\" "
                              "LoFiSwitch1=\"1\" LoFiBits1=\"0.75\" LoFiRate1=\"0.5\" LoFiNoise1=\"0.25\" LoFiMix1=\"0.6\" "
                              "SynthActive=\"1\" LoFiSwitch4=\"1\" LoFiRate4=\"0.25\"/>\n");
        std::vector<ds::ImportNote> notes;
        DrumStaplerProcessor p;
        const bool ok = p.importStackerPreset (file, notes);
        auto v = [&p] (int ch, const juce::String& id) { return p.apvts.getRawParameterValue (channelId (ch, id))->load(); };
        bool note = false;
        for (const auto& n : notes)
            note = note || n.text.contains ("Digitize");
        check (ok && v (0, ids::dgOn) > 0.5f && std::abs (v (0, ids::dgBits) - 0.75f) < 1e-6f && std::abs (v (0, ids::dgRate) - 0.5f) < 1e-6f
                   && std::abs (v (0, ids::dgNoise) - 0.25f) < 1e-6f && std::abs (v (0, ids::dgMix) - 0.6f) < 1e-6f
                   && v (synthChannel, ids::dgOn) > 0.5f && std::abs (v (synthChannel, ids::dgRate) - 0.25f) < 1e-6f
                   && v (1, ids::dgOn) < 0.5f && ! note,
               "digitize: import of all controls on a layer and the synth, without a note");
    }
}

// Sends per channel and the impulse return as in Stacker (ERGEBNIS-OFFEN-63, -64).
void testImpulseSends (const juce::File& outDir)
{
    std::cout << "\n--- Sends and impulse return ---\n";
    namespace sc = stacker;
    constexpr double sr = 48000.0;
    constexpr int blockSize = 512;
    auto db = [] (double g) { return juce::Decibels::gainToDecibels (g, -200.0); };
    check (std::abs (db (sc::sendGain (0.5)) + 11.41) < 0.01 && std::abs (db (sc::sendGain (0.25)) + 19.87) < 0.01
               && sc::sendGain (0.0) == 0.0 && std::abs (sc::sendGain (1.0) - 1.0) < 1e-12,
           "sends: gain (e^2x - 1) / (e^2 - 1), 0.5 = -11.41 dB, 0.25 = -19.87 dB (RT30 to RT32)");
    check (sc::impulseStep (0.0f) == 0 && sc::impulseStep (0.24f) == 0 && sc::impulseStep (0.25f) == 1 && sc::impulseStep (0.5f) == 1
               && sc::impulseStep (0.74f) == 1 && sc::impulseStep (0.75f) == 2 && sc::impulseStep (1.0f) == 2
               && sc::impulseSpeed (0) == 0.5 && sc::impulseSpeed (1) == 1.0 && sc::impulseSpeed (2) == 2.0
               && sc::impulseHighPassHz (0) == 0.0 && sc::impulseHighPassHz (1) == 252.0 && sc::impulseHighPassHz (2) == 813.0,
           "impulse: three steps floor (2x + 0.5) for Tune (half, normal, double) and HiPass (off, 252 Hz, 813 Hz) (RH)");

    //--- The voice: each layer goes to the sends with its own gains.
    {
        auto d = std::make_shared<SampleData>();
        d->sampleRate = sr;
        d->buffer.setSize (1, 4800);
        for (int i = 0; i < 4800; ++i)
            d->buffer.setSample (0, i, std::sin ((float) i * 0.05f) * 0.5f);
        DrumVoice v;
        v.prepare (sr, blockSize);
        VoiceSetup setup;
        auto& L = setup.layers[0];
        L.active = true;
        L.data = d;
        L.gainL = L.gainR = 1.0f;
        L.ampEnv.mode = EnvelopeMode::off;
        L.sendDelay = 0.25f;
        L.sendRoom = 0.5f;
        v.start (60, setup, 1);
        juce::AudioBuffer<float> out (2, 4096), sends (4, 4096);
        out.clear();
        sends.clear();
        float peaks[numChannels] {};
        for (int pos = 0; pos < out.getNumSamples(); pos += blockSize)
            v.render (out, sends, pos, juce::jmin (blockSize, out.getNumSamples() - pos), peaks);
        double err = 0.0, level = 0.0;
        for (int i = 0; i < out.getNumSamples(); ++i)
            for (int ch = 0; ch < 2; ++ch)
            {
                const double o = out.getSample (ch, i);
                level = std::max (level, std::abs (o));
                err = std::max ({ err, std::abs (sends.getSample (ch, i) - 0.25 * o), std::abs (sends.getSample (2 + ch, i) - 0.5 * o) });
            }
        check (level > 0.1 && err < 1e-6, "sends: the voice adds each layer to the delay send (x 0.25) and the room send (x 0.5), max error "
                                               + juce::String (err, 9));
    }

    //--- The impulse return: a 44.1 kHz file with 2000 samples, left 0.5 at sample 100, right 0.25 at sample 300.
    const auto folder = outDir.getChildFile ("impulse-sends");
    folder.createDirectory();
    const auto irFile = folder.getChildFile ("clicks_44k.wav");
    {
        juce::AudioBuffer<float> ir (2, 2000);
        ir.clear();
        ir.setSample (0, 100, 0.5f);
        ir.setSample (1, 300, 0.25f);
        DrumStaplerProcessor::writeWavFile (ir, 44100.0, irFile);
    }
    {
        FxChain chain;
        const bool initialLoad = chain.loadImpulse (irFile);
        chain.prepare (sr, blockSize);
        check (initialLoad && chain.currentImpulseSize() == 2000, "impulse handoff: loaded before the first block");

        std::atomic<bool> running { true }, finite { true };
        std::atomic<int> observedSize { -1 };
        std::thread audio ([&]
        {
            FxSettings settings;
            settings.roomMix = 1.0f;
            settings.duck = 0.0f;
            juce::AudioBuffer<float> output (2, blockSize), sends (4, blockSize);
            sends.clear();
            sends.setSample (2, 0, 0.5f);
            sends.setSample (3, 0, 0.5f);
            while (running.load())
            {
                output.clear();
                chain.process (output, sends, blockSize, settings);
                if (! analyse (output).finite)
                    finite.store (false);
                observedSize.store (chain.currentImpulseSize());
                juce::Thread::sleep (1);
            }
        });

        auto waitForSize = [&] (int size)
        {
            for (int attempt = 0; attempt < 400; ++attempt)
            {
                if (observedSize.load() == size)
                    return true;
                juce::Thread::sleep (5);
            }
            return false;
        };
        const bool started = waitForSize (2000);
        ImpulseShape shape;
        shape.end = 0.75f;
        chain.setImpulseShape (shape);
        shape.end = 0.5f;
        chain.setImpulseShape (shape);
        const bool reshaped = waitForSize (1000);
        const bool removed = ! chain.loadImpulse ({}) && waitForSize (0);
        const bool restored = chain.loadImpulse (irFile) && waitForSize (2000);
        running.store (false);
        audio.join();

        check (started && reshaped && removed && restored && finite.load(),
               "impulse handoff: reshape, remove and reload during audio processing");
        chain.prepare (44100.0, blockSize);
        check (chain.currentImpulseSize() == 2000, "impulse handoff: a host rate change preserves the impulse sample count");
    }
    // Send B gets a unit impulse at sample 0; the dry signal is silent. Returns the output.
    auto runReturn = [&] (ImpulseShape shape, int highPass, int total)
    {
        FxChain chain;
        chain.prepare (sr, blockSize);
        chain.loadImpulse (irFile, shape);
        FxSettings s;
        s.roomMix = 1.0f;
        s.duck = 0.0f;
        s.delayMix = 0.0f;
        s.impulseHighPass = highPass;
        juce::AudioBuffer<float> buf (2, blockSize), sends (4, blockSize);
        // Before the file is in use the convolution has an impulse of 1 sample; then it fades over 0.05 s.
        for (int t = 0; t < 300 && chain.currentImpulseSize() <= 1; ++t)
        {
            buf.clear();
            sends.clear();
            chain.process (buf, sends, blockSize, s);
            juce::Thread::sleep (5);
        }
        for (int t = 0; t < 10; ++t)
        {
            buf.clear();
            sends.clear();
            chain.process (buf, sends, blockSize, s);
        }
        chain.reset();
        juce::AudioBuffer<float> out (2, total);
        for (int pos = 0; pos < total; pos += blockSize)
        {
            const int n = juce::jmin (blockSize, total - pos);
            buf.clear();
            sends.clear();
            if (pos == 0)
            {
                sends.setSample (2, 0, 1.0f);
                sends.setSample (3, 0, 1.0f);
            }
            chain.process (buf, sends, n, s);
            for (int ch = 0; ch < 2; ++ch)
                out.copyFrom (ch, pos, buf, ch, 0, n);
        }
        return std::make_pair (out, chain.currentImpulseSize());
    };
    auto peakAt = [] (const juce::AudioBuffer<float>& b, int ch)
    {
        int at = 0;
        for (int i = 1; i < b.getNumSamples(); ++i)
            if (std::abs (b.getSample (ch, i)) > std::abs (b.getSample (ch, at)))
                at = i;
        return at;
    };
    const int lat = sc::impulseLatencySamples;
    {
        const auto [out, size] = runReturn ({}, 0, 8192);
        // The right channel comes one sample earlier (RH, RT): its click at 300 is heard at 299.
        check (size == 2000 && peakAt (out, 0) == lat + 100 && peakAt (out, 1) == lat + 299
                   && std::abs (out.getSample (0, lat + 100) - 0.5f) < 1e-3f && std::abs (out.getSample (1, lat + 299) - 0.25f) < 1e-3f,
               "impulse: the file sample by sample (44.1 kHz file at 48 kHz, no rate conversion), not normalised, "
               + juce::String (lat) + " samples after the dry signal: left " + juce::String (out.getSample (0, lat + 100), 4) + " at "
                   + juce::String (peakAt (out, 0) - lat) + ", right " + juce::String (out.getSample (1, lat + 299), 4) + " at "
                   + juce::String (peakAt (out, 1) - lat) + " (RH)");
    }
    {
        ImpulseShape start;
        start.start = 0.05f;   // from sample 100
        const auto [a, sizeA] = runReturn (start, 0, 8192);
        ImpulseShape end;
        end.end = 0.1f;        // up to sample 200: the right click is gone
        const auto [b, sizeB] = runReturn (end, 0, 8192);
        check (sizeA == 1900 && peakAt (a, 0) == lat && peakAt (a, 1) == lat + 199 && std::abs (a.getSample (0, lat) - 0.5f) < 1e-3f
                   && sizeB == 200 && b.getMagnitude (1, 0, b.getNumSamples()) < 1e-4f && peakAt (b, 0) == lat + 100,
               "impulse: Start and End cut the file at floor (Start N) and floor (End N), the return still starts after the same delay (RH6 to RH12)");
    }
    {
        ImpulseShape half, twice;
        half.tuneStep = 0;
        twice.tuneStep = 2;
        const auto [a, sizeA] = runReturn (half, 0, 8192);
        const auto [b, sizeB] = runReturn (twice, 0, 8192);
        // Half: every sample kept, 5-point interpolation between them, 4 samples later: the click (L 0.5 at 100)
        // lands at 204, with 0.467 x 0.5 before and 0.703 x 0.5 after it. Double: the odd samples only, so the clicks at the even samples
        // 100 and 300 are dropped.
        check (sizeA == 4004 && peakAt (a, 0) == lat + 204 && std::abs (a.getSample (0, lat + 204) - 0.5f) < 1e-3f
                   && std::abs (a.getSample (0, lat + 203) - 0.2335f) < 1e-3f && std::abs (a.getSample (0, lat + 205) - 0.3515f) < 1e-3f
                   && sizeB == 1001 && b.getMagnitude (0, b.getNumSamples()) < 1e-4f,
               "impulse: Tune half speed = 5-point interpolation (click at " + juce::String (peakAt (a, 0) - lat)
                   + ", level " + juce::String (a.getSample (0, peakAt (a, 0)), 3) + "), double = odd samples, no level change (RH13, RH14)");
    }
    {
        // High pass: the DC sum of the return goes to 0; at the corner frequency -3 dB.
        auto gainAt = [&] (const juce::AudioBuffer<float>& b, double hz)
        {
            std::complex<double> sum;
            for (int i = 0; i < b.getNumSamples(); ++i)
                sum += (double) b.getSample (0, i) * std::polar (1.0, -juce::MathConstants<double>::twoPi * hz * i / sr);
            return std::abs (sum);
        };
        const auto [off, s0] = runReturn ({}, 0, 48000);
        const auto [low, s1] = runReturn ({}, 1, 48000);
        const auto [mid, s2] = runReturn ({}, 2, 48000);
        const double c1 = db (gainAt (low, 252.0) / gainAt (off, 252.0)), c2 = db (gainAt (mid, 813.0) / gainAt (off, 813.0));
        const double l1 = db (gainAt (low, 100.0) / gainAt (off, 100.0));
        check (std::abs (c1 + 3.01) < 0.1 && std::abs (c2 + 3.01) < 0.1 && std::abs (l1 + 16.1) < 0.3 && gainAt (low, 0.0) < 1e-3,
               "impulse: HiPass is a 2nd order Butterworth: -3 dB at 252 Hz (" + juce::String (c1, 2) + ") and 813 Hz ("
                   + juce::String (c2, 2) + "), " + juce::String (l1, 1) + " dB at 100 Hz (RH: -15.8)");
    }

    //--- Import: sends per channel, return levels, impulse settings
    {
        const auto sk = folder.getChildFile ("sends.sk");
        sk.replaceWithText ("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<Stacker SynthActive=\"1\" MixerSendA1=\"0.5\" MixerSendB1=\"0.25\" "
                            "MixerSendA4=\"0\" MixerSendB4=\"1\" MixerFader6=\"0.5\" ReverbHiPass=\"1\" ReverbTune=\"0.2\" "
                            "ReverbStartPhase=\"0.1\" ReverbEndPhase=\"0.9\" ReverbImpulsePath=\"C:\\Nowhere\\Room.wav\"/>\n");
        DrumStaplerProcessor p;
        std::vector<ds::ImportNote> notes;
        const bool ok = p.importStackerPreset (sk, notes);
        auto value = [&p] (const juce::String& id) { return p.apvts.getRawParameterValue (id)->load(); };
        check (ok && std::abs (value (channelId (0, ids::sendDelay)) - 0.5f) < 1e-4f && std::abs (value (channelId (0, ids::sendRoom)) - 0.25f) < 1e-4f
                   && value (channelId (synthChannel, ids::sendDelay)) < 1e-4f && std::abs (value (channelId (synthChannel, ids::sendRoom)) - 1.0f) < 1e-4f
                   && std::abs (value (ids::pRoomMix) - juce::Decibels::decibelsToGain (sc::channelFaderDb (0.5f))) < 1e-4f
                   && (int) value (ids::pRoomHiPass) == 2 && (int) value (ids::pRoomTune) == 0
                   && std::abs (value (ids::pRoomStart) - 0.1f) < 1e-4f && std::abs (value (ids::pRoomEnd) - 0.9f) < 1e-4f,
               "import: the sends of each channel, Room Mix = fader 6 (without the send), HiPass, Tune, Start and End");
    }
    {
        // HN: without an impulse file Stacker has no reverb; the algorithmic room stays off.
        const auto sk = folder.getChildFile ("noimpulse.sk");
        sk.replaceWithText ("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<Stacker SynthActive=\"1\" MixerSendB4=\"1\" MixerFader6=\"0.76\"/>\n");
        DrumStaplerProcessor p;
        std::vector<ds::ImportNote> notes;
        const bool ok = p.importStackerPreset (sk, notes);
        check (ok && p.apvts.getRawParameterValue (ids::pRoomMix)->load() == 0.0f && ! p.getImpulseFile().existsAsFile(),
               "import: without an impulse file the room is off (HN)");
    }
}

// Return channels of the delay and the room: filter, EQ band 1 and pump (ERGEBNIS-OFFEN-63, -64).
void testReturns (const juce::File& outDir)
{
    std::cout << "\n--- Returns (filter, EQ, pump) ---\n";
    namespace sc = stacker;
    constexpr double sr = 48000.0;
    constexpr int blockSize = 512;

    // FxChain alone: send A carries the input, the dry signal is silent; returns the output.
    auto runChain = [&] (const FxSettings& s, const std::function<float (int)>& input, int total, std::vector<int> notes = {},
                         const std::function<float (int)>& dryInput = nullptr)
    {
        ds::FxChain chain;
        chain.prepare (sr, blockSize);
        juce::AudioBuffer<float> out (2, total), block (2, blockSize), sends (4, blockSize);
        for (int pos = 0; pos < total; pos += blockSize)
        {
            const int n = juce::jmin (blockSize, total - pos);
            block.clear();
            sends.clear();
            for (int i = 0; i < n; ++i)
            {
                const float x = input (pos + i);
                sends.setSample (0, i, x);
                sends.setSample (1, i, x);
                sends.setSample (2, i, x);
                sends.setSample (3, i, x);
                if (dryInput != nullptr)
                {
                    block.setSample (0, i, dryInput (pos + i));
                    block.setSample (1, i, dryInput (pos + i));
                }
            }
            for (int t : notes)
                if (t >= pos && t < pos + n)
                    chain.noteStarted (t - pos);
            chain.process (block, sends, n, s);
            for (int ch = 0; ch < 2; ++ch)
                out.copyFrom (ch, pos, block, ch, 0, n);
        }
        return out;
    };
    FxSettings base;
    base.duck = 0.0f;
    base.delaySeconds = 0.05;
    base.delayFeedback = 0.6f;
    base.delayTone = 20000.0f;
    base.delayMix = 1.0f;
    base.roomMix = 0.0f;
    const int total = (int) (0.5 * sr);
    juce::Random rnd (3);
    std::vector<float> noise ((size_t) total);
    for (int i = 0; i < (int) (0.02 * sr); ++i)
        noise[(size_t) i] = rnd.nextFloat() * 2.0f - 1.0f;
    // Silence after the burst: some runs are longer than the vector (reading past its end gave random values).
    const auto noiseIn = [&] (int i) { return i < (int) noise.size() ? noise[(size_t) i] : 0.0f; };

    // Filter and EQ sit behind the feedback: the return with them = the return without them, filtered once (RT11 to RT13).
    {
        auto withFilter = base;
        withFilter.returns[0].filter = { true, sc::filterFrequencyHz (0.25f), 0.707f, sc::filterFrequencyHz (0.5f), 0.707f, 1 };
        withFilter.returns[0].eqOn = true;
        withFilter.returns[0].eq = { EqMode::peak, 214.0f, 15.56f, 1.0f };
        const auto plain = runChain (base, noiseIn, total);
        const auto filtered = runChain (withFilter, noiseIn, total);
        ChannelFilter f;
        f.prepare ({ sr, (juce::uint32) blockSize, 2 });
        f.start (withFilter.returns[0].filter, sr);
        EqBand eq;
        eq.set (withFilter.returns[0].eq, sr);
        double d = 0.0, e = 1e-30;
        for (int i = 0; i < total; ++i)
        {
            float l = plain.getSample (0, i), r = plain.getSample (1, i);
            f.process (l, r);
            l = eq.process (l, 0);
            d += juce::square ((double) filtered.getSample (0, i) - l);
            e += juce::square ((double) l);
        }
        const double dist = 10.0 * std::log10 (d / e + 1e-30);
        // The echoes are equal: echo 1 and echo 3 of the filtered return have the same shape (feedback 0.6 -> 0.36).
        double e1 = 0.0, e3 = 0.0, x13 = 0.0;
        const int d0 = (int) (0.05 * sr);
        for (int i = 0; i < d0; ++i)
        {
            const double a = filtered.getSample (0, d0 + i), b = filtered.getSample (0, 3 * d0 + i);
            e1 += a * a;
            e3 += b * b;
            x13 += a * b;
        }
        check (dist < -100.0 && std::abs (x13 / std::sqrt (e1 * e3 + 1e-30) - 1.0) < 1e-4,
               "returns: filter and EQ band 1 act behind the delay feedback, every echo the same (" + juce::String (dist, 1) + " dB) (RT11 to RT13)");

        // Moving a control does not reset the filter: no jump at the block border.
        auto moved = withFilter;
        moved.returns[0].filter.highCut *= 1.001f;
        ds::FxChain chain;
        chain.prepare (sr, blockSize);
        juce::AudioBuffer<float> block (2, blockSize), sends (4, blockSize);
        float last = 0.0f, jump = 0.0f;
        for (int b = 0; b < 20; ++b)
        {
            block.clear();
            sends.clear();
            for (int i = 0; i < blockSize; ++i)
                for (int ch = 0; ch < 2; ++ch)
                    sends.setSample (ch, i, std::sin ((float) (b * blockSize + i) * 0.01f));
            chain.process (block, sends, blockSize, b < 10 ? withFilter : moved);
            if (b == 10)
                jump = std::abs (block.getSample (0, 0) - last);
            last = block.getSample (0, blockSize - 1);
        }
        check (jump < 0.02f, "returns: a moving filter control keeps the state (step " + juce::String (jump, 4) + ")");
    }

    // Pump: g = 1 - depth (1 - e); e from 1 to 0 over its length, the last level holds (RU4, RU8).
    auto pumpSettings = [&] (int r, float depth, bool loop, std::initializer_list<float> levels)
    {
        auto s = base;
        s.delayFeedback = 0.0f;
        s.delaySeconds = 0.001;
        if (r == 1)
        {
            s.delayMix = 0.0f;
            s.roomMix = 1.0f;
        }
        auto& R = s.returns[(size_t) r];
        R.pump.mode = EnvelopeMode::shape;
        R.pump.division = 4;
        R.pump.shape.numPoints = (int) levels.size();
        int i = 0;
        for (float l : levels)
        {
            R.pump.shape.level[(size_t) i] = l;
            R.pump.shape.pos[(size_t) i] = (float) i / (float) (levels.size() - 1);
            R.pump.shape.curve[(size_t) i] = 0.5f;
            ++i;
        }
        R.pumpDepth = depth;
        R.pumpLoop = loop;
        R.pumpSamples = 8000;                   // 1/3 beat at 120 BPM (RU12)
        return s;
    };
    {
        const auto one = [] (int) { return 1.0f; };
        const int n = (int) (0.6 * sr);
        const auto full = runChain (pumpSettings (0, 1.0f, false, { 1.0f, 0.0f }), one, n, { 0 });
        const auto half = runChain (pumpSettings (0, 0.5f, false, { 1.0f, 0.0f }), one, n, { 0 });
        const auto none = runChain (pumpSettings (0, 0.0f, false, { 1.0f, 0.0f }), one, n, { 0 });
        const auto plain = runChain (base, one, n, { 0 });
        // The delay return of a constant input: 1 after 1 ms (48 samples). At sample t the pump is e (t) = 1 - t / 8000.
        const int t = 4000;
        const float g = full.getSample (0, t), gHalf = half.getSample (0, t), unity = none.getSample (0, t);
        const float end = full.getSample (0, 10000), endHalf = half.getSample (0, 10000);
        const auto distance = [&] (const juce::AudioBuffer<float>& a, const juce::AudioBuffer<float>& b)
        {
            float m = 0.0f;
            for (int i = 0; i < n; ++i)
                m = juce::jmax (m, std::abs (a.getSample (0, i) - b.getSample (0, i)));
            return m;
        };
        auto noPump = base;
        noPump.delayFeedback = 0.0f;
        noPump.delaySeconds = 0.001;
        const auto plainShort = runChain (noPump, one, n, { 0 });
        check (std::abs (g - 0.5f) < 1e-3f && std::abs (gHalf - 0.75f) < 1e-3f && std::abs (end) < 1e-6f && std::abs (endHalf - 0.5f) < 1e-4f
                   && distance (none, plainShort) == 0.0f && plain.getNumSamples() == n,
               "pump: g = 1 - depth (1 - e): " + juce::String (g, 4) + " / " + juce::String (gHalf, 4) + " in the middle, "
                   + juce::String (end, 4) + " / " + juce::String (endHalf, 4) + " after the end; depth 0 changes nothing (RU4, RU8, RT15) ("
                   + juce::String (unity, 3) + ")");

        // LOOP: a sawtooth with the period of the length (RU12); a note starts the envelope again (RU16).
        const auto loop = runChain (pumpSettings (0, 1.0f, true, { 1.0f, 0.5f, 0.0f }), one, n, { 0 });
        const auto again = runChain (pumpSettings (0, 1.0f, false, { 1.0f, 0.0f }), one, n, { 0, 20000 });
        check (std::abs (loop.getSample (0, 8000 + 4000) - 0.5f) < 1e-3f && std::abs (loop.getSample (0, 16000 + 2000) - 0.75f) < 1e-3f
                   && std::abs (again.getSample (0, 19999)) < 1e-6f && std::abs (again.getSample (0, 20000) - 1.0f) < 1e-6f
                   && std::abs (again.getSample (0, 24000) - 0.5f) < 1e-3f,
               "pump: LOOP repeats the envelope after its length (RU12), a note starts it again at its sample (RU16)");

        // The room pump acts on the room return only, the delay pump on the delay only (RU9, RU11); the dry signal stays.
        auto delayPumpOnRoom = pumpSettings (1, 0.0f, false, { 1.0f, 0.0f });
        delayPumpOnRoom.returns[0] = pumpSettings (0, 1.0f, false, { 1.0f, 0.0f }).returns[0];
        auto roomPump = pumpSettings (1, 1.0f, false, { 1.0f, 0.0f });
        const auto sine = [] (int i) { return 0.5f * std::sin ((float) i * 0.05f); };
        const auto dryOnly = runChain (roomPump, [] (int) { return 0.0f; }, n, { 0 }, sine);
        float dryDiff = 0.0f;
        for (int i = 0; i < n; ++i)
            dryDiff = juce::jmax (dryDiff, std::abs (dryOnly.getSample (0, i) - sine (i)));
        const auto roomA = runChain (delayPumpOnRoom, noiseIn, n, { 0 });
        auto roomPlain = delayPumpOnRoom;
        roomPlain.returns[0] = {};
        const auto roomB = runChain (roomPlain, noiseIn, n, { 0 });
        const auto roomC = runChain (roomPump, noiseIn, n, { 0 });
        const float delayPumpOnRoomDiff = distance (roomA, roomB), roomPumpDiff = distance (roomC, roomB);
        check (dryDiff < 1e-6f && delayPumpOnRoomDiff == 0.0f && roomPumpDiff > 0.01f,
               "pump: the delay pump does not act on the room, the room pump does; the dry signal stays (RU9, RU11) (dry "
                   + juce::String (dryDiff, 9) + ", delay pump on the room " + juce::String (delayPumpOnRoomDiff, 9) + ", room pump "
                   + juce::String (roomPumpDiff, 4) + ")");
    }

    // Processor: the MIDI note starts the pump again; the length follows the tempo (120 BPM without host).
    {
        const auto sine = writeTestSample (outDir, "returns_sine.wav", 220.0f, 20.0f, false);
        auto render = [&] (float send)
        {
            auto p = std::make_unique<DrumStaplerProcessor>();
            p->setPlayConfigDetails (0, 2, sr, blockSize);
            p->prepareToPlay (sr, blockSize);
            p->loadSampleIntoLayer (0, sine);
            setParam (*p, channelId (0, ids::sendDelay), send);
            setParam (*p, ids::pDelaySyncOn, 0.0f);
            setParam (*p, ids::pDelayFree, 1.0f);
            setParam (*p, ids::pDelayFb, 0.0f);
            setParam (*p, ids::pDelayMix, 1.0f);
            setParam (*p, ids::pDelayTone, 20000.0f);
            setParam (*p, ids::pDuck, 0.0f);
            setParam (*p, returnId (0, ids::pumpDepth), 1.0f);
            auto envs = p->getEnvelopes();
            envs.amp[0] = LayerEnvelope { EnvelopeMode::off };
            envs.pump[0].mode = EnvelopeMode::shape;
            envs.pump[0].division = 4;
            envs.pump[0].shape.numPoints = 2;
            envs.pump[0].shape.level = { 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f };
            envs.pump[0].shape.pos = { 0.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f };
            p->setEnvelopes (envs);
            return renderNotes (*p, sr, blockSize, 0.5, { 0.0, 0.3 });
        };
        const auto wet = render (1.0f), dry = render (0.0f);
        auto rms = [&] (double from, double to)
        {
            double e = 0.0;
            for (int i = (int) (from * sr); i < (int) (to * sr); ++i)
                e += juce::square ((double) wet.getSample (0, i) - dry.getSample (0, i));
            return 10.0 * std::log10 (e / ((to - from) * sr) + 1e-30);
        };
        const double during = rms (0.02, 0.06), after = rms (0.2, 0.29), restarted = rms (0.31, 0.35);
        check (after < -100.0 && during > -30.0 && restarted > -30.0,
               "pump: the note of the processor starts it again (" + juce::String (during, 1) + " / " + juce::String (after, 1) + " / "
                   + juce::String (restarted, 1) + " dB), length 1/3 beat at 120 BPM");
    }

    // Import: channels 5 and 6 as the layers; band 2 not read; the pumps with Switch, AmpDepth and Loop.
    {
        const auto folder = outDir.getChildFile ("returns");
        folder.createDirectory();
        const auto file = folder.getChildFile ("Returns.sk");
        file.replaceWithText (R"(<?xml version="1.0" encoding="UTF-8"?>
<Stacker SampleLayerPath1="C:\Nowhere\Kick 01.wav" MixerFader1="0.76" MixerSendA1="0.5" MixerSendB1="0.5"
  FilterBandSwitch5="1" FilterBandLo5="0.25" FilterBandHi5="0.8" FilterBandSlope5="0.5"
  FilterBandSwitch6="1" FilterBandLo6="0" FilterBandHi6="0.5" FilterBandSlope6="1" FilterBandHiQ6="1"
  EQSwitch6="1" EQMode16="0.5" EQFrequency16="0.25" EQGain16="1" EQQ16="0.5" EQGain26="0"
  FXBPMEnv2Switch="1" FXBPMEnv2AmpDepth="0.5" FXBPMEnv2Loop="0" FXBPMEnv2Division="0.4" FXBPMEnv2EndPoint="0.142857"
  FXBPMEnv2Level1="1" FXBPMEnv2Level2="0" FXBPMEnv2Time1="1"
  FXBPMEnv3Switch="1" FXBPMEnv3AmpDepth="1" FXBPMEnv3Loop="1"/>
)");
        DrumStaplerProcessor p;
        std::vector<ds::ImportNote> notes;
        const bool ok = p.importStackerPreset (file, notes);
        auto v = [&] (const juce::String& id) { return p.apvts.getRawParameterValue (id)->load(); };
        const auto envs = p.getEnvelopes();
        bool returnNote = false;
        for (const auto& n : notes)
            returnNote |= n.text.contains ("return");
        const bool filters = v (returnId (0, ids::filterOn)) > 0.5f && std::abs (v (returnId (0, ids::lowCut)) - sc::filterFrequencyHz (0.25f)) < 0.5f
                             && std::abs (v (returnId (0, ids::highCut)) - sc::filterFrequencyHz (0.8f)) < 5.0f
                             && (int) v (returnId (0, ids::filterSlope)) == sc::filterSlopeIndex (0.5f)
                             && v (returnId (1, ids::filterOn)) > 0.5f && std::abs (v (returnId (1, ids::highCut)) - sc::filterFrequencyHz (0.5f)) < 1.0f
                             && std::abs (v (returnId (1, ids::highRes)) - juce::jmin (10.0f, sc::filterResonanceQ (1.0f))) < 0.01f;
        const bool eq = v (returnId (0, ids::eqOn)) < 0.5f && v (returnId (1, ids::eqOn)) > 0.5f
                        && (int) v (returnId (1, ids::eq1Mode)) == sc::eqMode (0.5f)
                        && std::abs (v (returnId (1, ids::eq1Freq)) - sc::eqFrequencyHz (0.25f)) < 0.5f
                        && std::abs (v (returnId (1, ids::eq1Gain)) - sc::eqGainDb (1.0f)) < 0.01f;
        const bool pumps = envs.pump[0].usesShape() && envs.pump[0].division == sc::noiseDivisionStep (0.4f) && envs.pump[0].shape.numPoints == 2
                           && std::abs (v (returnId (0, ids::pumpDepth)) - 0.5f) < 1e-4f && v (returnId (0, ids::pumpLoop)) < 0.5f
                           && envs.pump[1].usesShape() && v (returnId (1, ids::pumpDepth)) > 0.999f && v (returnId (1, ids::pumpLoop)) > 0.5f
                           // missing values: Default.sk (Division 0.4726 = step 4, 1 -> 0.5 -> 0)
                           && envs.pump[1].division == 4 && envs.pump[1].shape.numPoints == 3 && std::abs (envs.pump[1].shape.level[1] - 0.5f) < 1e-6f;
        check (ok && filters && eq && pumps && ! returnNote,
               "returns import: filter and EQ band 1 of channels 5 and 6, the pumps FXBPMEnv2 / 3 with AmpDepth, Loop and Default.sk values, no note"
                   + juce::String (ok && filters && eq && pumps && ! returnNote ? "" : juce::String (" (") + (ok ? "" : "read ") + (filters ? "" : "filter ")
                                   + (eq ? "" : "eq ") + (pumps ? "" : "pump ") + (returnNote ? "note" : "") + ")"));

        // Switch off: no pump, also with AmpDepth 1 (ESTIMATE); missing attributes: Default.sk (delay: Switch 1, AmpDepth 0, Loop 1).
        const auto off = folder.getChildFile ("Returns off.sk");
        off.replaceWithText (R"(<?xml version="1.0" encoding="UTF-8"?>
<Stacker SampleLayerPath1="C:\Nowhere\Kick 01.wav" MixerSendB1="0.5" FXBPMEnv3Switch="0" FXBPMEnv3AmpDepth="1"/>
)");
        DrumStaplerProcessor q;
        std::vector<ds::ImportNote> n2;
        const bool ok2 = q.importStackerPreset (off, n2);
        FxSettings fs;
        const auto e2 = q.getEnvelopes();
        check (ok2 && ! e2.pump[1].usesShape() && ! e2.pump[0].usesShape() && q.apvts.getRawParameterValue (returnId (0, ids::pumpDepth))->load() < 1e-6f,
               "returns import: Switch off gives no pump (ESTIMATE); without attributes the pumps are off");

        // State: the pump envelopes and the return parameters are kept.
        juce::MemoryBlock state;
        p.getStateInformation (state);
        DrumStaplerProcessor r;
        r.setStateInformation (state.getData(), (int) state.getSize());
        const auto er = r.getEnvelopes();
        auto same = [] (const PumpEnvelope& a, const PumpEnvelope& b)
        {
            bool eqShape = a.mode == b.mode && a.division == b.division && a.shape.numPoints == b.shape.numPoints;
            for (int i = 0; i < a.shape.numPoints; ++i)
                eqShape = eqShape && std::abs (a.shape.level[(size_t) i] - b.shape.level[(size_t) i]) < 1e-6f
                          && std::abs (a.shape.pos[(size_t) i] - b.shape.pos[(size_t) i]) < 1e-6f;
            return eqShape;
        };
        check (same (er.pump[0], envs.pump[0]) && same (er.pump[1], envs.pump[1])
                   && std::abs (r.apvts.getRawParameterValue (returnId (1, ids::eq1Gain))->load() - v (returnId (1, ids::eq1Gain))) < 1e-6f
                   && r.apvts.getRawParameterValue (returnId (1, ids::pumpLoop))->load() > 0.5f,
               "returns: the state keeps the pump envelopes and the return controls");
    }
}

void testModEnvelopes (const juce::File& outDir)
{
    std::cout << "\n--- Mod envelopes (sources of the modulation slots) ---\n";
    namespace sc = stacker;
    constexpr double sr = 48000.0;
    constexpr int blockSize = 512;

    check (sc::modEnvelopeIndex (0.0f) == 0 && sc::modEnvelopeIndex (0.1f) == 1 && sc::modEnvelopeIndex (1.0f / 6.0f) == 2
               && sc::modEnvelopeIndex (1.0f / 3.0f) == 3 && sc::modEnvelopeIndex (0.4f) == -1 && sc::modEnvelopeIndex (0.9f) == -1
               && sc::modMacroIndex (1.0f / 3.0f) == -1 && std::abs (sc::noiseEnvelopeBeats (8) - 16.0 / 3.0) < 1e-12
               && std::abs (sc::noiseEnvelopeBeats (3) - 1.0 / 6.0) < 1e-12,
           "mod envelopes: source round (10 x) 0..3 = Mod 1..4 (1/6 = Mod 3, 1/3 = Mod 4), length as the noise envelope (HK)");

    // Noise on S1 through the high cut at control position 0.25; a slot moves it.
    const auto noise = writeTestSample (outDir, "modenv_noise.wav", 0.0f, 100.0f, true);
    auto shape = [] (std::initializer_list<float> levels, int division)
    {
        ModEnvelope e;
        e.mode = EnvelopeMode::shape;
        e.division = division;
        e.shape.numPoints = (int) levels.size();
        int i = 0;
        for (float l : levels)
        {
            e.shape.level[(size_t) i] = l;
            e.shape.pos[(size_t) i] = levels.size() > 1 ? (float) i / (float) (levels.size() - 1) : 0.0f;
            ++i;
        }
        return e;
    };
    auto render = [&] (const ModSlots& slots, const ModEnvelope& env, float macro, double seconds = 0.4)
    {
        auto p = std::make_unique<DrumStaplerProcessor>();
        p->setPlayConfigDetails (0, 2, sr, blockSize);
        p->prepareToPlay (sr, blockSize);
        p->loadSampleIntoLayer (0, noise);
        setParam (*p, channelId (0, ids::filterOn), 1.0f);
        setParam (*p, channelId (0, ids::highCut), sc::filterFrequencyHz (0.25f));
        setParam (*p, macroId (0), macro);
        auto envs = p->getEnvelopes();
        envs.amp[0] = LayerEnvelope { EnvelopeMode::off };
        envs.mod[0] = env;
        p->setEnvelopes (envs);
        p->setModSlots (slots);
        p->releaseResources();
        p->prepareToPlay (sr, blockSize);
        return renderNotes (*p, sr, blockSize, seconds, { 0.0 });
    };
    auto distanceDb = [&] (const juce::AudioBuffer<float>& a, const juce::AudioBuffer<float>& b, double from, double to)
    {
        double d = 0.0, e = 1e-30;
        for (int i = (int) (from * sr); i < (int) (to * sr); ++i)
        {
            const double x = a.getSample (0, i), y = b.getSample (0, i);
            d += (x - y) * (x - y);
            e += y * y;
        }
        return 10.0 * std::log10 (d / e + 1e-30);
    };
    ModSlot envSlot { 0, 0, ModTarget::highCut, 1.0f, false };
    envSlot.envelope = 0;
    ModSlots envSlots, macroSlots, none;
    envSlots.add (envSlot);
    macroSlots.add ({ 0, 0, ModTarget::highCut, 1.0f, false });
    {
        // Pan (target 1 on a sample layer): the sum adds to the pan -1..1 (MP1: macro +0.5 -> left -6.02 dB;
        // HK5: mod envelope flat 1 -> left silent; HK11: flat 0.5 -> left -6.02 dB).
        auto levels = [&] (const juce::AudioBuffer<float>& b, int ch)
        {
            double e = 1e-30;
            for (int i = (int) (0.05 * sr); i < (int) (0.35 * sr); ++i)
                e += (double) b.getSample (ch, i) * b.getSample (ch, i);
            return 10.0 * std::log10 (e);
        };
        ModSlots panMacro, panEnv;
        panMacro.add ({ 0, 0, ModTarget::samplePan, 1.0f, false });
        ModSlot e1 { 0, 0, ModTarget::samplePan, 1.0f, false };
        e1.envelope = 0;
        panEnv.add (e1);
        const auto off = render (none, ModEnvelope(), 0.0f);
        const auto mac = render (panMacro, ModEnvelope(), 0.5f);
        const auto full = render (panEnv, shape ({ 1.0f, 1.0f, 1.0f }, 8), 0.0f);
        const auto half = render (panEnv, shape ({ 0.5f, 0.5f, 0.5f }, 8), 0.0f);
        const double macL = levels (mac, 0) - levels (off, 0), macR = levels (mac, 1) - levels (off, 1);
        const double fullL = levels (full, 0) - levels (off, 0), halfL = levels (half, 0) - levels (off, 0);
        check (std::abs (macL + 6.02) < 0.05 && std::abs (macR) < 0.05 && fullL < -100.0 && std::abs (halfL + 6.02) < 0.05,
               "pan macro and mod envelope: the sum adds to the pan (macro 0.5: left " + juce::String (macL, 2) + " dB, right "
                   + juce::String (macR, 2) + " dB; envelope 1: left " + juce::String (fullL, 1) + " dB; 0.5: " + juce::String (halfL, 2)
                   + " dB) (MP1, HK5, HK11)");
    }
    {
        // A flat envelope at 0.5 is the macro at 0.5 after the start (HK10, HK11); it starts from 0 (HK5).
        const auto env = render (envSlots, shape ({ 0.5f, 0.5f, 0.5f }, 8), 0.0f);
        const auto mac = render (macroSlots, ModEnvelope(), 0.5f);
        const auto off = render (none, ModEnvelope(), 0.0f);
        const double late = distanceDb (env, mac, 0.02, 0.4);
        const double start = distanceDb (env, mac, 0.0, 0.0005);
        check (late < -80.0 && start > -30.0,
               "mod envelope: flat 0.5 = macro 0.5 after the start (" + juce::String (late, 1) + " dB), different in the first 0.5 ms ("
                   + juce::String (start, 1) + " dB) (HK5, HK10, HK11)");
        // BI: 2e - 1 = 0 at e = 0.5, so no movement.
        auto bi = envSlots;
        bi.slots[0].bipolar = true;
        const double biDist = distanceDb (render (bi, shape ({ 0.5f, 0.5f, 0.5f }, 8), 0.0f), off, 0.02, 0.4);
        check (biDist < -80.0, "mod envelope: BI uses 2e - 1 (" + juce::String (biDist, 1) + " dB) (HK8)");

        // A slot that is off plays like no slot (mod envelope and macro).
        auto offEnv = envSlots, offMacro = macroSlots;
        offEnv.slots[0].on = offMacro.slots[0].on = false;
        const auto a = render (offEnv, shape ({ 0.0f, 1.0f }, 3), 0.0f);
        const auto b = render (offMacro, ModEnvelope(), 1.0f);
        float maxDiff = 0.0f;
        for (int i = 0; i < off.getNumSamples(); ++i)
            maxDiff = std::max ({ maxDiff, std::abs (a.getSample (0, i) - off.getSample (0, i)), std::abs (b.getSample (0, i) - off.getSample (0, i)) });
        check (maxDiff == 0.0f, "mod envelope: a slot that is off moves nothing (" + juce::String (maxDiff) + ")");
    }
    {
        // A ramp 0 -> 1 over 1/6 beat (83 ms at 120 BPM) holds 1 after its end = the macro at 1 (HK4, HK9).
        const auto env = render (envSlots, shape ({ 0.0f, 1.0f }, 3), 0.0f);
        const auto mac = render (macroSlots, ModEnvelope(), 1.0f);
        const auto off = render (none, ModEnvelope(), 0.0f);
        const double held = distanceDb (env, mac, 0.15, 0.4);
        const double early = distanceDb (env, off, 0.0, 0.002);
        const double mid = distanceDb (env, mac, 0.03, 0.05);
        check (held < -80.0 && early < -20.0 && mid > -20.0,
               "mod envelope: a ramp over 1/6 beat holds its last level (" + juce::String (held, 1) + " dB to the macro at 1), starts at 0 ("
                   + juce::String (early, 1) + " dB to no slot) (HK4, HK9)");
    }
    {
        // LOOP: the position starts again after the length (ERGEBNIS-OFFEN-45/47, ML1, BT1).
        ModEnvelope looped;
        looped.loop = true;
        const ModEnvelope once;
        check (std::abs (looped.phaseAt (5000.0, 4000.0) - 0.25) < 1e-12 && std::abs (looped.phaseAt (12000.0, 4000.0)) < 1e-12
                   && std::abs (once.phaseAt (5000.0, 4000.0) - 1.25) < 1e-12,
               "mod envelope loop: position modulo the length, without loop it runs past the end (the last level holds)");

        // A ramp 0 -> 1 over 1/6 beat (4000 samples at 120 BPM): with LOOP it is low again shortly after each
        // length (e about 0.05, the high cut already moves with that), without LOOP it holds 1 there.
        auto ramp = shape ({ 0.0f, 1.0f }, 3);
        auto rampLoop = ramp;
        rampLoop.loop = true;
        const auto held = render (envSlots, ramp, 0.0f);
        const auto loop = render (envSlots, rampLoop, 0.0f);
        const auto off = render (none, ModEnvelope(), 0.0f);
        const auto mac = render (macroSlots, ModEnvelope(), 1.0f);
        const double T = 4000.0 / sr;
        const double loopLow = distanceDb (loop, off, 2.0 * T + 0.004, 2.0 * T + 0.006);
        const double heldLow = distanceDb (held, off, 2.0 * T + 0.004, 2.0 * T + 0.006);
        const double loopHigh = distanceDb (loop, mac, 3.0 * T - 0.004, 3.0 * T - 0.001);
        const double same = distanceDb (loop, held, 0.0, T - 0.001);
        const double loopEarly = distanceDb (loop, off, 2.0 * T + 0.004, 2.0 * T + 0.0045);
        check (loopLow < heldLow - 20.0 && loopEarly < loopLow && loopHigh < -20.0 && same < -100.0,
               "mod envelope loop: the ramp starts again after each length (ML1, BT1) (" + juce::String (loopLow, 1) + " dB to no slot after the 2nd start, held "
                   + juce::String (heldLow, 1) + " dB; " + juce::String (loopHigh, 1) + " dB to the macro at 1 before the 3rd start), the first run is the same ("
                   + juce::String (same, 1) + " dB)");
    }
    {
        // The slots and envelopes are saved with the state.
        auto p = std::make_unique<DrumStaplerProcessor>();
        p->setModSlots (envSlots);
        auto envs = p->getEnvelopes();
        envs.mod[2] = shape ({ 0.2f, 0.9f, 0.4f }, 6);
        envs.mod[2].loop = true;
        p->setEnvelopes (envs);
        juce::MemoryBlock state;
        p->getStateInformation (state);
        auto q = std::make_unique<DrumStaplerProcessor>();
        q->setStateInformation (state.getData(), (int) state.getSize());
        const auto slots = q->getModSlots();
        const auto m = q->getEnvelopes().mod[2];
        check (slots.num == 1 && slots.slots[0].envelope == 0 && slots.slots[0].target == ModTarget::highCut && m.usesShape()
                   && m.division == 6 && m.shape.numPoints == 3 && std::abs (m.shape.level[1] - 0.9f) < 1e-5f && m.loop
                   && ! q->getEnvelopes().mod[0].usesShape() && ! q->getEnvelopes().mod[0].loop,
               "mod envelope: slots, envelopes and LOOP are saved with the state");
    }
    {
        // Import: BPMEnv1..4, the source, a looping envelope (Mod 2, slot 4) and an unsupported target.
        const auto folder = outDir.getChildFile ("modenv");
        folder.createDirectory();
        const auto file = folder.getChildFile ("modenv.sk");
        auto slot = [] (int n, float source, int layer, int target, const char* depth)
        {
            const auto m = "Mod" + juce::String (n);
            return m + "Switch=\"1\" " + m + "Source=\"" + juce::String (source, 6) + "\" " + m + "Layer=\"" + juce::String (layer / 5.0, 6)
                   + "\" " + m + "Target=\"" + juce::String (target / 27.0, 6) + "\" " + m + "Depth=\"" + depth + "\" " + m + "Polarity=\"0\" ";
        };
        file.replaceWithText ("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<Stacker SampleLayerPath1=\"C:\\Nowhere\\Kick 01.wav\" "
                              "SynthActive=\"1\" PitchEnv4Switch=\"1\" PitchEnv4HzMode=\"1\" "
                              "BPMEnv1Switch=\"1\" BPMEnv1Loop=\"0\" BPMEnv1Division=\"0.8\" BPMEnv1EndPoint=\"0.142857\" BPMEnv1Level1=\"0\" "
                              "BPMEnv1Level2=\"1\" BPMEnv1Time1=\"1\" BPMEnv1Curve1=\"0.2\" "
                              "BPMEnv3Switch=\"1\" BPMEnv3Loop=\"0\" BPMEnv4Switch=\"1\" BPMEnv4Loop=\"0\" BPMEnv2Switch=\"1\" BPMEnv2Loop=\"1\" "
                              + slot (1, 0.0f, 0, 26, "1") + slot (2, 1.0f / 6.0f, 3, 1, "0.75") + slot (3, 1.0f / 3.0f, 0, 25, "0.25")
                              + slot (4, 0.1f, 0, 26, "1") + slot (5, 0.0f, 0, 0, "1") + "/>\n");
        auto p = std::make_unique<DrumStaplerProcessor>();
        std::vector<ds::ImportNote> notes;
        const bool ok = p->importStackerPreset (file, notes);
        juce::StringArray texts;
        for (const auto& n : notes)
            texts.add (n.text);
        const auto all = texts.joinIntoString (" | ");
        const auto slots = p->getModSlots();
        const auto e1 = p->getEnvelopes().mod[0];
        const bool slotsOk = slots.num == 4 && slots.slots[0].envelope == 0 && slots.slots[0].target == ModTarget::highCut
                             && slots.slots[1].envelope == 2 && slots.slots[1].channel == synthChannel && slots.slots[1].target == ModTarget::synthWave
                             && std::abs (slots.slots[1].amount - 0.5f) < 1e-5f && slots.slots[2].envelope == 3
                             && slots.slots[2].target == ModTarget::lowCut && std::abs (slots.slots[2].amount + 0.5f) < 1e-5f
                             && slots.slots[3].envelope == 1 && slots.slots[3].target == ModTarget::highCut;
        const auto envs = p->getEnvelopes();
        const bool loopOk = envs.mod[1].loop && ! envs.mod[0].loop && ! envs.mod[2].loop && ! envs.mod[3].loop;
        const bool envOk = e1.usesShape() && e1.division == 8 && e1.shape.numPoints == 2 && std::abs (e1.shape.level[1] - 1.0f) < 1e-6f
                           && std::abs (e1.shape.curve[0] - 0.2f) < 1e-6f;
        check (ok && slotsOk && envOk && loopOk && ! all.contains ("source other than a macro")
                   && all.contains ("1 mod envelope slot(s) with a target") && ! all.contains ("Hz mode"),
               "import: BPMEnv1..4 and their slots (Mod 3, Mod 4 by 1/6 and 1/3), Loop of Mod 2 read, the Tune target is not "
               "converted, no Hz mode note (ERGEBNIS-OFFEN-62, -65): " + all);
    }
}

void testGate (const juce::File& outDir)
{
    std::cout << "\n--- Gate (note-off fades all voices) ---\n";
    namespace sc = stacker;
    constexpr double sr = 48000.0;
    constexpr int blockSize = 512;
    const int N = sc::gateSamples (sr);
    check (N == 2400 && sc::gateSamples (44100.0) == 2205 && std::abs (sc::gateOutputFade (N - 1, N) - 0.001) < 1e-12
               && std::abs (sc::gateEnvelopeValue (0.239669) - 0.7935) < 1e-3 && std::abs (sc::gateEnvelopeFade (1.0, N, N)) < 1e-12
               && std::abs (sc::gateEnvelopeFade (0.5, 0, N) - 1.0) < 1e-12,
           "gate: 50 ms at every sample rate, output fade to -60 dB, E of level 0.5 = 0.7935 (GE3)");

    const auto tone = writeTestSample (outDir, "gate_tone.wav", 300.0f, 100.0f, false);
    // A flat envelope: two equal points, the third (last) at the end; 10 s long.
    auto flat = [] (float gain)
    {
        LayerEnvelope e;
        e.mode = EnvelopeMode::shape;
        e.lengthMs = 10000.0f;
        e.shape.numPoints = 3;
        e.shape.level = { gain, gain, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f };
        e.shape.pos = { 0.0f, 0.99f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f };
        return e;
    };
    // kind 0: sample layer without amp envelope; 1: sample layer, flat envelope at level 0.5; 2: synth with a flat envelope 1;
    // 3: synth noise alone.
    auto make = [&] (int kind, bool gateOn)
    {
        auto p = std::make_unique<DrumStaplerProcessor>();
        p->setPlayConfigDetails (0, 2, sr, blockSize);
        p->prepareToPlay (sr, blockSize);
        setParam (*p, ids::gate, gateOn ? 1.0f : 0.0f);
        setParam (*p, ids::choke, 0.0f);
        auto envs = p->getEnvelopes();
        if (kind <= 1)
        {
            p->loadSampleIntoLayer (0, tone);
            envs.amp[0] = kind == 0 ? LayerEnvelope { EnvelopeMode::off } : flat (0.239669f);
        }
        else
        {
            setParam (*p, ids::synOn, 1.0f);
            setParam (*p, ids::synClick, 0.0f);
            setParam (*p, ids::synDrive, 0.0f);
            setParam (*p, ids::synOsc, kind == 2 ? 1.0f : 0.0f);
            setParam (*p, ids::synNoise, kind == 3 ? 0.5f : 0.0f);
            setParam (*p, ids::synStartFreq, 300.0f);
            setParam (*p, ids::synEndFreq, 300.0f);
            envs.amp[synthChannel] = flat (1.0f);
        }
        p->setEnvelopes (envs);
        p->releaseResources();
        p->prepareToPlay (sr, blockSize);
        p->setTestSeed (99);
        return p;
    };
    const std::vector<NoteEvent> hit { { 0.1, 60, 127 }, { 0.3, 60, 0 } };
    const int off = (int) std::lround (0.3 * sr);
    // Largest deviation in dB of gate / no gate from the model over the gate (only where the signal is large).
    auto deviation = [&] (int kind, const std::function<double (int)>& model, bool& silentAfter)
    {
        auto a = make (kind, false);
        auto b = make (kind, true);
        const auto ref = renderEvents (*a, sr, blockSize, 0.5, hit);
        const auto gated = renderEvents (*b, sr, blockSize, 0.5, hit);
        const float peak = ref.getMagnitude (0, off - 2000, 2000);
        double worst = 0.0;
        for (int n = 20; n < N - 200; ++n)
        {
            const float r = ref.getSample (0, off + n);
            if (std::abs (r) < 0.3f * peak)
                continue;
            worst = std::max (worst, std::abs (20.0 * std::log10 (std::abs (gated.getSample (0, off + n) / r) / model (n))));
        }
        silentAfter = gated.getMagnitude (0, off + N + 2, gated.getNumSamples() - off - N - 2) == 0.0f
                      && gated.getMagnitude (0, off - 2000, 2000) > 0.0f;
        bool same = true;
        for (int i = 0; i < off; ++i)
            same = same && gated.getSample (0, i) == ref.getSample (0, i);
        return same ? worst : 99.0;
    };

    bool silent0 = false, silent1 = false, silent2 = false;
    const double d0 = deviation (0, [&] (int n) { return sc::gateOutputFade (n, N); }, silent0);
    const double e1 = sc::gateEnvelopeValue (0.239669);
    const double d1 = deviation (1, [&] (int n) { return sc::gateOutputFade (n, N) * sc::gateEnvelopeFade (e1, n, N); }, silent1);
    const double d2 = deviation (2, [&] (int n) { const double e = sc::gateEnvelopeFade (1.0, n, N); return e * e; }, silent2);
    check (d0 < 0.01 && silent0, "gate: sample layer without envelope fades 1000^(-(n+1)/N), silent after 50 ms (GT1 to GT4), "
                                     + juce::String (d0, 4) + " dB");
    check (d1 < 0.05 && silent1, "gate: sample layer with a flat envelope at level 0.5: output fade times f(E (1 - n/N)) / f(E) (GE3), "
                                     + juce::String (d1, 4) + " dB");
    check (d2 < 0.01 && silent2, "gate: synth with the envelope at 1: f(1 - n/N)^2, no output fade (GE9, GT7), " + juce::String (d2, 4) + " dB");

    // Synth noise: not faded, cut at the end of the gate (GT9).
    {
        auto a = make (3, false);
        auto b = make (3, true);
        const auto ref = renderEvents (*a, sr, blockSize, 0.5, hit);
        const auto gated = renderEvents (*b, sr, blockSize, 0.5, hit);
        double ea = 0.0, eb = 0.0;
        for (int n = 0; n < N; ++n)
        {
            ea += std::pow (ref.getSample (0, off + n), 2.0);
            eb += std::pow (gated.getSample (0, off + n), 2.0);
        }
        const double ratio = 10.0 * std::log10 (eb / ea);
        check (std::abs (ratio) < 0.01 && gated.getMagnitude (0, off + N, 4000) == 0.0f,
               "gate: the synth noise keeps its level and stops after 50 ms (" + juce::String (ratio, 3) + " dB)");
    }

    // Several notes: one note-off ends both (GT11, GQ1); a note after the note-off sounds in full (GQ3); gate off: no effect (GT5).
    {
        auto two = make (0, true);
        const auto both = renderEvents (*two, sr, blockSize, 0.5, { { 0.1, 60, 127 }, { 0.2, 72, 127 }, { 0.3, 60, 0 } });
        auto again = make (0, true);
        const auto late = renderEvents (*again, sr, blockSize, 0.6, { { 0.1, 60, 127 }, { 0.3, 60, 0 }, { 0.31, 72, 127 } });
        auto alone = make (0, true);
        const auto only = renderEvents (*alone, sr, blockSize, 0.6, { { 0.31, 72, 127 } });
        double d = 0.0, e = 0.0;
        for (int i = off + N + 10; i < late.getNumSamples(); ++i)
        {
            d += std::pow (late.getSample (0, i) - only.getSample (0, i), 2.0);
            e += std::pow (only.getSample (0, i), 2.0);
        }
        auto offOn = make (0, false);
        auto offOff = make (0, false);
        const auto withNoteOff = renderEvents (*offOn, sr, blockSize, 0.5, hit);
        const auto withoutNoteOff = renderEvents (*offOff, sr, blockSize, 0.5, { { 0.1, 60, 127 } });
        bool identical = true;
        for (int i = 0; i < withNoteOff.getNumSamples(); ++i)
            identical = identical && withNoteOff.getSample (0, i) == withoutNoteOff.getSample (0, i);
        check (both.getMagnitude (0, off + N + 2, both.getNumSamples() - off - N - 2) == 0.0f
                   && 10.0 * std::log10 (d / e + 1e-30) < -100.0 && e > 0.0 && identical,
               "gate: one note-off ends all voices, a later note sounds in full, without the gate a note-off changes nothing");
    }

    // A layer that starts after the note-off (offset 60 ms, note-off after 10 ms) fades from its own start (GT16).
    {
        auto p = make (0, true);
        setParam (*p, layerId (0, ids::offset), 60.0f);
        const auto out = renderEvents (*p, sr, blockSize, 0.5, { { 0.1, 60, 127 }, { 0.11, 60, 0 } });
        const int start = (int) std::lround (0.16 * sr);
        check (out.getMagnitude (0, start - 200, 200) == 0.0f && out.getMagnitude (0, start, 200) > 0.0f
                   && out.getMagnitude (0, start + N + 100, 4000) == 0.0f,
               "gate: a layer that starts after the note-off sounds and fades out in 50 ms from its start");
    }

    // Import: 'GlobalGate' sets the switch; no note any more.
    {
        const auto folder = outDir.getChildFile ("gate");
        folder.createDirectory();
        auto import = [&] (const juce::String& gate, bool& note)
        {
            const auto file = folder.getChildFile ("gate.sk");
            file.replaceWithText ("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<Stacker SynthActive=\"1\" GlobalGate=\"" + gate + "\"/>\n");
            DrumStaplerProcessor p;
            std::vector<ds::ImportNote> notes;
            const bool ok = p.importStackerPreset (file, notes);
            note = false;
            for (const auto& n : notes)
                note = note || n.text.containsIgnoreCase ("gate");
            return ok ? p.apvts.getRawParameterValue (ids::gate)->load() : -1.0f;
        };
        bool note1 = true, note0 = true;
        check (import ("1", note1) > 0.5f && import ("0", note0) < 0.5f && ! note1 && ! note0,
               "gate: import of 'GlobalGate' 1 and 0, without a note");
    }
}

void testSynthWave (const juce::File& outDir)
{
    std::cout << "\n--- Synth waveform (additive, macro) ---\n";
    namespace sc = stacker;
    auto near = [] (double a, double b, double tol) { return std::abs (a - b) <= tol; };
    check (near (sc::synthWaveHarmonics (0.5f), 1.0, 1e-9) && near (sc::synthWaveHarmonics (0.0f), 255.0, 1e-9)
               && near (sc::synthWaveHarmonics (1.0f), 255.0, 1e-9) && near (sc::synthWaveHarmonics (0.375f), 9.143, 0.01)
               && near (sc::synthWaveHarmonics (0.25f), 31.28, 0.01) && near (sc::synthWaveHarmonics (0.875f), 91.45, 0.01),
           "synth wave: harmonic count 1 at the centre, 255 at the ends, 9.14 / 31.28 / 91.45 at d = 0.125 / 0.25 / 0.375");
    check (near (sc::modulatedSynthWaveHarmonics (0.5f, 0.05f), 13.7, 0.01) && near (sc::modulatedSynthWaveHarmonics (0.375f, 0.1f), 34.54, 0.01)
               && near (sc::modulatedSynthWaveHarmonics (0.25f, -0.1f), 5.88, 0.01) && near (sc::modulatedSynthWaveHarmonics (0.875f, -0.25f), 27.95, 0.03)
               && sc::modulatedSynthWaveHarmonics (0.625f, -0.05f) == 1.0 && sc::modulatedSynthWaveHarmonics (0.0f, 1.0f) == 255.0
               && ! sc::synthWaveIsSquare (0.49f) && sc::synthWaveIsSquare (0.5f),
           "synth wave macro: +254 S harmonics, limited to 1 to 255 (WS4_4, WS3_5, WS2_2, WG7_2, WS5_3, WG0_5)");

    // Spectrum of one period: 480 Hz at 48 kHz = 100 samples; half the sample rate is harmonic 50.
    constexpr double sr = 48000.0;
    auto harmonic = [&] (double h, bool square, int k)
    {
        double re = 0.0, im = 0.0;
        for (int n = 0; n < 100; ++n)
        {
            const double v = sc::synthWaveSample (n / 100.0, 480.0, h, square, sr);
            re += v * std::cos (6.283185307179586 * k * n / 100.0);
            im += v * std::sin (6.283185307179586 * k * n / 100.0);
        }
        return std::abs (im) > std::abs (re) ? im / 50.0 : re / 50.0;   // sine phase: the imaginary part
    };
    check (near (harmonic (255.0, false, 1), 1.0, 1e-6) && near (harmonic (255.0, false, 3), -1.0 / 9.0, 1e-6)
               && near (harmonic (255.0, false, 5), 1.0 / 25.0, 1e-6) && near (harmonic (255.0, true, 3), 1.0 / 3.0, 1e-6)
               && near (harmonic (255.0, true, 2), 0.0, 1e-6) && near (harmonic (1.0, true, 3), 0.0, 1e-6),
           "synth wave: triangle (-1)^k / h^2, square 1 / h, fundamental 1, only odd harmonics");
    check (near (harmonic (4.0, true, 3), 1.0 / 3.0, 1e-6) && near (harmonic (4.0, true, 5), 0.5 / 5.0, 1e-6)
               && near (harmonic (4.0, true, 7), 0.0, 1e-6),
           "synth wave: H = 4 gives harmonic 3 in full and harmonic 5 at half weight");
    // In 100 samples harmonic 51 would fold onto bin 49 with the opposite sign: a clean 1/49 shows that it is left out.
    check (near (harmonic (255.0, true, 49), 1.0 / 49.0, 1e-6) && near (harmonic (255.0, true, 47), 1.0 / 47.0, 1e-6),
           "synth wave: harmonics at or above half the sample rate are left out (49 of 50 at 480 Hz)");

    // Render: the macro on the knob position x = 0.375 with +10 % sounds like the knob at the same harmonic count.
    constexpr int blockSize = 512;
    auto render = [&] (float wave, float amount)
    {
        auto p = std::make_unique<DrumStaplerProcessor>();
        p->setPlayConfigDetails (0, 2, sr, blockSize);
        p->prepareToPlay (sr, blockSize);
        setParam (*p, ids::synOn, 1.0f);
        setParam (*p, ids::synWave, wave);
        ModSlots slots;
        if (amount != 0.0f)
            slots.add ({ 0, synthChannel, ModTarget::synthWave, amount, false });
        p->setModSlots (slots);
        setParam (*p, macroId (0), 1.0f);
        p->releaseResources();
        p->prepareToPlay (sr, blockSize);
        return renderNotes (*p, sr, blockSize, 0.3, { 0.0 }, 127);
    };
    auto difference = [] (const juce::AudioBuffer<float>& a, const juce::AudioBuffer<float>& b)
    {
        double d = 0.0, e = 0.0;
        for (int i = 0; i < a.getNumSamples(); ++i)
        {
            d += std::pow (a.getSample (0, i) - b.getSample (0, i), 2.0);
            e += std::pow (a.getSample (0, i), 2.0);
        }
        return 10.0 * std::log10 (d / (e + 1.0e-30) + 1.0e-30);
    };
    // Knob position with H = 34.54 on the triangle side.
    const double target = sc::modulatedSynthWaveHarmonics (0.375f, 0.1f);
    const float x = (float) (0.5 - std::log1p ((target - 1.0) * std::expm1 (4.0) / 254.0) / 8.0);
    const double same = difference (render (x, 0.0f), render (0.375f, 0.1f));
    const double moved = difference (render (0.375f, 0.0f), render (0.375f, 0.1f));
    const auto sine = render (0.625f, -0.05f);
    const double toSine = difference (render (0.5f, 0.0f), sine);
    check (same < -60.0 && moved > -50.0 && toSine < -100.0,
           "synth wave macro: 0.375 with +10 % = knob at H 34.54 (" + juce::String (same, 1) + " dB, without macro "
               + juce::String (moved, 1) + " dB), 0.625 with -5 % = sine (" + juce::String (toSine, 1) + " dB)");

    // Import: target 1 on the synth is the waveform, on a sample layer the pan.
    {
        const auto folder = outDir.getChildFile ("wavemacro");
        folder.createDirectory();
        const auto file = folder.getChildFile ("wave.sk");
        file.replaceWithText ("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<Stacker SampleLayerPath1=\"C:\\Nowhere\\Kick 01.wav\" SynthActive=\"1\" "
                              "Mod1Switch=\"1\" Mod1Source=\"0.4\" Mod1Layer=\"0.6\" Mod1Target=\"" + juce::String (1.0 / 27.0, 9) + "\" Mod1Depth=\"0.6\" Mod1Polarity=\"0\" "
                              "Mod2Switch=\"1\" Mod2Source=\"0.4\" Mod2Layer=\"0\" Mod2Target=\"" + juce::String (1.0 / 27.0, 9) + "\" Mod2Depth=\"0.6\" Mod2Polarity=\"0\"/>\n");
        std::vector<ds::ImportNote> notes;
        DrumStaplerProcessor p;
        const bool ok = p.importStackerPreset (file, notes);
        const auto slots = p.getModSlots();
        bool note = false;
        for (const auto& n : notes)
            note = note || n.text.contains ("target that is not supported");
        check (ok && slots.num == 2 && slots.slots[0].channel == synthChannel && slots.slots[0].target == ModTarget::synthWave
                   && std::abs (slots.slots[0].amount - 0.2f) < 1e-6f && slots.slots[1].channel == 0
                   && slots.slots[1].target == ModTarget::samplePan && std::abs (slots.slots[1].amount - 0.2f) < 1e-6f && ! note,
               "import of target 1: the waveform on the synth, the pan on a sample layer");
    }
}

void testStartMacro (const juce::File& outDir)
{
    namespace sc = ds::stacker;
    // ERGEBNIS-OFFEN-9: ST3 0.1 - 0.4 x 0.1 = 0.06, ST7 0.9 + 0.4 x 0.1 = 0.94, ST6 0.9 + 1 x 0.1 = 1, ST2 0.1 - 0.1 = 0,
    // ST10 0.5 + 0.5 x 0.5 = 0.75, BG6C 0.25 - 0.5 x 0.25 = 0.125; beyond |S| = 1 limited (estimate).
    auto near = [] (double a, double b) { return std::abs (a - b) < 1e-9; };
    check (near (sc::modulatedStartFraction (0.1, -0.4f), 0.06) && near (sc::modulatedStartFraction (0.9, 0.4f), 0.94)
               && near (sc::modulatedStartFraction (0.9, 1.0f), 1.0) && near (sc::modulatedStartFraction (0.1, -1.0f), 0.0)
               && near (sc::modulatedStartFraction (0.5, 0.5f), 0.75) && near (sc::modulatedStartFraction (0.25, -0.5f), 0.125)
               && near (sc::modulatedStartFraction (0.5, 2.0f), 1.0) && near (sc::modulatedStartFraction (0.5, -2.0f), 0.0)
               && near (sc::modulatedStartFraction (0.3, 0.0f), 0.3),
           "start macro: the sum moves the start along the rest of the way to the end or the beginning (ST2, ST3, ST6, ST7, ST10, BG6C)");

    constexpr double sr = 48000.0;
    constexpr int blockSize = 512;
    const auto sample = writeTestSample (outDir, "start_noise.wav", 300.0f, 5.0f, true);   // 1 s at 44.1 kHz
    auto render = [&] (float startMs, std::vector<float> amounts, float macro)
    {
        auto p = std::make_unique<DrumStaplerProcessor>();
        p->setPlayConfigDetails (0, 2, sr, blockSize);
        p->prepareToPlay (sr, blockSize);
        p->loadSampleIntoLayer (0, sample);
        for (const int ch : { 1, 2, 3 })
            setParam (*p, channelId (ch, ids::mute), 1.0f);
        setParam (*p, layerId (0, ids::start), startMs);
        ModSlots slots;
        for (const float a : amounts)
            slots.add ({ 0, 0, ModTarget::sampleStart, a, false });
        p->setModSlots (slots);
        setParam (*p, macroId (0), macro);
        p->releaseResources();
        p->prepareToPlay (sr, blockSize);
        return renderNotes (*p, sr, blockSize, 0.3, { 0.0 }, 127);
    };
    auto difference = [] (const juce::AudioBuffer<float>& a, const juce::AudioBuffer<float>& b)
    {
        double d = 0.0, e = 0.0;
        for (int i = 0; i < a.getNumSamples(); ++i)
        {
            d += std::pow (a.getSample (0, i) - b.getSample (0, i), 2.0);
            e += std::pow (a.getSample (0, i), 2.0);
        }
        return 10.0 * std::log10 (d / (e + 1.0e-30) + 1.0e-30);
    };
    // Down: 100 ms (0.1) with -40 % gives 60 ms; up: +40 % gives 460 ms; two slots of -25 % from 200 ms give 100 ms.
    const double down = difference (render (60.0f, {}, 0.0f), render (100.0f, { -0.4f }, 1.0f));
    const double up = difference (render (460.0f, {}, 0.0f), render (100.0f, { 0.4f }, 1.0f));
    const double two = difference (render (100.0f, {}, 0.0f), render (200.0f, { -0.25f, -0.25f }, 1.0f));
    const double notMoved = difference (render (100.0f, {}, 0.0f), render (100.0f, { 0.4f }, 1.0f));
    const auto silent = render (100.0f, { 1.0f }, 1.0f);
    // The references set the start through the control, which over 0 to 10 s rounds a little (about -50 dB on noise).
    check (down < -45.0 && up < -45.0 && two < -45.0 && notMoved > -20.0 && silent.getMagnitude (0, silent.getNumSamples()) < 1.0e-6f,
           "start macro: 100 ms -40 % = 60 ms (" + juce::String (down, 1) + " dB), +40 % = 460 ms (" + juce::String (up, 1)
               + " dB), two slots added (" + juce::String (two, 1) + " dB), +100 % is silent");

    // Import: target 2 on a sample layer is the start; on the synth it stays the drive.
    {
        const auto folder = outDir.getChildFile ("startmacro");
        folder.createDirectory();
        const auto file = folder.getChildFile ("start.sk");
        file.replaceWithText ("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<Stacker SampleLayerPath1=\"C:\\Nowhere\\Kick 01.wav\" SynthActive=\"1\" "
                              "Mod1Switch=\"1\" Mod1Source=\"0.4\" Mod1Layer=\"0\" Mod1Target=\"" + juce::String (2.0 / 27.0, 9) + "\" Mod1Depth=\"0.3\" Mod1Polarity=\"0\" "
                              "Mod2Switch=\"1\" Mod2Source=\"0.4\" Mod2Layer=\"0.6\" Mod2Target=\"" + juce::String (2.0 / 27.0, 9) + "\" Mod2Depth=\"0.75\" Mod2Polarity=\"0\"/>\n");
        std::vector<ds::ImportNote> notes;
        DrumStaplerProcessor p;
        const bool ok = p.importStackerPreset (file, notes);
        const auto slots = p.getModSlots();
        bool note = false;
        for (const auto& n : notes)
            note = note || n.text.contains ("target that is not supported");
        check (ok && slots.num == 2 && slots.slots[0].channel == 0 && slots.slots[0].target == ModTarget::sampleStart
                   && std::abs (slots.slots[0].amount + 0.4f) < 1e-6f && slots.slots[1].channel == synthChannel
                   && slots.slots[1].target == ModTarget::synthDrive && ! note,
               "start macro: import of target 2 as the start on a sample layer and as the drive on the synth");
    }
}

// Issue #65: a missing sample or impulse keeps its reference through open and save, the library search never picks
// one of several same-named files at random, and the offline render keeps what plays from memory.
void testMissingMedia (const juce::File& outDir)
{
    const auto root = outDir.getChildFile ("missingmedia");
    root.deleteRecursively();
    const auto library = root.getChildFile ("Library");
    const auto project = root.getChildFile ("Project");
    project.createDirectory();
    auto writeTone = [] (const juce::File& f, float level)
    {
        f.getParentDirectory().createDirectory();
        juce::AudioBuffer<float> b (2, 4800);
        for (int i = 0; i < b.getNumSamples(); ++i)
            for (int c = 0; c < 2; ++c)
                b.setSample (c, i, level * (float) std::sin (0.05 * i) * (1.0f - (float) i / (float) b.getNumSamples()));
        return DrumStaplerProcessor::writeWavFile (b, 48000.0, f);
    };
    const auto kick = project.getChildFile ("Kicks").getChildFile ("Kick.wav");
    const auto ir = project.getChildFile ("Room.wav");
    writeTone (kick, 0.5f);
    writeTone (ir, 0.3f);

    auto stateOf = [] (DrumStaplerProcessor& p) { juce::MemoryBlock b; p.getStateInformation (b); return b; };
    auto savedPaths = [] (const juce::MemoryBlock& b)
    {
        auto xml = juce::AudioProcessor::getXmlFromBinary (b.getData(), (int) b.getSize());
        auto* files = xml != nullptr ? xml->getChildByName ("Files") : nullptr;
        return files != nullptr ? files->getStringAttribute ("layer1") + " | " + files->getStringAttribute ("impulse") : juce::String();
    };

    DrumStaplerProcessor original;
    original.setLibraryFolder (library);
    const bool loaded = original.loadSampleIntoLayer (0, kick) && original.loadImpulse (ir);
    const auto state = stateOf (original);
    const auto wanted = savedPaths (state);

    // Missing: open, save again, the references stay; the editor sees them as missing.
    const auto hidden = root.getChildFile ("Hidden");
    hidden.createDirectory();
    kick.moveFileTo (hidden.getChildFile ("Kick.wav"));
    ir.moveFileTo (hidden.getChildFile ("Room.wav"));
    DrumStaplerProcessor reopened;
    reopened.setLibraryFolder (library);
    reopened.setStateInformation (state.getData(), (int) state.getSize());
    const auto resaved = stateOf (reopened);
    const bool kept = reopened.getLayerSample (0) == nullptr && reopened.getMissingSample (0).reference == kick.getFullPathName()
                      && reopened.getMissingImpulse().reference == ir.getFullPathName() && savedPaths (resaved) == wanted;

    // Restored: the saved copy plays again.
    hidden.getChildFile ("Kick.wav").moveFileTo (kick);
    hidden.getChildFile ("Room.wav").moveFileTo (ir);
    DrumStaplerProcessor restored;
    restored.setStateInformation (resaved.getData(), (int) resaved.getSize());
    const bool back = restored.getLayerSample (0) != nullptr && restored.getImpulseFile() == ir && ! restored.hasMissingMedia();
    check (loaded && wanted.contains ("Kick.wav") && kept && back,
           "missing media: open and save keep the sample and IR references; restoring the files plays the saved copy ("
               + savedPaths (resaved) + ")");

    // Relink: loading a sample or removing it ends the missing reference.
    kick.moveFileTo (hidden.getChildFile ("Kick.wav"));
    DrumStaplerProcessor relink;
    relink.setLibraryFolder (library);
    relink.setStateInformation (state.getData(), (int) state.getSize());
    const bool wasMissing = relink.getMissingSample (0).isMissing();
    const bool relinked = relink.loadSampleIntoLayer (0, hidden.getChildFile ("Kick.wav")) && ! relink.getMissingSample (0).isMissing()
                          && savedPaths (stateOf (relink)).startsWith (hidden.getChildFile ("Kick.wav").getFullPathName());
    relink.setStateInformation (state.getData(), (int) state.getSize());
    relink.clearLayer (0);
    check (wasMissing && relinked && ! relink.getMissingSample (0).isMissing() && savedPaths (stateOf (relink)).startsWith (" |"),
           "missing media: loading a sample relinks the layer, removing it ends the reference");

    // Moved: one file of that name in the library is found.
    library.getChildFile ("Drums").createDirectory();
    hidden.getChildFile ("Kick.wav").moveFileTo (library.getChildFile ("Drums").getChildFile ("Kick.wav"));
    DrumStaplerProcessor moved;
    moved.setLibraryFolder (library);
    moved.setStateInformation (state.getData(), (int) state.getSize());
    const bool foundMoved = moved.getLayerSample (0) != nullptr && ! moved.getMissingSample (0).isMissing();

    // Same name: two files of that name and neither in a folder "Kicks": none is picked, the reference stays.
    writeTone (library.getChildFile ("Snares").getChildFile ("Kick.wav"), 0.9f);
    DrumStaplerProcessor twins;
    twins.setLibraryFolder (library);
    twins.setStateInformation (state.getData(), (int) state.getSize());
    const auto twinMissing = twins.getMissingSample (0);
    const bool notPicked = twins.getLayerSample (0) == nullptr && twinMissing.ambiguous && twinMissing.reference == kick.getFullPathName();

    // A file in a folder of the same name ("Kicks") decides.
    writeTone (library.getChildFile ("Kicks").getChildFile ("Kick.wav"), 0.7f);
    DrumStaplerProcessor sameFolder;
    sameFolder.setLibraryFolder (library);
    sameFolder.setStateInformation (state.getData(), (int) state.getSize());
    const auto picked = sameFolder.getLayerSample (0);
    check (foundMoved && notPicked && picked != nullptr && picked->file.getParentDirectory().getFileName() == "Kicks",
           "missing media: a moved file is found by name; of several same-named files only one in a folder of the same name is taken");

    // Offline render: the files are gone after loading. With the source the hit keeps the sample from memory and
    // says that the IR is missing; without it the layer is silent.
    library.deleteRecursively();
    writeTone (kick, 0.5f);
    writeTone (ir, 0.3f);
    DrumStaplerProcessor live;
    live.loadSampleIntoLayer (0, kick);
    live.loadImpulse (ir);
    const auto liveState = stateOf (live);
    kick.deleteFile();
    auto peakOf = [] (const juce::AudioBuffer<float>& b) { return b.getMagnitude (0, b.getNumSamples()); };
    bool completeKept = false, completeLost = true;
    const auto withSource = DrumStaplerProcessor::renderHitOffline (liveState, 48000.0, 0.2, 110, 120.0, &live, &completeKept);
    ir.deleteFile();
    bool completeNoIr = true;
    DrumStaplerProcessor::renderHitOffline (liveState, 48000.0, 0.2, 110, 120.0, &live, &completeNoIr);
    const auto withoutSource = DrumStaplerProcessor::renderHitOffline (liveState, 48000.0, 0.2, 110, 120.0, nullptr, &completeLost);
    check (peakOf (withSource) > 0.01f && completeKept && ! completeNoIr && ! completeLost,
           "missing media: the offline render keeps the sample that plays from memory and reports a missing IR (peak "
               + juce::String (peakOf (withSource), 3) + ", without source " + juce::String (peakOf (withoutSource), 3) + ")");
    root.deleteRecursively();
}

// Issue #84: a typed name with dots keeps them, the extension is only appended when it is missing, and a final
// name other than the one the dialog checked needs its own overwrite question.
void testSaveFileNames (const juce::File& outDir)
{
    const auto folder = outDir.getChildFile ("savenames");
    folder.deleteRecursively();
    folder.createDirectory();
    juce::StringArray wrong;
    auto expect = [&] (const juce::String& typed, const juce::String& ext, const juce::String& want)
    {
        const auto got = ds::withExtensionIfMissing (folder.getChildFile (typed), ext).getFileName();
        if (got != want)
            wrong.add (typed + " -> " + got);
    };
    expect ("Kick v1.2", "dspreset", "Kick v1.2.dspreset");
    expect ("Kick v1.2.dspreset", "dspreset", "Kick v1.2.dspreset");
    expect ("Kick", "dspreset", "Kick.dspreset");
    expect ("Snare 1.5 dB", "wav", "Snare 1.5 dB.wav");
    expect ("Snare.WAV", "wav", "Snare.WAV");
    expect ("Hat.final", "wav", "Hat.final.wav");

    // The dialog asked about "Kick v1.2"; "Kick v1.2.dspreset" exists, so it needs a question. A name the dialog
    // checked itself, or a new file, does not.
    const auto typed = folder.getChildFile ("Kick v1.2");
    const auto finalFile = ds::withExtensionIfMissing (typed, "dspreset");
    finalFile.replaceWithText ("x");
    const bool asks = ds::needsOverwriteQuestion (typed, finalFile);
    const bool sameNoAsk = ! ds::needsOverwriteQuestion (finalFile, finalFile);
    const bool newNoAsk = ! ds::needsOverwriteQuestion (folder.getChildFile ("New"), folder.getChildFile ("New.wav"));
    check (wrong.isEmpty() && asks && sameNoAsk && newNoAsk,
           "save names: dots in a name are kept, the extension is only added when missing, and a changed final name that "
           "exists asks again (" + wrong.joinIntoString (", ") + ")");
    folder.deleteRecursively();
}

// Issue #85: the feedback that reaches the delay line stays below 1 at the top of the control.
void testDelayFeedbackLimit()
{
    ds::FxSettings s;
    s.delaySeconds = 0.01;      // 480 samples
    s.delayFeedback = 1.0f;
    s.delayMix = 1.0f;
    s.delayTone = 20000.0f;     // no tone filter: the loop gain is the feedback itself
    s.delayWidth = 0.0f;
    s.duck = 0.0f;
    auto prepared = [&s]
    {
        auto chain = std::make_unique<ds::FxChain>();
        chain->prepare (48000.0, 512);
        juce::AudioBuffer<float> lead (2, 4800);
        lead.clear();
        processWithSends (*chain, lead, lead.getNumSamples(), s);
        return chain;
    };

    // One hit: each echo is the feedback times the one before.
    auto chain = prepared();
    juce::AudioBuffer<float> b (2, 4000);
    b.clear();
    b.setSample (0, 0, 1.0f);
    b.setSample (1, 0, 1.0f);
    processWithSends (*chain, b, b.getNumSamples(), s);
    const double ratio = (double) b.getSample (0, 960) / (double) b.getSample (0, 480);

    // Repeated hits at the top of the control, then silence: finite, and decaying after the last hit.
    auto loud = prepared();
    const int sr = 48000, hits = 40, gap = 2400;
    juce::AudioBuffer<float> run (2, hits * gap + 3 * sr);
    run.clear();
    for (int h = 0; h < hits; ++h)
        for (int c = 0; c < 2; ++c)
            run.setSample (c, h * gap, 1.0f);
    for (int pos = 0; pos < run.getNumSamples(); pos += 512)
    {
        const int n = juce::jmin (512, run.getNumSamples() - pos);
        juce::AudioBuffer<float> part (run.getArrayOfWritePointers(), 2, pos, n);
        processWithSends (*loud, part, n, s);
    }
    const int end = hits * gap;
    auto rms = [&run] (int from, int length)
    {
        double e = 0.0;
        for (int i = from; i < from + length; ++i)
            e += (double) run.getSample (0, i) * run.getSample (0, i);
        return std::sqrt (e / length);
    };
    const double afterHits = rms (end, sr / 2), atEnd = rms (run.getNumSamples() - sr / 2, sr / 2);
    bool finite = true;
    for (int i = 0; i < run.getNumSamples(); ++i)
        finite = finite && std::isfinite (run.getSample (0, i));
    const float limit = ds::stacker::maxDelayFeedback();
    check (ratio < 1.0 && std::abs (ratio - (double) limit) < 1.0e-5 && finite && atEnd < afterHits && limit < 1.0f
               && ds::stacker::delayFeedback (1.0f) < limit,
           "delay feedback: at the top of the control the loop gain is " + juce::String (ratio, 6)
               + " (Stacker's limit), repeated hits stay finite and decay after the last (" + juce::String (afterHits, 4) + " -> "
               + juce::String (atEnd, 4) + "); imports stay below the limit");
}

// Issue #66: the Count history changes only together with the sample rate, and switching to Count takes it at once.
void testCountHistoryThreads()
{
    // Stress: prepare at changing rates while another thread asks for the history again and again.
    ds::FxChain chain;
    chain.prepare (48000.0, 512);
    chain.ensureEchoHistory();
    std::atomic<bool> stop { false };
    std::thread asker ([&chain, &stop]
    {
        while (! stop.load())
            chain.ensureEchoHistory();
    });
    const double rates[] = { 44100.0, 96000.0, 48000.0, 96000.0, 44100.0, 96000.0 };
    for (const double rate : rates)
        chain.prepare (rate, 512);
    stop = true;
    asker.join();
    chain.ensureEchoHistory();
    ds::FxChain fresh;
    fresh.prepare (96000.0, 512);
    fresh.ensureEchoHistory();

    // The history still works at the final rate: 3 echoes of an impulse, 960 samples apart (10 ms at 96 kHz).
    ds::FxSettings s;
    s.delaySeconds = 0.01;
    s.delayEchoes = 3;
    s.delayMix = 1.0f;
    s.delayTone = 20000.0f;
    s.delayWidth = 0.0f;
    s.duck = 0.0f;
    juce::AudioBuffer<float> lead (2, 9600);
    lead.clear();
    processWithSends (chain, lead, lead.getNumSamples(), s);
    juce::AudioBuffer<float> b (2, 4000);
    b.clear();
    b.setSample (0, 0, 1.0f);
    b.setSample (1, 0, 1.0f);
    processWithSends (chain, b, b.getNumSamples(), s);
    const bool echoes = std::abs (b.getSample (0, 960) - 1.0f) < 1.0e-5f && std::abs (b.getSample (0, 2880) - 1.0f) < 1.0e-5f
                        && std::abs (b.getSample (0, 3840)) < 1.0e-7f;
    check (chain.echoHistorySamples() == fresh.echoHistorySamples() && chain.echoHistorySamples() > 0 && echoes,
           "delay count history: consistent with the rate after preparing at 44.1/48/96 kHz while another thread asks for it ("
               + juce::String (chain.echoHistorySamples()) + " / " + juce::String (fresh.echoHistorySamples()) + " samples, echo 1: "
               + juce::String (b.getSample (0, 960), 4) + ")");

    // Switching to Count on the message thread takes the memory at once (before: up to two seconds of the timer).
    auto toCount = [] (DrumStaplerProcessor& proc)
    {
        auto* mode = proc.apvts.getParameter (ids::pDelayMode);
        mode->setValueNotifyingHost (mode->convertTo0to1 (1.0f));
    };
    DrumStaplerProcessor p;
    p.prepareToPlay (48000.0, 512);
    const int before = p.getTestEchoHistorySize();
    toCount (p);
    const int after = p.getTestEchoHistorySize();
    check (before == 0 && after > 0, "delay count history: switching to Count on the message thread takes the memory at once ("
                                         + juce::String (before) + " -> " + juce::String (after) + " samples)");

    // From another thread (host automation, audio) it goes through the message thread, the caller does not allocate.
    DrumStaplerProcessor q;
    q.prepareToPlay (48000.0, 512);
    std::thread automation ([&q, &toCount] { toCount (q); });
    automation.join();
    const int pending = q.getTestEchoHistorySize();
    q.runTestPendingUpdates();
    const int done = q.getTestEchoHistorySize();
    check (pending == 0 && done > 0, "delay count history: switching from another thread defers the memory to the message thread ("
                                         + juce::String (pending) + " -> " + juce::String (done) + " samples)");
}

// Issue #81: a host preparation with block size 0 gives every voice, the sends and the effects a size of at least 1;
// later blocks of 1 and 512 samples render without writing past a buffer.
void testZeroBlockPreparation()
{
    std::unique_ptr<juce::AudioProcessor> instance (createPluginFilter());
    auto& p = static_cast<DrumStaplerProcessor&> (*instance);
    p.prepareToPlay (48000.0, 0);
    const auto tiny = analyse (renderNotes (p, 48000.0, 1, 0.05, { 0.0 }));
    const auto large = analyse (renderNotes (p, 48000.0, 512, 0.5, { 0.0, 0.1 }));
    check (tiny.finite && tiny.peak > 0.0f && large.finite && large.peak > 0.0f,
           "zero block preparation: blocks of 1 and 512 samples after a preparation with 0 render (peaks "
               + juce::String (tiny.peak, 3) + ", " + juce::String (large.peak, 3) + ")");
}

namespace
{
// Writes a short valid WAV, then changes the sample rate and/or data size in its header.
juce::File writeDamagedWav (const juce::File& file, std::optional<juce::uint32> rate, std::optional<juce::uint32> dataBytes)
{
    juce::AudioBuffer<float> b (2, 1000);
    for (int i = 0; i < b.getNumSamples(); ++i)
        for (int ch = 0; ch < 2; ++ch)
            b.setSample (ch, i, 0.5f * std::sin (0.05f * (float) i));
    file.deleteFile();
    DrumStaplerProcessor::writeWavFile (b, 48000.0, file);
    juce::MemoryBlock bytes;
    file.loadFileAsData (bytes);
    auto* d = static_cast<char*> (bytes.getData());
    auto find = [&] (const char* id) -> int
    {
        for (int i = 12; i + 8 <= (int) bytes.getSize(); ++i)
            if (std::memcmp (d + i, id, 4) == 0)
                return i;
        return -1;
    };
    const int fmt = find ("fmt "), data = find ("data");
    if (rate.has_value() && fmt >= 0)
    {
        const juce::uint32 r = juce::ByteOrder::swapIfBigEndian (*rate);
        std::memcpy (d + fmt + 12, &r, 4);
    }
    if (dataBytes.has_value() && data >= 0)
    {
        const juce::uint32 n = juce::ByteOrder::swapIfBigEndian (*dataBytes);
        std::memcpy (d + data + 4, &n, 4);
    }
    file.replaceWithData (bytes.getData(), bytes.getSize());
    return file;
}
}

// Issue #82: every load is limited by a fixed frame count, and a header with an implausible rate is refused with a reason.
void testDamagedSampleHeaders (const juce::File& outDir)
{
    const auto folder = outDir.getChildFile ("damagedwav");
    folder.createDirectory();
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    auto load = [&formats] (const juce::File& f, juce::String& error) -> ds::SampleDataPtr
    {
        try
        {
            return ds::loadSampleFile (formats, f, 30.0, &error);
        }
        catch (...)
        {
            error = "exception";
            return nullptr;
        }
    };

    juce::String okError, rateError, lengthError, bothError, wideError;
    const auto ok = load (writeDamagedWav (folder.getChildFile ("ok.wav"), std::nullopt, std::nullopt), okError);
    const auto hugeRate = load (writeDamagedWav (folder.getChildFile ("rate.wav"), 4000000000u, std::nullopt), rateError);
    const auto hugeLength = load (writeDamagedWav (folder.getChildFile ("length.wav"), std::nullopt, 0xfffffff0u), lengthError);
    const auto both = load (writeDamagedWav (folder.getChildFile ("both.wav"), 4000000000u, 0xfffffff0u), bothError);
    const auto wide = load (writeDamagedWav (folder.getChildFile ("wide.wav"), 700000u, 0xfffffff0u), wideError);

    check (ok != nullptr && ok->numFrames() == 1000, "damaged samples: an intact file loads all 1000 frames");
    check (hugeRate == nullptr && rateError.contains ("sample rate") && both == nullptr && bothError.contains ("sample rate"),
           "damaged samples: a header rate of 4 GHz is refused with a reason, also with a huge length (" + rateError + ")");
    check (hugeLength != nullptr && hugeLength->numFrames() <= (int) (30.0 * 48000.0) && lengthError.isEmpty(),
           "damaged samples: a length beyond the file stays within 30 s (" + juce::String (hugeLength != nullptr ? hugeLength->numFrames() : -1)
               + " frames)");
    check (wide != nullptr && wide->numFrames() <= (int) ds::maxSampleFrames && wideError.isEmpty(),
           "damaged samples: a high rate with a huge length stays within the fixed frame limit ("
               + juce::String (wide != nullptr ? wide->numFrames() : -1) + " of " + juce::String (ds::maxSampleFrames) + ")");

    DrumStaplerProcessor p;
    juce::String error;
    const bool loaded = p.loadSampleIntoLayer (0, folder.getChildFile ("rate.wav"), &error);
    check (! loaded && error.contains ("sample rate"), "damaged samples: the layer load reports why (" + error + ")");
    folder.deleteRecursively();
}

// Issue #83: macro names and folders survive state saves and restores on one thread while another renames macros and
// reads the folders. ThreadSanitizer shows races here; a normal build checks that the names stay whole.
void testNamesThreads()
{
    DrumStaplerProcessor p;
    for (int m = 0; m < ds::numMacros; ++m)
        p.setMacroName (m, "State " + juce::String (m + 1));
    juce::MemoryBlock state;
    p.getStateInformation (state);

    std::atomic<bool> stop { false };
    std::atomic<int> badNames { 0 };
    std::thread host ([&p, &state, &stop]
    {
        for (int i = 0; i < 300 && ! stop.load(); ++i)
        {
            juce::MemoryBlock saved;
            p.getStateInformation (saved);
            p.setStateInformation (state.getData(), (int) state.getSize());
        }
    });
    for (int i = 0; i < 3000; ++i)
    {
        const int m = i % ds::numMacros;
        p.setMacroName (m, "Editor name with some length " + juce::String (i));
        const auto name = p.getMacroName (m);
        if (! (name.startsWith ("Editor name with some length ") || name.startsWith ("State ")))
            ++badNames;
        juce::ignoreUnused (p.getLibraryFolder().getFullPathName(), p.getStackerFolder().getFullPathName());
    }
    stop = true;
    host.join();
    check (badNames.load() == 0, "macro names: renames during state saves and restores on another thread stay whole ("
                                     + juce::String (badNames.load()) + " broken)");
}

// PLAY works like a key: its release is a note-off. With Gate on a held synth stops after the release; with Gate off
// the release changes nothing.
void testAuditionRelease()
{
    const double sr = 48000.0;
    const int blockSize = 512;
    auto make = [&] (bool gateOn)
    {
        auto p = std::make_unique<DrumStaplerProcessor>();
        p->setPlayConfigDetails (0, 2, sr, blockSize);
        p->prepareToPlay (sr, blockSize);
        setParam (*p, ids::gate, gateOn ? 1.0f : 0.0f);
        setParam (*p, ids::choke, 0.0f);
        for (int layer = 0; layer < numSampleLayers; ++layer)
            p->clearLayer (layer);
        setParam (*p, ids::synOn, 1.0f);
        setParam (*p, ids::synClick, 0.0f);
        setParam (*p, ids::synNoise, 0.0f);
        setParam (*p, ids::synStartFreq, 300.0f);
        setParam (*p, ids::synEndFreq, 300.0f);
        auto envs = p->getEnvelopes();
        LayerEnvelope e;
        e.mode = EnvelopeMode::shape;
        e.lengthMs = 10000.0f;
        e.shape.numPoints = 3;
        e.shape.level = { 1.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f };
        e.shape.pos = { 0.0f, 0.99f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f };
        envs.amp[synthChannel] = e;
        p->setEnvelopes (envs);
        p->setTestSeed (7);
        return p;
    };
    // Press, hold 0.2 s, optionally release, then 0.5 s more; returns the peak while held and at the end.
    auto run = [&] (bool gateOn, bool release, juce::AudioBuffer<float>* keep = nullptr)
    {
        auto p = make (gateOn);
        p->triggerAudition (110);
        const auto held = renderNotes (*p, sr, blockSize, 0.2, {});
        if (release)
            p->releaseAudition();
        const auto after = renderNotes (*p, sr, blockSize, 0.5, {});
        if (keep != nullptr)
            *keep = after;
        const auto tail = analyse (juce::AudioBuffer<float> (const_cast<float* const*> (after.getArrayOfReadPointers()), 2,
                                                             after.getNumSamples() - (int) (0.2 * sr), (int) (0.2 * sr)));
        return std::pair<float, float> { analyse (held).peak, tail.peak };
    };
    const auto gated = run (true, true);
    const auto heldOn = run (true, false);
    juce::AudioBuffer<float> withRelease, without;
    run (false, true, &withRelease);
    run (false, false, &without);
    bool same = withRelease.getNumSamples() == without.getNumSamples();
    for (int ch = 0; ch < 2 && same; ++ch)
        for (int i = 0; i < without.getNumSamples() && same; ++i)
            same = juce::exactlyEqual (withRelease.getSample (ch, i), without.getSample (ch, i));
    check (gated.first > 0.05f && gated.second < 1.0e-4f && heldOn.second > 0.05f && same,
           "PLAY as a key: with Gate on the release stops a held synth (peak " + juce::String (gated.first, 3) + " -> "
               + juce::String (gated.second, 7) + ", without release " + juce::String (heldOn.second, 3)
               + "); with Gate off the release changes nothing");
}

namespace
{
// A synth that holds a 60 Hz sine at full level for 10 s (no click, no noise): a cut shows as a step.
std::unique_ptr<DrumStaplerProcessor> makeHeldSine (double sr, int blockSize)
{
    auto p = std::make_unique<DrumStaplerProcessor>();
    p->setPlayConfigDetails (0, 2, sr, blockSize);
    p->prepareToPlay (sr, blockSize);
    setParam (*p, ids::choke, 0.0f);
    setParam (*p, ids::gate, 0.0f);
    for (int layer = 0; layer < numSampleLayers; ++layer)
        p->clearLayer (layer);
    setParam (*p, ids::synOn, 1.0f);
    setParam (*p, ids::synClick, 0.0f);
    setParam (*p, ids::synNoise, 0.0f);
    setParam (*p, ids::synDrive, 0.0f);
    setParam (*p, ids::synWave, 0.5f);
    setParam (*p, ids::synStartFreq, 60.0f);
    setParam (*p, ids::synEndFreq, 60.0f);
    auto envs = p->getEnvelopes();
    LayerEnvelope e;
    e.mode = EnvelopeMode::shape;
    e.lengthMs = 10000.0f;
    e.shape.numPoints = 3;
    e.shape.level = { 1.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f };
    e.shape.pos = { 0.0f, 0.99f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f };
    envs.amp[synthChannel] = e;
    p->setEnvelopes (envs);
    p->setTestSeed (3);
    return p;
}

float largestStep (const juce::AudioBuffer<float>& b, int from, int to)
{
    float step = 0.0f;
    for (int ch = 0; ch < b.getNumChannels(); ++ch)
        for (int i = juce::jmax (1, from); i < juce::jmin (to, b.getNumSamples()); ++i)
            step = juce::jmax (step, std::abs (b.getSample (ch, i) - b.getSample (ch, i - 1)));
    return step;
}
}

// Issue #87: when more long hits overlap than there are voices, the oldest fades out over 5 ms (also its sends)
// instead of being cut, and the new hit still starts on time.
void testVoiceStealFade()
{
    const double sr = 48000.0;
    const int blockSize = 512;
    auto single = makeHeldSine (sr, blockSize);
    const float one = analyse (renderNotes (*single, sr, blockSize, 0.1, { 0.0 })).peak;

    // 20 hits 12.5 ms apart: hit 17 steals hit 1, hit 18 hit 2 and so on, each at another phase of the sine.
    auto many = makeHeldSine (sr, blockSize);
    std::vector<double> times;
    for (int i = 0; i < maxVoices + 4; ++i)
        times.push_back (0.0125 * i);
    const auto out = renderNotes (*many, sr, blockSize, 0.4, times);
    const int firstSteal = (int) (0.0125 * maxVoices * sr);
    const float atSteals = largestStep (out, firstSteal - 10, firstSteal + (int) (0.06 * sr));
    const float before = largestStep (out, 0, firstSteal - 10);

    // The hit that steals starts at its time: its own sine is heard from that sample on.
    auto upTo17 = makeHeldSine (sr, blockSize);
    std::vector<double> sixteen (times.begin(), times.begin() + maxVoices);
    const auto without = renderNotes (*upTo17, sr, blockSize, 0.4, sixteen);
    const int start = firstSteal, probe = start + (int) (0.004 * sr);
    double diff = 0.0;
    for (int i = start; i < probe; ++i)
        diff = juce::jmax (diff, (double) std::abs (out.getSample (0, i) - without.getSample (0, i)));
    check (one > 0.01f && atSteals < 0.2f * one && analyse (out).finite && diff > 0.1 * one,
           "voice stealing: the stolen voice fades instead of a step (largest step " + juce::String (atSteals / one, 3)
               + " of one hit at the steals, " + juce::String (before / one, 3) + " before), the new hit starts at once");
}

// Issue #89: the audio thread does not wait for envelope and slot edits; a stress test edits both while audio runs.
void testEnvelopeEditsWhilePlaying()
{
    const double sr = 48000.0;
    const int blockSize = 64;
    auto p = makeHeldSine (sr, blockSize);
    const auto base = p->getEnvelopes();
    auto shorter = base;
    shorter.amp[synthChannel].lengthMs = 300.0f;
    std::atomic<bool> stop { false };
    std::thread editor ([&]
    {
        ModSlots slots;
        for (int i = 0; ! stop.load(); ++i)
        {
            p->setEnvelopes (i % 2 == 0 ? shorter : base);
            slots.num = i % 3;
            p->setModSlots (slots);
            juce::ignoreUnused (p->readFxSettings(), p->getEnvelopes(), p->getModSlots());
        }
    });
    std::vector<double> times;
    for (int i = 0; i < 40; ++i)
        times.push_back (0.025 * i);
    const auto out = renderNotes (*p, sr, blockSize, 1.2, times);
    stop = true;
    editor.join();

    // After the edits the last state is used at the next block (choke ends the long hits from before).
    p->setEnvelopes (shorter);
    setParam (*p, ids::choke, 1.0f);
    const auto after = renderNotes (*p, sr, blockSize, 1.0, { 0.0 });
    float lateTail = 0.0f, early = 0.0f;
    for (int i = 0; i < after.getNumSamples(); ++i)
    {
        const float v = std::abs (after.getSample (0, i));
        if (i < (int) (0.25 * sr))
            early = juce::jmax (early, v);
        else if (i >= (int) (0.4 * sr))
            lateTail = juce::jmax (lateTail, v);
    }
    check (analyse (out).finite && analyse (out).peak > 0.0f && early > 0.01f && lateTail < 1.0e-6f,
           "envelope edits while playing: audio stays finite; the last edit applies from the next block");
}

// Issue #67: a sample layer without attack and hold starts its decay at full level, for every start position
// and with SHAPE and OFF as well.
void testZeroAttackHold()
{
    constexpr double sr = 48000.0;
    constexpr int blockSize = 512;
    auto d = std::make_shared<SampleData>();
    d->sampleRate = sr;
    d->buffer.setSize (1, 4800);
    for (int i = 0; i < 4800; ++i)
        d->buffer.setSample (0, i, 0.5f);   // constant level
    auto run = [&] (EnvelopeMode mode, int hold, double startPos)
    {
        DrumVoice v;
        v.prepare (sr, blockSize);
        VoiceSetup setup;
        auto& L = setup.layers[0];
        L.active = true;
        L.data = d;
        L.gainL = L.gainR = 1.0f;
        L.ampEnv.mode = mode;
        L.attackSamples = 0;
        L.holdSamples = hold;
        L.decaySamples = 2400;
        L.startPos = startPos;
        v.start (60, setup, 1);
        juce::AudioBuffer<float> out (2, 1024), sends (4, 1024);
        out.clear();
        sends.clear();
        float peaks[numChannels] {};
        for (int pos = 0; pos < out.getNumSamples(); pos += blockSize)
            v.render (out, sends, pos, blockSize, peaks);
        return out;
    };
    const auto none = run (EnvelopeMode::simple, 0, 0.0), one = run (EnvelopeMode::simple, 1, 0.0);
    const auto offset = run (EnvelopeMode::simple, 0, 100.0), shape = run (EnvelopeMode::shape, 0, 0.0),
               off = run (EnvelopeMode::off, 0, 0.0);
    auto at = [] (const juce::AudioBuffer<float>& b, int i) { return (double) b.getSample (0, i); };
    // The first decay sample is the level times the decay factor, as after an attack or a hold.
    const double first = at (none, 0), coef = at (one, 1) / at (one, 0);
    check (first > 0.49 && at (one, 0) > 0.49 && std::abs (first - at (one, 1)) < 1.0e-6 && coef > 0.99 && coef < 1.0
               && at (none, 500) > 0.1 && at (none, 500) < first,
           "zero attack and hold: the decay starts at full level (first samples " + juce::String (first, 4) + ", "
               + juce::String (at (none, 1), 4) + "; with one sample of hold " + juce::String (at (one, 0), 4) + ", "
               + juce::String (at (one, 1), 4) + ")");
    check (at (offset, 0) > 0.0 && at (offset, 0) < 0.1 && at (offset, 30) > 0.45,
           "zero attack and hold, start inside the sample: the 16-sample fade-in, then the decay ("
               + juce::String (at (offset, 0), 4) + ", " + juce::String (at (offset, 30), 4) + ")");
    double shapePeak = 0.0;
    for (int i = 0; i < 200; ++i)
        shapePeak = std::max (shapePeak, std::abs (at (shape, i)));
    check (shapePeak > 0.1 && std::abs (at (off, 0) - 0.5) < 1.0e-6 && std::abs (at (off, 1000) - 0.5) < 1.0e-6,
           "zero attack and hold: SHAPE and OFF are not silent (SHAPE peak " + juce::String (shapePeak, 4) + ", OFF "
               + juce::String (at (off, 0), 4) + ")");
}

// Issue #69: a short synth hit keeps the delayed output of a fully wet flanger, then the voice ends. A gate lets
// the flanger ring out as well; a choke fades everything in 5 ms.
void testSynthInsertTail()
{
    constexpr double sr = 48000.0;
    constexpr int blockSize = 512;
    auto run = [&] (int decayMs, int actionAt, int action, int total, bool& activeAtEnd)   // action 1 = gate, 2 = choke
    {
        DrumVoice v;
        v.prepare (sr, blockSize);
        VoiceSetup setup;
        auto& y = setup.synth;
        y.active = true;
        y.gainL = y.gainR = 1.0f;
        y.startFreq = y.endFreq = 1000.0f;
        y.attackSamples = 0;
        y.decaySamples = (int) (decayMs * sr / 1000.0);
        y.fx.flanger.on = true;
        y.fx.flanger.delayMs = 25.0f;
        y.fx.flanger.depth = 0.0f;
        y.fx.flanger.feedback = 0.0f;
        y.fx.flanger.mix = 1.0f;
        v.start (60, setup, 1);
        juce::AudioBuffer<float> out (2, total), sends (4, total);
        out.clear();
        sends.clear();
        float peaks[numChannels] {};
        for (int pos = 0; pos < total; pos += blockSize)
        {
            const int n = juce::jmin (blockSize, total - pos);
            if (action != 0 && actionAt >= pos && actionAt < pos + n)
            {
                v.render (out, sends, pos, actionAt - pos, peaks);
                action == 1 ? v.gate() : v.choke();
                v.render (out, sends, actionAt, pos + n - actionAt, peaks);
            }
            else
                v.render (out, sends, pos, n, peaks);
        }
        activeAtEnd = v.isActive();
        return out;
    };
    auto ms = [&] (double t) { return (int) (t * sr / 1000.0); };
    auto level = [&] (const juce::AudioBuffer<float>& b, double from, double to) { return b.getMagnitude (ms (from), ms (to) - ms (from)); };

    bool active = true;
    const auto shortHit = run (10, 0, 0, ms (100), active);
    check (level (shortHit, 0, 24) < 1.0e-6 && level (shortHit, 26, 34) > 0.05 && level (shortHit, 37, 100) < 1.0e-6 && ! active,
           "synth insert tail: a 10 ms hit through a fully wet 25 ms flanger is heard from 25 to 35 ms, then the voice ends ("
               + juce::String (level (shortHit, 26, 34), 3) + ")");

    bool gatedActive = true;
    const auto gated = run (200, ms (5), 1, ms (150), gatedActive);
    check (level (gated, 0, 24) < 1.0e-6 && level (gated, 56, 75) > 1.0e-4 && level (gated, 82, 150) < 1.0e-6 && ! gatedActive,
           "synth insert tail: after a gate (5 ms + 50 ms) the flanger rings out until 80 ms, then the voice ends ("
               + juce::String (juce::Decibels::gainToDecibels (level (gated, 56, 75)), 1) + " dB)");

    bool chokedActive = true;
    const auto choked = run (200, ms (30), 2, ms (100), chokedActive);
    check (level (choked, 26, 30) > 0.05 && level (choked, 36, 100) < 1.0e-6 && ! chokedActive,
           "synth insert tail: a choke fades the flanger output in 5 ms and ends the voice");
}

// Issue #70: the tail the host gets follows the effects: 2 s without returns, Count echoes x time, feedback echoes
// down to -80 dB; never above 120 s.
void testHostTail()
{
    DrumStaplerProcessor p;
    p.setPlayConfigDetails (0, 2, 48000.0, 512);
    p.prepareToPlay (48000.0, 512);
    juce::AudioBuffer<float> block (2, 512);
    juce::MidiBuffer midi;
    auto tailAfterBlock = [&]
    {
        p.processBlock (block, midi);
        return p.getTailLengthSeconds();
    };
    setParam (p, ids::pDelayMix, 0.0f);
    setParam (p, ids::pRoomMix, 0.0f);
    const double plain = tailAfterBlock();
    setParam (p, ids::pDelayMix, 0.5f);
    setParam (p, ids::pDelaySyncOn, 0.0f);
    setParam (p, ids::pDelayFree, 1000.0f);
    setParam (p, ids::pDelayModDepth, 0.0f);
    setParam (p, ids::pDelayMode, 1.0f);
    setParam (p, ids::pDelayEchoes, 20.0f);
    const double count = tailAfterBlock();
    setParam (p, ids::pDelayMode, 0.0f);
    setParam (p, ids::pDelayFb, 0.5f);
    const double feedback = tailAfterBlock();   // 0.5^14 is below -80 dB: 15 gaps
    setParam (p, ids::pDelayFb, 1.0f);
    const double endless = tailAfterBlock();
    check (std::abs (plain - 2.0) < 1.0e-9 && std::abs (count - 20.5) < 1.0e-6 && std::abs (feedback - 15.5) < 1.0e-6
               && std::abs (endless - 120.0) < 1.0e-9,
           "host tail: " + juce::String (plain) + " s without returns, " + juce::String (count) + " s for 20 Count echoes of 1 s, "
               + juce::String (feedback) + " s for feedback 0.5 at 1 s, " + juce::String (endless) + " s at full feedback");
}

// Issue #88: Room Tune, Start and End reshape the impulse at once: offline exactly from the next block (also when a
// host thread sets them), in real time promptly through the message thread.
void testImpulseShapeFollows (const juce::File& outDir)
{
    const auto folder = outDir.getChildFile ("impulse-shape");
    folder.createDirectory();
    const auto irFile = folder.getChildFile ("ir_2000.wav");
    {
        juce::AudioBuffer<float> ir (2, 2000);
        ir.clear();
        ir.setSample (0, 100, 0.5f);
        ir.setSample (1, 300, 0.25f);
        DrumStaplerProcessor::writeWavFile (ir, 44100.0, irFile);
    }
    constexpr int blockSize = 512;
    DrumStaplerProcessor p;
    p.setPlayConfigDetails (0, 2, 44100.0, blockSize);
    p.setNonRealtime (true);
    p.prepareToPlay (44100.0, blockSize);
    juce::AudioBuffer<float> block (2, blockSize);
    juce::MidiBuffer midi;
    const bool loaded = p.loadImpulse (irFile);
    p.processBlock (block, midi);
    const int full = p.getTestImpulseSize();
    setParam (p, ids::pRoomEnd, 0.5f);
    p.processBlock (block, midi);
    const int half = p.getTestImpulseSize();
    std::thread host ([&p] { setParam (p, ids::pRoomEnd, 0.25f); });
    host.join();
    p.processBlock (block, midi);
    const int quarter = p.getTestImpulseSize();
    setParam (p, ids::pRoomTune, 2.0f);   // double speed: every second sample
    p.processBlock (block, midi);
    const int fast = p.getTestImpulseSize();
    check (loaded && full == 2000 && half == 1000 && quarter == 500 && fast == 251,
           "impulse shape offline: Room End and Tune apply from the next block, also from a host thread (sizes "
               + juce::String (full) + ", " + juce::String (half) + ", " + juce::String (quarter) + ", " + juce::String (fast) + ")");

    // In real time the message thread builds the new impulse at once; the convolution takes it in the background.
    p.setNonRealtime (false);
    setParam (p, ids::pRoomMix, 0.5f);   // the convolution takes a new impulse only while the room runs
    setParam (p, ids::pRoomTune, 1.0f);
    setParam (p, ids::pRoomEnd, 0.75f);
    int realtime = -1;
    for (int t = 0; t < 400 && realtime != 1500; ++t)
    {
        p.processBlock (block, midi);
        realtime = p.getTestImpulseSize();
        if (realtime != 1500)
            juce::Thread::sleep (5);
    }
    check (realtime == 1500, "impulse shape in real time: Room End applies without the 2 s timer (size " + juce::String (realtime) + ")");
}

// Issue #86: typed values are read in the unit the control shows; text without a number changes nothing.
void testTypedValues()
{
    // The parsers themselves.
    auto near = [] (std::optional<double> v, double want) { return v.has_value() && std::abs (*v - want) < 1.0e-9; };
    const bool parsers = near (ds::parseValueInUnit ("3 kHz", "Hz"), 3000.0) && near (ds::parseValueInUnit ("3k", "Hz"), 3000.0)
                         && near (ds::parseValueInUnit ("450", "Hz"), 450.0) && near (ds::parseValueInUnit ("2 s", "ms"), 2000.0)
                         && near (ds::parseValueInUnit ("1,5 s", "ms"), 1500.0) && near (ds::parseValueInUnit ("250 ms", "ms"), 250.0)
                         && near (ds::parseValueInUnit ("-3.5 dB", "dB"), -3.5) && ! ds::parseValueInUnit ("abc", "Hz").has_value()
                         && ds::parseNoteName ("C3") == 60 && ds::parseNoteName ("F#2") == 54 && ds::parseNoteName ("Db4") == 73
                         && ds::parseNoteName ("C-2") == 0 && ds::parseNoteName ("64") == 64 && ! ds::parseNoteName ("H3").has_value();
    check (parsers, "typed values: kHz, s, ms, dB, a decimal comma, note names; text without a number gives no value");

    std::unique_ptr<juce::AudioProcessor> instance (createPluginFilter());
    auto& p = static_cast<DrumStaplerProcessor&> (*instance);
    std::unique_ptr<juce::AudioProcessorEditor> editor (p.createEditor());

    // Every slider reads back the text it shows, and ignores text without a number.
    juce::Array<juce::Slider*> sliders;
    std::function<void (juce::Component&)> collect = [&] (juce::Component& c)
    {
        if (auto* s = dynamic_cast<juce::Slider*> (&c))
            sliders.add (s);
        for (auto* child : c.getChildren())
            collect (*child);
    };
    collect (*editor);
    juce::StringArray wrong;
    for (auto* s : sliders)
    {
        const auto shown = s->getTextFromValue (s->getValue());
        const auto back = s->getTextFromValue (s->getValueFromText (shown));
        if (! juce::exactlyEqual (s->getValueFromText (shown), s->getValue()) || back != shown)
            wrong.add (s->getComponentID() + " " + s->getName() + ": " + shown + " -> " + back);
        if (! juce::exactlyEqual (s->getValueFromText ("abc"), s->getValue()))
            wrong.add (s->getComponentID() + " " + s->getName() + ": 'abc' changed the value");
    }
    check (sliders.size() > 50 && wrong.isEmpty(), "typed values: all " + juce::String (sliders.size())
                                                       + " sliders read back what they show (" + wrong.joinIntoString ("; ") + ")");

    // One control of each unit with a changed value.
    auto sliderIn = [&] (const juce::String& id) -> juce::Slider*
    {
        auto* c = findById (*editor, id);
        if (c == nullptr)
            return nullptr;
        if (auto* s = dynamic_cast<juce::Slider*> (c))
            return s;
        for (auto* s : sliders)
            if (c->isParentOf (s))
                return s;
        return nullptr;
    };
    auto typed = [&] (const juce::String& id, const juce::String& text) -> double
    {
        auto* s = sliderIn (id);
        return s != nullptr ? s->getValueFromText (text) : -12345.0;
    };
    auto* send = sliderIn ("ctl-" + channelId (0, ids::sendDelay));
    const double sendValue = send != nullptr ? send->getValueFromText ("-6 dB") : -1.0;
    const juce::String sendText = send != nullptr ? send->getTextFromValue (sendValue) : juce::String();
    const double tone = typed ("ctl-" + ids::pDelayTone, "3 kHz"), release = typed ("ctl-" + ids::pDuckRel, "0.5 s"),
                 macro = typed ("macro-knob-1", "75"),
                 root = typed ("ctl-" + ids::rootNote, "D3"), endless = typed ("ctl-" + layerId (0, ids::loopRepeats), "Endless");
    // A choice shown on a knob: its last entry by name, in lower case.
    double mode = -1.0, wantMode = -2.0;
    juce::String modeName;
    for (auto* param : p.getParameters())
        if (auto* choice = dynamic_cast<juce::AudioParameterChoice*> (param); choice != nullptr && choice->choices.size() > 1)
            if (sliderIn ("ctl-" + choice->getParameterID()) != nullptr)
            {
                modeName = choice->getParameterID() + " = " + choice->choices[choice->choices.size() - 1];
                mode = typed ("ctl-" + choice->getParameterID(), choice->choices[choice->choices.size() - 1].toLowerCase());
                wantMode = choice->choices.size() - 1;
                break;
            }
    check (std::abs (tone - 3000.0) < 1.0e-6 && std::abs (release - 500.0) < 1.0e-6 && std::abs (macro - 0.75) < 1.0e-9
               && (modeName.isEmpty() || std::abs (mode - wantMode) < 1.0e-9) && std::abs (root - 62.0) < 1.0e-9 && std::abs (endless) < 1.0e-9
               && sendText == "-6.0 dB",
           "typed values: 3 kHz on Delay Tone (" + juce::String (tone) + "), 0.5 s on Pump Release (" + juce::String (release)
               + "), 75 on a macro (" + juce::String (macro) + "), a choice knob by name (" + (modeName.isEmpty() ? juce::String ("none on a knob") : modeName) + ": " + juce::String (mode) + "), D3 as root note ("
               + juce::String (root) + "), Endless loop (" + juce::String (endless) + "), -6 dB on a send (" + sendText + ")");
}

void testDelayEchoCount (const juce::File& outDir)
{
    auto run = [] (const ds::FxSettings& settings, bool withHistory, int length)
    {
        ds::FxChain chain;
        chain.prepare (48000.0, 512);
        if (withHistory)
            chain.ensureEchoHistory();
        // A lead-in, so that the delay time has finished its glide from 0 (50 ms).
        juce::AudioBuffer<float> lead (2, 4800);
        lead.clear();
        processWithSends (chain, lead, lead.getNumSamples(), settings);
        juce::AudioBuffer<float> b (2, length);
        b.clear();
        b.setSample (0, 0, 1.0f);
        b.setSample (1, 0, 1.0f);
        processWithSends (chain, b, b.getNumSamples(), settings);
        return b;
    };
    ds::FxSettings s;
    s.delaySeconds = 0.01;      // 480 samples
    s.delayEchoes = 5;
    s.delayMix = 1.0f;
    s.delayTone = 20000.0f;
    s.delayWidth = 0.25f;
    s.duck = 0.0f;
    const auto b = run (s, true, 4000);
    bool ok = true;
    juce::String got;
    for (int k = 1; k <= 7; ++k)
    {
        const float l = b.getSample (0, 480 * k), r = b.getSample (1, 480 * k);
        const float wantL = k > 5 ? 0.0f : (k % 2 == 1 ? 0.75f : 1.0f), wantR = k > 5 ? 0.0f : (k % 2 == 1 ? 1.0f : 0.75f);
        ok = ok && std::abs (l - wantL) < 1.0e-6f && std::abs (r - wantR) < 1.0e-6f;
        got << k << ": " << juce::String (l, 3) << "/" << juce::String (r, 3) << "  ";
    }
    float rest = 0.0f;
    for (int i = 1; i < b.getNumSamples(); ++i)
        if (i % 480 != 0)
            rest = juce::jmax (rest, std::abs (b.getSample (0, i)), std::abs (b.getSample (1, i)));
    check (ok && rest < 1.0e-7f, "delay count mode: 5 echoes at full level, the quiet side 1 - w (left first), then silence (" + got + ")");

    const auto none = run (s, false, 2000);
    float noEcho = 0.0f;
    for (int i = 1; i < none.getNumSamples(); ++i)
        noEcho = juce::jmax (noEcho, std::abs (none.getSample (0, i)));
    check (noEcho == 0.0f, "delay count mode: silent until its memory is there");

    // Import
    const auto folder = outDir.getChildFile ("delaycount");
    folder.createDirectory();
    const auto file = folder.getChildFile ("count.sk");
    file.replaceWithText ("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<Stacker SampleLayerPath1=\"C:\\Nowhere\\Kick 01.wav\" MixerFader1=\"0.76\" "
                          "MixerSendA1=\"1\" MixerFader5=\"0.76\" DelayMode=\"1\" DelayLength=\"0.663\"/>\n");
    DrumStaplerProcessor p;
    std::vector<ds::ImportNote> notes;
    const bool loaded = p.importStackerPreset (file, notes);
    auto value = [&] (const juce::String& id) { return p.apvts.getRawParameterValue (id)->load(); };
    bool shapeNote = false, modelNote = false;
    for (const auto& n : notes)
    {
        shapeNote = shapeNote || n.text.contains ("shape");
        modelNote = modelNote || n.text.contains ("model");
    }
    check (loaded && (int) value (ids::pDelayMode) == 1 && (int) value (ids::pDelayEchoes) == 13 && std::abs (value (ids::pDelayMix) - 1.0f) < 1.0e-4f
               && ! shapeNote && ! modelNote,
           "delay count mode: import with 13 echoes at the full level, without notes");
}

// Mod Shift (ERGEBNIS-OFFEN-28, -31, -32): sidebands of the ring, single sideband shift, conversions, import.
void testModShift (const juce::File& outDir)
{
    const double sr = 48000.0;
    namespace sc = ds::stacker;
    const double twoPi = 6.283185307179586;
    // Amplitudes at the given frequencies of a 1 kHz sine through Mod Shift (after 2000 samples, 4800 samples long).
    auto lines = [&] (const ds::ModShiftSetup& setup, std::initializer_list<double> freqs)
    {
        ds::ModShift m;
        m.start (setup, sr);
        std::vector<float> out (6800);
        for (int i = 0; i < 6800; ++i)
        {
            float l = (float) std::sin (twoPi * 1000.0 * i / sr), r = l;
            m.process (l, r);
            out[(size_t) i] = l;
        }
        std::vector<double> a;
        for (double f : freqs)
        {
            double re = 0.0, im = 0.0;
            for (int i = 2000; i < 6800; ++i)
            {
                re += out[(size_t) i] * std::cos (twoPi * f * i / sr);
                im += out[(size_t) i] * std::sin (twoPi * f * i / sr);
            }
            a.push_back (2.0 * std::sqrt (re * re + im * im) / 4800.0);
        }
        return a;
    };
    auto db = [] (double v) { return 20.0 * std::log10 (std::max (v, 1e-12)); };

    ds::ModShiftSetup s;
    s.on = true; s.carrierHz = 500.0f; s.mix = 0.5f;
    const auto ring = lines (s, { 500.0, 1000.0, 1500.0 });
    check (std::abs (db (ring[0]) + 12.04) < 0.05 && std::abs (db (ring[2]) + 12.04) < 0.05 && std::abs (db (ring[1]) + 6.02) < 0.05,
           "mod shift: ring at mix 0.5 keeps the dry line at -6 dB and gives both sidebands at -12 dB ("
               + juce::String (db (ring[0]), 2) + " / " + juce::String (db (ring[1]), 2) + " / " + juce::String (db (ring[2]), 2) + " dB)");

    // The carrier is a sine (silent at 0 Hz, RC5) and starts one sample after the given phase of the free-running
    // clock (Stacker's carrier is one sample ahead: RB2, RQ6, RY7 with Stacker's pre-roll).
    {
        ds::ModShiftSetup q;
        q.on = true; q.mix = 1.0f; q.carrierHz = 0.0f;
        ds::ModShift m;
        m.start (q, sr);
        float l0 = 1.0f, r0 = 1.0f;
        m.process (l0, r0);
        q.carrierHz = 100.0f; q.startPhase = 3.25;
        m.start (q, sr);
        float l1 = 1.0f, r1 = 1.0f;
        m.process (l1, r1);
        const double ahead = std::sin (2.0 * 3.141592653589793 * (0.25 + 100.0 / sr));
        check (l0 == 0.0f && std::abs (l1 - ahead) < 1e-6,
               "mod shift: sine carrier, silent at 0 Hz; one sample ahead of the free-running clock (" + juce::String (l1, 7) + ")");
    }

    // Stacker's network (ERGEBNIS-OFFEN-54, RP-phasennetz.csv): with the carrier at cos 1 the impulse response is the
    // cosine branch h_c, at sin 1 the sine branch h_s. At 0 Hz the shift passes the input through (RP1).
    {
        auto response = [sr] (double startPhase)
        {
            ds::ModShiftSetup q;
            q.on = true; q.mix = 1.0f; q.mode = ds::ModShiftMode::shiftUp; q.carrierHz = 1.0e-4f; q.startPhase = startPhase;
            ds::ModShift m;
            m.start (q, sr);
            std::vector<double> h;
            for (int i = 0; i < 6; ++i)
            {
                float l = i == 0 ? 1.0f : 0.0f, r = l;
                m.process (l, r);
                h.push_back (l);
            }
            return h;
        };
        const double hc[] = { 0.075495331, -0.686864931, 0.47433832, 0.377753522, 0.207768, 0.083116 };
        const double hs[] = { -0.172971678, 0.0713743494, 0.821357832, -0.296346949, -0.074120, -0.258476 };
        const auto c = response (0.0), sn = response (0.25);
        double worst = 0.0;
        for (int i = 0; i < 6; ++i)
            worst = std::max ({ worst, std::abs (c[(size_t) i] - hc[i]), std::abs (sn[(size_t) i] - hs[i]) });
        ds::ModShiftSetup z;
        z.on = true; z.mix = 1.0f; z.mode = ds::ModShiftMode::shiftUp; z.carrierHz = 0.0f;
        ds::ModShift m;
        m.start (z, sr);
        bool through = true;
        for (int i = 0; i < 64; ++i)
        {
            const float x = (float) std::sin (0.3 * i) * 0.7f;
            float l = x, r = -x;
            m.process (l, r);
            through = through && l == x && r == -x;
        }
        check (worst < 1.0e-4 && through, "mod shift: the network of Stacker (h_c and h_s on 6 values within "
                                              + juce::String (worst, 8) + "); at 0 Hz the shift passes the input through");
    }

    s.mode = ds::ModShiftMode::shiftUp; s.mix = 1.0f;
    const auto up = lines (s, { 500.0, 1000.0, 1500.0 });
    check (std::abs (db (up[2])) < 0.1 && db (up[0]) < -55.0 && db (up[1]) < -55.0,
           "mod shift: shift up keeps only f + fc, the lower sideband at " + juce::String (db (up[0]), 1) + " dB");

    s.mix = 0.5f;
    const auto upHalf = lines (s, { 1000.0 });
    check (std::abs (db (upHalf[0]) + 6.02) < 0.05, "mod shift: shift up at mix 0.5 keeps the dry line at -6 dB");

    // Conversions
    juce::StringArray wrong;
    if (std::abs (sc::modShiftCarrierHz (0.5f) - 1192.03f) > 0.01f || std::abs (sc::modShiftCarrierHz (0.8f) - 4390.55f) > 0.02f
        || std::abs (sc::modShiftCarrierHz (0.25f) - 320.6f) > 0.5f || std::abs (sc::modShiftCarrierHz (0.32572189f) - 500.0f) > 0.05f
        || std::abs (sc::modShiftCarrierHz (0.6f) - 1870.0f) > 2.0f || sc::modShiftCarrierHz (1.0f) != 10000.0f) wrong.add ("frequency");
    if (sc::modShiftModeIndex (0.0f) != 0 || sc::modShiftModeIndex (0.3f) != 1 || sc::modShiftModeIndex (0.5f) != 1 || sc::modShiftModeIndex (0.8f) != 2) wrong.add ("mode");
    if (sc::modShiftNote (0.47244096f) != 60 || sc::modShiftNote (0.25f) != 31 || sc::modShiftNote (0.75f) != 95) wrong.add ("note");
    check (wrong.isEmpty(), "mod shift: frequency, mode and note as measured" + (wrong.isEmpty() ? juce::String() : ": " + wrong.joinIntoString (", ")));

    // Import
    const auto folder = outDir.getChildFile ("modshift");
    folder.createDirectory();
    auto import = [&] (const juce::String& name, const juce::String& attributes, std::vector<ds::ImportNote>& notes)
    {
        const auto file = folder.getChildFile (name + ".sk");
        file.replaceWithText ("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<Stacker SampleLayerPath1=\"C:\\Nowhere\\Kick 01.wav\" " + attributes + "/>\n");
        auto p = std::make_unique<DrumStaplerProcessor>();
        return p->importStackerPreset (file, notes) ? std::move (p) : std::unique_ptr<DrumStaplerProcessor>();
    };
    auto value = [] (DrumStaplerProcessor& p, const juce::String& id) { return p.apvts.getRawParameterValue (channelId (0, id))->load(); };
    std::vector<ds::ImportNote> notes, defaultNotes, offNotes;
    auto all = import ("all", "RingModSwitch1=\"1\" RingModMode1=\"0.5\" RingModFrequency1=\"0.6\" RingModMIDISwitch1=\"0\" "
                              "RingModMIDINote1=\"0.5670\" RingModMix1=\"0.3\"", notes);
    auto defaults = import ("defaults", "RingModSwitch1=\"1\"", defaultNotes);
    auto off = import ("off", "RingModSwitch1=\"1\" RingModMode1=\"1\"", offNotes);
    auto hasNote = [] (const std::vector<ds::ImportNote>& n, const juce::String& text)
    {
        for (const auto& note : n)
            if (note.text.contains (text))
                return true;
        return false;
    };
    const bool ok = all != nullptr && defaults != nullptr && off != nullptr && value (*all, ids::msOn) > 0.5f && (int) value (*all, ids::msMode) == 1
                    && (int) value (*all, ids::msSource) == 1 && std::abs (value (*all, ids::msFreq) - sc::modShiftCarrierHz (0.6f)) < 0.01f
                    && (int) value (*all, ids::msNote) == 72 && std::abs (value (*all, ids::msMix) - 0.3f) < 1e-6f
                    && value (*defaults, ids::msOn) > 0.5f && (int) value (*defaults, ids::msMode) == 0 && (int) value (*defaults, ids::msSource) == 0
                    && std::abs (value (*defaults, ids::msFreq) - 500.0f) < 1e-3f && (int) value (*defaults, ids::msNote) == 60 && value (*defaults, ids::msMix) == 0.5f
                    && value (*off, ids::msOn) < 0.5f && ! hasNote (notes, "Mod Shift") && ! hasNote (defaultNotes, "Mod Shift");
    juce::String got;
    if (all != nullptr && defaults != nullptr && off != nullptr)
        for (auto* id : { &ids::msOn, &ids::msMode, &ids::msSource, &ids::msFreq, &ids::msNote, &ids::msMix })
            got << *id << " " << value (*all, *id) << "/" << value (*defaults, *id) << "/" << value (*off, *id) << "  ";
    check (ok, "mod shift: import of all controls; defaults of Stacker give the defaults of DrumStapler; mode 2 imports as off"
                   + (ok ? juce::String() : " (" + got + ")"));
}

// Filter slope (B7): 12 / 24 / 48 dB are 1 / 2 / 4 Butterworth stages on the same frequency. FT1 to FT6: -3 dB
// points of the low cut and the high cut at 967.6 Hz; the resonance acts only with 12 dB; the import maps
// 'FilterBandSlope' 0 / 1 / 2 / 3 (x 3) to 12 / 24 / 48 / 12 dB.
void testFilterSlope()
{
    const double sr = 48000.0;
    auto gainAt = [&] (bool lowCut, int stages, float res, double hz)
    {
        ds::ChannelFilter filter;
        filter.prepare ({ sr, 512, 2 });
        ds::ChannelFilterSetup setup;
        setup.on = true;
        setup.stages = stages;
        if (lowCut) { setup.lowCut = 967.6f; setup.lowRes = res; }
        else        { setup.highCut = 967.6f; setup.highRes = res; }
        filter.start (setup, sr);
        double in = 0.0, out = 0.0;
        for (int i = 0; i < (int) sr; ++i)
        {
            float l = (float) std::sin (juce::MathConstants<double>::twoPi * hz * i / sr), r = l;
            const float x = l;
            filter.process (l, r);
            if (i > (int) sr / 2) { in += (double) x * x; out += (double) l * l; }
        }
        return 10.0 * std::log10 (out / in);
    };
    juce::StringArray off;
    for (const auto& [lowCut, stages, hz] : std::vector<std::tuple<bool, int, double>> {
             { true, 1, 972.0 }, { true, 2, 1212.0 }, { true, 4, 1471.0 }, { false, 1, 963.0 }, { false, 2, 772.0 }, { false, 4, 638.0 } })
    {
        const double db = gainAt (lowCut, stages, 0.7071f, hz);
        if (std::abs (db + 3.0) > 0.15)
            off.add (juce::String (lowCut ? "low cut " : "high cut ") + juce::String (12 * stages) + " dB at " + juce::String (hz, 0) + " Hz: "
                     + juce::String (db, 2));
    }
    check (off.isEmpty(), "filter slope: -3 dB points of 12, 24 and 48 dB match FT1 to FT6 within 0.15 dB"
                              + (off.isEmpty() ? juce::String() : ": " + off.joinIntoString (", ")));

    // The slope between one and two octaves below the cutoff: about 12 and 48 dB (within 1.5 dB).
    const double s12 = gainAt (true, 1, 0.7071f, 240.0) - gainAt (true, 1, 0.7071f, 480.0);
    const double s48 = gainAt (true, 4, 0.7071f, 240.0) - gainAt (true, 4, 0.7071f, 480.0);
    check (std::abs (s12 + 12.0) < 1.5 && std::abs (s48 + 48.0) < 1.5,
           "filter slope: " + juce::String (s12, 1) + " and " + juce::String (s48, 1) + " dB per octave for 12 and 48 dB");

    const double res12 = gainAt (true, 1, 5.0f, 967.6), res24 = gainAt (true, 2, 5.0f, 967.6), plain24 = gainAt (true, 2, 0.7071f, 967.6);
    check (res12 > 10.0 && std::abs (res24 - plain24) < 1.0e-6,
           "filter slope: the resonance lifts 12 dB by " + juce::String (res12, 1) + " dB and does nothing with 24 dB");

    namespace sc = ds::stacker;
    check (sc::filterSlopeIndex (0.0f) == 0 && sc::filterSlopeIndex (0.3333333f) == 1 && sc::filterSlopeIndex (0.6666667f) == 2
               && sc::filterSlopeIndex (1.0f) == 0,
           "filter slope: import of 12 / 24 / 48 dB / Rez gives 12 / 24 / 48 / 12 dB");
}

// Renders presets in a repeatable way, to compare two versions of the plugin.
// Usage: DrumStaplerTest --render <stacker folder> <list.txt> <output folder> [--no-wav]
// The list has one preset path per line (.dspreset or .sk). Each render uses a new processor, 48 kHz,
// blocks of 512 samples and a fixed random seed. There are two renders for each preset:
//   single: note 60, velocity 110, 8 s
//   double: note 60 (velocity 110), then note 67 (velocity 70) after 0.25 s, 3 s
// renders.csv has a hash of the samples (exact comparison), the peak and the RMS level. The WAV files
// have 32-bit float samples without any change.
// 'withVelocity' adds a third pattern: velocity 127, 64 and 1 (for the calibration of the velocity curve).
int renderPresets (const juce::File& stackerFolder, const juce::File& listFile, const juce::File& outDir, bool writeWav, bool withVelocity = false)
{
    const double sr = 48000.0;
    const int blockSize = 512;
    outDir.createDirectory();

    enum class Pattern { single, twoNotes, velocity };
    // Loads the preset into a new processor. Returns nullptr if the preset does not load ('loaded' false) or if
    // the room's impulse was not in use in time.
    auto makeProcessor = [&] (const juce::File& file, bool& loaded) -> std::unique_ptr<DrumStaplerProcessor>
    {
        loaded = false;
        auto p = std::make_unique<DrumStaplerProcessor>();
        p->setPlayConfigDetails (0, 2, sr, blockSize);
        p->prepareToPlay (sr, blockSize);
        if (p->getStackerFolder() != stackerFolder)
            p->setStackerFolder (stackerFolder);
        if (! p->loadPresetFile (file))
            return nullptr;
        loaded = true;

        // The convolution loads the impulse on a background thread and then fades to it (0.05 s, 5 blocks). It
        // takes the impulse over only while it processes audio, so process 60 blocks of silence. The render
        // depends on the time this takes only if the fade has not ended by then (a slow computer).
        if (p->getImpulseFile().existsAsFile() && p->apvts.getRawParameterValue (ids::pRoomMix)->load() > 0.001f)
        {
            constexpr int waitBlocks = 60, fadeBlocks = 6;
            int takenAt = -1;
            for (int i = 0; i < waitBlocks; ++i)
            {
                juce::Thread::sleep (10);
                renderNotes (*p, sr, blockSize, (double) blockSize / sr, {});
                if (takenAt < 0 && p->getTestImpulseSize() > 1)
                    takenAt = i;
            }
            if (takenAt < 0 || takenAt > waitBlocks - fadeBlocks)
                return nullptr;
        }
        return p;
    };

    auto renderOne = [&] (const juce::File& file, Pattern pattern, juce::AudioBuffer<float>& out)
    {
        std::unique_ptr<DrumStaplerProcessor> p;
        for (int attempt = 0; attempt < 5 && p == nullptr; ++attempt)
        {
            bool loaded = false;
            p = makeProcessor (file, loaded);
            if (! loaded)
                return false;
            if (p == nullptr)
                std::cerr << "render: the impulse was not in use in time, again: " << file.getFileName() << std::endl;
        }
        if (p == nullptr)
            return false;

        p->setTestSeed (12345);
        if (pattern == Pattern::velocity)
        {
            // Velocity 127, 64 and 1, one second apart. Without key tracking all notes give the same sound.
            const auto a = renderNotes (*p, sr, blockSize, 1.0, { 0.0 }, 127, 60);
            const auto b = renderNotes (*p, sr, blockSize, 1.0, { 0.0 }, 64, 60);
            const auto c = renderNotes (*p, sr, blockSize, 2.0, { 0.0 }, 1, 60);
            out.setSize (2, a.getNumSamples() + b.getNumSamples() + c.getNumSamples());
            int pos = 0;
            for (const auto* part : { &a, &b, &c })
            {
                for (int ch = 0; ch < 2; ++ch)
                    out.copyFrom (ch, pos, *part, ch, 0, part->getNumSamples());
                pos += part->getNumSamples();
            }
            return true;
        }
        if (pattern == Pattern::single)
        {
            out = renderNotes (*p, sr, blockSize, 8.0, { 0.0 }, 110, 60);
            return true;
        }
        const double first = 12000.0 / sr;      // 0.25 s
        const auto a = renderNotes (*p, sr, blockSize, first, { 0.0 }, 110, 60);
        const auto b = renderNotes (*p, sr, blockSize, 3.0 - first, { 0.0 }, 70, 67);
        out.setSize (2, a.getNumSamples() + b.getNumSamples());
        for (int ch = 0; ch < 2; ++ch)
        {
            out.copyFrom (ch, 0, a, ch, 0, a.getNumSamples());
            out.copyFrom (ch, a.getNumSamples(), b, ch, 0, b.getNumSamples());
        }
        return true;
    };

    juce::StringArray lines;
    lines.addLines (listFile.loadFileAsString());
    lines.trim();
    lines.removeEmptyStrings();

    juce::String csv = "preset;pattern;loaded;finite;hash;peak_db;rms_db\n";
    int failed = 0, number = 0;
    for (const auto& line : lines)
    {
        const juce::File file (line);
        ++number;
        std::vector<Pattern> patterns { Pattern::single, Pattern::twoNotes };
        if (withVelocity)
            patterns.push_back (Pattern::velocity);
        for (const auto patternKind : patterns)
        {
            juce::AudioBuffer<float> out (2, 1);
            out.clear();
            const bool ok = renderOne (file, patternKind, out);
            const auto stats = analyse (out);

            // FNV-1a hash of the exact sample values
            juce::uint64 hash = 14695981039346656037ull;
            double sum = 0.0;
            for (int ch = 0; ch < out.getNumChannels(); ++ch)
                for (int i = 0; i < out.getNumSamples(); ++i)
                {
                    const float v = out.getSample (ch, i);
                    sum += (double) v * (double) v;
                    const auto* bytes = reinterpret_cast<const unsigned char*> (&v);
                    for (size_t b = 0; b < sizeof (v); ++b)
                        hash = (hash ^ bytes[b]) * 1099511628211ull;
                }
            const auto rms = (float) std::sqrt (sum / (2.0 * out.getNumSamples()));
            const juce::String pattern (patternKind == Pattern::single ? "single" : patternKind == Pattern::twoNotes ? "double" : "velocity");
            failed += ok && stats.finite ? 0 : 1;
            csv << line.replaceCharacter (';', ',') << ";" << pattern << ";" << (ok ? 1 : 0) << ";" << (stats.finite ? 1 : 0) << ";"
                << juce::String::toHexString ((juce::int64) hash) << ";" << juce::String (juce::Decibels::gainToDecibels (stats.peak, -120.0f), 3)
                << ";" << juce::String (juce::Decibels::gainToDecibels (rms, -120.0f), 3) << "\n";

            if (writeWav && ok)
            {
                const auto name = juce::String (number).paddedLeft ('0', 3) + " " + file.getFileNameWithoutExtension() + " " + pattern + ".wav";
                const auto wavFile = outDir.getChildFile (juce::File::createLegalFileName (name));
                wavFile.deleteFile();
                std::unique_ptr<juce::OutputStream> stream (wavFile.createOutputStream());
                juce::WavAudioFormat wav;
                const auto options = juce::AudioFormatWriterOptions{}.withSampleRate (sr).withNumChannels (2).withBitsPerSample (32)
                                         .withSampleFormat (juce::AudioFormatWriterOptions::SampleFormat::floatingPoint);
                std::unique_ptr<juce::AudioFormatWriter> writer;
                if (stream != nullptr)
                    writer = wav.createWriterFor (stream, options);
                if (writer == nullptr || ! writer->writeFromAudioSampleBuffer (out, 0, out.getNumSamples()))
                    ++failed;
            }
        }
    }
    if (! outDir.getChildFile ("renders.csv").replaceWithText (csv))
        ++failed;
    std::cout << "presets " << lines.size() << ", renders " << (withVelocity ? 3 : 2) * lines.size() << ", failed " << failed << std::endl;
    return failed == 0 && ! lines.isEmpty() ? 0 : 1;
}

// Saves DrumStapler presets that use the functions which the new user interface moves.
// Usage: DrumStaplerTest --make-presets <folder>
int makeComparisonPresets (const juce::File& folder)
{
    const auto samples = folder.getChildFile ("samples");
    samples.createDirectory();
    const auto kick = writeTestSample (samples, "kick.wav", 60.0f, 0.25f, false);
    const auto snare = writeTestSample (samples, "snare.wav", 190.0f, 0.12f, true);
    const auto tone = writeTestSample (samples, "tone.wav", 330.0f, 2.0f, false);
    const auto impulse = writeTestImpulse (samples);

    // A sample of 6 s that stays loud: it shows where the simple envelope ends.
    const auto longTone = samples.getChildFile ("long.wav");
    {
        juce::AudioBuffer<float> b (1, 6 * 44100);
        for (int i = 0; i < b.getNumSamples(); ++i)
            b.setSample (0, i, 0.5f * std::sin (juce::MathConstants<float>::twoPi * 220.0f * (float) i / 44100.0f));
        if (! DrumStaplerProcessor::writeWavFile (b, 44100.0, longTone))
            return 1;
    }

    using Values = std::vector<std::pair<juce::String, float>>;
    int failed = 0;
    auto save = [&] (const juce::String& name, const std::array<juce::File, numSampleLayers>& files, const Values& values,
                     const std::function<void (DrumStaplerProcessor&)>& edit)
    {
        auto p = std::make_unique<DrumStaplerProcessor>();
        for (int i = 0; i < numSampleLayers; ++i)
            if (files[(size_t) i] != juce::File() && ! p->loadSampleIntoLayer (i, files[(size_t) i]))
                ++failed;
        for (const auto& [id, v] : values)
        {
            if (p->apvts.getParameter (id) == nullptr)
            {
                std::cout << "unknown parameter " << id << std::endl;
                ++failed;
                continue;
            }
            setParam (*p, id, v);
        }
        if (edit != nullptr)
            edit (*p);
        if (! p->savePresetFile (folder.getChildFile (name + ".dspreset")))
            ++failed;
    };
    auto c = [] (int ch, const juce::String& id) { return channelId (ch, id); };
    const int sy = synthChannel;

    // Multi-point envelopes: amp and pitch with curves
    EnvelopeSet shapes;
    for (size_t ch = 0; ch < (size_t) numChannels; ++ch)
    {
        auto& amp = shapes.amp[ch];
        amp.mode = EnvelopeMode::shape;
        amp.lengthMs = 300.0f + 150.0f * (float) ch;
        amp.shape.numPoints = 4;
        amp.shape.level = { 0.2f, 1.0f, 0.5f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f };
        amp.shape.pos   = { 0.0f, 0.05f, 0.4f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f };
        amp.shape.curve[1] = 0.3f;
        amp.shape.curve[2] = 0.7f;
        auto& pitch = shapes.pitch[ch];
        pitch.mode = EnvelopeMode::shape;
        pitch.lengthMs = 200.0f;
        pitch.shape.numPoints = 3;
        pitch.shape.level = { 12.0f, 2.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f };
        pitch.shape.pos   = { 0.0f, 0.3f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f };
        pitch.shape.curve[0] = 0.3f;
    }
    auto useShapes = [&shapes] (DrumStaplerProcessor& p) { p.setEnvelopes (shapes); };
    auto onlyPart = [&shapes] (bool amp, bool pitch)
    {
        return [&shapes, amp, pitch] (DrumStaplerProcessor& p)
        {
            auto e = shapes;
            for (size_t ch = 0; ch < (size_t) numChannels; ++ch)
            {
                // setEnvelopes() replaces modes that are not allowed.
                e.amp[ch].mode = amp ? EnvelopeMode::shape : EnvelopeMode::simple;
                e.pitch[ch].mode = pitch ? EnvelopeMode::shape : EnvelopeMode::simple;
            }
            p.setEnvelopes (e);
        };
    };
    const Values synth { { ids::synOn, 1.0f }, { ids::synStartFreq, 400.0f }, { ids::synEndFreq, 52.0f }, { ids::synPitchDecay, 60.0f },
                         { ids::synAttack, 3.0f }, { ids::synDecay, 700.0f }, { ids::synClick, 0.4f }, { ids::synDrive, 0.3f } };
    auto plus = [] (Values base, const Values& more) { base.insert (base.end(), more.begin(), more.end()); return base; };
    const std::array<juce::File, numSampleLayers> three { kick, snare, tone }, none {};

    save ("01 defaults", three, {}, nullptr);
    save ("02 simple amp", three, { { c (0, ids::attack), 20.0f }, { c (0, ids::hold), 50.0f }, { c (0, ids::decay), 300.0f },
                                    { c (1, ids::attack), 5.0f }, { c (1, ids::hold), 0.0f }, { c (1, ids::decay), 80.0f },
                                    { c (2, ids::hold), 400.0f }, { c (2, ids::decay), 900.0f } }, nullptr);
    save ("03 simple amp long sample", { longTone, juce::File(), juce::File() },
          { { c (0, ids::hold), 3000.0f }, { c (0, ids::decay), 1000.0f } }, nullptr);
    save ("04 shape amp and pitch", three, synth, useShapes);
    save ("05 shape amp only", three, synth, onlyPart (true, false));
    save ("06 shape pitch only", three, synth, onlyPart (false, true));
    save ("07 shapes stored but off", three, synth, onlyPart (false, false));
    save ("08 synth sweep", none, synth, nullptr);
    save ("09 synth triangle and shape", none, plus (synth, { { ids::synWave, 0.0f }, { ids::synTune, 5.0f } }), useShapes);
    save ("10 synth noise", none, plus (synth, { { ids::synOsc, 0.3f }, { ids::synNoise, 0.8f }, { ids::synNoiseDecay, 250.0f },
                                                  { ids::synNoiseMode, 3.0f }, { ids::synNoiseTone, 3000.0f } }), nullptr);
    save ("11 synth noise and shape", none, plus (synth, { { ids::synNoise, 0.8f }, { ids::synNoiseMode, 1.0f } }), useShapes);
    save ("12 sample controls", three,
          { { c (0, ids::start), 30.0f }, { c (1, ids::reverse), 1.0f }, { c (2, ids::offset), 40.0f }, { c (0, ids::pan), -0.6f },
            { c (1, ids::pan), 0.6f }, { c (0, ids::tune), 5.0f }, { c (1, ids::fine), 37.0f }, { c (2, ids::velSens), 0.0f },
            { c (0, ids::velSens), 1.0f }, { c (1, ids::gain), -9.0f } }, nullptr);
    save ("13 filters", three, plus (synth, { { c (0, ids::filterOn), 1.0f }, { c (0, ids::highCut), 900.0f }, { c (0, ids::highRes), 3.0f },
                                              { c (1, ids::filterOn), 1.0f }, { c (1, ids::lowCut), 1500.0f }, { c (1, ids::lowRes), 2.0f },
                                              { c (sy, ids::filterOn), 1.0f }, { c (sy, ids::highCut), 500.0f } }), nullptr);
    save ("14 eq and clip", three,
          plus (synth, { { c (0, ids::eqOn), 1.0f }, { c (0, ids::eq1Gain), 8.0f }, { c (0, ids::eq2Gain), -6.0f },
                         { c (1, ids::eqOn), 1.0f }, { c (1, ids::eq1Mode), 2.0f }, { c (1, ids::eq1Freq), 800.0f }, { c (1, ids::eq1Gain), 10.0f },
                         { c (1, ids::eq1Q), 4.0f }, { c (1, ids::clipOn), 1.0f }, { c (1, ids::clipDrive), 0.6f }, { c (1, ids::clipModel), 1.0f },
                         { c (2, ids::clipOn), 1.0f }, { c (2, ids::clipDrive), 0.5f }, { c (2, ids::clipModel), 2.0f },
                         { c (2, ids::clipFilterMode), 1.0f }, { c (2, ids::clipCutoff), 1500.0f }, { c (2, ids::clipPost), 1.0f }, { c (2, ids::clipMix), 0.7f },
                         { c (sy, ids::clipOn), 1.0f }, { c (sy, ids::clipDrive), 0.4f }, { c (sy, ids::clipFilterMode), 3.0f },
                         { c (sy, ids::clipCutoff), 80.0f } }), nullptr);
    save ("15 macros", three, plus (synth, { { macroId (0), 0.7f }, { macroId (1), 0.3f }, { macroId (2), 0.9f }, { macroId (3), 0.5f },
                                             { c (0, ids::eqOn), 1.0f }, { c (1, ids::clipOn), 1.0f }, { c (2, ids::filterOn), 1.0f } }),
          [] (DrumStaplerProcessor& p)
          {
              ModSlots slots;
              slots.add ({ 0, 0, ModTarget::eq2Gain, 0.8f, true });
              slots.add ({ 1, 1, ModTarget::clipDrive, 0.9f, false });
              slots.add ({ 2, 2, ModTarget::highCut, -0.5f, false });
              slots.add ({ 3, synthChannel, ModTarget::tune, 0.25f, false });
              p.setModSlots (slots);
              p.setMacroName (0, "Tone");
          });
    save ("16 master effects", three,
          plus (synth, { { ids::fxDrive, 0.5f }, { ids::fxDriveMix, 0.7f }, { ids::fxLow, 4.0f }, { ids::fxMid, -5.0f }, { ids::fxMidFreq, 700.0f },
                         { ids::fxHigh, 3.0f }, { ids::fxCompThr, -24.0f }, { ids::fxCompRatio, 6.0f }, { ids::fxCompAtk, 5.0f },
                         { ids::fxCompRel, 90.0f }, { ids::fxCompMakeup, 5.0f }, { ids::fxCompMix, 0.8f }, { ids::outGain, -4.0f } }), nullptr);
    save ("17 delay, room and ducking", three,
          { { ids::pDelaySync, 5.0f }, { ids::pDelayFb, 0.5f }, { ids::pDelayTone, 3000.0f }, { ids::pDelayMix, 0.4f }, { ids::pDuck, 0.7f },
            { ids::pDuckRel, 200.0f }, { ids::pRoomSize, 0.6f }, { ids::pRoomDamp, 0.3f }, { ids::pRoomMix, 0.4f } }, nullptr);
    save ("18 impulse response", three, { { ids::pRoomMix, 0.6f }, { ids::pDuck, 0.0f } },
          [&impulse, &failed] (DrumStaplerProcessor& p) { if (! p.loadImpulse (impulse)) ++failed; });
    save ("19 no choke, key tracking", three, plus (synth, { { ids::choke, 0.0f }, { c (0, ids::channelKeyTrack), 1.0f },
                                                             { c (sy, ids::channelKeyTrack), 1.0f }, { ids::rootNote, 57.0f } }), nullptr);
    save ("20 mute and solo", three, plus (synth, { { c (0, ids::mute), 1.0f }, { c (1, ids::solo), 1.0f }, { c (sy, ids::solo), 1.0f } }), nullptr);
    // For the calibration (KALIBRIERUNG-AUFTRAG-MAC.md, step 0): a macro pushes the EQ gain above +12 dB,
    // a macro on the low cut, and EQ Q at both ends of its range.
    save ("21 macros over 12 dB and on low cut", three,
          plus (synth, { { macroId (0), 1.0f }, { macroId (1), 0.6f }, { c (0, ids::eqOn), 1.0f }, { c (0, ids::eq1Gain), 10.0f },
                         { c (1, ids::filterOn), 1.0f }, { c (1, ids::lowCut), 200.0f }, { c (sy, ids::filterOn), 1.0f },
                         { c (sy, ids::lowCut), 120.0f } }),
          [] (DrumStaplerProcessor& p)
          {
              ModSlots slots;
              slots.add ({ 0, 0, ModTarget::eq1Gain, 0.5f, false });
              slots.add ({ 1, 1, ModTarget::lowCut, 0.6f, false });
              slots.add ({ 1, synthChannel, ModTarget::lowCut, -0.4f, true });
              slots.add ({ 0, 2, ModTarget::tune, 0.3f, false });
              p.setModSlots (slots);
          });
    save ("22 eq q range", three,
          { { c (0, ids::eqOn), 1.0f }, { c (0, ids::eq1Mode), 2.0f }, { c (0, ids::eq1Freq), 400.0f }, { c (0, ids::eq1Gain), 9.0f },
            { c (0, ids::eq1Q), 0.25f }, { c (0, ids::eq2Mode), 2.0f }, { c (0, ids::eq2Freq), 3000.0f }, { c (0, ids::eq2Gain), -9.0f },
            { c (0, ids::eq2Q), 8.0f }, { c (1, ids::eqOn), 1.0f }, { c (1, ids::eq1Mode), 2.0f }, { c (1, ids::eq1Gain), 12.0f },
            { c (1, ids::eq1Q), 8.0f } }, nullptr);
    save ("90 random scatter", three, plus (synth, { { ids::scTime, 30.0f }, { ids::scSpread, 0.5f }, { ids::scGain, 6.0f }, { ids::scPitch, 50.0f } }), nullptr);

    std::cout << "presets saved, errors: " << failed << std::endl;
    return failed == 0 ? 0 : 1;
}
} // namespace

// Calibration step 4: velocity curve and macros on the layer filters.
void testCalibrationVelocityFilter (const juce::File& outDir)
{
    namespace sc = ds::stacker;
    constexpr double sr = 48000.0;
    constexpr int blockSize = 512;

    //--- Formulas
    {
        juce::StringArray wrong;
        for (const auto& [velocity, want] : std::vector<std::pair<int, double>> { { 1, 0.003482 }, { 32, 0.103452 }, { 64, 0.273032 }, { 100, 0.599830 }, { 127, 1.0 } })
            if (std::abs (sc::velocityCurve ((float) velocity / 127.0f) - want) > 1.0e-6)
                wrong.add ("velocity " + juce::String (velocity) + " = " + juce::String (sc::velocityCurve ((float) velocity / 127.0f), 6));

        auto shifted = [] (bool bipolar, float macro)
        {
            ModSlots slots;
            slots.add ({ 0, 1, ModTarget::lowCut, sc::modAmount (0.75f), bipolar });
            const auto mod = evaluateMacros (slots, { macro, 0.0f, 0.0f, 0.0f });
            return sc::modulatedFilterHz (192.861f, mod.get (1, ModTarget::lowCut));
        };
        for (const auto& [bipolar, macro, want] : std::vector<std::tuple<bool, float, double>> { { false, 0.0f, 192.86 }, { false, 0.5f, 967.6 }, { false, 1.0f, 4439.6 },
                                                                                                { true, 0.0f, 20.0 }, { true, 1.0f, 4439.6 } })
            if (std::abs (shifted (bipolar, macro) - want) > want * 0.0005)
                wrong.add (juce::String (bipolar ? "BI" : "UNI") + " macro " + juce::String (macro) + " = " + juce::String (shifted (bipolar, macro), 2) + " Hz");

        int changed = 0;
        for (int i = 0; i <= 1000; ++i)
        {
            const float hz = 20.0f * std::pow (1000.0f, (float) i / 1000.0f) + 0.123f;
            if (hz <= 20000.0f && sc::modulatedFilterHz (hz, 0.0f) != hz)
                ++changed;
        }
        if (changed > 0)
            wrong.add ("without a shift " + juce::String (changed) + " frequencies change");
        if (std::abs (sc::filterFrequencyHz ((float) sc::filterFrequencyPosition (5000.0)) - 5000.0f) > 0.05f)
            wrong.add ("position and frequency are not inverse");
        if (sc::modulatedFilterHz (19000.0f, 0.5f) != 20000.0f || sc::modulatedFilterHz (5.0f, 0.0f) != 20.0f)
            wrong.add ("limits");
        check (wrong.isEmpty(), "calibration velocity and filter macros: values of the work order"
                                    + (wrong.isEmpty() ? juce::String() : ": " + wrong.joinIntoString ("; ")));
    }

    //--- In the processor
    const auto noise = writeTestSample (outDir, "cal4_noise.wav", 200.0f, 2.0f, true);
    auto make = [&]
    {
        auto p = std::make_unique<DrumStaplerProcessor>();
        p->setPlayConfigDetails (0, 2, sr, blockSize);
        p->prepareToPlay (sr, blockSize);
        p->loadSampleIntoLayer (1, noise);
        for (const int ch : { 0, 2, 3 })
            setParam (*p, channelId (ch, ids::mute), 1.0f);
        setParam (*p, layerId (1, ids::velSens), 1.0f);
        return p;
    };
    auto peakOf = [&] (DrumStaplerProcessor& p, int velocity)
    {
        p.releaseResources();
        p.prepareToPlay (sr, blockSize);
        return analyse (renderNotes (p, sr, blockSize, 0.3, { 0.0 }, velocity)).peak;
    };
    {
        auto on = make();
        const double ratioOn = peakOf (*on, 64) / peakOf (*on, 127);
        // The same for the synth oscillator alone.
        auto synthOnly = [&]
        {
            auto p = make();
            setParam (*p, channelId (1, ids::mute), 1.0f);
            setParam (*p, channelId (3, ids::mute), 0.0f);
            setParam (*p, ids::synOn, 1.0f);
            setParam (*p, ids::synVelSens, 1.0f);
            return p;
        };
        auto synthOn = synthOnly();
        const double synthRatioOn = peakOf (*synthOn, 64) / peakOf (*synthOn, 127);
        check (std::abs (synthRatioOn - 0.273032) < 1.0e-3,
               "calibration velocity: the synth gives " + juce::String (synthRatioOn, 5) + " at velocity 64 (0.27303)");
        check (std::abs (ratioOn - 0.273032) < 1.0e-4,
               "calibration velocity: velocity 64 gives " + juce::String (ratioOn, 5) + " (0.27303, not v squared)");
    }
    {
        // Low cut of layer 2 at 192.861 Hz, macro 1 at 0.5 with depth +50 %: 967.6 Hz (before the
        // calibration 192.861 * 1000^0.25 = 1084.6 Hz). Compared with the same sound without a macro.
        auto withMacro = [&] (ModTarget target, const juce::String& id, float base, float amount)
        {
            auto p = make();
            setParam (*p, channelId (1, ids::filterOn), 1.0f);
            setParam (*p, channelId (1, id), base);
            ModSlots slots;
            slots.add ({ 0, 1, target, amount, false });
            p->setModSlots (slots);
            setParam (*p, macroId (0), 0.5f);
            p->releaseResources();
            p->prepareToPlay (sr, blockSize);
            return renderNotes (*p, sr, blockSize, 0.3, { 0.0 }, 127);
        };
        auto fixed = [&] (const juce::String& id, float hz)
        {
            auto p = make();
            setParam (*p, channelId (1, ids::filterOn), 1.0f);
            setParam (*p, channelId (1, id), hz);
            p->releaseResources();
            p->prepareToPlay (sr, blockSize);
            return renderNotes (*p, sr, blockSize, 0.3, { 0.0 }, 127);
        };
        auto difference = [] (const juce::AudioBuffer<float>& a, const juce::AudioBuffer<float>& b)
        {
            double d = 0.0, e = 0.0;
            for (int i = 0; i < a.getNumSamples(); ++i)
            {
                d += std::pow (a.getSample (0, i) - b.getSample (0, i), 2.0);
                e += std::pow (a.getSample (0, i), 2.0);
            }
            return 10.0 * std::log10 (d / e + 1.0e-30);
        };
        const auto on = withMacro (ModTarget::lowCut, ids::lowCut, 192.861f, 0.5f);
        const double onTo967 = difference (fixed (ids::lowCut, 967.57f), on), onTo1084 = difference (fixed (ids::lowCut, 1084.6f), on);
        check (onTo967 < -40.0 && onTo1084 > -30.0,
               "calibration filter macro: the low cut moves to 967.6 Hz (" + juce::String (onTo967, 1) + " dB), not to 1084.6 Hz as before ("
                   + juce::String (onTo1084, 1) + " dB)");

        // High cut 20 kHz, depth -50 %, macro 0.5: position 0.75 = 4439.6 Hz (before 20000 / 1000^0.25 = 3556.6 Hz).
        const auto highOn = withMacro (ModTarget::highCut, ids::highCut, 20000.0f, -0.5f);
        const double highOnDiff = difference (fixed (ids::highCut, 4439.57f), highOn), highOldDiff = difference (fixed (ids::highCut, 3556.6f), highOn);
        check (highOnDiff < -40.0 && highOldDiff > -30.0,
               "calibration filter macro: the high cut moves to 4439.6 Hz (" + juce::String (highOnDiff, 1) + " dB), not to 3556.6 Hz ("
                   + juce::String (highOldDiff, 1) + " dB)");
    }
    {
        // EQ 2 gain (peak at 3 kHz), step 9: a macro moves the stored value of Stacker by
        // 0.5 x depth x source, summed over the slots and then limited (before: +/-24 dB).
        auto eq = [&] (float baseDb, std::vector<float> amounts, float macro)
        {
            auto p = make();
            setParam (*p, channelId (1, ids::eqOn), 1.0f);
            setParam (*p, channelId (1, ids::eq2Mode), 2.0f);
            setParam (*p, channelId (1, ids::eq2Freq), 3000.0f);
            setParam (*p, channelId (1, ids::eq2Gain), baseDb);
            ModSlots slots;
            for (const float a : amounts)
                slots.add ({ 0, 1, ModTarget::eq2Gain, a, false });
            p->setModSlots (slots);
            setParam (*p, macroId (0), macro);
            p->releaseResources();
            p->prepareToPlay (sr, blockSize);
            return renderNotes (*p, sr, blockSize, 0.3, { 0.0 }, 127);
        };
        auto difference = [] (const juce::AudioBuffer<float>& a, const juce::AudioBuffer<float>& b)
        {
            double d = 0.0, e = 0.0;
            for (int i = 0; i < a.getNumSamples(); ++i)
            {
                d += std::pow (a.getSample (0, i) - b.getSample (0, i), 2.0);
                e += std::pow (a.getSample (0, i), 2.0);
            }
            return 10.0 * std::log10 (d / e + 1.0e-30);
        };
        const double d1 = difference (eq (0.0f, {}, 0.0f), eq (0.0f, {}, 0.0f));
        const double plus50 = difference (eq (10.88f, {}, 0.0f), eq (0.0f, { 0.5f }, 1.0f));      // X7: +10.881 dB
        const double half = difference (eq (7.04f, {}, 0.0f), eq (0.0f, { 0.5f }, 0.5f));        // MQ1: +7.044 dB
        const double limited = difference (eq (15.56f, {}, 0.0f), eq (10.88f, { 1.0f, -0.5f }, 1.0f)); // MS3: +15.563 dB
        const double wrongOld = difference (eq (12.0f, {}, 0.0f), eq (0.0f, { 0.5f }, 1.0f));     // before: 0.5 x 24 dB
        check (d1 < -200.0 && plus50 < -60.0 && half < -60.0 && limited < -60.0 && wrongOld > -50.0,
               "calibration EQ macro: +50 % / macro 1 = +10.88 dB (" + juce::String (plus50, 1) + " dB), macro 0.5 = +7.04 dB ("
                   + juce::String (half, 1) + " dB), two slots limited to +15.56 dB (" + juce::String (limited, 1) + " dB), not +12 dB as before ("
                   + juce::String (wrongOld, 1) + " dB)");
    }
    {
        // The macro sounds the same as the moved value without a macro: Clip Filter cutoff by the factor 1000,
        // noise tone by the control position of Stacker (MW3), colour with s = 1 (MW4), width with s = 2 (MW5).
        auto same = [] (const juce::AudioBuffer<float>& m, const juce::AudioBuffer<float>& f)
        {
            double d = 0.0, e = 0.0;
            for (int i = 0; i < m.getNumSamples(); ++i)
            {
                d += std::pow ((double) m.getSample (0, i) - f.getSample (0, i), 2.0);
                e += std::pow ((double) f.getSample (0, i), 2.0);
            }
            return e > 1.0e-6 && d <= e * 1.0e-10;
        };
        const float movedHz = std::pow (1000.0f, -0.3f * 0.7f);
        const float movedTone = sc::noiseFilterHz ((float) (sc::noiseFilterPosition (4000.0) - 0.3 * 0.7));
        auto clip = [&] (bool macro)
        {
            auto p = make();
            setParam (*p, channelId (1, ids::clipOn), 1.0f);
            setParam (*p, channelId (1, ids::clipCutoff), macro ? 1000.0f : 1000.0f * std::pow (1000.0f, 0.3f * 0.7f));
            setParam (*p, channelId (1, ids::clipFilterMode), 1.0f);
            ModSlots slots;
            if (macro)
                slots.add ({ 0, 1, ModTarget::clipCutoff, 0.3f, false });
            p->setModSlots (slots);
            setParam (*p, macroId (0), 0.7f);
            p->setTestSeed (11);
            p->releaseResources();
            p->prepareToPlay (sr, blockSize);
            return renderNotes (*p, sr, blockSize, 0.3, { 0.0 }, 127);
        };
        // Noise alone: the macro moves a setting of the noise by -0.3 x 0.7 (tone) or +0.3 x 0.7.
        auto noise = [&] (ModTarget target, bool macro)
        {
            auto p = make();
            for (const int ch : { 0, 1, 2 })
                setParam (*p, channelId (ch, ids::mute), 1.0f);
            setParam (*p, channelId (3, ids::mute), 0.0f);
            setParam (*p, ids::synOn, 1.0f);
            setParam (*p, ids::synOsc, 0.0f);
            setParam (*p, ids::synClick, 0.0f);
            setParam (*p, ids::synNoise, 0.5f);
            setParam (*p, ids::synNoiseTone, target == ModTarget::noiseTone && ! macro ? movedTone : 4000.0f);
            setParam (*p, ids::synNoiseColour, target == ModTarget::noiseColour && ! macro ? 0.1f + 0.21f : 0.1f);
            setParam (*p, ids::synNoiseWidth, target == ModTarget::noiseWidth && ! macro ? 0.1f + 2.0f * 0.21f : 0.1f);
            ModSlots slots;
            if (macro)
                slots.add ({ 0, 3, target, target == ModTarget::noiseTone ? -0.3f : 0.3f, false });
            p->setModSlots (slots);
            setParam (*p, macroId (0), 0.7f);
            p->setTestSeed (11);
            p->releaseResources();
            p->prepareToPlay (sr, blockSize);
            return renderNotes (*p, sr, blockSize, 0.3, { 0.0 }, 127);
        };
        const float oldTone = 4000.0f * movedHz;
        check (same (noise (ModTarget::noiseTone, true), noise (ModTarget::noiseTone, false)) && std::abs (movedTone - oldTone) > 100.0f,
               "calibration filter macro: the noise tone moves along the control of Stacker (" + juce::String (movedTone, 0)
                   + " Hz, the old factor 1000 gave " + juce::String (oldTone, 0) + " Hz)");
        check (same (noise (ModTarget::noiseColour, true), noise (ModTarget::noiseColour, false)),
               "calibration noise macro: colour moves with strength 1");
        check (same (noise (ModTarget::noiseWidth, true), noise (ModTarget::noiseWidth, false)),
               "calibration noise macro: width moves with strength 2");
        check (same (clip (true), clip (false)), "calibration filter macro: the Clip Filter cutoff moves by the old factor 1000");
    }
}

// Calibration, step 6: the amp envelope of the synth oscillator drops twice as many dB as that of a
// sample layer (measured, G1 to G14). The noise keeps the gain of a sample layer (VERIFIED NE2 to NE4).
void testCalibrationSynthAmp()
{
    namespace sc = ds::stacker;
    constexpr double sr = 48000.0;
    constexpr int blockSize = 512;

    // Synth alone, amp envelope SHAPE: 'held' from 0 to 95 % of 2 s, then 0. Returns the RMS in dB
    // from 0.2 to 1.5 s.
    auto level = [&] (bool noise, float held)
    {
        auto p = std::make_unique<DrumStaplerProcessor>();
        p->setPlayConfigDetails (0, 2, sr, blockSize);
        for (const int ch : { 0, 1, 2 })
            setParam (*p, channelId (ch, ids::mute), 1.0f);
        setParam (*p, ids::synOn, 1.0f);
        setParam (*p, ids::synOsc, noise ? 0.0f : 1.0f);
        setParam (*p, ids::synNoise, noise ? 1.0f : 0.0f);
        setParam (*p, ids::synDrive, 0.0f);   // the drive and the click would change the level
        setParam (*p, ids::synClick, 0.0f);
        setParam (*p, ids::synGain, -12.0f);
        EnvelopeSet envs;
        auto& amp = envs.amp[3];
        amp.mode = EnvelopeMode::shape;
        amp.lengthMs = 2000.0f;
        amp.shape.numPoints = 3;
        amp.shape.level = { held, held, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f };
        amp.shape.pos   = { 0.0f, 0.95f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f };
        amp.shape.curve = { 0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f };
        p->setEnvelopes (envs);
        p->setTestSeed (21);
        p->prepareToPlay (sr, blockSize);
        const auto out = renderNotes (*p, sr, blockSize, 1.6, { 0.0 }, 127);
        double e = 0.0;
        const int a = (int) (0.2 * sr), b = (int) (1.5 * sr);
        for (int i = a; i < b; ++i)
            e += (double) out.getSample (0, i) * out.getSample (0, i);
        return 10.0 * std::log10 (e / (b - a) + 1.0e-30);
    };

    const float g = sc::ampEnvGain (0.5f);   // -12.41 dB on a sample layer
    const double oscOn = level (false, g) - level (false, 1.0f);
    const double noiseOn = level (true, g) - level (true, 1.0f);
    const double want = 20.0 * std::log10 ((double) g);
    check (std::abs (oscOn - 2.0 * want) < 0.05,
           "calibration synth amp: level 0.5 gives " + juce::String (oscOn, 2) + " dB (" + juce::String (2.0 * want, 2) + ")");
    check (std::abs (noiseOn - want) < 0.3,
           "calibration synth amp: the noise keeps the gain of a sample layer: " + juce::String (noiseOn, 2) + " dB (" + juce::String (want, 2) + ")");
}

// Calibration, step 7: the drive of the synth as measured (DR1 to DR13, Y6 to Y10, Z1 to Z4, P1 to P4).
void testCalibrationSynthDrive()
{
    namespace sc = ds::stacker;
    constexpr double sr = 48000.0;
    constexpr int blockSize = 512;

    {
        juce::StringArray wrong;
        auto expect = [&] (const juce::String& what, double got, double want, double tolerance)
        {
            if (! (std::abs (got - want) <= tolerance))
                wrong.add (what + " = " + juce::String (got, 5) + " instead of " + juce::String (want, 5));
        };
        expect ("pre-gain (0)", sc::synthDrivePreGain (0.0f), 1.0, 1.0e-6);
        expect ("pre-gain (0.5)", sc::synthDrivePreGain (0.5f), 2.87, 1.0e-5);
        expect ("pre-gain (0.625)", sc::synthDrivePreGain (0.625f), 3.2, 1.0e-5);
        expect ("pre-gain (1)", sc::synthDrivePreGain (1.0f), 3.93, 1.0e-5);
        expect ("shape (0.05)", sc::synthDriveShape (0.05f), 0.04995, 1.0e-5);
        expect ("shape (1)", sc::synthDriveShape (1.0f), 0.8021, 1.0e-5);
        expect ("shape (-2)", sc::synthDriveShape (-2.0f), -1.0036, 1.0e-5);
        expect ("shape (3.55)", sc::synthDriveShape (3.55f), 0.8587, 1.0e-5);
        expect ("shape (9)", sc::synthDriveShape (9.0f), 0.799, 1.0e-5);
        check (wrong.isEmpty(), "calibration synth drive: pre-gain and shape" + (wrong.isEmpty() ? juce::String() : ": " + wrong.joinIntoString ("; ")));
    }

    // Synth alone, amp envelope held at 'held' (gain of a sample layer), drive 'drive'. RMS in dB from
    // 0.2 to 1.5 s.
    auto level = [&] (bool noise, float held, float drive)
    {
        auto p = std::make_unique<DrumStaplerProcessor>();
        p->setPlayConfigDetails (0, 2, sr, blockSize);
        for (const int ch : { 0, 1, 2 })
            setParam (*p, channelId (ch, ids::mute), 1.0f);
        setParam (*p, ids::synOn, 1.0f);
        setParam (*p, ids::synOsc, noise ? 0.0f : 1.0f);
        setParam (*p, ids::synNoise, noise ? 1.0f : 0.0f);
        setParam (*p, ids::synDrive, drive);
        setParam (*p, ids::synClick, 0.0f);
        setParam (*p, ids::synGain, -12.0f);
        EnvelopeSet envs;
        auto& amp = envs.amp[3];
        amp.mode = EnvelopeMode::shape;
        amp.lengthMs = 2000.0f;
        amp.shape.numPoints = 3;
        amp.shape.level = { held, held, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f };
        amp.shape.pos   = { 0.0f, 0.95f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f };
        amp.shape.curve = { 0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f };
        p->setEnvelopes (envs);
        p->setTestSeed (31);
        p->prepareToPlay (sr, blockSize);
        const auto out = renderNotes (*p, sr, blockSize, 1.6, { 0.0 }, 127);
        double e = 0.0;
        const int a = (int) (0.2 * sr), b = (int) (1.5 * sr);
        for (int i = a; i < b; ++i)
            e += (double) out.getSample (0, i) * out.getSample (0, i);
        return 10.0 * std::log10 (e / (b - a) + 1.0e-30);
    };
    auto gain = [&] (bool noise, float held, float drive)
    {
        return level (noise, held, drive) - level (noise, held, 0.0f);
    };

    // Stacker: +1.58 (level 1), +4.87 (level 0.8), +2.36 (level 0.7), 0 (level 0.6); drive 0.5 at level 0.8: +3.13.
    juce::StringArray wrong;
    for (const auto& [lv, drive, want] : std::vector<std::tuple<float, float, double>> { { 1.0f, 1.0f, 1.58 }, { 0.8f, 1.0f, 4.87 }, { 0.7f, 1.0f, 2.36 },
                                                                                         { 0.6f, 1.0f, -0.03 }, { 0.8f, 0.5f, 3.13 } })
    {
        const double got = gain (false, sc::ampEnvGain (lv), drive);
        if (std::abs (got - want) > 0.2)
            wrong.add ("level " + juce::String (lv) + ", drive " + juce::String (drive) + ": " + juce::String (got, 2) + " dB instead of " + juce::String (want, 2));
    }
    check (wrong.isEmpty(), "calibration synth drive: gain at a held level as measured" + (wrong.isEmpty() ? juce::String() : ": " + wrong.joinIntoString ("; ")));

    const double noiseOn = gain (true, 1.0f, 1.0f);
    const double quiet = gain (false, sc::ampEnvGain (0.5f), 1.0f);
    check (std::abs (noiseOn) < 0.01 && std::abs (quiet) < 0.05,
           "calibration synth drive: the noise does not go through it (" + juce::String (noiseOn, 3)
               + " dB); a quiet level stays as it is (" + juce::String (quiet, 3) + " dB, the old drive raised it)");
}

// Calibration, step 8: 'SynthAmp' and 'SynthNoiseAmp' as measured (SA1 to SA11, NE1 to NE7).
void testCalibrationSynthLevels()
{
    namespace sc = ds::stacker;
    constexpr double sr = 48000.0;
    constexpr int blockSize = 512;
    auto dB = [] (double g) { return 20.0 * std::log10 (g); };

    // Formula values (ERGEBNIS-OFFEN-1, measured against SynthAmp 1).
    bool formulaOk = sc::synthAmpGain (0.0f) == 0.0f && std::abs (sc::synthAmpGain (1.0f) - 1.0f) < 1.0e-6f;
    for (const auto& [x, want] : std::vector<std::pair<float, double>> { { 0.1f, -40.75 }, { 0.5f, -18.47 }, { 0.819f, -6.46 },
                                                                         { 0.974168f, -0.92 }, { 0.25f, -29.88 }, { 0.75f, -8.97 } })
        formulaOk = formulaOk && std::abs (dB (sc::synthAmpGain (x)) - want) < 0.01;
    check (formulaOk, "calibration synth levels: SynthAmp curve as measured (0.5 = " + juce::String (dB (sc::synthAmpGain (0.5f)), 2) + " dB)");

    // Synth alone, amp envelope held at level 1; RMS in dB from 0.2 to 1.5 s.
    auto level = [&] (float synthAmp, bool noise, float noiseAmp, float drive = 0.0f)
    {
        auto p = std::make_unique<DrumStaplerProcessor>();
        p->setPlayConfigDetails (0, 2, sr, blockSize);
        for (const int ch : { 0, 1, 2 })
            setParam (*p, channelId (ch, ids::mute), 1.0f);
        setParam (*p, ids::synOn, 1.0f);
        setParam (*p, ids::synOsc, noise ? 0.0f : 1.0f);
        setParam (*p, ids::synNoise, noise ? noiseAmp : 0.0f);
        setParam (*p, ids::synNoiseMode, 0.0f);         // filter off, as in NE1
        setParam (*p, ids::synDrive, drive);
        setParam (*p, ids::synClick, 0.0f);
        setParam (*p, ids::synGain, -12.0f);
        EnvelopeSet envs;
        envs.stackerSynthAmp = synthAmp;
        auto& amp = envs.amp[3];
        amp.mode = EnvelopeMode::shape;
        amp.lengthMs = 2000.0f;
        amp.shape.numPoints = 3;
        amp.shape.level = { 1.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f };
        amp.shape.pos   = { 0.0f, 0.95f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f };
        amp.shape.curve = { 0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f };
        p->setEnvelopes (envs);
        p->setTestSeed (21);
        p->prepareToPlay (sr, blockSize);
        const auto out = renderNotes (*p, sr, blockSize, 1.6, { 0.0 }, 127);
        double e = 0.0;
        const int a = (int) (0.2 * sr), b = (int) (1.5 * sr);
        for (int i = a; i < b; ++i)
            e += (double) out.getSample (0, i) * out.getSample (0, i);
        return 10.0 * std::log10 (e / (b - a) + 1.0e-30);
    };

    // Oscillator: SynthAmp acts, also behind the drive.
    const double osc05 = level (0.5f, false, 0.0f) - level (1.0f, false, 0.0f);
    const double osc0819 = level (0.819f, false, 0.0f) - level (1.0f, false, 0.0f);
    const double oscDrive = level (0.5f, false, 0.0f, 1.0f) - level (1.0f, false, 0.0f, 1.0f);
    check (std::abs (osc05 + 18.47) < 0.05 && std::abs (osc0819 + 6.46) < 0.05 && std::abs (oscDrive + 18.47) < 0.05,
           "calibration synth levels: SynthAmp 0.5 / 0.819 = " + juce::String (osc05, 2) + " / " + juce::String (osc0819, 2)
               + " dB, with drive 1 " + juce::String (oscDrive, 2) + " dB (after the drive)");
    check (level (0.0f, false, 0.0f) < -200.0, "calibration synth levels: SynthAmp 0 silences the oscillator");

    // Noise: SynthNoiseAmp follows the same curve; SynthAmp does not act on it.
    const double n1 = level (1.0f, true, 1.0f);
    const double n05 = level (1.0f, true, 0.5f) - n1;
    const double n025 = level (1.0f, true, 0.25f) - n1;
    const double nAmp = level (0.0f, true, 1.0f) - n1;
    check (std::abs (n05 + 18.47) < 0.05 && std::abs (n025 + 29.88) < 0.05 && std::abs (nAmp) < 1.0e-6,
           "calibration synth levels: noise 0.5 / 0.25 = " + juce::String (n05, 2) + " / " + juce::String (n025, 2)
               + " dB, SynthAmp 0 changes it by " + juce::String (nAmp, 3) + " dB");
    // NE1 (filter off): the level of Stacker, 1.83 dB below the level that was set with a low pass at 16 kHz.
    check (std::abs (n1 + 19.863) < 0.05,
           "calibration synth levels: noise 1 is " + juce::String (n1, 3) + " dB (NE1, filter off)");

    // State: kept below 1, not written at 1.
    DrumStaplerProcessor p;
    auto roundTrip = [&] (float synthAmp, bool& written)
    {
        EnvelopeSet envs;
        envs.stackerSynthAmp = synthAmp;
        p.setEnvelopes (envs);
        juce::MemoryBlock block;
        p.getStateInformation (block);
        const auto xml = juce::AudioProcessor::getXmlFromBinary (block.getData(), (int) block.getSize());
        written = xml != nullptr && xml->toString().contains ("stackerSynthAmp");
        p.setEnvelopes (EnvelopeSet {});
        p.setStateInformation (block.getData(), (int) block.getSize());
        return p.getEnvelopes().stackerSynthAmp;
    };
    bool w1 = false, w3 = false;
    const float kept = roundTrip (0.819f, w1);
    const float one = roundTrip (1.0f, w3);
    check (std::abs (kept - 0.819f) < 1.0e-6f && w1 && ! w3 && one == 1.0f,
           "calibration synth levels: SynthAmp is saved with the sound (only below 1): kept "
               + juce::String (kept, 4) + ", written " + juce::String ((int) w1) + juce::String ((int) w3));
}

// Calibration, step 10: the noise filter as measured (NF1 to NF12, NG2 to NG5) and the Q of the layer filters,
// which acts only with the type Rez (FT7, FT8, FQ1 to FQ4).
// Stage B, B5a: the own envelope of the synth noise ('FXBPMEnv1' of Stacker).
void testNoiseEnvelope (const juce::File& outDir)
{
    namespace sc = ds::stacker;
    constexpr double sr = 48000.0;
    constexpr int blockSize = 512;

    // Lengths in beats (ERGEBNIS-OFFEN-3): 1/48 .. 16/3, 8, 32/3; at 120 BPM step 4 is 166.7 ms, step 7 1333 ms.
    check (std::abs (sc::noiseEnvelopeBeats (0) - 1.0 / 48.0) < 1.0e-9 && std::abs (sc::noiseEnvelopeBeats (4) - 1.0 / 3.0) < 1.0e-9
               && std::abs (sc::noiseEnvelopeBeats (8) - 16.0 / 3.0) < 1.0e-9 && sc::noiseEnvelopeBeats (9) == 8.0
               && std::abs (sc::noiseEnvelopeBeats (10) - 32.0 / 3.0) < 1.0e-9
               && sc::noiseDivisionStep (0.106f) == 1 && sc::noiseDivisionStep (0.428f) == 4 && sc::noiseDivisionStep (0.527f) == 5
               && sc::noiseDivisionStep (0.75f) == 7 && sc::noiseDivisionStep (1.0f) == 10 && sc::noiseDivisionStep (0.0f) == 0,
           "noise envelope: division steps and lengths in beats as measured");

    // Line (NU2, NU3, NU5): curve 0.25 rises fast, 0.75 slow; three points 1 -> 0.5 -> 0.
    {
        ds::EnvelopeShape up;
        up.numPoints = 2;
        up.level = { 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f };
        up.curve[0] = 0.25f;
        ds::EnvelopeShape slow = up;
        slow.curve[0] = 0.75f;
        ds::EnvelopeShape three;
        three.numPoints = 3;
        three.level = { 1.0f, 0.5f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f };
        three.pos = { 0.0f, 0.5f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f };
        three.curve = { 0.25f, 0.75f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f };
        ds::EnvelopeShape held = up;
        held.level[1] = 0.8f;
        held.level[0] = 0.2f;
        check (std::abs (up.stackerLinearAt (0.25f) - 0.645f) < 0.003f && std::abs (up.stackerLinearAt (0.5f) - 0.882f) < 0.003f
                   && std::abs (slow.stackerLinearAt (0.5f) - 0.119f) < 0.003f && std::abs (slow.stackerLinearAt (0.9f) - 0.665f) < 0.003f
                   && std::abs (three.stackerLinearAt (0.1f) - 0.720f) < 0.003f && std::abs (three.stackerLinearAt (0.75f) - 0.441f) < 0.003f
                   && std::abs (held.stackerLinearAt (2.0f) - 0.8f) < 1.0e-6f,
               "noise envelope: line as measured (NU2, NU3, NU4, NU5 within 0.003), the last level holds");
    }

    // Import: switch, division, points, levels, times and curves.
    const auto folder = outDir.getChildFile ("noise-envelope");
    folder.createDirectory();
    auto import = [&] (const juce::String& name, const juce::String& attributes)
    {
        const auto file = folder.getChildFile (name + ".sk");
        file.replaceWithText ("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<Stacker " + attributes + "/>\n");
        std::vector<ds::ImportNote> notes;
        auto p = std::make_unique<DrumStaplerProcessor>();
        if (! p->importStackerPreset (file, notes))
            return std::unique_ptr<DrumStaplerProcessor>();
        return p;
    };
    const juce::String noiseOnly = "SynthActive=\"0\" SynthNoiseActive=\"1\" SynthNoiseAmp=\"1\" MixerFader4=\"0.76\" ";
    {
        auto p = import ("env on", noiseOnly + "FXBPMEnv1Switch=\"1\" FXBPMEnv1Division=\"0.75\" FXBPMEnv1EndPoint=\"0.2857143\" "
                                               "FXBPMEnv1Level1=\"1\" FXBPMEnv1Time1=\"0.5\" FXBPMEnv1Curve1=\"0.25\" "
                                               "FXBPMEnv1Level2=\"0.5\" FXBPMEnv1Time2=\"1\" FXBPMEnv1Curve2=\"0.75\" FXBPMEnv1Level3=\"0\"");
        auto q = import ("env off", noiseOnly + "FXBPMEnv1Switch=\"0\" FXBPMEnv1Division=\"0.106\"");
        const auto e = p != nullptr ? p->getEnvelopes().noise : ds::NoiseEnvelope();
        const auto f = q != nullptr ? q->getEnvelopes().noise : ds::NoiseEnvelope();
        check (p != nullptr && q != nullptr && e.usesShape() && e.division == 7 && e.shape.numPoints == 3
                   && e.shape.level[1] == 0.5f && e.shape.pos[1] == 0.5f && e.shape.pos[2] == 1.0f && e.shape.curve[0] == 0.25f
                   && e.shape.curve[1] == 0.75f && ! f.usesShape() && f.division == 1,
               "noise envelope import: switch, division step, points, levels, times and curves");

        // State: kept through save and load.
        DrumStaplerProcessor r;
        if (p != nullptr)
        {
            juce::MemoryBlock state;
            p->getStateInformation (state);
            r.setStateInformation (state.getData(), (int) state.getSize());
        }
        const auto g = r.getEnvelopes().noise;
        check (g.usesShape() && g.division == 7 && g.shape.numPoints == 3 && std::abs (g.shape.curve[1] - 0.75f) < 1.0e-6f,
               "noise envelope: kept in the state");
    }

    // Sound: noise alone, filter off. The ratio to the same noise with a flat envelope is the envelope.
    auto render = [&] (bool on, float last, int division, double bpm)
    {
        auto p = std::make_unique<DrumStaplerProcessor>();
        p->setPlayConfigDetails (0, 2, sr, blockSize);
        for (const int ch : { 0, 1, 2 })
            setParam (*p, channelId (ch, ids::mute), 1.0f);
        setParam (*p, ids::synOn, 1.0f);
        setParam (*p, ids::synOsc, 0.0f);
        setParam (*p, ids::synClick, 0.0f);
        setParam (*p, ids::synNoise, 1.0f);
        setParam (*p, ids::synNoiseMode, 0.0f);
        ds::EnvelopeSet envs;
        auto& amp = envs.amp[3];
        amp.mode = ds::EnvelopeMode::shape;
        amp.lengthMs = 3000.0f;
        amp.shape.numPoints = 3;
        amp.shape.level = { 1.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f };
        amp.shape.pos   = { 0.0f, 0.95f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f };
        envs.noise.mode = on ? ds::EnvelopeMode::shape : ds::EnvelopeMode::off;
        envs.noise.division = division;
        envs.noise.shape.numPoints = 2;
        envs.noise.shape.level = { 1.0f, last, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f };
        envs.noise.shape.pos   = { 0.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f };
        p->setEnvelopes (envs);
        p->setTestSeed (41);
        p->setTestBpm (bpm);
        p->prepareToPlay (sr, blockSize);
        return renderNotes (*p, sr, blockSize, 3.5, { 0.0 }, 127);
    };
    auto rms = [&] (const juce::AudioBuffer<float>& b, double from, double to)
    {
        double e = 0.0;
        const int a = (int) (from * sr), z = (int) (to * sr);
        for (int i = a; i < z; ++i)
            e += (double) b.getSample (0, i) * b.getSample (0, i);
        return std::sqrt (e / juce::jmax (1, z - a));
    };
    const auto flat = render (false, 0.0f, 4, 120.0);
    const auto line = render (true, 0.0f, 4, 120.0);          // 1 -> 0 in 166.7 ms
    const auto slow = render (true, 0.0f, 4, 60.0);           // 333.3 ms at 60 BPM
    const auto hold = render (true, 0.5f, 4, 120.0);          // 1 -> 0.5, then 0.5 until the amp envelope ends
    const double r25 = rms (line, 0.040, 0.044) / rms (flat, 0.040, 0.044);    // about 0.75
    const double after = rms (line, 0.170, 0.5);
    const double r60 = rms (slow, 0.164, 0.170) / rms (flat, 0.164, 0.170);    // about 0.5
    const double held = rms (hold, 1.0, 2.0) / rms (flat, 1.0, 2.0);
    const double heldEnd = rms (hold, 3.0, 3.4);
    check (std::abs (r25 - 0.75) < 0.02 && after < 1.0e-9 && std::abs (r60 - 0.5) < 0.02 && std::abs (held - 0.5) < 0.01 && heldEnd < 1.0e-9,
           "noise envelope: 1 -> 0 over 1/8T is " + juce::String (r25, 3) + " at a quarter, silent after it; at 60 BPM twice as long ("
               + juce::String (r60, 3) + " at the middle); a last level 0.5 holds (" + juce::String (held, 3) + ") until the amp envelope ends");
}

void testCalibrationNoiseFilter (const juce::File& outDir)
{
    namespace sc = ds::stacker;
    constexpr double sr = 48000.0;
    constexpr int blockSize = 512;

    bool formulaOk = true;
    for (const auto& [x, want] : std::vector<std::pair<float, double>> { { 0.0f, 20.0 }, { 0.1f, 64.90 }, { 0.25f, 210.164 }, { 0.5f, 1062.42 },
                                                                         { 0.603f, 2000.62 }, { 0.804f, 6763.29 }, { 1.0f, 22000.0 } })
        formulaOk = formulaOk && std::abs (sc::noiseFilterHz (x) - want) <= want * 0.0005;
    formulaOk = formulaOk && sc::filterSlopeIsRez (1.0f) && ! sc::filterSlopeIsRez (0.0f) && ! sc::filterSlopeIsRez (1.0f / 3.0f)
                && ! sc::filterSlopeIsRez (2.0f / 3.0f) && sc::filterSlopeIsRez (0.9f);
    check (formulaOk, "calibration noise filter: frequency 20 + 21980 S(x, 6) Hz (0.5 = " + juce::String (sc::noiseFilterHz (0.5f), 2)
                          + " Hz) and the Q only with the type Rez");

    // Band pass against the low pass at 16 kHz: the Q is 0.7071 (Stacker); before it was 0.9. Power of a
    // band pass with peak gain Q grows with Q, so it is 10 log10 (0.7071 / 0.9) = -1.05 dB below the old one
    // (-8.24 dB); measured here -9.29 dB.
    auto level = [&] (int mode, float tone)
    {
        auto p = std::make_unique<DrumStaplerProcessor>();
        p->setPlayConfigDetails (0, 2, sr, blockSize);
        for (const int ch : { 0, 1, 2 })
            setParam (*p, channelId (ch, ids::mute), 1.0f);
        setParam (*p, ids::synOn, 1.0f);
        setParam (*p, ids::synOsc, 0.0f);
        setParam (*p, ids::synClick, 0.0f);
        setParam (*p, ids::synNoise, 1.0f);
        setParam (*p, ids::synNoiseMode, (float) mode);
        setParam (*p, ids::synNoiseTone, tone);
        setParam (*p, ids::synDrive, 0.0f);
        EnvelopeSet envs;
        auto& amp = envs.amp[3];
        amp.mode = EnvelopeMode::shape;
        amp.lengthMs = 3000.0f;
        amp.shape.numPoints = 3;
        amp.shape.level = { 1.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f };
        amp.shape.pos   = { 0.0f, 0.95f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f };
        amp.shape.curve = { 0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f };
        p->setEnvelopes (envs);
        p->setTestSeed (31);
        p->prepareToPlay (sr, blockSize);
        const auto out = renderNotes (*p, sr, blockSize, 2.6, { 0.0 }, 127);
        double e = 0.0;
        const int a = (int) (0.1 * sr), b = (int) (2.5 * sr);
        for (int i = a; i < b; ++i)
            e += (double) out.getSample (0, i) * out.getSample (0, i);
        return 10.0 * std::log10 (e / (b - a) + 1.0e-30);
    };
    const double on = level (2, 2000.0f) - level (1, 16000.0f);
    check (std::abs (on + 9.287) < 0.05,
           "calibration noise filter: the band pass is " + juce::String (on, 3)
               + " dB against the low pass at 16 kHz (Q 0.7071; 1.05 dB below the old Q 0.9)");

    // Import: noise frequency over the full range of Stacker (20 Hz to 22 kHz), and the Q of the layer filters.
    const auto folder = outDir.getChildFile ("calibration");
    folder.createDirectory();
    auto import = [&] (const juce::String& name, const juce::String& attributes, std::vector<ds::ImportNote>& notes)
    {
        const auto file = folder.getChildFile (name + ".sk");
        file.replaceWithText ("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<Stacker " + attributes + "/>\n");
        auto p = std::make_unique<DrumStaplerProcessor>();
        if (! p->importStackerPreset (file, notes))
            return std::unique_ptr<DrumStaplerProcessor>();
        return p;
    };
    auto value = [] (DrumStaplerProcessor& p, const juce::String& id) { return p.apvts.getRawParameterValue (id)->load(); };
    auto limitNote = [] (const std::vector<ds::ImportNote>& notes)
    {
        for (const auto& n : notes)
            if (n.text.contains ("noise filter frequency is limited"))
                return true;
        return false;
    };
    auto noise = [] (const juce::String& freq, const juce::String& mode)
    {
        return "SynthNoiseActive=\"1\" SynthNoiseAmp=\"1\" SynthNoiseFilterMode=\"" + mode + "\" SynthNoiseFilterFreq=\"" + freq + "\" ";
    };
    std::vector<ds::ImportNote> n1, n2, n3, n4;
    auto p1 = import ("Noise 0603", noise ("0.603", "0.3333333"), n1);
    auto p2 = import ("Noise 01", noise ("0.1", "0.3333333"), n2);
    auto p3 = import ("Noise 01 off", noise ("0.1", "0"), n3);
    std::vector<ds::ImportNote> n0, n9;
    auto p0 = import ("Noise 0", noise ("0", "0.3333333"), n0);
    auto p9 = import ("Noise 1", noise ("1", "0.3333333"), n9);
    check (p1 != nullptr && p2 != nullptr && p3 != nullptr && p0 != nullptr && p9 != nullptr
               && std::abs (value (*p1, ids::synNoiseTone) - 2000.62f) < 1.0f && ! limitNote (n1)
               && std::abs (value (*p2, ids::synNoiseTone) - sc::noiseFilterHz (0.1f)) < 0.1f && ! limitNote (n2) && ! limitNote (n3)
               && std::abs (value (*p0, ids::synNoiseTone) - 20.0f) < 0.1f && std::abs (value (*p9, ids::synNoiseTone) - 22000.0f) < 1.0f
               && ! limitNote (n0) && ! limitNote (n9) && value (*p3, ids::synNoiseMode) == 0.0f,
           "calibration noise filter: import 0.603 = " + juce::String (p1 != nullptr ? value (*p1, ids::synNoiseTone) : 0.0f, 1)
               + " Hz, 0.1 = " + juce::String (p2 != nullptr ? value (*p2, ids::synNoiseTone) : 0.0f, 1)
               + " Hz, 0 and 1 = 20 Hz and 22 kHz, without a note; filter off is Off");

    const juce::String layer = "SampleLayerPath1=\"C:\\Nowhere\\Kick 01.wav\" MixerFader1=\"0.76\" FilterBandSwitch1=\"1\" "
                               "FilterBandLoQ1=\"0.5\" FilterBandHiQ1=\"0.75\" ";
    auto p5 = import ("Slope Rez", layer + "FilterBandSlope1=\"1\"", n4);
    auto p6 = import ("Slope 12", layer + "FilterBandSlope1=\"0\"", n4);
    auto p7 = import ("Slope 48", layer + "FilterBandSlope1=\"0.6666667\"", n4);
    const float q0 = sc::filterResonanceQ (0.0f);
    check (p5 != nullptr && p6 != nullptr && p7 != nullptr
               && std::abs (value (*p5, channelId (0, ids::lowRes)) - sc::filterResonanceQ (0.5f)) < 0.01f
               && std::abs (value (*p5, channelId (0, ids::highRes)) - std::min (sc::filterResonanceQ (0.75f), 10.0f)) < 0.01f
               && std::abs (value (*p6, channelId (0, ids::lowRes)) - q0) < 0.01f && std::abs (value (*p6, channelId (0, ids::highRes)) - q0) < 0.01f
               && std::abs (value (*p7, channelId (0, ids::lowRes)) - q0) < 0.01f && std::abs (value (*p7, channelId (0, ids::highRes)) - q0) < 0.01f,
           "calibration noise filter: the Q of the layer filters is imported only with the type Rez");
}

void testCalibrationEnvelopes (const juce::File& outDir, const juce::File& stackerFolder, const juce::String& samplePath)
{
    namespace sc = ds::stacker;
    using Mode = EnvelopeMode;
    constexpr double sr = 48000.0;
    constexpr int blockSize = 512;

    //--- Formulas
    {
        juce::StringArray wrong;
        auto expect = [&] (const juce::String& what, double got, double want, double tolerance)
        {
            if (! (std::abs (got - want) <= tolerance))
                wrong.add (what + " = " + juce::String (got, 5) + " instead of " + juce::String (want, 5));
        };
        expect ("warp (0.5, 0.5)", sc::envelopeWarp (0.5f, 0.5f), 0.2689, 0.0001);
        expect ("warp (0.7, 0.5)", sc::envelopeWarp (0.7f, 0.5f), 0.4782, 0.0001);
        expect ("warp (0.5, 1)", sc::envelopeWarp (0.5f, 1.0f), 0.1192, 0.0001);
        expect ("warp (0.37, 0)", sc::envelopeWarp (0.37f, 0.0f), 0.37, 1.0e-6);
        expect ("warp (1, 0.5)", sc::envelopeWarp (1.0f, 0.5f), 1.0, 1.0e-6);
        for (const auto& [x, want] : std::vector<std::pair<float, double>> { { 0.0f, -36 }, { 0.25f, -18 }, { 0.443f, -4 }, { 0.5f, 0 }, { 0.6f, 7 }, { 1.0f, 36 } })
            expect ("sample pitch (" + juce::String (x) + ")", sc::samplePitchEnvSemitones (x), want, 1.0e-6);
        auto synthHz = [] (float level, int tune) { return sc::synthBaseHz * std::exp2 ((sc::synthPitchEnvSemitones (level, tune) + (float) tune) / 12.0f); };
        for (const auto& [x, want] : std::vector<std::pair<float, double>> { { 0.08f, 34 }, { 0.15f, 55 }, { 0.17515957f, 65 }, { 0.405f, 311 }, { 0.45f, 440 }, { 0.5f, 622 } })
            expect ("synth pitch (" + juce::String (x, 8) + ", tune 0)", synthHz (x, 0), want, 0.01);
        expect ("synth pitch (0.45, tune -24)", synthHz (0.45f, -24), 110, 0.01);
        expect ("synth pitch (0.17515957, tune -24)", synthHz (0.17515957f, -24), 16, 0.01);
        for (const auto& [x, want] : std::vector<std::pair<float, double>> { { 0.0f, 0.0 }, { 0.02f, 0.000382 }, { 0.2f, 0.016028 }, { 0.5f, 0.239669 },
                                                                            { 0.75f, 0.674289 }, { 0.95f, 0.954428 }, { 1.0f, 1.0 } })
            expect ("amp gain (" + juce::String (x) + ")", sc::ampEnvGain (x), want, 2.0e-6);
        const double between = sc::ampEnvGain (0.45f), y = 0.999 * between + 0.001;
        expect ("amp gain (0.45) is log y between 0.4 and 0.5", y, std::sqrt ((0.999 * 0.120295 + 0.001) * (0.999 * 0.239669 + 0.001)), 1.0e-6);

        EnvelopeShape amp;
        amp.numPoints = 2;
        amp.level = { 1.0f, 1.0f };     // the last point counts as 0
        amp.pos = { 0.0f, 1.0f };
        for (const auto& [u, db] : std::vector<std::pair<float, double>> { { 0.2f, -12.03 }, { 0.5f, -30.27 }, { 0.8f, -50.50 } })
            expect ("amp to the end at " + juce::String (u), 20.0 * std::log10 (amp.stackerGainAt (u)), db, 0.05);

        EnvelopeShape speed;
        speed.numPoints = 2;
        speed.level = { 0.0f, 12.0f };
        speed.pos = { 0.0f, 1.0f };
        expect ("sample speed half way from 0 to +12", speed.stackerSpeedAt (0.5f), 1.5, 1.0e-6);
        expect ("synth semitones half way from 0 to +12", speed.stackerSemitonesAt (0.5f), 6.0, 1.0e-5);
        speed.curve = { 0.25f, 0.5f };     // k = 16 (0.25 - 0.5) = -4: S (0.5, -4) = 0.880797
        expect ("synth semitones half way with curve 0.25", speed.stackerSemitonesAt (0.5f), 12.0 * 0.880797, 1.0e-4);
        expect ("sample speed half way with curve 0.25", speed.stackerSpeedAt (0.5f), 1.0 + 0.880797, 1.0e-5);
        check (wrong.isEmpty(), "calibration envelopes: warp, pitch, amp table and curves give the values of the work order"
                                    + (wrong.isEmpty() ? juce::String() : ": " + wrong.joinIntoString ("; ")));
    }

    //--- No invalid values: curves 0, 0.5 and 1 (also next to them), level 0, points at the same position
    {
        bool ok = true;
        for (const float c : { 0.0f, 0.0001f, 0.4999f, 0.5f, 0.5001f, 0.9999f, 1.0f })
            for (const float levelB : { 0.0f, 0.3f, 1.0f })
            {
                EnvelopeShape e;
                e.numPoints = 4;
                e.level = { 0.0f, levelB, 0.0f, 1.0f };
                e.pos = { 0.0f, 0.5f, 0.5f, 0.5f };
                e.curve = { c, c, c, c };
                e.sanitise();
                for (int i = 0; i <= 200; ++i)
                {
                    const float phase = (float) i / 200.0f;
                    const float g = e.stackerGainAt (phase);
                    const double v = e.stackerSpeedAt (phase);
                    const float st = e.stackerSemitonesAt (phase);
                    ok = ok && std::isfinite (g) && g >= 0.0f && g <= 1.0f && std::isfinite (v) && v > 0.0 && std::isfinite (st);
                }
            }
        for (const float skew : { 0.0f, 1.0f })
            for (const float t : { 0.0f, 0.5f, 1.0f })
                ok = ok && std::isfinite (sc::envelopeWarp (t, skew)) && sc::envelopeWarp (t, skew) >= 0.0f && sc::envelopeWarp (t, skew) <= 1.0f;
        check (ok, "calibration envelopes: no invalid values for curve 0, 0.5, 1, warp 0 and 4, level 0 and points at the same position");
    }

    //--- The voice plays the curves: sample layer with a constant and with a rising sample
    {
        auto data = std::make_shared<SampleData>();
        data->sampleRate = sr;
        data->buffer.setSize (1, (int) sr * 2);
        for (int i = 0; i < data->buffer.getNumSamples(); ++i)
            data->buffer.setSample (0, i, 1.0f);
        auto ramp = std::make_shared<SampleData>();
        ramp->sampleRate = sr;
        ramp->buffer.setSize (1, (int) sr * 2);
        for (int i = 0; i < ramp->buffer.getNumSamples(); ++i)
            ramp->buffer.setSample (0, i, (float) i * 1.0e-5f);

        auto play = [&] (const SampleDataPtr& d, const LayerEnvelope& ampEnv, const LayerEnvelope& pitchEnv)
        {
            DrumVoice v;
            v.prepare (sr, blockSize);
            VoiceSetup setup;
            auto& L = setup.layers[0];
            L.active = true;
            L.data = d;
            L.gainL = L.gainR = 1.0f;
            L.ampEnv = ampEnv;
            L.pitchEnv = pitchEnv;
            v.start (60, setup, 1);
            juce::AudioBuffer<float> out (2, (int) sr), sends (4, (int) sr);
            out.clear();
            float peaks[numChannels] {};
            for (int pos = 0; pos < out.getNumSamples(); pos += blockSize)
                v.render (out, sends, pos, juce::jmin (blockSize, out.getNumSamples() - pos), peaks);
            return out;
        };
        LayerEnvelope amp;
        amp.mode = Mode::shape;
        amp.lengthMs = 1000.0f;
        amp.shape.numPoints = 2;
        amp.shape.level = { 1.0f, 1.0f };
        amp.shape.pos = { 0.0f, 1.0f };
        LayerEnvelope off;
        off.mode = Mode::off;

        const auto a = play (data, amp, off);
        auto db = [&] (double t) { return 20.0 * std::log10 (a.getSample (0, (int) (t * sr))); };
        check (std::abs (db (0.2) + 12.03) < 0.05 && std::abs (db (0.5) + 30.27) < 0.05 && std::abs (db (0.8) + 50.50) < 0.05,
               "calibration envelopes: the sample layer plays the amp curve (" + juce::String (db (0.2), 2) + ", " + juce::String (db (0.5), 2)
                   + ", " + juce::String (db (0.8), 2) + " dB)");

        // Last point before the end: silent after it.
        auto early = amp;
        early.shape.numPoints = 3;
        early.shape.level = { 1.0f, 0.5f, 1.0f };
        early.shape.pos = { 0.0f, 0.25f, 0.5f };
        const auto e = play (data, early, off);
        float after = 0.0f;
        for (int i = (int) (0.5 * sr); i < (int) sr; ++i)
            after = juce::jmax (after, std::abs (e.getSample (0, i)));
        check (after == 0.0f && e.getSample (0, (int) (0.4 * sr)) > 0.0f, "calibration envelopes: after a last point before the end the layer is silent");

        // Pitch: from 0 to +12 semitones, straight line: speed 1.5 half way.
        LayerEnvelope pitch;
        pitch.mode = Mode::shape;
        pitch.lengthMs = 1000.0f;
        pitch.shape.numPoints = 2;
        pitch.shape.level = { 0.0f, 12.0f };
        pitch.shape.pos = { 0.0f, 1.0f };
        LayerEnvelope ampOff;
        ampOff.mode = Mode::off;
        const auto r = play (ramp, ampOff, pitch);
        const int mid = (int) (0.5 * sr);
        const double step = (r.getSample (0, mid + 1) - r.getSample (0, mid)) / 1.0e-5;
        check (std::abs (step - 1.5) < 0.01,
               "calibration envelopes: the sample pitch is straight in speed (" + juce::String (step, 3) + " half way, not sqrt 2)");
    }

    //--- Import
    DrumStaplerProcessor p;
    p.setPlayConfigDetails (0, 2, sr, blockSize);
    p.prepareToPlay (sr, blockSize);
    p.setStackerFolder (stackerFolder);
    const auto file = outDir.getChildFile ("Test Envelopes.sk");
    using Attributes = std::vector<std::pair<juce::String, juce::String>>;
    auto load = [&] (const Attributes& changes)
    {
        juce::XmlElement xml ("Stacker");
        for (const auto& [name, value] : changes)
            xml.setAttribute (name, value);
        return xml.writeTo (file) && p.loadPresetFile (file);
    };
    // A render starts without the voices and effect tails of the one before.
    auto render = [&] (double seconds)
    {
        p.releaseResources();
        p.prepareToPlay (sr, blockSize);
        return renderNotes (p, sr, blockSize, seconds, { 0.0 });
    };
    auto state = [] (DrumStaplerProcessor& q)
    {
        juce::MemoryBlock b;
        q.getStateInformation (b);
        return b;
    };

    // Synth with a constant pitch (one point) and a long amp envelope with one point.
    auto synth = [] (const juce::String& level, const juce::String& transpose)
    {
        return Attributes { { "SynthActive", "1" }, { "SynthWaveform", "0.5" }, { "SynthTranspose", transpose },
                            { "PitchEnv4EndPoint", "0" }, { "PitchEnv4Level1", level }, { "PitchEnv4Switch", "1" },
                            { "AmpEnv4EndPoint", "0" }, { "AmpEnv4Level1", "1" }, { "AmpEnv4Time", "1" }, { "AmpEnv4Switch", "1" } };
    };
    auto frequency = [&] (const juce::AudioBuffer<float>& b)
    {
        int crossings = 0;
        const int from = (int) (0.5 * sr), to = (int) (2.5 * sr);
        int first = -1, lastCrossing = -1;
        for (int i = from; i < to; ++i)
            if (b.getSample (0, i - 1) < 0.0f && b.getSample (0, i) >= 0.0f)
            {
                if (first < 0) first = i;
                lastCrossing = i;
                ++crossings;
            }
        return crossings > 1 ? (double) (crossings - 1) * sr / (double) (lastCrossing - first) : 0.0;
    };
    {
        const bool ok1 = load (synth ("0.17515957", "0.5"));
        const double f65 = frequency (render (3.0));
        const bool ok2 = load (synth ("0.17515957", "0"));
        const double f16 = frequency (render (3.0));
        const bool ok3 = load (synth ("0.45", "0"));
        const double f110 = frequency (render (3.0));
        check (ok1 && ok2 && ok3 && std::abs (f65 - 65.0) < 0.1 && std::abs (f16 - 16.0) < 0.1 && std::abs (f110 - 110.0) < 0.1,
               "calibration envelopes: the synth plays 65 Hz (tune 0), 16 Hz and 110 Hz (tune -24): " + juce::String (f65, 2) + ", "
                   + juce::String (f16, 2) + ", " + juce::String (f110, 2) + " Hz");
        const auto notes = p.getLastImportNotes().joinIntoString (" | ");
        check (notes.contains ("Synth: amp envelope with one point is approximated"),
               "calibration envelopes: an amp envelope with one point gives a note");
    }

    // The switches of the synth envelopes have no effect.
    {
        auto on = synth ("0.3", "0.5");
        on.push_back ({ "PitchEnv4EndPoint", "0.2857" });   // replaces the one point by three points
        on.push_back ({ "PitchEnv4Level3", "0.1" });
        on.push_back ({ "AmpEnv4EndPoint", "0.2857" });
        on.push_back ({ "AmpEnv4Time", "0.3" });
        auto off = on;
        for (auto& [name, value] : off)
            if (name == "PitchEnv4Switch" || name == "AmpEnv4Switch")
                value = "0";
        load (on);
        const auto a = render (1.0);
        load (off);
        const auto b = render (1.0);
        bool same = analyse (a).peak > 0.01f;
        for (int i = 0; i < a.getNumSamples() && same; ++i)
            same = a.getSample (0, i) == b.getSample (0, i);
        check (same, "calibration envelopes: the synth sounds the same with its envelope switches on and off");
    }

    // The last level of an amp envelope does not matter.
    {
        Attributes base { { "SampleLayerPath2", samplePath }, { "AmpEnv2Switch", "1" }, { "AmpEnv2EndPoint", "0.2857" },
                          { "AmpEnv2Level2", "0.6" }, { "AmpEnv2Time1", "0.3" }, { "AmpEnv2Time2", "0.6" } };
        auto withLast = [base] (const juce::String& level) { auto a = base; a.push_back ({ "AmpEnv2Level3", level }); return a; };
        load (withLast ("1"));
        const auto a = render (1.0);
        load (withLast ("0"));
        const auto b = render (1.0);
        bool same = analyse (a).peak > 0.001f;
        for (int i = 0; i < a.getNumSamples() && same; ++i)
            same = a.getSample (0, i) == b.getSample (0, i);
        check (same, "calibration envelopes: the last level 1 or 0 of an amp envelope gives the same sound");
        const auto envs = p.getEnvelopes();
        check (std::abs (envs.amp[1].shape.pos[1] - sc::envelopeWarp (0.3f, 0.5f)) < 1.0e-6f
                   && std::abs (envs.amp[1].shape.pos[2] - sc::envelopeWarp (0.6f, 0.5f)) < 1.0e-6f
                   && std::abs (envs.amp[1].shape.level[1] - sc::ampEnvGain (0.6f)) < 1.0e-6f && envs.amp[1].shape.level[2] == 0.0f,
               "calibration envelopes: the import warps the positions (missing Skew = 0.5) and converts the levels");
    }

    // State: SynthAmp is kept by save and load, a failed import changes nothing, and an older state
    // after an import keeps nothing of the import. The old switch 'stackerCurves' is no longer stored.
    {
        auto xmlOf = [] (const juce::MemoryBlock& b)
        {
            const auto xml = juce::AudioProcessor::getXmlFromBinary (b.getData(), (int) b.getSize());
            return xml != nullptr ? xml->toString() : juce::String();
        };
        DrumStaplerProcessor fresh;
        const auto freshXml = xmlOf (state (fresh));
        check (freshXml.isNotEmpty() && ! freshXml.contains ("stackerCurves") && ! freshXml.contains ("stackerSynthAmp"),
               "calibration envelopes: a new sound stores neither the old switch nor SynthAmp");

        load ({ { "SampleLayerPath2", samplePath }, { "AmpEnv2Switch", "1" }, { "SynthActive", "1" }, { "SynthAmp", "0.5" } });
        const auto imported = state (p);
        const bool importedAmp = p.getEnvelopes().stackerSynthAmp == 0.5f && ! xmlOf (imported).contains ("stackerCurves");

        DrumStaplerProcessor copy;
        copy.setStateInformation (imported.getData(), (int) imported.getSize());
        const bool kept = copy.getEnvelopes().stackerSynthAmp == 0.5f;

        const auto bad = outDir.getChildFile ("Test Broken.sk");
        bad.replaceWithText ("not a preset");
        const bool failed = ! p.loadPresetFile (bad);
        const bool unchanged = state (p) == imported;

        // An older state (with the old switch on) after an import: SynthAmp goes back to 1.
        DrumStaplerProcessor old;
        old.setPlayConfigDetails (0, 2, sr, blockSize);
        old.prepareToPlay (sr, blockSize);
        old.setStackerFolder (stackerFolder);
        auto set = old.getEnvelopes();
        set.amp[3].mode = Mode::shape;
        set.amp[3].shape.numPoints = 3;
        set.amp[3].shape.level = { 1.0f, 0.4f, 0.2f };
        set.amp[3].shape.pos = { 0.0f, 0.3f, 0.7f };
        set.amp[3].shape.curve = { 0.2f, 0.8f, 0.5f };
        set.pitch[3].mode = Mode::shape;
        set.pitch[3].shape.level = { 24.0f, 0.0f };
        set.pitch[3].shape.curve = { 0.3f, 0.5f };
        old.setEnvelopes (set);
        setParam (old, ids::synOn, 1.0f);
        juce::MemoryBlock oldState;
        {
            auto xml = juce::AudioProcessor::getXmlFromBinary (state (old).getData(), (int) state (old).getSize());
            if (xml != nullptr)
                if (auto* envTree = xml->getChildByName ("Envelopes"))
                    envTree->setAttribute ("stackerCurves", 1);
            if (xml != nullptr)
                juce::AudioProcessor::copyXmlToBinary (*xml, oldState);
        }
        const bool oldHasSwitch = xmlOf (oldState).contains ("stackerCurves");
        p.releaseResources();
        p.prepareToPlay (sr, blockSize);
        p.setStateInformation (oldState.getData(), (int) oldState.getSize());
        const auto after = renderNotes (p, sr, blockSize, 1.0, { 0.0 });

        // The same history with an import without SynthAmp. JUCE leaves tiny float residues in parameters
        // that a state changes, so the comparison is with the same import, not with a new processor.
        DrumStaplerProcessor twin;
        twin.setPlayConfigDetails (0, 2, sr, blockSize);
        twin.prepareToPlay (sr, blockSize);
        twin.setStackerFolder (stackerFolder);
        juce::XmlElement twinXml ("Stacker");
        twinXml.setAttribute ("SampleLayerPath2", samplePath);
        twinXml.setAttribute ("AmpEnv2Switch", "1");
        twinXml.setAttribute ("SynthActive", "1");
        twinXml.writeTo (file);
        twin.loadPresetFile (file);
        twin.setStateInformation (oldState.getData(), (int) oldState.getSize());
        const auto twinOut = renderNotes (twin, sr, blockSize, 1.0, { 0.0 });

        bool same = analyse (after).peak > 0.01f && state (twin) == state (p) && p.getEnvelopes().stackerSynthAmp == 1.0f;
        for (int i = 0; i < after.getNumSamples() && same; ++i)
            for (int ch = 0; ch < 2; ++ch)
                same = same && twinOut.getSample (ch, i) == after.getSample (ch, i);

        check (importedAmp && kept && failed && unchanged && oldHasSwitch && same,
               "calibration envelopes: SynthAmp kept by a state, unchanged by a failed import; an older state after an import loads "
               "with the old switch and keeps nothing of the import");
    }

    //--- Editor: a point at +100 semitones stays; the range grows only above 48
    {
        auto set = p.getEnvelopes();
        set.pitch[3].mode = Mode::shape;
        set.pitch[3].shape.numPoints = 2;
        set.pitch[3].shape.level = { 100.0f, -18.0f };
        set.pitch[3].shape.pos = { 0.0f, 1.0f };
        p.setEnvelopes (set);
        const auto before = state (p);
        float range = 0.0f;
        {
            ds::ui::EnvelopePage page (p);
            page.setBounds (0, 0, 740, 200);
            page.select (3, true);
            page.refresh();
            range = page.getGraph().getLevelMax();
        }
        ds::ui::EnvelopeGraph small;
        LayerEnvelope e;
        e.mode = Mode::shape;
        e.shape.level = { 30.0f, 0.0f };
        small.setEnvelope (e, true, juce::Colours::white);
        LayerEnvelope sampleEnvelope = set.pitch[3];
        sampleEnvelope.shape.level = { 0.0f, 12.0f };
        sampleEnvelope.shape.curve = { 0.5f, 0.5f };
        ds::ui::EnvelopeGraph line;
        line.setEnvelope (sampleEnvelope, true, juce::Colours::white, false);
        check (state (p) == before && range >= 100.0f && small.getLevelMax() == 48.0f
                   && std::abs (line.lineValueAt (0.5f) - 12.0f * std::log2 (1.5f)) < 1.0e-4f,
               "calibration envelopes: the editor keeps a point at +100 semitones (range " + juce::String (range, 0)
                   + "), keeps +/-48 below it, and draws the sample pitch as it sounds");
    }
}

// Renders Stacker presets as the recordings of the original in stacker-messung/ (R1 to R7): 48 kHz, 120 BPM,
// note 60 with velocity 127 at 1.0 s and its note-off at 1.1 s (EINZEL), 10 s in all.
// Usage: DrumStaplerTest --render-reference <stacker folder> <output folder> [--midi=<file.mid>] <preset>...
// '--midi=' takes the notes of a MIDI file (seconds as at 120 BPM) for the presets after it; '--midi=' alone goes back.
// Writes <preset name>.wav (32-bit float) and prints the sample files that the import loaded.
// Renders a list of jobs for the comparison with recordings of the original. One job per line, separated by tabs:
// name, settings file (.sk or preset), sample rate, host tempo, seconds, output WAV, MIDI events. An event is
// "position:status:data1:data2" with the position in samples from the start of the output; events are comma separated.
// Each job gets a new processor; the output is 32-bit float stereo.
int renderJobs (const juce::File& stackerFolder, const juce::File& jobFile)
{
    constexpr int blockSize = 512;
    juce::StringArray lines;
    lines.addLines (jobFile.loadFileAsString());
    lines.removeEmptyStrings();
    int failed = 0, done = 0;
    for (const auto& line : lines)
    {
        juce::StringArray f;
        f.addTokens (line, "\t", "");
        if (f.size() < 7)
        {
            std::cerr << "job: wrong line: " << line << std::endl;
            ++failed;
            continue;
        }
        const auto name = f[0];
        const juce::File settings (f[1]);
        const double sr = f[2].getDoubleValue(), bpm = f[3].getDoubleValue(), seconds = f[4].getDoubleValue();
        const juce::File outFile (f[5]);
        struct Event { int pos; juce::MidiMessage msg; };
        std::vector<Event> events;
        for (const auto& e : juce::StringArray::fromTokens (f[6], ",", ""))
        {
            const auto v = juce::StringArray::fromTokens (e, ":", "");
            if (v.size() == 4)
                events.push_back ({ v[0].getIntValue(), juce::MidiMessage (v[1].getIntValue(), v[2].getIntValue(), v[3].getIntValue()) });
        }

        auto p = std::make_unique<DrumStaplerProcessor>();
        p->setPlayConfigDetails (0, 2, sr, blockSize);
        p->prepareToPlay (sr, blockSize);
        if (p->getStackerFolder() != stackerFolder)
            p->setStackerFolder (stackerFolder);
        if (! p->loadPresetFile (settings))
        {
            std::cerr << "job: not loaded: " << name << std::endl;
            ++failed;
            continue;
        }
        // Wait until the room uses its impulse (see renderPresets).
        if (p->getImpulseFile().existsAsFile() && p->apvts.getRawParameterValue (ids::pRoomMix)->load() > 0.001f)
            for (int i = 0; i < 200 && p->getTestImpulseSize() <= 1; ++i)
            {
                juce::Thread::sleep (10);
                renderNotes (*p, sr, blockSize, (double) blockSize / sr, {});
            }
        for (int i = 0; i < 10; ++i)
            renderNotes (*p, sr, blockSize, (double) blockSize / sr, {});   // the impulse fade, and silence before the start
        p->setTestBpm (bpm);
        p->setTestSeed (12345);

        const int total = (int) std::lround (seconds * sr);
        juce::AudioBuffer<float> out (2, total), block (2, blockSize);
        for (int pos = 0; pos < total; pos += blockSize)
        {
            const int n = juce::jmin (blockSize, total - pos);
            block.setSize (2, n, false, false, true);
            juce::MidiBuffer midi;
            for (const auto& e : events)
                if (e.pos >= pos && e.pos < pos + n)
                    midi.addEvent (e.msg, e.pos - pos);
            p->processBlock (block, midi);
            for (int ch = 0; ch < 2; ++ch)
                out.copyFrom (ch, pos, block, ch, 0, n);
        }
        outFile.deleteFile();
        std::unique_ptr<juce::OutputStream> stream (outFile.createOutputStream());
        juce::WavAudioFormat wav;
        const auto options = juce::AudioFormatWriterOptions{}.withSampleRate (sr).withNumChannels (2).withBitsPerSample (32)
                                 .withSampleFormat (juce::AudioFormatWriterOptions::SampleFormat::floatingPoint);
        std::unique_ptr<juce::AudioFormatWriter> writer;
        if (stream != nullptr)
            writer = wav.createWriterFor (stream, options);
        if (writer == nullptr || ! writer->writeFromAudioSampleBuffer (out, 0, out.getNumSamples()))
        {
            std::cerr << "job: not written: " << name << std::endl;
            ++failed;
            continue;
        }
        if (++done % 100 == 0)
            std::cout << done << " rendered" << std::endl;
    }
    std::cout << done << " rendered, " << failed << " failed" << std::endl;
    return failed == 0 ? 0 : 1;
}

// Renders each factory preset to "<name>.wav" in outDir: one hit at velocity 110, automatic length.
int renderFactoryPresets (const juce::File& outDir)
{
    outDir.createDirectory();
    int failures = 0;
    for (const auto& name : DrumStaplerProcessor::getFactoryPresetNames())
    {
        DrumStaplerProcessor p;
        if (! p.loadFactoryPreset (name))
        {
            std::cout << "not loaded: " << name << std::endl;
            ++failures;
            continue;
        }
        juce::MemoryBlock state;
        p.getStateInformation (state);
        const auto hit = DrumStaplerProcessor::renderHitOffline (state, 48000.0, std::nullopt, 110);
        if (! DrumStaplerProcessor::writeWavFile (hit, 48000.0, outDir.getChildFile (name + ".wav")))
            ++failures;
    }
    return failures == 0 ? 0 : 1;
}

int renderReference (const juce::File& stackerFolder, const juce::File& outDir, const juce::StringArray& presets)
{
    const double sr = 48000.0;
    const int blockSize = 512;
    outDir.createDirectory();
    int failed = 0;
    std::vector<NoteEvent> events { { 1.0, 60, 127 }, { 1.1, 60, 0 } };
    const auto standardEvents = events;
    for (const auto& entry : presets)
    {
        if (entry.startsWith ("--midi="))
        {
            const auto path = entry.fromFirstOccurrenceOf ("=", false, false);
            events = standardEvents;
            if (path.isNotEmpty())
            {
                juce::MidiFile midiFile;
                juce::FileInputStream in { juce::File (path) };
                if (! in.openedOk() || ! midiFile.readFrom (in))
                {
                    std::cout << "FAILED (MIDI file) " << path << std::endl;
                    return 1;
                }
                midiFile.convertTimestampTicksToSeconds();
                events.clear();
                for (int t = 0; t < midiFile.getNumTracks(); ++t)
                    for (const auto* m : *midiFile.getTrack (t))
                        if (m->message.isNoteOnOrOff())
                            events.push_back ({ m->message.getTimeStamp(), m->message.getNoteNumber(),
                                                m->message.isNoteOn() ? (int) m->message.getVelocity() : 0 });
            }
            continue;
        }
        // "file.sk@90": render with the host tempo 90 BPM (default 120).
        const auto path = entry.containsChar ('@') ? entry.upToLastOccurrenceOf ("@", false, false) : entry;
        const double bpm = entry.containsChar ('@') ? entry.fromLastOccurrenceOf ("@", false, false).getDoubleValue() : 120.0;
        const juce::File file (path);
        auto p = std::make_unique<DrumStaplerProcessor>();
        p->setTestBpm (bpm);
        p->setPlayConfigDetails (0, 2, sr, blockSize);
        p->prepareToPlay (sr, blockSize);
        if (p->getStackerFolder() != stackerFolder)
            p->setStackerFolder (stackerFolder);
        if (! p->loadPresetFile (file))
        {
            std::cout << "FAILED " << file.getFullPathName() << std::endl;
            ++failed;
            continue;
        }
        if (p->getImpulseFile().existsAsFile())
        {
            // As in renderPresets: the impulse must be in use and its fade (5 blocks) over.
            int takenAt = -1;
            for (int i = 0; i < 60; ++i)
            {
                juce::Thread::sleep (10);
                renderNotes (*p, sr, blockSize, (double) blockSize / sr, {});
                if (takenAt < 0 && p->getTestImpulseSize() > 1)
                    takenAt = i;
            }
            if (p->apvts.getRawParameterValue (ids::pRoomMix)->load() > 0.001f && (takenAt < 0 || takenAt > 54))
            {
                std::cout << "FAILED (the impulse was not in use in time) " << file.getFullPathName() << std::endl;
                ++failed;
                continue;
            }
        }
        p->releaseResources();
        p->prepareToPlay (sr, blockSize);
        p->setTestSeed (12345);
        const auto out = renderEvents (*p, sr, blockSize, 10.0, events);
        juce::String files;
        for (int i = 0; i < numSampleLayers; ++i)
            if (auto data = p->getLayerSample (i))
                files << " | S" << (i + 1) << " " << data->file.getFullPathName();
        std::cout << file.getFileNameWithoutExtension() << files << std::endl;

        const auto wavFile = outDir.getChildFile (file.getFileNameWithoutExtension() + ".wav");
        wavFile.deleteFile();
        std::unique_ptr<juce::OutputStream> stream (wavFile.createOutputStream());
        juce::WavAudioFormat wav;
        const auto options = juce::AudioFormatWriterOptions{}.withSampleRate (sr).withNumChannels (2).withBitsPerSample (32)
                                 .withSampleFormat (juce::AudioFormatWriterOptions::SampleFormat::floatingPoint);
        if (auto writer = wav.createWriterFor (stream, options))
            writer->writeFromAudioSampleBuffer (out, 0, out.getNumSamples());
        else
            ++failed;
    }
    return failed == 0 ? 0 : 1;
}

int main (int argc, char* argv[])
{
    juce::ScopedJuceInitialiser_GUI juceInit;

    auto fileArg = [&] (int i) { return juce::File (juce::String::fromUTF8 (argv[i])); };
    if (argc > 4 && juce::String (argv[1]) == "--render")
    {
        // Options after the folder: --no-wav (no WAV files), --velocity (third pattern with velocity 127, 64 and 1)
        bool writeWav = true, withVelocity = false;
        for (int i = 5; i < argc; ++i)
        {
            writeWav = writeWav && juce::String (argv[i]) != "--no-wav";
            withVelocity = withVelocity || juce::String (argv[i]) == "--velocity";
        }
        return renderPresets (fileArg (2), fileArg (3), fileArg (4), writeWav, withVelocity);
    }
    if (argc > 4 && juce::String (argv[1]) == "--render-reference")
    {
        juce::StringArray presets;
        for (int i = 4; i < argc; ++i)
            presets.add (juce::String::fromUTF8 (argv[i]));
        return renderReference (fileArg (2), fileArg (3), presets);
    }
    if (argc > 3 && juce::String (argv[1]) == "--render-jobs")
        return renderJobs (fileArg (2), fileArg (3));
    if (argc > 2 && juce::String (argv[1]) == "--dump-params")
    {
        // Loads presets and prints every parameter value with all digits (to compare versions).
        for (int i = 2; i < argc; ++i)
        {
            DrumStaplerProcessor p;
            const juce::File file (juce::String::fromUTF8 (argv[i]));
            const bool ok = p.loadPresetFile (file);
            std::cout << "# " << file.getFileName() << (ok ? "" : " (not loaded)") << std::endl;
            for (auto* q : p.getParameters())
                if (auto* r = dynamic_cast<juce::RangedAudioParameter*> (q))
                    std::cout << r->paramID << " " << juce::String (p.apvts.getRawParameterValue (r->paramID)->load(), 9) << std::endl;
        }
        return 0;
    }
    if (argc > 2 && juce::String (argv[1]) == "--render-factory")
        return renderFactoryPresets (fileArg (2));
    if (argc > 2 && juce::String (argv[1]) == "--docs-screenshots")
        return writeDocsScreenshots (fileArg (2));
    if (argc > 2 && juce::String (argv[1]) == "--make-presets")
        return makeComparisonPresets (fileArg (2));

    if (argc > 3 && juce::String (argv[1]) == "--scan")
        return scanPresets (juce::File (juce::String::fromUTF8 (argv[2])), juce::File (juce::String::fromUTF8 (argv[3])));

    const juce::File outDir = argc > 1 ? juce::File (juce::String::fromUTF8 (argv[1])) : juce::File::getCurrentWorkingDirectory().getChildFile ("test-output");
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

    // 5b. Parameters that are missing in older states
    testMissingParameters (outDir);
    testFactoryPresets (outDir);
    testHitExport (outDir);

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
  EQSwitch2="1" EQMode12="0" EQFrequency12="0.5" EQGain12="0.75" EQQ12="0.5" EQGain22="0.25"
  DistSwitch2="0" DistFilterMode2="0.6667"
  DistSwitch3="1" DistDrive3="0.4" DistMode3="1" DistFilterMode3="0.3333" DistFilter3="0.5"
  DistFilterPos3="1" DistMix3="0.8"
  MacroName1="EQ TOP" MacroName2="HP" Macro1="0.75" Macro2="0.5" Macro3="0.2"
  Mod1Switch="1" Mod1Source="0.4" Mod1Layer="0.2" Mod1Target="0.888889" Mod1Depth="1" Mod1Polarity="1"
  Mod2Switch="1" Mod2Source="0.5" Mod2Layer="0.4" Mod2Target="0.925926" Mod2Depth="0.75" Mod2Polarity="0"
  Mod3Switch="1" Mod3Source="0.6" Mod3Layer="0.6" Mod3Target="0.5" Mod3Depth="0.5" Mod3Polarity="0"
  Mod4Switch="1" Mod4Source="0.9" Mod4Layer="0" Mod4Target="0.925926" Mod4Depth="0.9" Mod4Polarity="0"
  Mod5Switch="1" Mod5Source="0.7" Mod5Layer="0.6" Mod5Target="0.296296" Mod5Depth="0.9" Mod5Polarity="0"
  Mod6Switch="1" Mod6Source="0.4" Mod6Layer="0.2" Mod6Target="0.444444" Mod6Depth="0.80198" Mod6Polarity="0"
  Mod7Switch="1" Mod7Source="0.4" Mod7Layer="0.4" Mod7Target="0.370370" Mod7Depth="1" Mod7Polarity="0"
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
                   // measured curve of Stacker 1.0.1: 20 + 19980 (e^(6 x) - 1) / (e^6 - 1) Hz
                   && std::abs (value (channelId (1, ids::lowCut)) - (20.0f + 19980.0f * std::expm1 (6.0f * 0.692f) / std::expm1 (6.0f))) < 2.0f,
               "Stacker filter of layer 2 (" + juce::String (value (channelId (1, ids::lowCut)), 0) + " Hz)");
        check (std::abs (value (layerId (2, ids::tune)) - 3.0f) < 0.01f, "Stacker transpose of layer 3 = +3 st");
        check (std::abs (value (layerId (2, ids::pan)) + 0.5f) < 0.01f, "Stacker pan of layer 3");
        check (value (ids::synOn) > 0.5f, "Stacker synth is on");
        {
            const auto envs = q.getEnvelopes();
            const auto& amp2 = envs.amp[1];
            const auto& pitch4 = envs.pitch[3];
            check (amp2.usesShape() && std::abs (amp2.lengthMs - stacker::envelopeMs (0.36f)) < 0.01f && amp2.shape.numPoints == 3,
                   "Stacker amp envelope of layer 2 (" + juce::String (amp2.lengthMs, 1) + " ms, "
                       + juce::String (amp2.shape.numPoints) + " points)");
            check (envs.amp[0].mode == EnvelopeMode::off && envs.amp[2].mode == EnvelopeMode::off && envs.amp[3].usesShape(),
                   "Stacker amp envelope switches");
            check (pitch4.usesShape() && pitch4.shape.numPoints == 3
                       && std::abs (pitch4.shape.level[0] - stacker::synthPitchEnvSemitones (0.376f, (int) value (ids::synTune))) < 0.001f
                       && pitch4.shape.level[2] < pitch4.shape.level[1] && pitch4.shape.level[1] < pitch4.shape.level[0],
                   "Stacker pitch envelope of the synth falls over 3 points");
            check (envs.pitch[0].mode == EnvelopeMode::off && envs.pitch[1].mode == EnvelopeMode::off, "Stacker pitch envelopes of the sample layers are off");
        }
        check (q.getPresetName() == "Test Kick", "Stacker preset name");
        check (value (channelId (1, ids::eqOn)) > 0.5f && value (channelId (0, ids::eqOn)) < 0.5f
                   // measured curve of Stacker 1.0.1: 0.75 gives +10.88 dB, 0.25 gives -4.68 dB
                   && std::abs (value (channelId (1, ids::eq1Gain)) - 10.881f) < 0.01f
                   && std::abs (value (channelId (1, ids::eq2Gain)) + 4.682f) < 0.01f
                   && (int) value (channelId (1, ids::eq1Mode)) == 0
                   && std::abs (value (channelId (1, ids::eq1Freq)) - 1062.42f) < 2.0f,      // measured: 20 + 21980 S(0.5, 6)
               "Stacker EQ of layer 2 (+10.88 dB low shelf at " + juce::String (value (channelId (1, ids::eq1Freq)), 0) + " Hz, -4.68 dB)");
        {
            const auto slots = q.getModSlots();
            const auto notes = q.getLastImportNotes().joinIntoString (" | ");
            check (slots.num == 5 && slots.slots[0].macro == 0 && slots.slots[0].channel == 1
                       && slots.slots[0].target == ModTarget::eq2Gain && slots.slots[0].bipolar
                       && std::abs (slots.slots[0].amount - 1.0f) < 0.001f
                       && slots.slots[1].macro == 1 && slots.slots[1].channel == 2
                       && slots.slots[1].target == ModTarget::lowCut && ! slots.slots[1].bipolar
                       && std::abs (slots.slots[1].amount - 0.5f) < 0.001f,
                   "Stacker macro slots: 5 of 7 converted (depth 0.5 is skipped)");
            check (slots.slots[3].macro == 0 && slots.slots[3].channel == 1 && slots.slots[3].target == ModTarget::clipDrive
                       && std::abs (slots.slots[3].amount - 0.604f) < 0.001f && ! slots.slots[3].bipolar,
                   "Stacker macro target 12 = Clip Filter drive");
            check (slots.slots[2].channel == synthChannel && slots.slots[2].target == ModTarget::digitizeRate
                       && std::abs (slots.slots[2].amount - 0.8f) < 0.001f
                       && slots.slots[4].channel == 2 && slots.slots[4].target == ModTarget::digitizeMix && std::abs (slots.slots[4].amount - 1.0f) < 0.001f,
                   "Stacker macro targets 8 and 10 = Digitize Rate and Mix");
            check (notes.contains ("1 slot(s) with a source other than a macro") && ! notes.contains ("macro slot(s) with a target"),
                   "Stacker import notes name the slots that are not converted (the Digitize targets are converted now)");
            check (q.getMacroName (0) == "EQ TOP" && q.getMacroName (1) == "HP" && q.getMacroName (2) == "Macro 3"
                       && std::abs (value (macroId (0)) - 0.75f) < 0.001f && std::abs (value (macroId (2)) - 0.2f) < 0.001f,
                   "Stacker macro names and values");
        }
        check (value (channelId (2, ids::clipOn)) > 0.5f && value (channelId (1, ids::clipOn)) < 0.5f
                   && std::abs (value (channelId (2, ids::clipDrive)) - 0.4f) < 0.01f
                   && (int) value (channelId (2, ids::clipModel)) == 2
                   && (int) value (channelId (2, ids::clipFilterMode)) == 1
                   && value (channelId (2, ids::clipPost)) > 0.5f
                   && std::abs (value (channelId (2, ids::clipMix)) - 0.8f) < 0.01f,
               "Stacker Clip Filter of layer 3");
        check ((int) value (channelId (1, ids::clipFilterMode)) == (int) ClipFilterMode::highPass,
               "Stacker Clip Filter type 0.6667 of layer 2 = high pass");
        check (stacker::clipFilterMode (0.0f) == (int) ClipFilterMode::off
                   && stacker::clipFilterMode (0.3333f) == (int) ClipFilterMode::lowPass
                   && stacker::clipFilterMode (0.6667f) == (int) ClipFilterMode::highPass
                   && stacker::clipFilterMode (1.0f) == (int) ClipFilterMode::bandPass,
               "Stacker Clip Filter types: off, low pass, high pass, band pass");
        check (clipFilterModeNames() == juce::StringArray { "Off", "Low Pass", "Band Pass", "High Pass" },
               "Clip Filter choices keep their order (stored in presets and projects)");

        check (std::abs (value (ids::synWave)) < 1.0e-6f && ! q.getLastImportNotes().joinIntoString (" | ").contains ("waveform"),
               "Stacker synth waveform 0 = triangle end of the control, without a note");
        {
            DrumStaplerProcessor w;
            w.setPlayConfigDetails (0, 2, sr, blockSize);
            w.prepareToPlay (sr, blockSize);
            w.setStackerFolder (stacker);
            const auto variantFile = outDir.getChildFile ("Test Waveform.sk");
            auto importSynth = [&] (const juce::String& synth)
            {
                variantFile.replaceWithText (sk.replace ("SynthActive=\"1\"", synth).replace ("SynthWaveform=\"0\" ", ""));
                return w.loadPresetFile (variantFile);
            };
            auto wave = [&w] { return w.apvts.getRawParameterValue (ids::synWave)->load(); };
            auto hasNote = [&w] { return w.getLastImportNotes().joinIntoString (" | ").contains ("waveform"); };

            check (importSynth ("SynthActive=\"1\" SynthWaveform=\"0.4\"") && std::abs (wave() - 0.4f) < 1.0e-6f && ! hasNote(),
                   "import Stacker synth waveform 0.4 as it is, without a note");
            check (importSynth ("SynthActive=\"1\" SynthWaveform=\"1\"") && std::abs (wave() - 1.0f) < 1.0e-6f && ! hasNote(),
                   "import Stacker synth waveform 1 = square");
        }

        {
            auto k = std::make_unique<DrumStaplerProcessor>();
            k->setPlayConfigDetails (0, 2, sr, blockSize);
            k->prepareToPlay (sr, blockSize);
            k->setStackerFolder (stacker);
            setParam (*k, ids::keyTrack, 1.0f);
            const auto keyFile = outDir.getChildFile ("Test Key Tracking.sk");
            keyFile.replaceWithText (sk.replace ("<Stacker ", "<Stacker KeyTracking1=\"1\" KeyTracking2=\"1\" "
                                                              "KeyTracking3=\"0\" KeyTracking4=\"1\" "));
            auto isOn = [&k] (const juce::String& id) { return k->apvts.getRawParameterValue (id)->load() > 0.5f; };
            check (k->loadPresetFile (keyFile) && ! isOn (ids::keyTrack)
                       && isOn (channelId (0, ids::channelKeyTrack)) && isOn (channelId (1, ids::channelKeyTrack))
                       && ! isOn (channelId (2, ids::channelKeyTrack)) && isOn (channelId (3, ids::channelKeyTrack)),
                   "import Stacker key tracking 1/1/0/1, switch for all layers off");
        }

        const auto s = analyse (renderNotes (q, sr, blockSize, 1.0, { 0.0 }));
        check (s.finite && s.peak > 0.05f, "imported Stacker preset is audible");

        // Optional: a real Stacker preset given as second argument (paths as UTF-8)
        if (argc > 2)
        {
            juce::StringArray notes;
            // Third argument: the Stacker folder with "AudioFiles" (to find the samples)
            const juce::File realPreset (juce::String::fromUTF8 (argv[2]));
            if (argc > 3)
                q.setStackerFolder (juce::File (juce::String::fromUTF8 (argv[3])));
            const bool ok = q.importStackerPreset (realPreset, notes);
            check (ok, "import real Stacker preset " + realPreset.getFileName());
            for (int i = 0; i < numSampleLayers; ++i)
                if (auto d = q.getLayerSample (i))
                    std::cout << "    layer " << (i + 1) << ": " << d->file.getFileName() << std::endl;
            for (const auto& n : notes)
                std::cout << "    note: " << n << std::endl;
            const auto envs = q.getEnvelopes();
            for (int ch = 0; ch < numChannels; ++ch)
                std::cout << "    amp envelope " << (ch + 1) << ": " << (envs.amp[(size_t) ch].usesShape() ? "shape" : envs.amp[(size_t) ch].mode == EnvelopeMode::off ? "off" : "simple") << ", "
                          << juce::String (envs.amp[(size_t) ch].lengthMs, 1) << " ms, "
                          << envs.amp[(size_t) ch].shape.numPoints << " points" << std::endl;
            const auto r = renderNotes (q, sr, blockSize, 1.5, { 0.0 });
            DrumStaplerProcessor::writeWavFile (r, sr, outDir.getChildFile ("real_stacker_preset.wav"));
        }
    }

    // 9a. Import notes for settings that are not converted
    testImportNotes (outDir, outDir.getChildFile ("stacker"),
                     "C:\\ProgramData\\Sample Magic\\Stacker\\AudioFiles/HiHat/HH Test/HH Test 01.wav");

    // 9a2. Envelope modes
    testEnvelopeModes (outDir, outDir.getChildFile ("stacker"),
                       "C:\\ProgramData\\Sample Magic\\Stacker\\AudioFiles/HiHat/HH Test/HH Test 01.wav");

    // 9b. Multi-point envelopes
    {
        // Stacker calibration: values that the original displays
        check (std::abs (stacker::envelopeMs (0.35880103707313537598f) - 500.0f) < 0.5f, "envelope length: default = 500 ms");
        check (std::abs (stacker::envelopeMs (0.6427275538444519043f) - 1957.0f) < 1957.0f * 0.015f,
               "envelope length: 0.6427 = 1957 ms within 1.5 %");
        for (const auto& [stored, shown] : std::vector<std::pair<float, float>> {
                 { 0.35880103707313537598f, 501.0f }, { 0.24938866496086120605f, 282.0f }, { 0.20792059600353240967f, 223.0f },
                 { 0.21017616987228393555f, 226.0f }, { 0.28454360365867614746f, 341.0f } })
            check (std::abs (stacker::envelopeMs (stored) - shown) < shown * 0.003f,
                   "envelope length: " + juce::String (stored, 4) + " = " + juce::String (shown, 0) + " ms within 0.3 % ("
                       + juce::String (stacker::envelopeMs (stored), 1) + ")");
        check (std::abs (stacker::envelopeMs (0.0f) - 50.0f) < 0.01f && std::abs (stacker::envelopeMs (1.0f) - 10000.0f) < 0.5f,
               "envelope length: range 50 ms to 10 s");

        // Shape
        EnvelopeShape shape;
        shape.numPoints = 4;
        shape.level = { 0.0f, 1.0f, 0.5f, 0.0f, 9.0f, 9.0f, 9.0f, 9.0f };
        shape.pos   = { 0.0f, 0.1f, 0.5f, 0.8f, 1.0f, 1.0f, 1.0f, 1.0f };
        shape.sanitise();
        check (std::abs (shape.stackerSemitonesAt (0.0f)) < 1.0e-6f && std::abs (shape.stackerSemitonesAt (0.05f) - 0.5f) < 1.0e-5f
                   && std::abs (shape.stackerSemitonesAt (0.1f) - 1.0f) < 1.0e-5f && std::abs (shape.stackerSemitonesAt (0.3f) - 0.75f) < 1.0e-5f,
               "envelope shape: straight segments at curve 0.5");
        check (shape.stackerSemitonesAt (0.8f) == 0.0f && shape.stackerSemitonesAt (0.9f) == 0.0f && shape.stackerSemitonesAt (2.0f) == 0.0f,
               "envelope shape: last level holds; unused points are ignored");
        shape.curve[1] = 0.2f;
        const float fast = shape.stackerSemitonesAt (0.3f);
        shape.curve[1] = 0.8f;
        const float slow = shape.stackerSemitonesAt (0.3f);
        check (fast < 0.75f && slow > 0.75f && fast >= 0.5f && slow <= 1.0f, "envelope shape: curve bends a falling segment");
        shape.pos = { 0.0f, 0.5f, 0.5f, 0.5f, 1.0f, 1.0f, 1.0f, 1.0f };
        shape.curve[1] = 0.5f;
        check (std::isfinite (shape.stackerSemitonesAt (0.5f)) && shape.stackerSemitonesAt (0.5f) == 0.0f, "envelope shape: segments of length 0 are a jump");

        // Sound: the amp envelope sets the length of a layer.
        DrumStaplerProcessor q;
        q.setPlayConfigDetails (0, 2, sr, blockSize);
        q.prepareToPlay (sr, blockSize);
        q.loadSampleIntoLayer (0, kick);           // 1 s long, slow decay
        auto energy = [] (const juce::AudioBuffer<float>& b, double from, double to, double rate)
        {
            float sum = 0.0f;
            for (int i = (int) (from * rate); i < (int) (to * rate) && i < b.getNumSamples(); ++i)
                sum += std::abs (b.getSample (0, i));
            return sum;
        };
        const auto plain = renderNotes (q, sr, blockSize, 1.0, { 0.0 });
        check (energy (plain, 0.25, 0.4, sr) > 0.0f, "without envelope the layer still sounds after 250 ms");

        EnvelopeSet envs;
        envs.amp[0].mode = EnvelopeMode::shape;
        envs.amp[0].lengthMs = 200.0f;
        envs.amp[0].shape.numPoints = 3;
        envs.amp[0].shape.level = { 1.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f };
        envs.amp[0].shape.pos   = { 0.0f, 0.5f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f };
        q.setEnvelopes (envs);
        const auto shaped = renderNotes (q, sr, blockSize, 1.0, { 0.0 });
        check (energy (shaped, 0.0, 0.19, sr) > 0.0f && energy (shaped, 0.21, 1.0, sr) == 0.0f,
               "amp envelope of 200 ms ends the layer at 200 ms");
        check (analyse (shaped).finite, "amp envelope output is finite");

        // Sound: the pitch envelope changes the playback speed (+12 semitones = half the time).
        envs.amp[0].mode = EnvelopeMode::simple;
        setParam (q, layerId (0, ids::hold), 3000.0f);
        q.setEnvelopes (envs);
        const auto normalSpeed = renderNotes (q, sr, blockSize, 1.5, { 0.0 });
        envs.pitch[0].mode = EnvelopeMode::shape;
        envs.pitch[0].shape.numPoints = 1;
        envs.pitch[0].shape.level[0] = 12.0f;
        q.setEnvelopes (envs);
        const auto doubleSpeed = renderNotes (q, sr, blockSize, 1.5, { 0.0 });
        check (energy (normalSpeed, 0.6, 0.9, sr) > 0.0f && energy (doubleSpeed, 0.6, 0.9, sr) == 0.0f
                   && energy (doubleSpeed, 0.3, 0.45, sr) > 0.0f,
               "pitch envelope at +12 semitones plays the sample in half the time");

        // State round trip
        envs.amp[3].mode = EnvelopeMode::shape;
        envs.amp[3].lengthMs = 1234.5f;
        envs.amp[3].shape.numPoints = 5;
        envs.amp[3].shape.level = { 0.2f, 1.0f, 0.6f, 0.3f, 0.0f, 0.0f, 0.0f, 0.0f };
        envs.amp[3].shape.pos   = { 0.0f, 0.05f, 0.3f, 0.7f, 1.0f, 1.0f, 1.0f, 1.0f };
        envs.amp[3].shape.curve[2] = 0.25f;
        q.setEnvelopes (envs);
        juce::MemoryBlock state;
        q.getStateInformation (state);
        DrumStaplerProcessor r;
        r.setStateInformation (state.getData(), (int) state.getSize());
        const auto back = r.getEnvelopes();
        bool same = back.amp[3].usesShape() && std::abs (back.amp[3].lengthMs - 1234.5f) < 0.01f && back.amp[3].shape.numPoints == 5
                    && back.pitch[0].usesShape() && back.pitch[0].shape.numPoints == 1 && back.amp[0].mode == EnvelopeMode::simple;
        for (size_t i = 0; i < 5; ++i)
            same = same && std::abs (back.amp[3].shape.level[i] - envs.amp[3].shape.level[i]) < 1.0e-5f
                        && std::abs (back.amp[3].shape.pos[i] - envs.amp[3].shape.pos[i]) < 1.0e-5f
                        && std::abs (back.amp[3].shape.curve[i] - envs.amp[3].shape.curve[i]) < 1.0e-5f;
        check (same, "state round trip keeps the envelopes");

        // A state without envelopes (older version) turns all envelopes off.
        r.setStateInformation (state.getData(), (int) state.getSize());
        DrumStaplerProcessor old;
        juce::MemoryBlock oldState;
        old.getStateInformation (oldState);
        r.setStateInformation (oldState.getData(), (int) oldState.getSize());
        check (! r.getEnvelopes().amp[3].usesShape() && ! r.getEnvelopes().pitch[0].usesShape(), "loading another state resets the envelopes");
    }

    testKeyTracking (outDir, sr, blockSize);

    // 9d. Insert effects: EQ and Clip Filter
    {
        // Distortion curves
        bool curvesOk = true;
        for (auto model : { ClipModel::tube, ClipModel::softClip, ClipModel::fold })
            for (float drive : { 0.0f, 0.5f, 1.0f })
                for (float x : { -4.0f, -1.0f, -0.1f, 0.0f, 0.1f, 1.0f, 4.0f })
                {
                    const float y = LayerFx::shape (model, x, drive);
                    curvesOk = curvesOk && std::isfinite (y) && std::abs (y) <= 1.35f && (x != 0.0f || y == 0.0f);
                }
        check (curvesOk, "clip curves are finite, bounded and 0 at 0");
        check (std::abs (LayerFx::shape (ClipModel::softClip, 0.3f, 0.5f) + LayerFx::shape (ClipModel::softClip, -0.3f, 0.5f)) < 1.0e-6f
                   && std::abs (LayerFx::shape (ClipModel::tube, 0.3f, 0.5f) + LayerFx::shape (ClipModel::tube, -0.3f, 0.5f)) > 1.0e-3f,
               "soft clip is symmetric, tube is not");

        // Tube (Stacker model 0): fundamental of a 100 Hz sine against the ramp recordings C8, C10, C12
        // (gain at the amplitude, phase lead 26.6 degrees from the two high passes).
        {
            juce::StringArray wrongTube;
            for (const auto& [amp, drive, gain, tol] : std::vector<std::array<float, 4>> {
                     { 0.138f, 0.0f, 0.693f, 0.5f }, { 0.138f, 0.5f, 3.859f, 1.0f }, { 0.138f, 1.0f, 5.011f, 1.0f },
                     { 0.513f, 0.0f, 0.652f, 0.3f }, { 0.513f, 0.5f, 1.561f, 0.3f }, { 0.513f, 1.0f, 1.621f, 0.3f } })
            {
                LayerFx fx;
                juce::dsp::ProcessSpec spec { 48000.0, 512, 2 };
                fx.prepare (spec);
                LayerFxSetup setup;
                setup.clipOn = true;
                setup.model = ClipModel::tube;
                setup.drive = drive;
                fx.start (setup, 48000.0);
                std::complex<double> in, out;
                for (int i = 0; i < 48000; ++i)
                {
                    const double ph = juce::MathConstants<double>::twoPi * 100.0 * i / 48000.0;
                    float l = amp * (float) std::sin (ph), r = l;
                    const float x = l;
                    fx.process (l, r);
                    if (i >= 24000)
                    {
                        const std::complex<double> w (std::cos (ph), -std::sin (ph));
                        in += (double) x * w;
                        out += (double) l * w;
                    }
                }
                const auto h = out / in;
                const double db = 20.0 * std::log10 (std::abs (h) / gain), deg = std::arg (h) * 180.0 / juce::MathConstants<double>::pi;
                if (std::abs (db) > tol || std::abs (deg - 26.6) > 0.5)
                    wrongTube.add (juce::String (amp) + "/" + juce::String (drive) + ": " + juce::String (db, 2) + " dB, " + juce::String (deg, 1) + " deg");
            }
            check (wrongTube.isEmpty(), "tube: fundamental gain and phase at 100 Hz as recorded (drive 0, 0.5, 1)"
                                            + (wrongTube.isEmpty() ? juce::String() : ": " + wrongTube.joinIntoString (", ")));
        }

        // Synth as a clean 55 Hz sine
        DrumStaplerProcessor q;
        q.setPlayConfigDetails (0, 2, sr, blockSize);
        q.prepareToPlay (sr, blockSize);
        setParam (q, ids::synOn, 1.0f);
        setParam (q, ids::synClick, 0.0f);
        setParam (q, ids::synDrive, 0.0f);
        setParam (q, ids::synNoise, 0.0f);
        setParam (q, ids::synStartFreq, 55.0f);
        setParam (q, ids::synEndFreq, 55.0f);
        setParam (q, ids::synVelSens, 0.0f);
        setParam (q, ids::synGain, -24.0f);       // far below the threshold of the master compressor
        const auto sy = [] (const juce::String& id) { return channelId (synthChannel, id); };
        auto rms = [] (const juce::AudioBuffer<float>& b)
        {
            double sum = 0.0;
            for (int i = 0; i < b.getNumSamples(); ++i)
                sum += (double) b.getSample (0, i) * (double) b.getSample (0, i);
            return (float) std::sqrt (sum / juce::jmax (1, b.getNumSamples()));
        };
        // The first hit of a new processor must sound like the next ones (no fade-in of the output).
        const float firstPeak = analyse (renderNotes (q, sr, blockSize, 1.5, { 0.0 })).peak;
        const auto dry = renderNotes (q, sr, blockSize, 1.5, { 0.0 });
        const float dryPeak = analyse (dry).peak;
        check (std::abs (juce::Decibels::gainToDecibels (firstPeak / dryPeak)) < 0.01f,
               "the first hit after start is as loud as the second ("
                   + juce::String (juce::Decibels::gainToDecibels (firstPeak / dryPeak), 2) + " dB)");
        check (std::abs (analyse (renderNotes (q, sr, blockSize, 1.5, { 0.0 })).peak - dryPeak) < 1.0e-5f,
               "two hits with the same settings give the same peak");

        // EQ: +12 dB low shelf far above 55 Hz lifts the sine by 12 dB.
        setParam (q, sy (ids::eqOn), 1.0f);
        setParam (q, sy (ids::eq1Mode), 0.0f);
        setParam (q, sy (ids::eq1Freq), 2000.0f);
        setParam (q, sy (ids::eq1Gain), 12.0f);
        const float boosted = analyse (renderNotes (q, sr, blockSize, 1.5, { 0.0 })).peak;
        check (std::abs (juce::Decibels::gainToDecibels (boosted / dryPeak) - 12.0f) < 0.5f,
               "EQ low shelf +12 dB lifts a 55 Hz sine by " + juce::String (juce::Decibels::gainToDecibels (boosted / dryPeak), 2) + " dB");

        // The same shelf as high shelf leaves 55 Hz alone.
        setParam (q, sy (ids::eq1Mode), 1.0f);
        const float untouched = analyse (renderNotes (q, sr, blockSize, 1.5, { 0.0 })).peak;
        check (std::abs (juce::Decibels::gainToDecibels (untouched / dryPeak)) < 0.5f, "EQ high shelf at 2 kHz leaves a 55 Hz sine alone");

        // Peak band at 55 Hz with -12 dB
        setParam (q, sy (ids::eq1Mode), 2.0f);
        setParam (q, sy (ids::eq1Freq), 55.0f);
        setParam (q, sy (ids::eq1Gain), -12.0f);
        const float cut = rms (renderNotes (q, sr, blockSize, 1.5, { 0.0 })) / rms (dry);
        check (juce::Decibels::gainToDecibels (cut) < -8.0f, "EQ peak -12 dB at 55 Hz cuts the sine ("
                                                                  + juce::String (juce::Decibels::gainToDecibels (cut), 1) + " dB)");

        // EQ off: the same output as before
        setParam (q, sy (ids::eqOn), 0.0f);
        check (std::abs (analyse (renderNotes (q, sr, blockSize, 1.5, { 0.0 })).peak - dryPeak) < 1.0e-5f, "EQ off restores the dry sound");

        // Clip Filter: drive changes the wave; mix 0 gives the dry sound; all models stay finite.
        setParam (q, sy (ids::clipOn), 1.0f);
        setParam (q, sy (ids::clipDrive), 1.0f);
        bool clipOk = true;
        for (int model = 0; model < 3; ++model)
        {
            setParam (q, sy (ids::clipModel), (float) model);
            const auto wet = renderNotes (q, sr, blockSize, 1.5, { 0.0 });
            const auto s = analyse (wet);
            float diff = 0.0f;
            for (int i = 0; i < wet.getNumSamples(); ++i)
                diff = juce::jmax (diff, std::abs (wet.getSample (0, i) - dry.getSample (0, i)));
            clipOk = clipOk && s.finite && s.peak > 0.01f && s.peak < 2.0f && diff > 0.01f;
        }
        check (clipOk, "all clip models change the sound and stay finite");
        setParam (q, sy (ids::clipMix), 0.0f);
        check (std::abs (analyse (renderNotes (q, sr, blockSize, 1.5, { 0.0 })).peak - dryPeak) < 1.0e-5f, "clip mix 0 gives the dry sound");

        // Clip Filter as a filter only: a high pass at 2 kHz removes the 55 Hz sine.
        setParam (q, sy (ids::clipMix), 1.0f);
        setParam (q, sy (ids::clipDrive), 0.0f);
        setParam (q, sy (ids::clipFilterMode), 3.0f);
        setParam (q, sy (ids::clipCutoff), 2000.0f);
        const float highPassed = rms (renderNotes (q, sr, blockSize, 1.5, { 0.0 })) / rms (dry);
        check (juce::Decibels::gainToDecibels (highPassed) < -30.0f, "clip filter high pass at 2 kHz removes a 55 Hz sine ("
                                                                         + juce::String (juce::Decibels::gainToDecibels (highPassed), 0) + " dB)");

        // Macros: a macro moves the EQ gain of the synth at note-on.
        {
            DrumStaplerProcessor m;
            m.setPlayConfigDetails (0, 2, sr, blockSize);
            m.prepareToPlay (sr, blockSize);
            for (const auto& [id, v] : std::vector<std::pair<juce::String, float>> {
                     { ids::synOn, 1.0f }, { ids::synClick, 0.0f }, { ids::synDrive, 0.0f }, { ids::synNoise, 0.0f },
                     { ids::synStartFreq, 55.0f }, { ids::synEndFreq, 55.0f }, { ids::synVelSens, 0.0f }, { ids::synGain, -24.0f },
                     { sy (ids::eqOn), 1.0f }, { sy (ids::eq1Mode), 0.0f }, { sy (ids::eq1Freq), 2000.0f }, { sy (ids::eq1Gain), 0.0f } })
                setParam (m, id, v);
            ModSlots slots;
            slots.add ({ 1, synthChannel, ModTarget::eq1Gain, 0.5f, false });     // macro 2: moves the stored value by up to 0.25
            slots.add ({ 2, synthChannel, ModTarget::eq1Gain, 0.25f, true });     // macro 3: -0.125 .. +0.125
            m.setModSlots (slots);
            setParam (m, macroId (2), 0.5f);                                       // bipolar centre: no change
            const float base = analyse (renderNotes (m, sr, blockSize, 1.5, { 0.0 })).peak;
            check (std::abs (juce::Decibels::gainToDecibels (base / dryPeak)) < 0.05f, "macro at 0 and bipolar macro at centre change nothing");
            setParam (m, macroId (1), 0.5f);
            const float half = analyse (renderNotes (m, sr, blockSize, 1.5, { 0.0 })).peak;
            check (std::abs (juce::Decibels::gainToDecibels (half / base) - 7.04f) < 0.1f, "macro at 50 % lifts the EQ gain by "
                                                                                    + juce::String (juce::Decibels::gainToDecibels (half / base), 2) + " dB");
            setParam (m, macroId (2), 0.0f);
            const float both = analyse (renderNotes (m, sr, blockSize, 1.5, { 0.0 })).peak;
            check (std::abs (juce::Decibels::gainToDecibels (both / base)) < 0.1f, "a bipolar macro at 0 takes the 7.04 dB away again");

            // The tune target moves the pitch: +12 semitones = twice as many zero crossings.
            ModSlots tune;
            tune.add ({ 0, synthChannel, ModTarget::tune, 0.25f, false });         // 0.25 * 48 = 12 semitones
            m.setModSlots (tune);
            setParam (m, macroId (1), 0.0f);
            auto crossings = [] (const juce::AudioBuffer<float>& b, int from, int to)
            {
                int n = 0;
                for (int i = from + 1; i < to; ++i)
                    if ((b.getSample (0, i - 1) < 0.0f) != (b.getSample (0, i) < 0.0f))
                        ++n;
                return n;
            };
            const int low = crossings (renderNotes (m, sr, blockSize, 1.5, { 0.0 }), 0, (int) (0.2 * sr));
            setParam (m, macroId (0), 1.0f);
            const int high = crossings (renderNotes (m, sr, blockSize, 1.5, { 0.0 }), 0, (int) (0.2 * sr));
            check (low > 10 && std::abs (high - 2 * low) <= 2, "macro on tune: +12 semitones doubles the frequency ("
                                                                   + juce::String (low) + " -> " + juce::String (high) + " zero crossings)");

            // State round trip
            m.setMacroName (3, "Punch");
            juce::MemoryBlock state;
            m.getStateInformation (state);
            DrumStaplerProcessor back;
            back.setStateInformation (state.getData(), (int) state.getSize());
            const auto s2 = back.getModSlots();
            check (s2.num == 1 && s2.slots[0].target == ModTarget::tune && std::abs (s2.slots[0].amount - 0.25f) < 1.0e-5f
                       && back.getMacroName (3) == "Punch" && back.getMacroName (0) == "Macro 1",
                   "state round trip keeps macro slots and names");
        }

        // Sample layer: the same EQ boost works on layer 1; the meter shows the result after the effects.
        DrumStaplerProcessor r;
        r.setPlayConfigDetails (0, 2, sr, blockSize);
        r.prepareToPlay (sr, blockSize);
        r.loadSampleIntoLayer (0, kick);
        setParam (r, layerId (0, ids::gain), -24.0f);
        renderNotes (r, sr, blockSize, 1.5, { 0.0 });
        const float layerDry = rms (renderNotes (r, sr, blockSize, 0.5, { 0.0 }));
        renderNotes (r, sr, blockSize, 1.0, {});
        setParam (r, channelId (0, ids::eqOn), 1.0f);
        setParam (r, channelId (0, ids::eq1Mode), 0.0f);
        setParam (r, channelId (0, ids::eq1Freq), 8000.0f);
        setParam (r, channelId (0, ids::eq1Gain), 6.0f);
        renderNotes (r, sr, blockSize, 1.0, {});
        const float layerWet = rms (renderNotes (r, sr, blockSize, 0.5, { 0.0 }));
        check (std::abs (juce::Decibels::gainToDecibels (layerWet / layerDry) - 6.0f) < 0.6f, "EQ on a sample layer (+"
                                                                                           + juce::String (juce::Decibels::gainToDecibels (layerWet / layerDry), 2) + " dB)");

        // State round trip keeps the effect parameters.
        juce::MemoryBlock state;
        r.getStateInformation (state);
        DrumStaplerProcessor back;
        back.setStateInformation (state.getData(), (int) state.getSize());
        check (back.apvts.getRawParameterValue (channelId (0, ids::eqOn))->load() > 0.5f
                   && std::abs (back.apvts.getRawParameterValue (channelId (0, ids::eq1Gain))->load() - 6.0f) < 0.01f,
               "state round trip keeps the EQ");
    }

    // 9c. Envelope editor: edits reach the processor; screenshot of the page
    {
        const auto st = juce::String::fromUTF8 (argc > 3 ? argv[3] : "");
        DrumStaplerProcessor q;
        q.setPlayConfigDetails (0, 2, sr, blockSize);
        q.prepareToPlay (sr, blockSize);
        if (argc > 3)
        {
            q.setStackerFolder (juce::File (st));
            q.loadPresetFile (juce::File (juce::String::fromUTF8 (argv[2])));
        }
        else
        {
            EnvelopeSet envs;
            envs.amp[3].mode = EnvelopeMode::shape;
            envs.amp[3].shape.numPoints = 3;
            envs.amp[3].shape.level = { 1.0f, 0.7f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f };
            envs.amp[3].shape.pos   = { 0.0f, 0.3f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f };
            q.setEnvelopes (envs);
        }

        std::unique_ptr<juce::AudioProcessorEditor> editor (q.createEditor());
        editor->setBounds (0, 0, editor->getWidth(), editor->getHeight());
        auto* page = dynamic_cast<ds::ui::EnvelopePage*> (findById (*editor, "lower-envelope"));
        check (page != nullptr, "editor has the envelope page");
        if (page != nullptr)
        {
            page->select (3, false);
            const int before = q.getEnvelopes().amp[3].shape.numPoints;
            check (page->getGraph().insertPoint (0.6f, 0.4f), "envelope editor: insert a point");
            auto after = q.getEnvelopes().amp[3];
            bool rising = true;
            for (int i = 1; i < after.shape.numPoints; ++i)
                rising = rising && after.shape.pos[(size_t) i] >= after.shape.pos[(size_t) i - 1];
            check (after.shape.numPoints == before + 1 && rising, "envelope editor: the new point is in the processor, positions rise");
            check (! page->getGraph().removePoint (0), "envelope editor: the first point cannot be deleted");
            int inserted = -1;
            for (int i = 0; i < after.shape.numPoints; ++i)
                if (std::abs (after.shape.pos[(size_t) i] - 0.6f) < 1.0e-4f)
                    inserted = i;
            check (inserted > 0 && page->getGraph().removePoint (inserted)
                       && q.getEnvelopes().amp[3].shape.numPoints == before, "envelope editor: delete the point again");
            for (int i = 0; i < 12; ++i)
                page->getGraph().insertPoint (0.05f * (float) (i + 1), 0.5f);
            check (q.getEnvelopes().amp[3].shape.numPoints == maxEnvPoints, "envelope editor: at most 8 points");

            if (argc > 3)
                q.loadPresetFile (juce::File (juce::String::fromUTF8 (argv[2])));   // undo the test edits
            page->select (3, false);
            auto image = editor->createComponentSnapshot (editor->getLocalBounds(), true, 1.0f);
            juce::PNGImageFormat png;
            {
                const auto f = outDir.getChildFile ("editor_envelope_amp.png");
                f.deleteFile();
                juce::FileOutputStream stream (f);
                check (stream.openedOk() && png.writeImageToStream (image, stream), "envelope page screenshot (amp)");
            }
            // Screenshots of the EQ, CLIP, MACRO and GLOBAL pages
            clickButton (*editor, "page-fx");
            for (const auto& [name, power] : std::vector<std::pair<juce::String, juce::String>> { { "EQ", ids::eqOn }, { "CLIP", ids::clipOn } })
            {
                auto* fxPage = findById (*editor, "fx-S1");
                check (fxPage != nullptr && fxPage->isVisible() && findById (*fxPage, "ctl-" + channelId (0, power)) != nullptr,
                       "editor has the " + name + " section on the FX page");
                check (writeScreenshot (*editor, outDir.getChildFile ("editor_" + name.toLowerCase() + ".png")), name + " page screenshot");
            }
            for (const auto& [name, buttonId, pageId] : std::vector<std::array<juce::String, 3>> {
                     { "MACRO", "right-assignments", "right-assignment-list" }, { "GLOBAL", "tab-global", "lower-global" } })
            {
                clickButton (*editor, buttonId);
                auto* shown = findById (*editor, pageId);
                check (shown != nullptr && shown->isVisible(), "editor has the " + name + " page");
                check (writeScreenshot (*editor, outDir.getChildFile ("editor_" + name.toLowerCase() + ".png")), name + " page screenshot");
            }
            clickButton (*editor, "tab-pitch");

            page->select (3, true);
            image = editor->createComponentSnapshot (editor->getLocalBounds(), true, 1.0f);
            {
                const auto f = outDir.getChildFile ("editor_envelope_pitch.png");
                f.deleteFile();
                juce::FileOutputStream stream (f);
                check (stream.openedOk() && png.writeImageToStream (image, stream), "envelope page screenshot (pitch)");
            }
        }
    }

    // 9e. Navigation of the editor
    testNavigation (outDir, kick);

    // 9f. EDIT, FX, AMP and PITCH
    testChannelPages (outDir, kick, snare);

    // 9g. Moving a control switches its unit on
    testAutoSwitchOn (outDir, kick);

    // 9h. Macros, assignments and the preset area
    testMacrosAndPresets (outDir, kick);
    testPresetNavigation (outDir);
    testAssignmentEditor (outDir, kick);

    // 9i. MASTER, SCATTER and GLOBAL
    testMasterScatterGlobal (outDir, kick, ir);

    // 9j. Scope, menus, import status, help and tooltips
    testScopeMenusStatus (outDir, kick, snare);

    // 9k. Look, logo, sizes and scaling
    testLookAndScale (outDir, kick);

    // 9l. Screenshots of all views for the end of stage A
    testFinalScreenshots (outDir, kick, snare);

    // 9m. Calibration: measured conversions of the import
    testCalibrationImport (outDir);

    // 9n. Calibration: EQ gain and Q
    testCalibrationEq();
    testFilterSlope();
    testDelay (outDir);
    testDelayModulation();
    testImportRest (outDir, kick);
    testSampleLoop (outDir);
    testInsertOrder();
    testStereoTools (outDir);
    testFlanger (outDir);
    testModShift (outDir);
    testDelayEchoCount (outDir);
    testMissingMedia (outDir);
    testSaveFileNames (outDir);
    testDelayFeedbackLimit();
    testCountHistoryThreads();
    testZeroBlockPreparation();
    testDamagedSampleHeaders (outDir);
    testNamesThreads();
    testAuditionRelease();
    testVoiceStealFade();
    testEnvelopeEditsWhilePlaying();
    testTypedValues();
    testImpulseShapeFollows (outDir);
    testZeroAttackHold();
    testAutoRenderLaterTaps (outDir);
    testSynthInsertTail();
    testHostTail();
    testDigitize (outDir);
    testStartMacro (outDir);
    testSynthWave (outDir);
    testGate (outDir);
    testImpulseSends (outDir);
    testModEnvelopes (outDir);
    testReturns (outDir);

    // 9o. Calibration: envelopes
    testCalibrationEnvelopes (outDir, outDir.getChildFile ("stacker"),
                              "C:\\ProgramData\\Sample Magic\\Stacker\\AudioFiles/HiHat/HH Test/HH Test 01.wav");

    // 9p. Calibration: velocity and macros on the layer filters
    testCalibrationVelocityFilter (outDir);
    testCalibrationSynthAmp();
    testCalibrationSynthDrive();
    testCalibrationSynthLevels();
    testCalibrationNoiseFilter (outDir);
    testNoiseEnvelope (outDir);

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
