#include "StereoTools.h"
#include "StackerCalibration.h"

#include <cmath>

namespace ds
{
void StereoTools::prepare()
{
    delayLine.assign ((size_t) maxDelaySamples + 1, 0.0f);
    delayWrite = 0;
}

void StereoTools::start (const StereoSetup& newSetup, double sampleRate)
{
    setup = newSetup;
    setup.delaySamples = std::clamp (setup.delaySamples, -maxDelaySamples, maxDelaySamples);
    if (delayLine.size() < (size_t) maxDelaySamples + 1)
        setup.delaySamples = 0;
    anyActive = setup.stereoOn || setup.widthOn || setup.delaySamples != 0;

    mid = stacker::stereoWidthMid (setup.width);
    side = stacker::stereoWidthSide (setup.width);

    // Mono limit: 2nd order Butterworth (RBJ, Q 1/sqrt 2) high pass on the side and low pass on the mid.
    const double f = std::clamp ((double) setup.monoHz, 1.0, 0.49 * sampleRate);
    const double w0 = 2.0 * 3.14159265358979323846 * f / sampleRate;
    const double cs = std::cos (w0), alpha = std::sin (w0) / (2.0 * 0.70710678118654752440);
    const double a0 = 1.0 + alpha;
    auto set = [&] (Biquad& q, double b0, double b1, double b2)
    {
        q.b0 = (float) (b0 / a0); q.b1 = (float) (b1 / a0); q.b2 = (float) (b2 / a0);
        q.a1 = (float) (-2.0 * cs / a0); q.a2 = (float) ((1.0 - alpha) / a0);
        q.z1 = q.z2 = 0.0f;
    };
    set (sideHighPass, (1.0 + cs) / 2.0, -(1.0 + cs), (1.0 + cs) / 2.0);
    set (midLowPass, (1.0 - cs) / 2.0, 1.0 - cs, (1.0 - cs) / 2.0);

    std::fill (delayLine.begin(), delayLine.end(), 0.0f);
    delayWrite = 0;
}

void StereoTools::process (float& left, float& right) noexcept
{
    if (! anyActive)
        return;

    if (setup.stereoOn)
    {
        switch (setup.mode)
        {
            case StereoMode::swapped:   std::swap (left, right); break;
            case StereoMode::monoLeft:  right = left; break;
            case StereoMode::monoRight: left = right; break;
            case StereoMode::stereo:
            default: break;
        }
        if (setup.phaseLeft)  left = -left;
        if (setup.phaseRight) right = -right;
    }

    if (setup.widthOn)
    {
        const float m = 0.5f * (left + right), s = 0.5f * (left - right);
        const float s2 = side * sideHighPass.process (s);
        const float m2 = mid * m + 0.5f * side * midLowPass.process (m);
        left = m2 + s2;
        right = m2 - s2;
    }

    if (setup.delaySamples != 0)
    {
        const int n = (int) delayLine.size();
        float& delayed = setup.delaySamples < 0 ? left : right;
        const int d = tailSamples();
        delayLine[(size_t) delayWrite] = delayed;
        int read = delayWrite - d;
        if (read < 0)
            read += n;
        delayed = delayLine[(size_t) read];
        delayWrite = (delayWrite + 1) % n;
    }
}
} // namespace ds
