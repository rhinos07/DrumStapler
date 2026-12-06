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
    for (int i = 0; i < maxStages; ++i)
    {
        highPass[(size_t) i].prepare (spec);
        lowPass[(size_t) i].prepare (spec);
        highPass[(size_t) i].setType (juce::dsp::StateVariableTPTFilterType::highpass);
        lowPass[(size_t) i].setType (juce::dsp::StateVariableTPTFilterType::lowpass);
    }
}

// VERIFIED (FT1 to FT6, FQ1 to FQ4): 12 / 24 / 48 dB are 1 / 2 / 4 Butterworth stages on the same frequency;
// the -3 dB points and slopes match. The Q of Stacker acts only with its type Rez, which is 12 dB here.
void ChannelFilter::start (const ChannelFilterSetup& setup, double sampleRate)
{
    active = setup.on;
    stages = setup.stages == 4 ? 4 : setup.stages == 2 ? 2 : 1;
    for (int i = 0; i < maxStages; ++i)
    {
        highPass[(size_t) i].reset();
        lowPass[(size_t) i].reset();
    }
    if (! active)
        return;

    const float limit = (float) (sampleRate * 0.45);
    const float butterworth = 1.0f / juce::MathConstants<float>::sqrt2;
    for (int i = 0; i < stages; ++i)
    {
        highPass[(size_t) i].setCutoffFrequency (juce::jlimit (20.0f, limit, setup.lowCut));
        highPass[(size_t) i].setResonance (stages == 1 ? setup.lowRes : butterworth);
        lowPass[(size_t) i].setCutoffFrequency (juce::jlimit (20.0f, limit, setup.highCut));
        lowPass[(size_t) i].setResonance (stages == 1 ? setup.highRes : butterworth);
    }
}

void ChannelFilter::update (const ChannelFilterSetup& setup, double sampleRate)
{
    const int newStages = setup.stages == 4 ? 4 : setup.stages == 2 ? 2 : 1;
    if (setup.on != active || newStages != stages)
    {
        start (setup, sampleRate);
        return;
    }
    if (! active)
        return;
    const float limit = (float) (sampleRate * 0.45);
    const float butterworth = 1.0f / juce::MathConstants<float>::sqrt2;
    for (int i = 0; i < stages; ++i)
    {
        highPass[(size_t) i].setCutoffFrequency (juce::jlimit (20.0f, limit, setup.lowCut));
        highPass[(size_t) i].setResonance (stages == 1 ? setup.lowRes : butterworth);
        lowPass[(size_t) i].setCutoffFrequency (juce::jlimit (20.0f, limit, setup.highCut));
        lowPass[(size_t) i].setResonance (stages == 1 ? setup.highRes : butterworth);
    }
}

void ChannelFilter::setCutoffs (float lowCut, float highCut, double sampleRate) noexcept
{
    if (! active)
        return;
    const float limit = (float) (sampleRate * 0.45);
    for (int i = 0; i < stages; ++i)
    {
        highPass[(size_t) i].setCutoffFrequency (juce::jlimit (20.0f, limit, lowCut));
        lowPass[(size_t) i].setCutoffFrequency (juce::jlimit (20.0f, limit, highCut));
    }
}

void ChannelFilter::process (float& left, float& right) noexcept
{
    if (! active)
        return;
    for (int i = 0; i < stages; ++i)
        left = highPass[(size_t) i].processSample (0, left);
    for (int i = 0; i < stages; ++i)
        left = lowPass[(size_t) i].processSample (0, left);
    for (int i = 0; i < stages; ++i)
        right = highPass[(size_t) i].processSample (1, right);
    for (int i = 0; i < stages; ++i)
        right = lowPass[(size_t) i].processSample (1, right);
}

