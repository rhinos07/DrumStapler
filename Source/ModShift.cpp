#include "ModShift.h"

#include <cmath>
#include <cstdlib>

namespace ds
{
namespace
{
    // VERIFIED (ERGEBNIS-OFFEN-54, -57): Stacker's 90 degree network, fitted to its impulse responses (rest 7e-9).
    // Each branch is a chain of six first order allpass sections H = (a - z^-1) / (1 - a z^-1) with fixed
    // coefficients per sample (also at 44.1 kHz), so the 90 degree band moves with the sample rate.
    constexpr double cosineBranch[6] = { 0.12101619, 0.70019644, 0.91578884, 0.97833335, 0.99463037, 0.99929157 };
    constexpr double sineBranch[6]   = { -0.46236656, 0.47255308, 0.83824061, 0.95706625, 0.98912756, 0.99754346 };
    constexpr double pi = 3.141592653589793238463;
    constexpr double twoPi = 2.0 * pi;
}

void ModShift::Hilbert::reset() noexcept
{
    for (size_t i = 0; i < re.size(); ++i)
    {
        re[i] = {};
        im[i] = {};
        re[i].a = cosineBranch[i];
        im[i].a = sineBranch[i];
    }
}

void ModShift::Hilbert::process (float x, float& real, float& imag) noexcept
{
    double r = x, i = x;
    for (auto& s : re) r = s.process (r);
    for (auto& s : im) i = s.process (i);
    real = (float) r;
    imag = (float) i;
}

void ModShift::start (const ModShiftSetup& newSetup, double sampleRate)
{
    setup = newSetup;
    active = setup.on && setup.mix > 0.0f;
    phaseStep = (double) setup.carrierHz / sampleRate;
    // VERIFIED (RB2-RB6, RQ6, RY7-RY9, RC, RP against Stacker with its pre-roll): Stacker's carrier is one sample
    // ahead of the other free running oscillators (delay modulation, flanger, Digitize), as if it had started one
    // sample before processing.
    phase = setup.startPhase + phaseStep;
    phase -= std::floor (phase);
    left.reset();
    right.reset();
}

void ModShift::process (float& l, float& r) noexcept
{
    if (! active)
        return;

    const double w = twoPi * phase;
    const float c = (float) std::cos (w), s = (float) std::sin (w);
    phase += phaseStep;
    phase -= std::floor (phase);

    float wetL, wetR;
    if (setup.mode == ModShiftMode::ring)
    {
        // VERIFIED (ERGEBNIS-OFFEN-51, RC5): a sine carrier, silent at 0 Hz.
        wetL = l * s;
        wetR = r * s;
    }
    else if (phaseStep == 0.0)
    {
        // VERIFIED (ERGEBNIS-OFFEN-54, RP1): at 0 Hz the shift passes the input through, without the network.
        wetL = l;
        wetR = r;
    }
    else
    {
        // VERIFIED (RP3, RP5, RP6 to 1e-6): y = (h_c * x) cos + (h_s * x) sin with the carrier phase of the ring
        // (ERGEBNIS-OFFEN-54 writes a minus; only the plus fits the recordings and shifts up). The dry part stays
        // as it is (RY7, RX1).
        float reL, imL, reR, imR;
        left.process (l, reL, imL);
        right.process (r, reR, imR);
        wetL = reL * c + imL * s;
        wetR = reR * c + imR * s;
    }
    l += (wetL - l) * setup.mix;
    r += (wetR - r) * setup.mix;
}
} // namespace ds
