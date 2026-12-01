#pragma once

#include <algorithm>
#include <cmath>

// Conversion of the normalised values (0..1) in Stacker presets to physical units.
// This is the only place for these conversions. Each function states if it is VERIFIED
// (matches values that the original displays) or an ESTIMATE (to replace when measured).
namespace ds::stacker
{
inline float clamp01 (float x) { return std::clamp (x, 0.0f, 1.0f); }

// VERIFIED. Total length of an amp or pitch envelope: 50 ms .. 10 s.
// Matches the display for four values within 1.5 %; the default 0.358801 gives 500.0 ms.
inline float envelopeMs (float x)
{
    constexpr float k = 4.5f;
    return 50.0f + 9950.0f * std::expm1 (k * clamp01 (x)) / std::expm1 (k);
}

// VERIFIED. Number of envelope points from 'EndPoint' (EndPoint * 7 = number of segments).
inline int envelopePoints (float endPoint)
{
    return std::clamp ((int) std::lround (clamp01 (endPoint) * 7.0f) + 1, 1, 8);
}

// ESTIMATE. Level of a pitch envelope point: 0.5 = no shift, 0 and 1 = -/+ 24 semitones.
constexpr float pitchEnvRangeSemitones = 24.0f;
inline float pitchEnvSemitones (float level) { return (clamp01 (level) - 0.5f) * 2.0f * pitchEnvRangeSemitones; }

// ESTIMATE. Pitch of the synth oscillator at the root key without transpose.
constexpr float synthBaseHz = 55.0f;

// ESTIMATE. Transpose: 0.5 = 0, 0 and 1 = -/+ 24 semitones. The display shows that the full range
// is below 63 semitones.
inline float transposeSemitones (float x) { return (clamp01 (x) - 0.5f) * 48.0f; }

// ESTIMATE. Logarithmic frequency: 0 -> 20 Hz, 1 -> 20 kHz.
inline float frequencyHz (float x) { return 20.0f * std::pow (1000.0f, clamp01 (x)); }

// ESTIMATE. Resonance: 0 -> Q 0.707 (no peak), 1 -> Q 8.
inline float resonanceQ (float x) { return 0.707f + clamp01 (x) * 7.3f; }

// ESTIMATE. Mixer fader: 0.76 is the Stacker default and taken as 0 dB; 1.0 = +6 dB.
inline float faderDb (float x)
{
    constexpr float unity = 0.76f;
    if (x <= 0.001f)
        return -60.0f;
    if (x >= unity)
        return (x - unity) / (1.0f - unity) * 6.0f;
    return std::max (-60.0f, 40.0f * std::log10 (x / unity));
}

// VERIFIED. EQ gain: +/-12 dB (manual), 0.5 = 0 dB.
inline float eqGainDb (float x) { return (clamp01 (x) - 0.5f) * 24.0f; }

// ESTIMATE. EQ Q: 0.25 .. 4, 0.5 = 1.
inline float eqQ (float x) { return 0.25f * std::pow (16.0f, clamp01 (x)); }

// ESTIMATE. EQ type: 3 steps in the order low shelf, high shelf, peak (2 is the Stacker default).
inline int eqMode (float x) { return std::clamp ((int) std::lround (clamp01 (x) * 2.0f), 0, 2); }

// Filter of the Clip Filter: 4 steps. The result is a ClipFilterMode (off, low, band, high pass).
// VERIFIED. Step 2 is high pass: "Stacker Kick STK 14" stores 0.6667 and Stacker shows "HP".
// ESTIMATE. Step 0 is "off" (the value of 90 % of the factory presets), step 1 is low pass and
// step 3 is band pass, the type that is left. The manual names only three filter types.
inline int clipFilterMode (float x)
{
    const int step = (int) std::lround (clamp01 (x) * 3.0f);
    return step == 2 ? 3 : step == 3 ? 2 : step;
}

// ESTIMATE. Distortion model: the presets use 11 values; the names of the Stacker models are not
// known. The range is split into three parts: tube, soft clip, fold.
inline int clipModel (float x) { return std::clamp ((int) (clamp01 (x) * 2.999f), 0, 2); }

// Waveform of the synth. The result is an index of waveNames() (sine, triangle, soft square).
// VERIFIED. Order on the Stacker control: triangle (left), sine (centre), square (right).
// ESTIMATE. The stored value is the position of the control. Stacker morphs between the shapes;
// the nearest one is used here, and the soft square only comes close to the square of Stacker.
inline int synthWave (float x)
{
    const int position = (int) std::lround (clamp01 (x) * 2.0f);
    return position == 0 ? 1 : position == 1 ? 0 : 2;
}

// ESTIMATE. True if the waveform is a mix of two shapes. Up to 0.02 next to a shape counts as the
// shape (plus 0.0005 for rounding): this includes the two most common values next to the sine
// (0.489 and 0.481). There is no clear gap in the values of the factory presets.
inline bool isSynthWaveMorph (float x)
{
    const float position = clamp01 (x) * 2.0f;
    return std::abs (position - std::round (position)) * 0.5f > 0.0205f;
}

// ESTIMATE. Noise filter of the synth: 4 steps, taken as low pass, band pass, high pass; the 4th
// step is read as band pass.
inline int noiseFilterMode (float x)
{
    const int step = (int) std::lround (clamp01 (x) * 3.0f);
    return step == 3 ? 1 : step;
}

// Modulation matrix.
// VERIFIED by the macro names of the factory presets: 'Source' 0.4 / 0.5 / 0.6 / 0.7 are the macros 1-4.
inline int modMacroIndex (float source)
{
    const int s = (int) std::lround (clamp01 (source) * 30.0f);
    return (s == 12 || s == 15 || s == 18 || s == 21) ? (s - 12) / 3 : -1;
}

// Target number ('Target' * 27) and channel ('Layer' * 5; 3 = synth).
inline int modTargetIndex (float target) { return (int) std::lround (clamp01 (target) * 27.0f); }
inline int modChannel (float layer) { return (int) std::lround (clamp01 (layer) * 5.0f); }

// ESTIMATE. 'Depth' 0.5 = none; 0 and 1 = the full range of the parameter down and up.
inline float modAmount (float depth) { return (clamp01 (depth) - 0.5f) * 2.0f; }

// ESTIMATE. Scatter: 'ScatterTimeRange' * 100 ms is the time of position 1.
inline float scatterRangeMs (float timeRange) { return clamp01 (timeRange) * 100.0f; }
} // namespace ds::stacker
