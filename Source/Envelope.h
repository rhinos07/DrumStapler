#pragma once

#include "CurveShape.h"
#include <algorithm>
#include <array>
#include <cmath>

// Multi-point envelope (up to 8 points) for the amp and pitch envelopes of the layers.
// This header has no JUCE dependency.
namespace ds
{
constexpr int maxEnvPoints = 8;

// Shape of an envelope over the phase 0..1.
// Point i has a level and a position. Segment i runs from point i to point i + 1.
// After the last point the level of the last point holds.
struct EnvelopeShape
{
    int numPoints = 2;
    std::array<float, maxEnvPoints> level { 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f };
    std::array<float, maxEnvPoints> pos   { 0.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f };
    std::array<float, maxEnvPoints> curve { 0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f };   // 0.5 = linear

    // Range of the curve control: at 0 and 1 the exponent is 2^-curveOctaves and 2^+curveOctaves.
    static constexpr float curveOctaves = 4.0f;

    // Brings the values into the valid range: 1..8 points, first point at 0, positions rising.
    void sanitise() noexcept
    {
        numPoints = std::clamp (numPoints, 1, maxEnvPoints);
        pos[0] = 0.0f;
        for (int i = 1; i < maxEnvPoints; ++i)
            pos[(size_t) i] = std::clamp (pos[(size_t) i], pos[(size_t) i - 1], 1.0f);
        for (auto& c : curve)
            c = std::clamp (c, 0.0f, 1.0f);
    }

    // Curve below 0.5: the segment moves fast first. Curve above 0.5: slow first.
    static float shapeSegment (float u, float c) noexcept
    {
        if (std::abs (c - 0.5f) < 0.001f)
            return u;
        return std::pow (u, std::exp2 ((c - 0.5f) * 2.0f * curveOctaves));
    }

    float valueAt (float phase) const noexcept
    {
        const int last = numPoints - 1;
        if (phase <= 0.0f || last <= 0)
            return level[0];

        for (int i = 0; i < last; ++i)
        {
            const float end = pos[(size_t) i + 1];
            if (phase < end)
            {
                const float start = pos[(size_t) i];
                const float u = (phase - start) / (end - start);   // end > start because phase >= start
                const float a = level[(size_t) i], b = level[(size_t) i + 1];
                return a + (b - a) * shapeSegment (u, curve[(size_t) i]);
            }
        }
        return level[(size_t) last];
    }

    //--- Curves of Stacker (switch 'stackerCurves' of the sound, see KALIBRIERUNG-AUFTRAG-MAC.md step 3)

    // VERIFIED (pitch envelopes): the line of a segment is S (u, 16 (curve - 0.5)).
    static double stackerSegment (float u, float c) noexcept
    {
        return expShape ((double) u, 16.0 * ((double) c - 0.5));
    }

    // Segment that contains 'phase' and the share 'u' within it.
    // -1: at the start or with only one point (the level of the first point holds).
    // numPoints - 1: after the last point.
    int locate (float phase, float& u) const noexcept
    {
        u = 0.0f;
        const int last = numPoints - 1;
        if (phase <= 0.0f || last <= 0)
            return -1;
        for (int i = 0; i < last; ++i)
        {
            const float end = pos[(size_t) i + 1];
            if (phase < end)
            {
                const float start = pos[(size_t) i];
                u = (phase - start) / (end - start);   // end > start because phase >= start
                return i;
            }
        }
        return last;
    }

    // Amp envelope of Stacker (ESTIMATE, matches the measurements within 0.2 dB from level 1 to the end).
    // The levels are gains g (0..1). Between two points y = 0.999 g + 0.001 changes geometrically along
    // the segment line. With more than one point the last point is always 0, whatever level it stores.
    float stackerGainAt (float phase) const noexcept
    {
        float u = 0.0f;
        const int i = locate (phase, u);
        const int last = numPoints - 1;
        if (i < 0)
            return level[0];
        if (i >= last)
            return 0.0f;
        auto y = [this, last] (int k)
        {
            const double g = k == last ? 0.0 : std::clamp ((double) level[(size_t) k], 0.0, 1.0);
            return 0.999 * g + 0.001;
        };
        const double ya = y (i), yb = y (i + 1);
        const double value = ya * std::pow (yb / ya, stackerSegment (u, curve[(size_t) i]));
        return (float) std::max (0.0, (value - 0.001) / 0.999);
    }

