#pragma once

#include <array>
#include <vector>

// Stereo tools of a sample layer, in the order of Stacker: Matrix -> Phase -> Width with mono limit -> Sample Delay.
// Matrix and Phase act only with 'stereoOn', Width only with 'widthOn'; the delay always acts.
namespace ds
{
enum class StereoMode { stereo = 0, swapped, monoLeft, monoRight };

struct StereoSetup
{
    bool stereoOn = false;
    StereoMode mode = StereoMode::stereo;
    bool phaseLeft = false, phaseRight = false;
    bool widthOn = false;
    float width = 0.5f;                 // 0..1, 0.5 = unchanged above the mono limit
    float monoHz = 20.0f;               // below it the layer is mono
    int delaySamples = 0;               // < 0 delays the left side, > 0 the right side
};

class StereoTools
{
public:
    static constexpr int maxDelaySamples = 10000;

    void prepare();
    void start (const StereoSetup& setup, double sampleRate);
    void process (float& left, float& right) noexcept;

    // Samples the layer keeps sounding after its source ends (the delayed side).
    int tailSamples() const noexcept { return setup.delaySamples < 0 ? -setup.delaySamples : setup.delaySamples; }

private:
    // Biquad, transposed direct form 2, one channel.
    struct Biquad
    {
        float b0 = 1.0f, b1 = 0.0f, b2 = 0.0f, a1 = 0.0f, a2 = 0.0f, z1 = 0.0f, z2 = 0.0f;
        float process (float x) noexcept
        {
            const float y = b0 * x + z1;
            z1 = b1 * x - a1 * y + z2;
            z2 = b2 * x - a2 * y;
            return y;
        }
    };

    StereoSetup setup;
    bool anyActive = false;
    float mid = 1.0f, side = 1.0f;
    Biquad sideHighPass, midLowPass;
    std::vector<float> delayLine;
    int delayWrite = 0;
};
} // namespace ds
