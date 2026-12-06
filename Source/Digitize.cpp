#include "Digitize.h"

#include <algorithm>
#include <cmath>
#include <iterator>

namespace ds
{
namespace
{
    // VERIFIED (ERGEBNIS-OFFEN-55, -57): samples per value at 48 kHz for the Rate control. Between the points
    // the length is interpolated (ESTIMATE). Above 0.9995 up to just below 1: ESTIMATE (480 at 1).
    struct HoldPoint { float rate; float samples; };
    constexpr HoldPoint holdTable[] = {
        { 0.0f / 32, 1 }, { 1.0f / 32, 2 }, { 2.0f / 32, 2 }, { 3.0f / 32, 3 }, { 4.0f / 32, 3 }, { 5.0f / 32, 4 },
        { 6.0f / 32, 4 }, { 7.0f / 32, 5 }, { 8.0f / 32, 6 }, { 9.0f / 32, 6 }, { 10.0f / 32, 7 }, { 11.0f / 32, 9 },
        { 12.0f / 32, 10 }, { 13.0f / 32, 11 }, { 14.0f / 32, 13 }, { 15.0f / 32, 15 }, { 16.0f / 32, 17 }, { 17.0f / 32, 20 },
        { 18.0f / 32, 23 }, { 19.0f / 32, 27 }, { 20.0f / 32, 31 }, { 21.0f / 32, 36 }, { 22.0f / 32, 42 }, { 23.0f / 32, 50 },
        { 24.0f / 32, 59 }, { 25.0f / 32, 71 }, { 26.0f / 32, 86 }, { 27.0f / 32, 105 }, { 28.0f / 32, 131 }, { 29.0f / 32, 167 },
        { 30.0f / 32, 222 }, { 31.0f / 32, 310 }, { 0.98f, 358 }, { 0.99f, 411 }, { 0.995f, 443 }, { 0.997f, 457 },
        { 0.998f, 464 }, { 0.9985f, 468 }, { 0.999f, 472 }, { 0.9995f, 476 }, { 1.0f, 480 } };

    // VERIFIED (ERGEBNIS-OFFEN-57): the envelope of the noise is |x| smoothed with 8.7 ms, up and down.
    constexpr double noiseEnvelopeSeconds = 0.0087;
    // VERIFIED (DY1 to DY4, DQ5): the hold is a time T, N = floor (T rate). T = (N48 + d) / 48 kHz with d = 0.5
    // up to Rate 0.875 and 0.2 at 0.999 lies inside every range measured at 44.1 kHz (one d does not fit all:
    // Rate 0.5 needs d >= 0.41, Rate 0.999 d < 0.38). Between and beyond: ESTIMATE.
    constexpr double measuredRate = 48000.0;
    double fraction (float rate) noexcept
    {
        if (rate <= 0.875f)
            return 0.5;
        return std::max (0.2, 0.5 - 0.3 * (double) (rate - 0.875f) / (0.999 - 0.875));
    }
    // VERIFIED (ERGEBNIS-OFFEN-55): at Rate 1 the value 32 samples after the note holds to the end.
    constexpr int wholeNoteSample = 32;
}

int Digitize::holdSamples (float rate, double sampleRate) noexcept
{
    if (rate <= 0.0f)
        return 1;
    if (rate >= 1.0f)
        return 0;
    size_t i = 1;
    while (i + 1 < std::size (holdTable) && holdTable[i].rate < rate)
        ++i;
    const auto& a = holdTable[i - 1];
    const auto& b = holdTable[i];
    const double t = (double) (rate - a.rate) / (double) (b.rate - a.rate);
    const double n48 = a.samples + t * (b.samples - a.samples);
    return std::max (1, (int) std::floor ((n48 + fraction (rate)) * sampleRate / measuredRate + 1.0e-9));
}

float Digitize::gridStep (float bits) noexcept
{
    // VERIFIED (ERGEBNIS-OFFEN-55): grid 0.5 (e^(2b) - 1) / (e^2 - 1) at the input of the layer.
    const double b = std::clamp ((double) bits, 0.0, 1.0);
    return (float) (0.5 * std::expm1 (2.0 * b) / std::expm1 (2.0));
}

void Digitize::start (const DigitizeSetup& newSetup, double sampleRate)
{
    setup = newSetup;
    step = gridStep (setup.bits);
    hold = holdSamples (setup.rate, sampleRate);
    active = setup.on && setup.mix != 0.0f && (step > 0.0f || hold != 1 || setup.noise > 0.0f);
    // The hold grid: a new value at every multiple of N samples since the start of processing.
    untilNext = hold > 1 ? (int) ((hold - setup.clock % hold) % hold) : 0;
    sinceStart = 0;
    heldL = heldR = 0.0f;
    envL = envR = 0.0f;
    envCoef = (float) (1.0 - std::exp (-1.0 / (noiseEnvelopeSeconds * sampleRate)));
    random = 1;
    // VERIFIED (BG16A): after the input the noise fades with its envelope (1e-7 after 100 ms): 20 time constants.
    tail = std::max (setup.noise > 0.0f ? (int) (20.0 * noiseEnvelopeSeconds * sampleRate) : 0, hold > 1 ? hold : 0);
}

void Digitize::process (float& left, float& right) noexcept
{
    if (! active)
        return;

    float l = left, r = right;
    if (setup.noise > 0.0f)
    {
        // VERIFIED (ERGEBNIS-OFFEN-57): noise = Noise 0.25 e u, u even in -1..1, added before the rounding.
        envL += (std::abs (l) - envL) * envCoef;
        envR += (std::abs (r) - envR) * envCoef;
        random = random * 1664525u + 1013904223u;
        const float u = (float) (random >> 8) * (2.0f / 16777216.0f) - 1.0f;    // ESTIMATE: the same u on both sides
        l += setup.noise * 0.25f * envL * u;
        r += setup.noise * 0.25f * envR * u;
    }
    if (step > 0.0f)
    {
        l = step * std::floor (l / step + 0.5f);
        r = step * std::floor (r / step + 0.5f);
    }
    if (hold == 0)
    {
        if (sinceStart == wholeNoteSample)
        {
            heldL = l;
            heldR = r;
        }
        if (sinceStart <= wholeNoteSample)
            ++sinceStart;
        l = heldL;
        r = heldR;
    }
    else if (hold > 1)
    {
        if (untilNext == 0)
        {
            heldL = l;
            heldR = r;
            untilNext = hold;
        }
        --untilNext;
        l = heldL;
        r = heldR;
    }
    left += (l - left) * setup.mix;
    right += (r - right) * setup.mix;
}
} // namespace ds
