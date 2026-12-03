#include "DrumVoice.h"
#include "StackerCalibration.h"
#include <limits>

namespace ds
{
namespace
{
    // 4-point Hermite interpolation. 'getSample' clamps the index.
    inline float readHermite (const float* data, int numFrames, double pos)
    {
        const int i = (int) pos;
        const float frac = (float) (pos - (double) i);
        auto at = [data, numFrames] (int idx) { return data[juce::jlimit (0, numFrames - 1, idx)]; };
        const float xm1 = at (i - 1), x0 = at (i), x1 = at (i + 1), x2 = at (i + 2);
        const float c1 = 0.5f * (x1 - xm1);
        const float c2 = xm1 - 2.5f * x0 + 2.0f * x1 - 0.5f * x2;
        const float c3 = 0.5f * (x2 - xm1) + 1.5f * (x0 - x1);
        return ((c3 * frac + c2) * frac + c1) * frac + x0;
    }

    // Coefficient for an exponential decay that falls by 60 dB over 'samples'.
    inline float decayCoefFor (float samples)
    {
        return std::exp (-6.9078f / juce::jmax (1.0f, samples));
    }

    inline int envSamples (const LayerEnvelope& e, double sampleRate)
    {
        return juce::jmax (1, (int) std::lround (e.lengthMs * 0.001 * sampleRate));
    }

