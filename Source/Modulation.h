#pragma once

#include <algorithm>
#include <array>
#include <cmath>

// Macros: four knobs that move several parameters of the layers at note-on (the master delay: all the time).
// Mod envelopes: four envelopes that restart with each note and move their targets like a macro with the
// running envelope value (ERGEBNIS-OFFEN-62).
// This header has no JUCE dependency.
namespace ds
{
constexpr int numMacros = 4;
constexpr int maxModSlots = 16;
constexpr int numModChannels = 5;   // 0..2 = sample layers, 3 = synth, 4 = the master delay (Stacker: mod layer 4)
constexpr int delayModChannel = 4;
constexpr int numModEnvelopes = 4;
constexpr int maxEditableModSlots = 9;   // the assignment editor adds slots up to the 9 of Stacker

// Parameter of a channel that a macro can move. The names are used in the state; do not rename.
enum class ModTarget
{
    none = 0,
    tune,            // amount 1 = 48 semitones
    synthDrive,      // amount 1 = full range
    synthClick,
    noiseTone,       // amount 1 = the full control range of Stacker (noiseFilterHz)
    clipDrive,
    clipCutoff,      // amount 1 = 3 decades (factor 1000)
    clipResonance,
    clipMix,
    eq1Gain,         // amount 1 = 24 dB
    eq2Gain,
    lowCut,
    highCut,
    noiseColour,     // amount 1 = full range
    noiseWidth,      // amount 1 = full range; the processor applies the strength of Stacker (2)
    eq1Freq,         // amount 1 = the full control range of Stacker (eqFrequencyHz)
    eq2Freq,
    flangerDelay,    // amount 1 = +99.8 ms
    flangerDepth,    // amount 1 = +25.1 ms of the sweep
    flangerMix,      // amount 1 = full range
    flangerFeedback, // amount 1 = full range
    delayTime,       // master delay; amount 1 = +250 ms
    delayLength,     // master delay; amount 1 = the full range of Stacker's Length
    digitizeBits,    // amount: the sum S moves the control by sign (S) S^2
    digitizeRate,    // amount 1 = full range
    digitizeMix,     // amount 1 = full range, not limited
    sampleStart,     // sample layers; the sum moves the start point towards the end or the beginning of the sample
    synthWave,       // synth; the sum S adds 254 S harmonics (modulatedSynthWaveHarmonics)
    sampleLoop,      // sample layers, loop on; the sum moves the loop end (stacker::modulatedLoopEnd)
    samplePan,       // sample layers; the sum S moves the pan (-1..1) by S (stacker::modulatedPan)
    count
};

inline const char* modTargetId (ModTarget t)
{
    static const char* ids[] = { "none", "tune", "synthDrive", "synthClick", "noiseTone", "clipDrive", "clipCutoff",
                                 "clipResonance", "clipMix", "eq1Gain", "eq2Gain", "lowCut", "highCut",
                                 "noiseColour", "noiseWidth", "eq1Freq", "eq2Freq", "flangerDelay", "flangerDepth",
                                 "flangerMix", "flangerFeedback", "delayTime", "delayLength",
                                 "digitizeBits", "digitizeRate", "digitizeMix", "sampleStart", "synthWave",
                                 "sampleLoop", "samplePan" };
    return ids[std::clamp ((int) t, 0, (int) ModTarget::count - 1)];
}

inline const char* modTargetName (ModTarget t)
{
    static const char* names[] = { "-", "Tune", "Drive", "Click", "Noise Tone", "Clip Drive", "Clip Cutoff",
                                   "Clip Resonance", "Clip Mix", "EQ 1 Gain", "EQ 2 Gain", "Low Cut", "High Cut",
                                   "Noise Colour", "Noise Width", "EQ 1 Freq", "EQ 2 Freq", "Flanger Delay", "Flanger Depth",
                                   "Flanger Mix", "Flanger Feedback", "Delay Time", "Delay Length",
                                   "Digitize Bits", "Digitize Rate", "Digitize Mix", "Start", "Wave",
                                   "Loop End", "Pan" };
    return names[std::clamp ((int) t, 0, (int) ModTarget::count - 1)];
}

// One assignment: macro or mod envelope -> parameter of a channel.
// Unipolar: the parameter moves by amount * value. Bipolar: by amount * (2 * value - 1).
struct ModSlot
{
    int macro = 0;
    int channel = 0;
    ModTarget target = ModTarget::none;
    float amount = 0.0f;     // -1..1
    bool bipolar = false;
    int envelope = -1;       // 0..3: the source is mod envelope 1..4 (then 'macro' is not used); -1: a macro
    bool on = true;          // a slot that is off keeps its settings but moves nothing

    bool operator== (const ModSlot& o) const noexcept
    {
        return macro == o.macro && channel == o.channel && target == o.target && ! (amount < o.amount) && ! (o.amount < amount)
               && bipolar == o.bipolar && envelope == o.envelope && on == o.on;
    }
    bool operator!= (const ModSlot& o) const noexcept { return ! (*this == o); }
};

struct ModSlots
{
    int num = 0;
    std::array<ModSlot, maxModSlots> slots;

    bool add (const ModSlot& s)
    {
        if (num >= maxModSlots)
            return false;
        slots[(size_t) num++] = s;
        return true;
    }

