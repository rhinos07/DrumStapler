#include "ModShift.h"

#include <cmath>
#include <cstdlib>

namespace ds
{
namespace
{
    // Corner frequencies f in Hz of the sections y = c (x + y[n-2]) - x[n-2], c = e^(-4 pi f / sr), one set per
    // sample rate, fitted (minimax over 20 Hz to 20 kHz) for a 90 degree difference between the chains. The other
    // sideband stays below -61 / -60 / -57 / -53 dB at 44.1 / 48 / 88.2 / 96 kHz (Stacker: -56 to -62 dB at 48 kHz).
    struct Network { double rate; double re[6]; double im[6]; };
    constexpr Network networks[] = {
        { 44100.0, { 4125.966332, 1199.229682, 368.140793, 113.884241, 34.479956, 5.190807 },
                   { 8337.908409, 2194.690280, 663.093868, 204.685058, 63.253424, 17.140718 } },
        { 48000.0, { 5823.098206, 1838.098070, 559.720982, 168.063036, 46.771164, 6.447637 },
                   { 10790.178846, 3281.969665, 1016.938286, 307.745820, 90.198741, 22.046356 } },
        { 88200.0, { 9003.376629, 2429.640676, 645.460997, 174.735159, 46.517989, 6.403958 },
                   { 17857.011451, 4699.240013, 1249.878495, 334.975028, 91.016291, 21.869231 } },
        { 96000.0, { 8647.479493, 2364.373049, 664.106041, 186.343061, 50.271303, 6.887776 },
                   { 17772.769181, 4484.954685, 1252.301050, 352.118093, 97.942922, 23.600890 } },
    };
    constexpr double pi = 3.141592653589793238463;
    constexpr double twoPi = 2.0 * pi;
}

void ModShift::Hilbert::reset (double sampleRate) noexcept
{
    // The set of the nearest sample rate (above 96 kHz the 96 kHz set, then the other sideband rises).
    const Network* n = &networks[0];
    for (const auto& candidate : networks)
        if (std::abs (candidate.rate - sampleRate) < std::abs (n->rate - sampleRate))
            n = &candidate;
    for (size_t i = 0; i < re.size(); ++i)
    {
        re[i] = {};
        im[i] = {};
        re[i].a = (float) std::exp (-4.0 * pi * n->re[i] / sampleRate);
        im[i].a = (float) std::exp (-4.0 * pi * n->im[i] / sampleRate);
    }
    reDelay = 0.0f;
}

void ModShift::Hilbert::process (float x, float& real, float& imag) noexcept
{
    float r = x, i = x;
    for (auto& s : re) r = s.process (r);
    for (auto& s : im) i = s.process (i);
    real = reDelay;     // the first chain is one sample late to the second
    reDelay = r;
    imag = i;
}

void ModShift::start (const ModShiftSetup& newSetup, double sampleRate)
{
    setup = newSetup;
    active = setup.on && setup.mix > 0.0f;
    phase = setup.startPhase - std::floor (setup.startPhase);
    phaseStep = (double) setup.carrierHz / sampleRate;
    left.reset (sampleRate);
    right.reset (sampleRate);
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
    else
    {
        // Single sideband with the sine carrier: re sin - im cos keeps only f + fc with this network (tested).
        float reL, imL, reR, imR;
        left.process (l, reL, imL);
        right.process (r, reR, imR);
        wetL = reL * s - imL * c;
        wetR = reR * s - imR * c;
        // VERIFIED (RY7, RX1): the dry part stays as it is (phase 0 at 1 kHz).
    }
    l += (wetL - l) * setup.mix;
    r += (wetR - r) * setup.mix;
}
} // namespace ds
