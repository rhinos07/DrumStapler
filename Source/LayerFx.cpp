#include "LayerFx.h"
#include "StackerCalibration.h"

namespace ds
{
// Coefficients from the "Audio EQ Cookbook" (R. Bristow-Johnson).
void EqBand::set (const EqBandSetup& setup, double sampleRate) noexcept
{
    reset();
    active = std::abs (setup.gainDb) > 0.01f;
    if (! active)
        return;

    const double freq = juce::jlimit (20.0, sampleRate * 0.45, (double) setup.freq);
    // Stacker's peak EQ goes down to Q 0.03 (10 octaves); the lowest value of the control is 0.03.
    const double q = juce::jlimit (0.02, 20.0, (double) setup.q);
    const double a = std::pow (10.0, (double) setup.gainDb / 40.0);
    const double w = juce::MathConstants<double>::twoPi * freq / sampleRate;
    const double cosW = std::cos (w), sinW = std::sin (w);
    const double alpha = sinW / (2.0 * q);
    double nb0, nb1, nb2, na0, na1, na2;

    if (setup.mode == EqMode::peak)
    {
        nb0 = 1.0 + alpha * a;  nb1 = -2.0 * cosW;  nb2 = 1.0 - alpha * a;
        na0 = 1.0 + alpha / a;  na1 = -2.0 * cosW;  na2 = 1.0 - alpha / a;
    }
    else
    {
        // The shelves take their own Q from the same control (calibration B7).
        const double shelfAlpha = sinW / (2.0 * stacker::eqShelfQ ((double) setup.q));
        const double k = 2.0 * std::sqrt (a) * shelfAlpha;
        const double sign = setup.mode == EqMode::lowShelf ? 1.0 : -1.0;
        nb0 = a * ((a + 1.0) - sign * (a - 1.0) * cosW + k);
        nb1 = sign * 2.0 * a * ((a - 1.0) - sign * (a + 1.0) * cosW);
        nb2 = a * ((a + 1.0) - sign * (a - 1.0) * cosW - k);
        na0 = (a + 1.0) + sign * (a - 1.0) * cosW + k;
        na1 = -sign * 2.0 * ((a - 1.0) + sign * (a + 1.0) * cosW);
        na2 = (a + 1.0) + sign * (a - 1.0) * cosW - k;
    }

    b0 = (float) (nb0 / na0);  b1 = (float) (nb1 / na0);  b2 = (float) (nb2 / na0);
    a1 = (float) (na1 / na0);  a2 = (float) (na2 / na0);
}

void LayerFx::prepare (const juce::dsp::ProcessSpec& spec)
{
    filter.prepare (spec);
    flanger.prepare (spec.sampleRate);
}

void LayerFx::start (const LayerFxSetup& newSetup, double sampleRate)
{
    setup = newSetup;

    eqActive = false;
    for (size_t i = 0; i < bands.size(); ++i)
    {
        if (setup.eqOn)
            bands[i].set (setup.bands[i], sampleRate);
        else
            bands[i].active = false;
        eqActive |= bands[i].active;
    }

    filter.reset();
    filterActive = setup.clipOn && setup.filterMode != ClipFilterMode::off;
    if (filterActive)
    {
        filter.setType (setup.filterMode == ClipFilterMode::lowPass ? juce::dsp::StateVariableTPTFilterType::lowpass
                        : setup.filterMode == ClipFilterMode::bandPass ? juce::dsp::StateVariableTPTFilterType::bandpass
                                                                       : juce::dsp::StateVariableTPTFilterType::highpass);
        filter.setCutoffFrequency (juce::jlimit (20.0f, (float) (sampleRate * 0.45), setup.cutoff));
        filter.setResonance (juce::jlimit (0.3f, 10.0f, setup.resonance));
    }
    tubePre.set (stacker::tubePreHighPassHz, sampleRate);
    tubePost.set (stacker::tubePostHighPassHz, sampleRate);
    updateClipActive();
    digitize.start (setup.digitize, sampleRate);
    flanger.start (setup.flanger, sampleRate);
    modShift.start (setup.modShift, sampleRate);
}

void LayerFx::setClip (float drive, float cutoff, double sampleRate) noexcept
{
    setup.drive = drive;
    setup.cutoff = cutoff;
    if (filterActive)
        filter.setCutoffFrequency (juce::jlimit (20.0f, (float) (sampleRate * 0.45), cutoff));
    updateClipActive();
}

// The tube acts also at drive 0 (VERIFIED, C8); the other models do nothing there.
void LayerFx::updateClipActive() noexcept
{
    clipActive = setup.clipOn && (filterActive || setup.model == ClipModel::tube || setup.drive > 0.001f) && setup.mix > 0.001f;
}

void LayerFx::HighPass::set (double hz, double sampleRate) noexcept
{
    const double k = std::tan (juce::MathConstants<double>::pi * hz / sampleRate);
    b0 = (float) (1.0 / (1.0 + k));
    a1 = (float) ((k - 1.0) / (k + 1.0));
    x1 = {};
    y1 = {};
}

// Tube (Stacker model 0): high pass, measured curve, high pass (StackerCalibration.h, tubeCurve).
float LayerFx::tube (float x, size_t channel) noexcept
{
    return tubePost.process (stacker::tubeCurve (setup.drive, tubePre.process (x, channel)), channel);
}

// Soft clip and fold (ESTIMATE): drive 0..1 = 0..30 dB gain into the curve. The output is turned down by half of
// that gain (in dB), so that the level stays in a useful range. Tube: the measured static curve.
float LayerFx::shape (ClipModel model, float x, float drive) noexcept
{
    if (model == ClipModel::tube)
        return stacker::tubeCurve (drive, x);
    const float gain = std::pow (10.0f, drive * 30.0f / 20.0f);
    const float in = x * gain;
    float out;
    switch (model)
    {
        case ClipModel::softClip:
        {
            const float c = juce::jlimit (-1.0f, 1.0f, in);
            out = 1.5f * (c - c * c * c / 3.0f);
            break;
        }
        case ClipModel::fold:
            out = std::sin (in * juce::MathConstants<float>::halfPi);
            break;
        case ClipModel::tube:
        default:
            out = in;
            break;
    }
    return out / std::sqrt (gain);
}

void LayerFx::process (float& left, float& right) noexcept
{
    digitize.process (left, right);

    if (clipActive)
        processClip (left, right);

    if (eqActive)
        for (auto& band : bands)
            if (band.active)
            {
                left = band.process (left, 0);
                right = band.process (right, 1);
            }

    flanger.process (left, right);
    modShift.process (left, right);
}

void LayerFx::processClip (float& left, float& right) noexcept
{
    float l = left, r = right;
    if (filterActive && ! setup.filterPost)
    {
        l = filter.processSample (0, l);
        r = filter.processSample (1, r);
    }
    if (setup.model == ClipModel::tube)
    {
        l = tube (l, 0);
        r = tube (r, 1);
    }
    else if (setup.drive > 0.001f)
    {
        l = shape (setup.model, l, setup.drive);
        r = shape (setup.model, r, setup.drive);
    }
    if (filterActive && setup.filterPost)
    {
        l = filter.processSample (0, l);
        r = filter.processSample (1, r);
    }
    left += (l - left) * setup.mix;
    right += (r - right) * setup.mix;
}
} // namespace ds