void DrumVoice::prepare (double newSampleRate, int maxBlockSize)
{
    maxBlockSize = juce::jmax (1, maxBlockSize);
    sampleRate = newSampleRate;
    gateLength = stacker::gateSamples (sampleRate);
    juce::dsp::ProcessSpec spec { sampleRate, (juce::uint32) maxBlockSize, 2 };
    for (auto& layer : sampleLayers)
    {
        layer.filter.prepare (spec);
        layer.fx.prepare (spec);
        layer.stereo.prepare();
    }
    synthLayer.fx.prepare (spec);
    synthLayer.noiseFilter.prepare (spec);
    synthLayer.filter.prepare (spec);
    scratch.setSize (6, maxBlockSize);
    layerScratch.setSize (2, maxBlockSize);
    modEnvBuffer.setSize (numModEnvelopes, maxBlockSize);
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

    // VERIFIED (ERGEBNIS-OFFEN-62, HK5, HK11, HK12): at the note start the value runs from 0 with a one-pole
    // filter, tau = 38.1 samples at 48 kHz (0.79 ms; the same time at every rate is an ESTIMATE). It acts only
    // at the start: afterwards it follows the envelope within a fraction of a sample.
    modEnv = setup.modEnv;
    modEnvT = 0;
    modEnvValue.fill (0.0f);
    modEnvSmoothCoef = (float) (1.0 - std::exp (-1.0 / (38.1 / 48000.0 * sampleRate)));
    modEnvUsed.fill (false);
    for (int k = 0; k < modEnv.slots.num; ++k)
        if (const int e = modEnv.slots.slots[(size_t) k].envelope; e >= 0 && e < numModEnvelopes)
            modEnvUsed[(size_t) e] = true;
    for (auto& e : modEnv.envelopes)
        e.sanitise();
    for (auto& n : modEnv.lengthSamples)
        n = juce::jmax (1, n);

    for (int i = 0; i < numSampleLayers; ++i)
    {
        auto& s = sampleLayers[(size_t) i];
        s.setup = setup.layers[(size_t) i];
        s.running = s.setup.active && s.setup.data != nullptr && s.setup.data->numFrames() > 1
                    && s.setup.startPos < (double) (s.setup.data->numFrames() - 1);
        s.setup.data = s.running ? s.setup.data : nullptr;

        if (! s.running)
            continue;

        // An endless loop with its end at or before the start is silent. VERIFIED for the end at the start (LM4:
        // loop end 0 with start 0, the original is silent). ESTIMATE for the end before the start (LX6: the original
        // repeats about 23 samples from the start, a quiet buzz at about -30 dB; silence is nearer than the whole file).
        // ESTIMATE: with a number of repeats it plays as no loop (not measured).
        if (s.setup.loopOn && s.setup.loopEndPos <= s.setup.startPos)
        {
            if (s.setup.loopRepeats == 0)
            {
                s.running = false;
                s.setup.data = nullptr;
                continue;
            }
            s.setup.loopOn = false;
        }

        s.pos = s.setup.startPos;
        s.loopJumps = 0;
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
        s.stereo.start (s.setup.stereo, sampleRate);
        s.ending = false;
        s.tail = 0;
        s.gateN = -1;
        active = true;
    }

    auto& y = synthLayer;
    y.setup = setup.synth;
    y.running = y.setup.active;
    if (y.running)
    {
        y.phase = 0.0;
        y.t = 0;
        y.gateN = -1;
        y.ending = false;
        y.tail = 0;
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
        y.setup.noiseEnvelope.sanitise();
        y.setup.noiseEnvSamples = juce::jmax (1, y.setup.noiseEnvSamples);
        y.ampEnvSamples = envSamples (y.setup.ampEnv, sampleRate);
        y.pitchEnvStep = 1.0f / (float) envSamples (y.setup.pitchEnv, sampleRate);
        y.random.setSeed ((juce::int64) seed);
        y.sideRandom.setSeed ((juce::int64) seed * 7919 + 17);   // WIDTH: an independent second noise
        y.holdLeft = 0;
        y.heldMid = y.heldSide = 0.0f;
        y.noiseFilter.reset();
        y.noiseFilter.setType (y.setup.noiseMode == 1 ? juce::dsp::StateVariableTPTFilterType::lowpass
                               : y.setup.noiseMode == 3 ? juce::dsp::StateVariableTPTFilterType::highpass
                                                        : juce::dsp::StateVariableTPTFilterType::bandpass);
        y.noiseFilter.setCutoffFrequency (juce::jlimit (20.0f, nyquistLimit, y.setup.noiseTone));
        // VERIFIED: a state variable filter; the band pass is not normalised (-3 dB in the centre at Q 0).
        y.noiseFilter.setResonance (y.setup.noiseResonance);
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

void DrumVoice::gate()
{
    if (! active)
        return;
    // A layer that has not started yet (delay, scatter) fades from its own start (VERIFIED, GT16).
    // ESTIMATE: a second note-off does not restart a gate that runs.
    for (auto& s : sampleLayers)
        if (s.running && ! s.ending && s.gateN < 0)
            s.gateN = 0;
    if (synthLayer.running && ! synthLayer.ending && synthLayer.gateN < 0)
        synthLayer.gateN = 0;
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

void DrumVoice::render (juce::AudioBuffer<float>& out, juce::AudioBuffer<float>& sends, int startSample, int numSamples,
                        float* channelPeaks)
{
    if (! active || numSamples <= 0)
        return;

    // Never write past the scratch buffers: a longer block is rendered in pieces of the prepared size.
    const int maxBlock = scratch.getNumSamples();
    if (numSamples > maxBlock)
    {
        if (maxBlock <= 0)
            return;
        for (int done = 0; done < numSamples; done += maxBlock)
            render (out, sends, startSample + done, juce::jmin (maxBlock, numSamples - done), channelPeaks);
        return;
    }
    scratch.clear (0, numSamples);
    bool anySend = false;

    // Each layer goes to the mix and, with its send gains, to the delay and room sends.
    auto mixLayer = [&] (float sendDelay, float sendRoom)
    {
        for (int ch = 0; ch < 2; ++ch)
        {
            scratch.addFrom (ch, 0, layerScratch, ch, 0, numSamples);
            if (sendDelay > 0.0f)
                scratch.addFrom (2 + ch, 0, layerScratch, ch, 0, numSamples, sendDelay);
            if (sendRoom > 0.0f)
                scratch.addFrom (4 + ch, 0, layerScratch, ch, 0, numSamples, sendRoom);
        }
        anySend |= sendDelay > 0.0f || sendRoom > 0.0f;
    };

    // With mod envelopes each layer renders in steps of modEnvStep samples; before each step the envelope targets
    // of its channel are set to the value at that sample.
    const bool withModEnv = modEnv.any();
    if (withModEnv)
        computeModEnvelopes (numSamples);
    constexpr int modEnvStep = 8;
    auto renderLayer = [&] (int channel, auto&& renderPart)
    {
        auto* l = layerScratch.getWritePointer (0);
        auto* r = layerScratch.getWritePointer (1);
        if (! withModEnv)
            return renderPart (l, r, numSamples);
        bool running = true;
        for (int i = 0; i < numSamples && running; i += modEnvStep)
        {
            applyModEnvelopes (channel, i);
            running = renderPart (l + i, r + i, juce::jmin (modEnvStep, numSamples - i));
        }
        return running;
    };

    bool anyRunning = false;
    const float fadeNow = fading ? fadeGain : 1.0f;
    for (size_t i = 0; i < sampleLayers.size(); ++i)
    {
        auto& s = sampleLayers[i];
        if (s.running)
        {
            float peak = 0.0f;
            layerScratch.clear (0, numSamples);
            anyRunning |= renderLayer ((int) i, [&] (float* l, float* r, int n) { return renderSampleLayer (s, l, r, n, peak); });
            mixLayer (s.setup.sendDelay, s.setup.sendRoom);
            channelPeaks[i] = juce::jmax (channelPeaks[i], peak * fadeNow);
        }
    }

    if (synthLayer.running)
    {
        float peak = 0.0f;
        layerScratch.clear (0, numSamples);
        anyRunning |= renderLayer (synthChannel, [&] (float* l, float* r, int n) { return renderSynthLayer (synthLayer, l, r, n, peak); });
        mixLayer (synthLayer.setup.sendDelay, synthLayer.setup.sendRoom);
        channelPeaks[synthChannel] = juce::jmax (channelPeaks[synthChannel], peak * fadeNow);
    }

    const int used = anySend ? 6 : 2;
    if (fading)
    {
        float g = fadeGain;
        for (int ch = 0; ch < used; ++ch)
        {
            auto* d = scratch.getWritePointer (ch);
            g = fadeGain;
            for (int i = 0; i < numSamples; ++i)
            {
                d[i] *= g;
                g = juce::jmax (0.0f, g - fadeStep);
            }
        }
        fadeGain = g;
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
    if (anySend && sends.getNumChannels() >= 4)
        for (int ch = 0; ch < 4; ++ch)
            sends.addFrom (ch, startSample, scratch, 2 + ch, 0, numSamples);

    if (! anyRunning)
        kill();
}

void DrumVoice::computeModEnvelopes (int numSamples)
{
    // VERIFIED (ERGEBNIS-OFFEN-62, HK1 to HK3, HK9): the value follows the noise envelope formula, tracked per
    // sample; after the last point the last level holds. Off: value 0 (ESTIMATE, no factory preset uses it).
    // LOOP: see ModEnvelope; the jump back to the start goes through the same smoothing.
    for (int k = 0; k < numModEnvelopes; ++k)
    {
        if (! modEnvUsed[(size_t) k])
            continue;
        const auto& e = modEnv.envelopes[(size_t) k];
        const double length = (double) modEnv.lengthSamples[(size_t) k];
        float y = modEnvValue[(size_t) k];
        float* out = modEnvBuffer.getWritePointer (k);
        for (int i = 0; i < numSamples; ++i)
        {
            const float x = e.usesShape() ? e.shape.stackerLinearAt ((float) e.phaseAt ((double) (modEnvT + i), length)) : 0.0f;
            y += modEnvSmoothCoef * (x - y);
            out[i] = y;
        }
        modEnvValue[(size_t) k] = y;
    }
    modEnvT += numSamples;
}

void DrumVoice::applyModEnvelopes (int channel, int index)
{
    // VERIFIED (ERGEBNIS-OFFEN-62, HK6 to HK11, HK21 to HK28): the envelope acts like a macro with its running
    // value e (BI: 2e - 1); it adds to the macros on the same target.
    ModValues m = modEnv.macros;
    bool filterMoves = false, clipMoves = false, synthMoves = false, panMoves = false;
    for (int k = 0; k < modEnv.slots.num; ++k)
    {
        const auto& slot = modEnv.slots.slots[(size_t) k];
        if (slot.channel != channel || slot.envelope < 0 || slot.envelope >= numModEnvelopes)
            continue;
        const float e = modEnvBuffer.getSample (slot.envelope, index);
        m.v[(size_t) channel][(size_t) slot.target] += slot.amount * (slot.bipolar ? 2.0f * e - 1.0f : e);
        filterMoves |= slot.target == ModTarget::lowCut || slot.target == ModTarget::highCut;
        clipMoves |= slot.target == ModTarget::clipCutoff || slot.target == ModTarget::clipDrive;
        panMoves |= slot.target == ModTarget::samplePan;
        synthMoves |= slot.target == ModTarget::synthWave || slot.target == ModTarget::synthDrive
                      || slot.target == ModTarget::noiseColour || slot.target == ModTarget::noiseTone;
    }
    const auto& base = modEnv.channels[(size_t) channel];
    ChannelFilter& filter = channel == synthChannel ? synthLayer.filter : sampleLayers[(size_t) channel].filter;
    LayerFx& fx = channel == synthChannel ? synthLayer.fx : sampleLayers[(size_t) channel].fx;
    if (filterMoves)
        filter.setCutoffs (stacker::modulatedFilterHz (base.lowCutHz, m.get (channel, ModTarget::lowCut)),
                           stacker::modulatedFilterHz (base.highCutHz, m.get (channel, ModTarget::highCut)), sampleRate);
    if (clipMoves)
        fx.setClip (m.unit (channel, ModTarget::clipDrive, base.clipDrive),
                    m.frequency (channel, ModTarget::clipCutoff, base.clipCutoffHz), sampleRate);
    if (panMoves && channel != synthChannel)
    {
        auto& L = sampleLayers[(size_t) channel].setup;
        const float pan = stacker::modulatedPan (L.pan, m.get (channel, ModTarget::samplePan));
        L.gainL = stacker::panGainLeft (pan) * L.level;
        L.gainR = stacker::panGainRight (pan) * L.level;
    }
    if (synthMoves && channel == synthChannel)
    {
        auto& p = synthLayer.setup;
        p.waveHarmonics = (float) stacker::modulatedSynthWaveHarmonics (modEnv.synthWave, m.get (channel, ModTarget::synthWave));
        p.drive = m.unit (channel, ModTarget::synthDrive, modEnv.synthDrive);
        p.noiseHold = stacker::noiseColourHoldSamples (m.unit (channel, ModTarget::noiseColour, modEnv.noiseColour), sampleRate);
        p.noiseTone = stacker::modulatedNoiseFilterHz (modEnv.noiseToneHz, m.get (channel, ModTarget::noiseTone));
        synthLayer.noiseFilter.setCutoffFrequency (juce::jlimit (20.0f, (float) (sampleRate * 0.45), p.noiseTone));
    }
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

        const bool looping = s.setup.loopOn && (s.setup.loopRepeats == 0 || s.loopJumps < s.setup.loopRepeats);
        if (looping && s.pos >= s.setup.loopEndPos)
        {
            s.pos = s.setup.startPos + std::fmod (s.pos - s.setup.loopEndPos, s.setup.loopEndPos - s.setup.startPos);
            ++s.loopJumps;
        }
        if (! s.ending && ((! looping && s.pos >= juce::jmin (lastPos, s.setup.endPos)) || s.t >= end || s.gateN >= gateLength))
        {
            s.ending = true;
            s.tail = s.fx.tailSamples() + s.stereo.tailSamples();
        }
        if (s.ending)
        {
            // The source has ended; the flanger echoes and the delayed side of the stereo tools are left.
            if (s.tail <= 0)
            {
                s.running = false;
                s.setup.data = nullptr;
                return false;
            }
            --s.tail;
            float l = 0.0f, r = 0.0f;
            s.fx.process (l, r);
            s.filter.process (l, r);
            s.stereo.process (l, r);
            l *= s.setup.gainL;
            r *= s.setup.gainR;
            left[i]  += l;
            right[i] += r;
            peak = juce::jmax (peak, std::abs (l), std::abs (r));
            continue;
        }

        if (customAmp)
        {
            const auto& shape = s.setup.ampEnv.shape;
            const float phase = (float) s.t * ampStep;
            s.env = shape.stackerGainAt (phase) * envEndFade (s.t, end);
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
        {
            // The decay starts at full level. Without attack and hold nothing has set it yet (issue #67).
            if (s.t == holdEnd)
                s.env = 1.0f;
            s.env *= s.decayCoef;
        }

        float level = s.env;
        if (s.gateN >= 0)
        {
            // Gate: the envelope stops at its value and goes to 0 on the 60 dB curve; the output fades as well.
            if (s.gateN == 0)
            {
                s.gateLevel = s.env;
                s.gateE = stacker::gateEnvelopeValue ((double) s.env);
            }
            const double fade = stacker::gateOutputFade (s.gateN, gateLength);
            level = ampOff ? (float) (s.env * fade)
                           : (float) (s.gateLevel * stacker::gateEnvelopeFade (s.gateE, s.gateN, gateLength) * fade);
            ++s.gateN;
        }

        const double readPos = s.setup.reverse ? lastPos - s.pos : s.pos;
        // A loop end beyond the file reads silence until the jump (VERIFIED, LM3 and LM5).
        const bool inside = s.pos <= lastPos;
        float l = inside ? readHermite (srcL, frames, readPos) : 0.0f;
        float r = inside ? readHermite (srcR, frames, readPos) : 0.0f;

        // As in Stacker (calibration, packages 41, 45, 47, 48): envelope -> Clip Filter -> EQ -> Flanger -> Mod Shift -> layer filter ->
        // stereo tools -> pan and fader. The envelope acts before the insert effects (the distortion follows it).
        l *= level;
        r *= level;
        s.fx.process (l, r);
        s.filter.process (l, r);
        s.stereo.process (l, r);
        l *= s.setup.gainL;
        r *= s.setup.gainR;
        left[i]  += l;
        right[i] += r;
        peak = juce::jmax (peak, std::abs (l), std::abs (r));

        if (customPitch)
            s.pos += s.setup.rate * s.setup.pitchEnv.shape.stackerSpeedAt ((float) s.t * s.pitchEnvStep);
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
    const int bodyEnd = customAmp ? y.ampEnvSamples : p.attackSamples + p.decaySamples;
    const float ampStep = 1.0f / (float) y.ampEnvSamples;
    // Noise envelope: after its last point the level of that point holds until the amp envelope of the synth ends;
    // a longer noise envelope plays to its own end (VERIFIED: NU1 to NU4 end with the amp envelope, NV6 to NV9
    // after it at their own length; up to 12 ms apart).
    const bool noiseEnvOn = p.noiseEnvelope.usesShape();
    const auto& noiseShape = p.noiseEnvelope.shape;
    const bool noiseHolds = noiseEnvOn && noiseShape.level[(size_t) noiseShape.numPoints - 1] > 0.0f;
    const int noiseEnd = ! noiseEnvOn ? (int) p.noiseDecaySamples
                         : noiseHolds ? juce::jmax (p.noiseEnvSamples, bodyEnd) : p.noiseEnvSamples;
    const float noiseEnvStep = 1.0f / (float) p.noiseEnvSamples;
    const int end = juce::jmax (bodyEnd,
                                p.noise > 0.0f ? noiseEnd : 0,
                                p.click > 0.0f ? (int) (0.01 * sampleRate) : 0);
    const double invSr = 1.0 / sampleRate;
    const float stackerDriveK = stacker::synthDrivePreGain (p.drive);
    const float clickFreq = 3000.0f;

    for (int i = 0; i < numSamples; ++i)
    {
        if (y.delay > 0)
        {
            --y.delay;
            continue;
        }

        // Gate: the noise is not faded, it stops with the end of the gate (VERIFIED, GT9).
        if (! y.ending && (y.t >= end || y.gateN >= gateLength))
        {
            y.ending = true;
            y.tail = y.fx.tailSamples();
        }
        if (y.ending)
        {
            // The source has ended; the delayed output of the inserts (flanger) is left, as for the sample layers
            // (issue #69).
            if (y.tail <= 0)
            {
                y.running = false;
                return false;
            }
            --y.tail;
            float l = 0.0f, r = 0.0f;
            y.fx.process (l, r);
            y.filter.process (l, r);
            l *= p.gainL;
            r *= p.gainR;
            left[i]  += l;
            right[i] += r;
            peak = juce::jmax (peak, std::abs (l), std::abs (r));
            continue;
        }

        // Body oscillator with exponential pitch sweep
        float freq = p.endFreq + (p.startFreq - p.endFreq) * y.pitchEnv;
        if (customPitch)
        {
            const float pitchPhase = (float) y.t * y.pitchEnvStep;
            freq = p.endFreq * std::exp2 (p.pitchEnv.shape.stackerSemitonesAt (pitchPhase) / 12.0f);
        }
        y.pitchEnv *= y.pitchCoef;
        const float osc = stacker::synthWaveSample (y.phase, freq, p.waveHarmonics, p.waveSquare, sampleRate);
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
                // Oscillator: VERIFIED (G1 to G14), it drops twice as many dB as a sample layer.
                // Noise: VERIFIED (NE2 to NE4), the gain of a sample layer, without the square.
                const float g = p.ampEnv.shape.stackerGainAt (phase);
                amp = g * g * fade;
                noiseAmp = g * fade;
            }
        }
        else if (y.t < p.attackSamples)
            amp = (float) (y.t + 1) / (float) p.attackSamples;
        else if (y.t < bodyEnd)
        {
            amp = y.ampEnv;
            y.ampEnv *= y.ampDecayCoef;
        }

        float gateClick = 1.0f;
        if (y.gateN >= 0)
        {
            // Gate: the oscillator takes the stopped envelope squared, without an output fade (VERIFIED, GR, GK9, GE9).
            if (y.gateN == 0)
            {
                y.gateLevel = amp;
                y.gateE = stacker::gateEnvelopeValue (std::sqrt ((double) std::max (0.0f, amp)));
            }
            const double e = stacker::gateEnvelopeFade (y.gateE, y.gateN, gateLength);
            amp = (float) (y.gateLevel * e * e);
            gateClick = (float) (e * e);   // ESTIMATE: the click fades with the oscillator
            ++y.gateN;
        }

        float body = osc * amp * p.oscLevel;

        // Noise (snare wires, hats): COLOUR -> filter -> WIDTH; the side noise gets the same COLOUR (one hold
        // counter for both) and the same filter as the mid noise. VERIFIED (package 27, RO0 to RO10).
        float noiseL = 0.0f, noiseR = 0.0f;
        if (p.noise > 0.0f)
        {
            const bool side = p.noiseWidth > 0.0f;
            float mid = y.random.nextFloat() * 2.0f - 1.0f;
            float sideNoise = side ? y.sideRandom.nextFloat() * 2.0f - 1.0f : 0.0f;
            if (p.noiseHold > 1)
            {
                // COLOUR: the value at the start of each hold stays for noiseHold samples.
                if (y.holdLeft <= 0)
                {
                    y.heldMid = mid;
                    y.heldSide = sideNoise;
                    y.holdLeft = p.noiseHold;
                }
                --y.holdLeft;
                mid = y.heldMid;
                sideNoise = y.heldSide;
            }
            if (p.noiseMode != 0)
            {
                mid = y.noiseFilter.processSample (0, mid);
                if (side)
                    sideNoise = y.noiseFilter.processSample (1, sideNoise);
            }
            // With its own envelope the noise follows only that one, not the amp envelope (VERIFIED, NV6 to NV9: the noise
            // keeps its level while the amp envelope fades). Else: the multi-point amp envelope, or the simple decay.
            const float noiseGain = stacker::synthAmpGain (p.noise) * stacker::synthNoiseLevel;
            float envGain = customAmp ? noiseAmp : y.noiseEnv;
            if (noiseEnvOn)
            {
                envGain = noiseShape.stackerLinearAt ((float) y.t * noiseEnvStep);
                if (noiseHolds && y.t >= p.noiseEnvSamples)
                    envGain *= envEndFade (y.t, noiseEnd);
            }
            noiseL = noiseR = mid * envGain * noiseGain;
            if (side)
            {
                const float s = p.noiseWidth * (sideNoise * envGain * noiseGain);
                noiseL += s;
                noiseR -= s;
            }
            y.noiseEnv *= y.noiseCoef;
        }

        // Click transient
        float click = 0.0f;
        if (p.click > 0.0f)
        {
            click = std::sin (juce::MathConstants<float>::twoPi * (float) y.clickPhase) * y.clickEnv * p.click * gateClick;
            y.clickPhase += clickFreq * invSr;
            y.clickPhase -= std::floor (y.clickPhase);
            y.clickEnv *= y.clickCoef;
        }

        // As in Stacker: the drive works on oscillator + click and depends on the envelope value;
        // then 'SynthAmp'; the noise is added after both.
        const float tone = p.drive > 0.001f ? stacker::synthDriveShape ((body + click) * std::max (1.0f, stackerDriveK * amp))
                                            : body + click;
        const float x = tone * p.oscOutGain;

        float l = x + noiseL, r = x + noiseR;
        // Same order as the sample layers (package 42): Clip Filter -> EQ -> layer filter.
        y.fx.process (l, r);
        y.filter.process (l, r);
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