    // Short fades for the multi-point envelope: they avoid a click when the envelope
    // starts above 0 inside a sample or ends above 0.
    constexpr int envEdgeSamples = 32;
    inline float envEndFade (int t, int length)
    {
        const int left = length - t;
        return left >= envEdgeSamples ? 1.0f : (float) left / (float) envEdgeSamples;
    }

}

void ChannelFilter::prepare (const juce::dsp::ProcessSpec& spec)
{
    highPass.prepare (spec);
    lowPass.prepare (spec);
    highPass.setType (juce::dsp::StateVariableTPTFilterType::highpass);
    lowPass.setType (juce::dsp::StateVariableTPTFilterType::lowpass);
}

void ChannelFilter::start (const ChannelFilterSetup& setup, double sampleRate)
{
    active = setup.on;
    highPass.reset();
    lowPass.reset();
    if (! active)
        return;

    const float limit = (float) (sampleRate * 0.45);
    highPass.setCutoffFrequency (juce::jlimit (20.0f, limit, setup.lowCut));
    highPass.setResonance (setup.lowRes);
    lowPass.setCutoffFrequency (juce::jlimit (20.0f, limit, setup.highCut));
    lowPass.setResonance (setup.highRes);
}

void ChannelFilter::process (float& left, float& right) noexcept
{
    if (! active)
        return;
    left  = lowPass.processSample (0, highPass.processSample (0, left));
    right = lowPass.processSample (1, highPass.processSample (1, right));
}

void DrumVoice::prepare (double newSampleRate, int maxBlockSize)
{
    sampleRate = newSampleRate;
    juce::dsp::ProcessSpec spec { sampleRate, (juce::uint32) maxBlockSize, 2 };
    for (auto& layer : sampleLayers)
    {
        layer.filter.prepare (spec);
        layer.fx.prepare (spec);
    }
    synthLayer.fx.prepare (spec);
    synthLayer.noiseFilter.prepare (spec);
    synthLayer.filter.prepare (spec);
    scratch.setSize (2, maxBlockSize);
    kill();
}

void DrumVoice::start (int newNote, const VoiceSetup& setup, juce::uint32 seed)
{
    note = newNote;
    active = false;
    fading = false;
    fadeGain = 1.0f;
    fadeStep = 0.0f;

    const float nyquistLimit = (float) (sampleRate * 0.45);

    for (int i = 0; i < numSampleLayers; ++i)
    {
        auto& s = sampleLayers[(size_t) i];
        s.setup = setup.layers[(size_t) i];
        s.running = s.setup.active && s.setup.data != nullptr && s.setup.data->numFrames() > 1
                    && s.setup.startPos < (double) (s.setup.data->numFrames() - 1);
        s.setup.data = s.running ? s.setup.data : nullptr;

        if (! s.running)
            continue;

        s.pos = s.setup.startPos;
        s.t = 0;
        s.delay = s.setup.delaySamples;
        s.env = 0.0f;
        s.decayCoef = decayCoefFor ((float) s.setup.decaySamples);
        s.setup.ampEnv.shape.sanitise();
        s.setup.pitchEnv.shape.sanitise();
        s.ampEnvSamples = envSamples (s.setup.ampEnv, sampleRate);
        s.pitchEnvStep = 1.0f / (float) envSamples (s.setup.pitchEnv, sampleRate);

        // Avoid a click when the sample does not start at its first frame.
        if (s.setup.startPos > 0.0)
            s.setup.attackSamples = juce::jmax (s.setup.attackSamples, 16);

        s.filter.start (s.setup.filter, sampleRate);
        s.fx.start (s.setup.fx, sampleRate);
        active = true;
    }

    auto& y = synthLayer;
    y.setup = setup.synth;
    y.running = y.setup.active;
    if (y.running)
    {
        y.phase = 0.0;
        y.t = 0;
        y.delay = y.setup.delaySamples;
        y.ampEnv = 1.0f;
        y.ampDecayCoef = decayCoefFor ((float) y.setup.decaySamples);
        y.noiseEnv = 1.0f;
        y.noiseCoef = decayCoefFor (y.setup.noiseDecaySamples);
        y.pitchEnv = 1.0f;
        y.pitchCoef = std::exp (-3.0f / juce::jmax (1.0f, y.setup.pitchDecaySamples));
        y.clickEnv = 1.0f;
        y.clickCoef = decayCoefFor ((float) (0.003 * sampleRate));
        y.clickPhase = 0.0;
        y.setup.ampEnv.shape.sanitise();
        y.setup.pitchEnv.shape.sanitise();
        y.ampEnvSamples = envSamples (y.setup.ampEnv, sampleRate);
        y.pitchEnvStep = 1.0f / (float) envSamples (y.setup.pitchEnv, sampleRate);
        y.random.setSeed ((juce::int64) seed);
        y.noiseFilter.reset();
        y.noiseFilter.setType (y.setup.noiseMode == 0 ? juce::dsp::StateVariableTPTFilterType::lowpass
                               : y.setup.noiseMode == 2 ? juce::dsp::StateVariableTPTFilterType::highpass
                                                        : juce::dsp::StateVariableTPTFilterType::bandpass);
        y.noiseFilter.setCutoffFrequency (juce::jlimit (20.0f, nyquistLimit, y.setup.noiseTone));
        // With the switch the band pass has the Q of Stacker (-3 dB in the centre); before, it was wider.
        y.noiseFilter.setResonance (y.setup.noiseMode == 1 ? (y.setup.stackerCurves ? stacker::noiseFilterQ : 0.9f) : 0.707f);
        y.filter.start (y.setup.filter, sampleRate);
        y.fx.start (y.setup.fx, sampleRate);
        active = true;
    }
}

void DrumVoice::choke()
{
    if (! active || fading)
        return;
    fading = true;
    fadeStep = 1.0f / (float) juce::jmax (1.0, 0.005 * sampleRate);  // 5 ms fade
}

void DrumVoice::kill()
{
    active = false;
    fading = false;
    note = -1;
    for (auto& s : sampleLayers)
    {
        s.running = false;
        s.setup.data = nullptr;   // releases the sample reference
    }
    synthLayer.running = false;
}

void DrumVoice::render (juce::AudioBuffer<float>& out, int startSample, int numSamples, float* channelPeaks)
{
    if (! active || numSamples <= 0)
        return;

    jassert (numSamples <= scratch.getNumSamples());
    scratch.clear (0, numSamples);
    auto* left = scratch.getWritePointer (0);
    auto* right = scratch.getWritePointer (1);

    bool anyRunning = false;
    const float fadeNow = fading ? fadeGain : 1.0f;
    for (size_t i = 0; i < sampleLayers.size(); ++i)
    {
        auto& s = sampleLayers[i];
        if (s.running)
        {
            float peak = 0.0f;
            anyRunning |= renderSampleLayer (s, left, right, numSamples, peak);
            channelPeaks[i] = juce::jmax (channelPeaks[i], peak * fadeNow);
        }
    }

    if (synthLayer.running)
    {
        float peak = 0.0f;
        anyRunning |= renderSynthLayer (synthLayer, left, right, numSamples, peak);
        channelPeaks[synthChannel] = juce::jmax (channelPeaks[synthChannel], peak * fadeNow);
    }

    if (fading)
    {
        for (int i = 0; i < numSamples; ++i)
        {
            left[i] *= fadeGain;
            right[i] *= fadeGain;
            fadeGain = juce::jmax (0.0f, fadeGain - fadeStep);
        }
        if (fadeGain <= 0.0f)
            anyRunning = false;
    }

    const int outChannels = out.getNumChannels();
    if (outChannels >= 2)
    {
        out.addFrom (0, startSample, scratch, 0, 0, numSamples);
        out.addFrom (1, startSample, scratch, 1, 0, numSamples);
    }
    else if (outChannels == 1)
    {
        out.addFrom (0, startSample, scratch, 0, 0, numSamples, 0.5f);
        out.addFrom (0, startSample, scratch, 1, 0, numSamples, 0.5f);
    }

    if (! anyRunning)
        kill();
}

bool DrumVoice::renderSampleLayer (SampleLayerState& s, float* left, float* right, int numSamples, float& peak)
{
    const auto& data = *s.setup.data;
    const int frames = data.numFrames();
    const float* srcL = data.buffer.getReadPointer (0);
    const float* srcR = data.buffer.getReadPointer (data.buffer.getNumChannels() > 1 ? 1 : 0);
    const int attack = s.setup.attackSamples;
    const int holdEnd = attack + s.setup.holdSamples;
    const bool customAmp = s.setup.ampEnv.usesShape();
    const bool ampOff = s.setup.ampEnv.mode == EnvelopeMode::off;
    const bool customPitch = s.setup.pitchEnv.usesShape();
    const bool stackerCurves = s.setup.stackerCurves;
    // Off: only the end of the sample stops the layer.
    const int end = customAmp ? s.ampEnvSamples
                              : ampOff ? std::numeric_limits<int>::max() : holdEnd + s.setup.decaySamples;
    const float ampStep = 1.0f / (float) s.ampEnvSamples;
    const bool startsInside = s.setup.startPos > 0.0;
    const double lastPos = (double) (frames - 1);

    for (int i = 0; i < numSamples; ++i)
    {
        if (s.delay > 0)
        {
            --s.delay;
            continue;
        }

        if (s.pos >= lastPos || s.t >= end)
        {
            s.running = false;
            s.setup.data = nullptr;
            return false;
        }

        if (customAmp)
        {
            const auto& shape = s.setup.ampEnv.shape;
            const float phase = (float) s.t * ampStep;
            s.env = (stackerCurves ? shape.stackerGainAt (phase) : shape.valueAt (phase)) * envEndFade (s.t, end);
            if (startsInside && s.t < envEdgeSamples)
                s.env *= (float) (s.t + 1) / (float) envEdgeSamples;
        }
        else if (ampOff)
            s.env = startsInside && s.t < envEdgeSamples ? (float) (s.t + 1) / (float) envEdgeSamples : 1.0f;
        else if (s.t < attack)
            s.env = (float) (s.t + 1) / (float) attack;
        else if (s.t < holdEnd)
            s.env = 1.0f;
        else
            s.env *= s.decayCoef;

        const double readPos = s.setup.reverse ? lastPos - s.pos : s.pos;
        float l = readHermite (srcL, frames, readPos);
        float r = readHermite (srcR, frames, readPos);

        s.filter.process (l, r);

        // The envelope acts before the insert effects (the distortion follows the envelope),
        // the fader after them.
        l *= s.env;
        r *= s.env;
        s.fx.process (l, r);
        l *= s.setup.gainL;
        r *= s.setup.gainR;
        left[i]  += l;
        right[i] += r;
        peak = juce::jmax (peak, std::abs (l), std::abs (r));

        if (customPitch && stackerCurves)
            s.pos += s.setup.rate * s.setup.pitchEnv.shape.stackerSpeedAt ((float) s.t * s.pitchEnvStep);
        else if (customPitch)
            s.pos += s.setup.rate * std::exp2 ((double) s.setup.pitchEnv.shape.valueAt ((float) s.t * s.pitchEnvStep) / 12.0);
        else
            s.pos += s.setup.rate;
        ++s.t;
    }
    return true;
}

bool DrumVoice::renderSynthLayer (SynthLayerState& y, float* left, float* right, int numSamples, float& peak)
{
    const auto& p = y.setup;
    const bool customAmp = p.ampEnv.usesShape();
    const bool customPitch = p.pitchEnv.usesShape();
    const bool stackerCurves = p.stackerCurves;
    const int bodyEnd = customAmp ? y.ampEnvSamples : p.attackSamples + p.decaySamples;
    const float ampStep = 1.0f / (float) y.ampEnvSamples;
    const int end = juce::jmax (bodyEnd,
                                p.noise > 0.0f ? (int) p.noiseDecaySamples : 0,
                                p.click > 0.0f ? (int) (0.01 * sampleRate) : 0);
    const double invSr = 1.0 / sampleRate;
    const float driveK = 1.0f + p.drive * 8.0f;
    const float driveNorm = 1.0f / std::tanh (driveK);
    const float stackerDriveK = stacker::synthDrivePreGain (p.drive);
    const float clickFreq = 3000.0f;

    for (int i = 0; i < numSamples; ++i)
    {
        if (y.delay > 0)
        {
            --y.delay;
            continue;
        }

        if (y.t >= end)
        {
            y.running = false;
            return false;
        }

        // Body oscillator with exponential pitch sweep
        float freq = p.endFreq + (p.startFreq - p.endFreq) * y.pitchEnv;
        if (customPitch)
        {
            const float pitchPhase = (float) y.t * y.pitchEnvStep;
            freq = p.endFreq * std::exp2 ((stackerCurves ? p.pitchEnv.shape.stackerSemitonesAt (pitchPhase)
                                                         : p.pitchEnv.shape.valueAt (pitchPhase)) / 12.0f);
        }
        y.pitchEnv *= y.pitchCoef;
        const float sine = std::sin (juce::MathConstants<float>::twoPi * (float) y.phase);
        float osc = sine;
        if (p.wave == 1)
            osc = (2.0f / juce::MathConstants<float>::pi) * std::asin (sine);
        else if (p.wave == 2)
            osc = std::tanh (4.0f * sine) / std::tanh (4.0f);
        y.phase += freq * invSr;
        y.phase -= std::floor (y.phase);

        float amp = 0.0f;
        float noiseAmp = 0.0f;   // gain of the noise; with a multi-point amp envelope it follows it
        if (customAmp)
        {
            if (y.t < bodyEnd)
            {
                const float phase = (float) y.t * ampStep;
                const float fade = envEndFade (y.t, bodyEnd);
                if (stackerCurves)
                {
                    // Oscillator: VERIFIED (G1 to G14), it drops twice as many dB as a sample layer.
                    // Noise: VERIFIED (NE2 to NE4), the gain of a sample layer, without the square.
                    const float g = p.ampEnv.shape.stackerGainAt (phase);
                    amp = g * g * fade;
                    noiseAmp = g * fade;
                }
                else
                {
                    amp = p.ampEnv.shape.valueAt (phase) * fade;
                    noiseAmp = amp;
                }
            }
        }
        else if (y.t < p.attackSamples)
            amp = (float) (y.t + 1) / (float) p.attackSamples;
        else if (y.t < bodyEnd)
        {
            amp = y.ampEnv;
            y.ampEnv *= y.ampDecayCoef;
        }

        float body = osc * amp * p.oscLevel;

        // Noise (snare wires, hats)
        float noise = 0.0f;
        if (p.noise > 0.0f)
        {
            const float white = y.random.nextFloat() * 2.0f - 1.0f;
            // With a multi-point amp envelope the noise follows it; else it has its own decay.
            const float noiseGain = stackerCurves ? stacker::synthAmpGain (p.noise) * stacker::synthNoiseLevel
                                                  : p.noise * 2.0f;
            noise = y.noiseFilter.processSample (0, white) * (customAmp ? noiseAmp : y.noiseEnv) * noiseGain;
            y.noiseEnv *= y.noiseCoef;
        }

        // Click transient
        float click = 0.0f;
        if (p.click > 0.0f)
        {
            click = std::sin (juce::MathConstants<float>::twoPi * (float) y.clickPhase) * y.clickEnv * p.click;
            y.clickPhase += clickFreq * invSr;
            y.clickPhase -= std::floor (y.clickPhase);
            y.clickEnv *= y.clickCoef;
        }

        float x = 0.0f;
        if (stackerCurves)
        {
            // As in Stacker: the drive works on oscillator + click and depends on the envelope value;
            // then 'SynthAmp'; the noise is added after both.
            const float tone = p.drive > 0.001f ? stacker::synthDriveShape ((body + click) * std::max (1.0f, stackerDriveK * amp))
                                                : body + click;
            x = tone * p.oscOutGain + noise;
        }
        else
        {
            x = body + noise + click;
            if (p.drive > 0.001f)
                x = std::tanh (x * driveK) * driveNorm;
        }

        float l = x, r = x;
        y.filter.process (l, r);
        y.fx.process (l, r);
        l *= p.gainL;
        r *= p.gainR;
        left[i]  += l;
        right[i] += r;
        peak = juce::jmax (peak, std::abs (l), std::abs (r));
        ++y.t;
    }
    return true;
}
} // namespace ds
