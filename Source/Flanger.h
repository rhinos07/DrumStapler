#pragma once

#include <cstdint>
#include <vector>

// Flanger of one layer, as in Stacker (calibration, packages 50 to 60):
// - Normal: dry undelayed, wet delayed by D + H * u, with u the movement 0..1 and H = 25 ms * depth.
// - Through-zero: dry delayed by D, wet by D * (1 + depth * (2u - 1)); wet minus dry goes through zero.
// - Feedback: each round trip multiplies by g (negative with the 'negative' switch); echoes follow the wet delay.
// - Movement: one of six shapes with a period in seconds; both sides move together.
namespace ds
{
enum class FlangerShape { sine = 0, triangle, sawUp, sawDown, square, random };

struct FlangerSetup
{
    bool on = false;
    bool throughZero = false;
    float delayMs = 1.0f;               // D
    float depth = 0.1f;                 // a, 0..1
    FlangerShape shape = FlangerShape::sine;
    double periodSeconds = 1.128;
    double startPhase = 0.0;            // in periods, where the movement starts
    std::uint32_t randomIndex = 0;      // step of the fixed random sequence at the start
    double startDelaySeconds = 0.0;     // the movement holds this long before it runs (1 ms with Retrigger)
    float feedback = 0.0f;              // g per round trip, -1..1
    float mix = 0.5f;                   // 0 = dry, 1 = wet, linear (VERIFIED, ERGEBNIS-OFFEN-56)
};

class Flanger
{
public:
    static constexpr double maxDelayMs = 125.0;    // D: 25 ms with the control, up to 125 ms with a macro (ESTIMATE)
    static constexpr double hubMs = 25.0;           // 1200 samples at 48 kHz for depth 1

    void prepare (double sampleRate);
    void start (const FlangerSetup& setup, double sampleRate);
    void process (float& left, float& right) noexcept;
    bool isActive() const noexcept { return active; }

    // Samples the flanger keeps sounding after its input ends (longest delay and the feedback down to -80 dB).
    int tailSamples() const noexcept;

    // Position 0..1 of the movement at the phase p (in periods) for a shape; 'randomValue' for the random steps.
    static float movement (FlangerShape shape, double phase, float randomValue) noexcept;
    // Value 0.5..1 of the random step 'index' of the fixed sequence.
    static float randomStep (std::uint32_t index) noexcept;

private:
    // Cubic (Catmull-Rom) interpolation, as in Stacker: echoes between two samples keep 0.996 of their height
    // at 0.04 samples (FW11), where a linear one keeps 0.96. 'newest' is the delay of the newest sample in the line.
    float read (const std::vector<float>& line, double delaySamples, int newest) const noexcept;

    FlangerSetup setup;
    bool active = false;
    double sr = 48000.0;
    double phase = 0.0, phaseStep = 0.0;
    int holdSamples = 0;
    std::uint32_t randomIndex = 0;
    float randomValue = 0.75f;
    double delaySamples = 0.0, hubSamples = 0.0;
    std::vector<float> wetLeft, wetRight, dryLeft, dryRight;
    int write = 0, size = 0;
};
} // namespace ds
