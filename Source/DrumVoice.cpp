#include "DrumVoice.h"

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

    juce::dsp::StateVariableTPTFilterType toFilterType (int type)
    {
        switch (type)
        {
            case 2:  return juce::dsp::StateVariableTPTFilterType::highpass;
            case 3:  return juce::dsp::StateVariableTPTFilterType::bandpass;
            default: return juce::dsp::StateVariableTPTFilterType::lowpass;
        }
    }
}

void DrumVoice::prepare (double newSampleRate, int maxBlockSize)
{
    sampleRate = newSampleRate;
    juce::dsp::ProcessSpec spec { sampleRate, (juce::uint32) maxBlockSize, 2 };
    for (auto& layer : sampleLayers)
        layer.filter.prepare (spec);
    synthLayer.noiseFilter.prepare (spec);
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

        // Avoid a click when the sample does not start at its first frame.
        if (s.setup.startPos > 0.0)
            s.setup.attackSamples = juce::jmax (s.setup.attackSamples, 16);

        s.filter.reset();
        if (s.setup.filterType != 0)
        {
            s.filter.setType (toFilterType (s.setup.filterType));
            s.filter.setCutoffFrequency (juce::jlimit (20.0f, nyquistLimit, s.setup.cutoff));
            s.filter.setResonance (s.setup.reso);
        }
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
        y.random.setSeed ((juce::int64) seed);
        y.noiseFilter.reset();
        y.noiseFilter.setType (juce::dsp::StateVariableTPTFilterType::bandpass);
        y.noiseFilter.setCutoffFrequency (juce::jlimit (20.0f, nyquistLimit, y.setup.noiseTone));
        y.noiseFilter.setResonance (0.9f);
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

void DrumVoice::render (juce::AudioBuffer<float>& out, int startSample, int numSamples)
{
    if (! active || numSamples <= 0)
        return;

    jassert (numSamples <= scratch.getNumSamples());
    scratch.clear (0, numSamples);
    auto* left = scratch.getWritePointer (0);
    auto* right = scratch.getWritePointer (1);

    bool anyRunning = false;
    for (auto& s : sampleLayers)
        if (s.running)
            anyRunning |= renderSampleLayer (s, left, right, numSamples);

    if (synthLayer.running)
        anyRunning |= renderSynthLayer (synthLayer, left, right, numSamples);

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

bool DrumVoice::renderSampleLayer (SampleLayerState& s, float* left, float* right, int numSamples)
{
    const auto& data = *s.setup.data;
    const int frames = data.numFrames();
    const float* srcL = data.buffer.getReadPointer (0);
    const float* srcR = data.buffer.getReadPointer (data.buffer.getNumChannels() > 1 ? 1 : 0);
    const bool filtered = s.setup.filterType != 0;
    const int attack = s.setup.attackSamples;
    const int holdEnd = attack + s.setup.holdSamples;
    const int end = holdEnd + s.setup.decaySamples;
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

        if (s.t < attack)
            s.env = (float) (s.t + 1) / (float) attack;
        else if (s.t < holdEnd)
            s.env = 1.0f;
        else
            s.env *= s.decayCoef;

        const double readPos = s.setup.reverse ? lastPos - s.pos : s.pos;
        float l = readHermite (srcL, frames, readPos);
        float r = readHermite (srcR, frames, readPos);

        if (filtered)
        {
            l = s.filter.processSample (0, l);
            r = s.filter.processSample (1, r);
        }

        left[i]  += l * s.env * s.setup.gainL;
        right[i] += r * s.env * s.setup.gainR;

        s.pos += s.setup.rate;
        ++s.t;
    }
    return true;
}

bool DrumVoice::renderSynthLayer (SynthLayerState& y, float* left, float* right, int numSamples)
{
    const auto& p = y.setup;
    const int bodyEnd = p.attackSamples + p.decaySamples;
    const int end = juce::jmax (bodyEnd,
                                p.noise > 0.0f ? (int) p.noiseDecaySamples : 0,
                                p.click > 0.0f ? (int) (0.01 * sampleRate) : 0);
    const double invSr = 1.0 / sampleRate;
    const float driveK = 1.0f + p.drive * 8.0f;
    const float driveNorm = 1.0f / std::tanh (driveK);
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
        const float freq = p.endFreq + (p.startFreq - p.endFreq) * y.pitchEnv;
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
        if (y.t < p.attackSamples)
            amp = (float) (y.t + 1) / (float) p.attackSamples;
        else if (y.t < bodyEnd)
        {
            amp = y.ampEnv;
            y.ampEnv *= y.ampDecayCoef;
        }

        float body = osc * amp;

        // Noise (snare wires, hats)
        float noise = 0.0f;
        if (p.noise > 0.0f)
        {
            const float white = y.random.nextFloat() * 2.0f - 1.0f;
            noise = y.noiseFilter.processSample (0, white) * y.noiseEnv * p.noise * 2.0f;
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

        float x = body + noise + click;
        if (p.drive > 0.001f)
            x = std::tanh (x * driveK) * driveNorm;

        left[i]  += x * p.gainL;
        right[i] += x * p.gainR;
        ++y.t;
    }
    return true;
}
} // namespace ds