    // Pitch envelope of the sample layers in Stacker (VERIFIED): the levels are semitones, the line
    // is straight in playback speed. Returns the factor of the playback speed.
    double stackerSpeedAt (float phase) const noexcept
    {
        float u = 0.0f;
        const int i = locate (phase, u);
        if (i < 0)
            return std::exp2 ((double) level[0] / 12.0);
        if (i >= numPoints - 1)
            return std::exp2 ((double) level[(size_t) i] / 12.0);
        const double a = std::exp2 ((double) level[(size_t) i] / 12.0);
        const double b = std::exp2 ((double) level[(size_t) i + 1] / 12.0);
        return a + (b - a) * stackerSegment (u, curve[(size_t) i]);
    }

    // Pitch envelope of the synth in Stacker (VERIFIED): the line is straight in semitones.
    float stackerSemitonesAt (float phase) const noexcept
    {
        float u = 0.0f;
        const int i = locate (phase, u);
        if (i < 0)
            return level[0];
        if (i >= numPoints - 1)
            return level[(size_t) i];
        const double a = level[(size_t) i], b = level[(size_t) i + 1];
        return (float) (a + (b - a) * stackerSegment (u, curve[(size_t) i]));
    }
};

// How a layer uses an envelope.
enum class EnvelopeMode
{
    simple = 0,   // simple controls: attack / hold / decay, or the pitch sweep of the synth
    shape,        // multi-point envelope
    off           // amp: full level until the sample ends; pitch: no change
};

// Number of the synth in an EnvelopeSet. Channels 0..2 are the sample layers.
constexpr int envSynthChannel = 3;

// Allowed modes:            sample layers          synth
//   amp envelope            simple, shape, off     simple, shape (an oscillator has no end of its own)
//   pitch envelope          shape, off             simple, shape
inline bool isEnvelopeModeAllowed (bool pitch, int channel, EnvelopeMode mode) noexcept
{
    switch (mode)
    {
        case EnvelopeMode::shape:  return true;
        case EnvelopeMode::simple: return ! pitch || channel == envSynthChannel;
        case EnvelopeMode::off:    return channel != envSynthChannel;
        default:                   return false;
    }
}

// The mode of an envelope that is not a multi-point envelope in a state without modes (older versions).
inline EnvelopeMode defaultEnvelopeMode (bool pitch, int channel) noexcept
{
    return pitch && channel != envSynthChannel ? EnvelopeMode::off : EnvelopeMode::simple;
}

struct LayerEnvelope
{
    EnvelopeMode mode = EnvelopeMode::simple;
    float lengthMs = 500.0f;
    EnvelopeShape shape;

    bool usesShape() const noexcept { return mode == EnvelopeMode::shape; }
};

// All envelopes of a sound. Index: 0..2 = sample layers, 3 = synth.
// Amp levels are gains (0..1). Pitch levels are semitones relative to the layer pitch.
struct EnvelopeSet
{
    static constexpr int numEnvChannels = 4;
    std::array<LayerEnvelope, numEnvChannels> amp;
    std::array<LayerEnvelope, numEnvChannels> pitch;

    // The envelopes use the curves of Stacker (stackerGainAt, stackerSpeedAt, stackerSemitonesAt)
    // instead of valueAt. On after a Stacker import; off in new sounds and in states without it.
    bool stackerCurves = false;

    // 'SynthAmp' of the imported Stacker sound (stored value 0..1). Only used with stackerCurves; 1 elsewhere.
    float stackerSynthAmp = 1.0f;

    EnvelopeSet() noexcept { sanitiseModes(); }

    // Replaces modes that are not allowed by the default mode.
    void sanitiseModes() noexcept
    {
        for (int ch = 0; ch < numEnvChannels; ++ch)
        {
            auto& a = amp[(size_t) ch];
            auto& p = pitch[(size_t) ch];
            if (! isEnvelopeModeAllowed (false, ch, a.mode))
                a.mode = defaultEnvelopeMode (false, ch);
            if (! isEnvelopeModeAllowed (true, ch, p.mode))
                p.mode = defaultEnvelopeMode (true, ch);
        }
    }
};
} // namespace ds