    void remove (int index)
    {
        if (index < 0 || index >= num)
            return;
        for (int i = index; i + 1 < num; ++i)
            slots[(size_t) i] = slots[(size_t) i + 1];
        slots[(size_t) --num] = {};
    }

    bool operator== (const ModSlots& o) const noexcept
    {
        if (num != o.num)
            return false;
        for (int i = 0; i < num; ++i)
            if (slots[(size_t) i] != o.slots[(size_t) i])
                return false;
        return true;
    }
    bool operator!= (const ModSlots& o) const noexcept { return ! (*this == o); }
};

// Sum of the macro movements per channel and target, in the units of 'amount'.
struct ModValues
{
    std::array<std::array<float, (size_t) ModTarget::count>, numModChannels> v {};

    float get (int channel, ModTarget t) const noexcept { return v[(size_t) channel][(size_t) t]; }

    // Helpers that apply a movement to a parameter value.
    float semitones (int ch, float base) const noexcept { return base + get (ch, ModTarget::tune) * 48.0f; }
    float unit (int ch, ModTarget t, float base) const noexcept { return std::clamp (base + get (ch, t), 0.0f, 1.0f); }
    float frequency (int ch, ModTarget t, float base) const noexcept
    {
        return std::clamp (base * std::pow (1000.0f, get (ch, t)), 20.0f, 20000.0f);
    }
    float resonance (int ch, ModTarget t, float base) const noexcept { return std::clamp (base + get (ch, t) * 7.3f, 0.3f, 10.0f); }
};

// Targets that a mod envelope moves while the note plays (the targets of the factory presets). The voice
// updates them every few samples; other targets are not supported for mod envelopes.
inline bool isEnvelopeTarget (ModTarget t) noexcept
{
    return t == ModTarget::lowCut || t == ModTarget::highCut || t == ModTarget::clipCutoff || t == ModTarget::clipDrive
           || t == ModTarget::synthWave || t == ModTarget::synthDrive || t == ModTarget::noiseColour
           || t == ModTarget::noiseTone || t == ModTarget::samplePan;
}

// Targets that the voice or the master delay applies on a channel: the sample layers have Start, the synth
// its oscillator and noise, both the filters and the layer effects; the master delay has Time and Length.
inline bool isChannelTarget (int channel, ModTarget t) noexcept
{
    if (channel == delayModChannel)
        return t == ModTarget::delayTime || t == ModTarget::delayLength;
    if (channel < 0 || channel > delayModChannel || t <= ModTarget::none || t >= ModTarget::count
        || t == ModTarget::delayTime || t == ModTarget::delayLength)
        return false;
    const bool synth = channel == delayModChannel - 1;
    const bool synthOnly = t == ModTarget::synthWave || t == ModTarget::synthDrive || t == ModTarget::synthClick
                           || t == ModTarget::noiseColour || t == ModTarget::noiseTone || t == ModTarget::noiseWidth;
    if (synthOnly)
        return synth;
    return (t != ModTarget::sampleStart && t != ModTarget::sampleLoop && t != ModTarget::samplePan) || ! synth;
}

// A slot that the voice can play: a macro on any target of its channel, a mod envelope only on the envelope
// targets of a layer (not on the master delay).
inline bool isValidSlot (int channel, ModTarget target, bool envelope) noexcept
{
    return isChannelTarget (channel, target) && (! envelope || (channel != delayModChannel && isEnvelopeTarget (target)));
}

// The targets in the order of the assignment editor.
inline constexpr std::array<ModTarget, 29> editorModTargets {
    ModTarget::tune, ModTarget::sampleStart, ModTarget::sampleLoop, ModTarget::samplePan, ModTarget::synthWave, ModTarget::synthDrive, ModTarget::synthClick,
    ModTarget::noiseColour, ModTarget::noiseTone, ModTarget::noiseWidth, ModTarget::lowCut, ModTarget::highCut,
    ModTarget::eq1Freq, ModTarget::eq1Gain, ModTarget::eq2Freq, ModTarget::eq2Gain, ModTarget::clipDrive,
    ModTarget::clipCutoff, ModTarget::clipResonance, ModTarget::clipMix, ModTarget::flangerDelay,
    ModTarget::flangerDepth, ModTarget::flangerFeedback, ModTarget::flangerMix, ModTarget::digitizeBits,
    ModTarget::digitizeRate, ModTarget::digitizeMix, ModTarget::delayTime, ModTarget::delayLength
};

inline ModValues evaluateMacros (const ModSlots& slots, const std::array<float, numMacros>& macros) noexcept
{
    ModValues out;
    for (int i = 0; i < slots.num; ++i)
    {
        const auto& s = slots.slots[(size_t) i];
        if (! s.on || s.envelope >= 0 || s.target == ModTarget::none || s.target >= ModTarget::count
            || s.channel < 0 || s.channel >= numModChannels || s.macro < 0 || s.macro >= numMacros)
            continue;
        const float m = std::clamp (macros[(size_t) s.macro], 0.0f, 1.0f);
        out.v[(size_t) s.channel][(size_t) s.target] += s.amount * (s.bipolar ? 2.0f * m - 1.0f : m);
    }
    return out;
}
} // namespace ds
