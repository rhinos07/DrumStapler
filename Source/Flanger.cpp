#include "Flanger.h"

#include <algorithm>
#include <cmath>

namespace ds
{
void Flanger::prepare (double sampleRate)
{
    sr = sampleRate;
    size = (int) std::ceil ((maxDelayMs + hubMs) * 0.001 * sr) + 4;
    for (auto* line : { &wetLeft, &wetRight, &dryLeft, &dryRight })
        line->assign ((size_t) size, 0.0f);
    write = 0;
    active = false;
}

void Flanger::start (const FlangerSetup& newSetup, double sampleRate)
{
    if (sampleRate != sr || size == 0)
        prepare (sampleRate);
    setup = newSetup;
    active = setup.on && (setup.mix > 0.0f || setup.throughZero);    // VERIFIED (FY4, FY6): Through-Zero delays the dry signal also at mix 0
    if (! active)
        return;

    for (auto* line : { &wetLeft, &wetRight, &dryLeft, &dryRight })
        std::fill (line->begin(), line->end(), 0.0f);
    write = 0;
    delaySamples = std::clamp ((double) setup.delayMs, 0.0, maxDelayMs) * 0.001 * sr;
    hubSamples = std::clamp ((double) setup.depth, 0.0, 1.0) * hubMs * 0.001 * sr;
    phase = setup.startPhase;
    phaseStep = 1.0 / (std::max (0.001, setup.periodSeconds) * sr);
    holdSamples = (int) std::lround (std::max (0.0, setup.startDelaySeconds) * sr);
    randomIndex = setup.randomIndex;
    randomValue = randomStep (randomIndex);
    setup.feedback = std::clamp (setup.feedback, -0.9999f, 0.9999f);
}

float Flanger::randomStep (std::uint32_t index) noexcept
{
    // A fixed sequence (splitmix32), the same on every render. VERIFIED: steps lie evenly between 0.5 and 1.
    std::uint32_t z = index * 0x9e3779b9u + 0x7f4a7c15u;
    z = (z ^ (z >> 16)) * 0x85ebca6bu;
    z = (z ^ (z >> 13)) * 0xc2b2ae35u;
    z ^= z >> 16;
    const float r = (float) (z >> 8) / 16777216.0f;
    return 0.5f * (1.0f + r);
}

float Flanger::movement (FlangerShape shape, double phase, float randomValue) noexcept
{
    const double f = phase - std::floor (phase);
    switch (shape)
    {
        case FlangerShape::triangle: return (float) (f < 0.25 ? 0.5 + 2.0 * f : f < 0.75 ? 1.5 - 2.0 * f : 2.0 * f - 1.5);
        case FlangerShape::sawUp:    return (float) f;
        case FlangerShape::sawDown:  return (float) (1.0 - f);
        case FlangerShape::square:   return f < 0.5 ? 0.0f : 1.0f;
        case FlangerShape::random:   return randomValue;
        case FlangerShape::sine:
        default:                     return (float) (0.5 + 0.5 * std::sin (2.0 * 3.14159265358979323846 * f));
    }
}

float Flanger::read (const std::vector<float>& line, double delay, int newest) const noexcept
{
    const int whole = (int) delay;
    const float t = (float) (delay - whole);
    auto at = [&] (int k)
    {
        int i = write - k;
        if (i < 0) i += size;
        return line[(size_t) i];
    };
    const float y0 = at (whole), y1 = at (whole + 1);
    if (whole - 1 < newest)
        return y0 + (y1 - y0) * t;     // the newer neighbour is not there yet
    const float ym = at (whole - 1), y2 = at (whole + 2);
    // Catmull-Rom between y0 (delay 'whole') and y1 (one sample older).
    return y0 + 0.5f * t * ((y1 - ym) + t * ((2.0f * ym - 5.0f * y0 + 4.0f * y1 - y2) + t * (3.0f * (y0 - y1) + y2 - ym)));
}

void Flanger::process (float& left, float& right) noexcept
{
    if (! active)
        return;

    const float u = movement (setup.shape, phase, randomValue);
    if (holdSamples > 0)
        --holdSamples;
    else
    {
        const double before = std::floor (phase);
        phase += phaseStep;
        if (std::floor (phase) != before)
            randomValue = randomStep (++randomIndex);
    }

    double d = setup.throughZero ? delaySamples * (1.0 + setup.depth * (2.0 * u - 1.0)) : delaySamples + hubSamples * u;
    d = std::clamp (d, 0.0, (double) size - 3.0);
    const float g = setup.feedback;

    float wetL, wetR;
    if (g != 0.0f || d >= 1.0)
    {
        // Echoes repeat at the wet delay: the line holds the input plus g times the wet output.
        d = std::max (d, 1.0);
        wetL = read (wetLeft, d, 1);
        wetR = read (wetRight, d, 1);
        wetLeft[(size_t) write] = left + g * wetL;
        wetRight[(size_t) write] = right + g * wetR;
    }
    else
    {
        wetLeft[(size_t) write] = left;
        wetRight[(size_t) write] = right;
        wetL = read (wetLeft, d, 0);
        wetR = read (wetRight, d, 0);
    }

    float dryL = left, dryR = right;
    if (setup.throughZero)
    {
        dryLeft[(size_t) write] = left;
        dryRight[(size_t) write] = right;
        dryL = read (dryLeft, delaySamples, 0);
        dryR = read (dryRight, delaySamples, 0);
    }

    if (++write >= size)
        write = 0;

    left = dryL + (wetL - dryL) * setup.mix;
    right = dryR + (wetR - dryR) * setup.mix;
}

int Flanger::tailSamples() const noexcept
{
    if (! active)
        return 0;
    const double longest = setup.throughZero ? delaySamples * (1.0 + setup.depth) : delaySamples + hubSamples;
    const double g = std::abs ((double) setup.feedback);
    const double echoes = g > 1.0e-6 ? std::ceil (std::log (1.0e-4) / std::log (g)) : 0.0;
    return (int) std::min ((echoes + 1.0) * std::max (1.0, longest) + 2.0, 10.0 * sr);
}
} // namespace ds
