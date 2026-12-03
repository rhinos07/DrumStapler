#pragma once

#include <cstdint>

// Digitize of one layer (Stacker: LoFi), the first insert effect, before the Clip Filter and the fader
// (calibration, packages 43, 44, 74, 76):
// input + noise (follows the level of the input) -> round to the grid of Bits -> hold for N samples (Rate)
// -> mix with the dry input. The hold grid runs freely from the start of processing, not from the note.
namespace ds
{
struct DigitizeSetup
{
    bool on = false;
    float bits = 0.0f;                  // control 0..1; 0 = no rounding
    float rate = 0.0f;                  // control 0..1; 0 = no hold, 1 = one value for the whole note
    float noise = 0.0f;                 // control 0..1
    float mix = 1.0f;                   // 0 = dry, 1 = wet; a macro can move it beyond 0..1
    std::int64_t clock = 0;             // samples since the start of processing, at the note
};

class Digitize
{
public:
    void start (const DigitizeSetup& setup, double sampleRate);
    void process (float& left, float& right) noexcept;
    bool isActive() const noexcept { return active; }
    // Samples it keeps sounding after the input ends: the noise fades with its envelope, a held value lasts.
    int tailSamples() const noexcept { return active ? tail : 0; }

    // Hold length in samples for the Rate control at a sample rate; 0 = one value for the whole note.
    static int holdSamples (float rate, double sampleRate) noexcept;
    // Distance of the grid of the Bits control (0 = no rounding).
    static float gridStep (float bits) noexcept;

private:
    DigitizeSetup setup;
    bool active = false;
    float step = 0.0f;
    int hold = 1;                       // samples per value; 0 = whole note
    int untilNext = 0;                  // samples until the next value is taken
    int sinceStart = 0;
    int tail = 0;
    float heldL = 0.0f, heldR = 0.0f;
    float envL = 0.0f, envR = 0.0f, envCoef = 0.0f;
    std::uint32_t random = 1;
};
} // namespace ds
