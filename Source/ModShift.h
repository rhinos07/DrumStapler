#pragma once

#include <array>

// Mod Shift of one layer (Stacker: ring modulator), after the Flanger and before the layer filter
// (calibration, packages 45 to 51):
// - Ring: y = (1 - m) x + m x sin (2 pi fc t), both sidebands at -6 dB each for m = 1.
// - Shift up: y = (1 - m) x + m * (x shifted up by fc), only the upper sideband (single sideband modulation).
// Both sides use the same carrier. The carrier runs freely; 'startPhase' gives its phase at the note.
namespace ds
{
enum class ModShiftMode { ring = 0, shiftUp };

struct ModShiftSetup
{
    bool on = false;
    ModShiftMode mode = ModShiftMode::ring;
    float carrierHz = 500.0f;
    double startPhase = 0.0;            // phase of the carrier at the start, in cycles
    float mix = 0.5f;                   // 0 = dry, 1 = wet
};

class ModShift
{
public:
    void start (const ModShiftSetup& setup, double sampleRate);
    void process (float& left, float& right) noexcept;
    bool isActive() const noexcept { return active; }

private:
    // 90 degree phase difference network (two chains of six 2nd order allpass sections, the form of
    // O. Niemitalo's Hilbert transformer with own coefficients): 'real' and 'imaginary' of the analytic signal.
    struct Allpass
    {
        float a = 0.0f, x1 = 0.0f, x2 = 0.0f, y1 = 0.0f, y2 = 0.0f;
        float process (float x) noexcept
        {
            const float y = a * (x + y2) - x2;
            x2 = x1; x1 = x;
            y2 = y1; y1 = y;
            return y;
        }
    };
    struct Hilbert
    {
        std::array<Allpass, 6> re, im;
        float reDelay = 0.0f;
        void reset (double sampleRate) noexcept;
        void process (float x, float& real, float& imag) noexcept;
    };

    ModShiftSetup setup;
    bool active = false;
    double phase = 0.0, phaseStep = 0.0;
    Hilbert left, right;
};
} // namespace ds
