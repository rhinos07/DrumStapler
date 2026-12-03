#include "FxChain.h"

namespace ds
{
void FxChain::prepare (double newSampleRate, int maxBlockSize)
{
    sampleRate = newSampleRate;
    maxBlock = maxBlockSize;

    juce::dsp::ProcessSpec spec { sampleRate, (juce::uint32) maxBlockSize, 2 };
    lowShelf.prepare (spec);
    midPeak.prepare (spec);
    highShelf.prepare (spec);
    compressor.prepare (spec);

    dryBuffer.setSize (2, maxBlockSize);
    wetBuffer.setSize (2, maxBlockSize);

    delayLine.setSize (3, (int) (sampleRate * maxDelaySeconds) + 4);
    // A history of another sample rate does not fit; ensureEchoHistory makes a new one when needed.
    if (echoHistoryStore != nullptr && echoHistoryStore->size != echoHistorySize())
    {
        echoHistory.store (nullptr);
        echoHistoryStore.reset();
    }
    delayTimeSmoothed.reset (sampleRate, 0.05);
    outputGain.reset (sampleRate, 0.02);
    outputGainStarted = false;

    reverb.setSampleRate (sampleRate);
    convolution.prepare (spec);

    lastLow = lastMid = lastHigh = 1000.0f;   // forces coefficient update
    lastMidFreq = -1.0f;
    reset();
}

void FxChain::reset()
{
    lowShelf.reset();
    midPeak.reset();
    highShelf.reset();
    compressor.reset();
    delayLine.clear();
    delayWrite = 0;
    toneState[0] = toneState[1] = toneState[2] = 0.0f;
    historyWrite = 0;
    historyValid = 0;
    countWasRunning = false;
    countTone.fill (0.0f);
    duckEnv = 0.0f;
    reverb.reset();
    convolution.reset();
    delayLineSilent = true;
}

bool FxChain::loadImpulse (const juce::File& file)
{
    if (file == juce::File() || ! file.existsAsFile())
    {
        impulseLoaded = false;
        return false;
    }

    // Size 0 means: use the full impulse length.
    convolution.loadImpulseResponse (file, juce::dsp::Convolution::Stereo::yes,
                                     juce::dsp::Convolution::Trim::yes, 0,
                                     juce::dsp::Convolution::Normalise::yes);
    impulseLoaded = true;
    return true;
}

void FxChain::updateEq (const FxSettings& s)
{
    if (! juce::exactlyEqual (s.lowDb, lastLow))
    {
        *lowShelf.state = *juce::dsp::IIR::Coefficients<float>::makeLowShelf (sampleRate, 100.0f, 0.707f,
                                                                              juce::Decibels::decibelsToGain (s.lowDb));
        lastLow = s.lowDb;
    }
    if (! juce::exactlyEqual (s.midDb, lastMid) || ! juce::exactlyEqual (s.midFreq, lastMidFreq))
    {
        const float f = juce::jlimit (20.0f, (float) (sampleRate * 0.45), s.midFreq);
        *midPeak.state = *juce::dsp::IIR::Coefficients<float>::makePeakFilter (sampleRate, f, 1.0f,
                                                                               juce::Decibels::decibelsToGain (s.midDb));
        lastMid = s.midDb;
        lastMidFreq = s.midFreq;
    }
    if (! juce::exactlyEqual (s.highDb, lastHigh))
    {
        const float f = juce::jmin (8000.0f, (float) (sampleRate * 0.4));
        *highShelf.state = *juce::dsp::IIR::Coefficients<float>::makeHighShelf (sampleRate, f, 0.707f,
                                                                                juce::Decibels::decibelsToGain (s.highDb));
        lastHigh = s.highDb;
    }
}

void FxChain::process (juce::AudioBuffer<float>& buffer, int numSamples, const FxSettings& s)
{
    if (buffer.getNumChannels() < 2 || numSamples <= 0)
        return;

    // Internal buffers have the prepared block size. Larger host blocks are split.
    for (int start = 0; start < numSamples; start += maxBlock)
    {
        const int n = juce::jmin (maxBlock, numSamples - start);
        juce::AudioBuffer<float> view (buffer.getArrayOfWritePointers(), 2, start, n);
        processChunk (view, n, s);
    }
}

void FxChain::processChunk (juce::AudioBuffer<float>& buffer, int numSamples, const FxSettings& s)
{
    auto* left = buffer.getWritePointer (0);
    auto* right = buffer.getWritePointer (1);

    // 1. Drive (tanh saturation with dry/wet)
    if (driveRuns (s))
    {
        const float k = 1.0f + s.drive * 15.0f;
        const float norm = 1.0f / std::tanh (k);
        for (int i = 0; i < numSamples; ++i)
        {
            left[i]  += s.driveMix * (std::tanh (left[i] * k) * norm - left[i]);
            right[i] += s.driveMix * (std::tanh (right[i] * k) * norm - right[i]);
        }
    }

    juce::dsp::AudioBlock<float> block (buffer.getArrayOfWritePointers(), 2, (size_t) numSamples);
    juce::dsp::ProcessContextReplacing<float> ctx (block);

    // 2. EQ
    updateEq (s);
    if (eqBandRuns (s.lowDb))  lowShelf.process (ctx);
    if (eqBandRuns (s.midDb))  midPeak.process (ctx);
    if (eqBandRuns (s.highDb)) highShelf.process (ctx);

    // 3. Compressor (parallel mix)
    if (compressorRuns (s))
    {
        for (int ch = 0; ch < 2; ++ch)
            dryBuffer.copyFrom (ch, 0, buffer, ch, 0, numSamples);

        compressor.setThreshold (s.compThreshold);
        compressor.setRatio (s.compRatio);
        compressor.setAttack (s.compAttack);
        compressor.setRelease (s.compRelease);
        compressor.process (ctx);

        const float makeup = juce::Decibels::decibelsToGain (s.compMakeupDb);
        for (int ch = 0; ch < 2; ++ch)
        {
            auto* d = buffer.getWritePointer (ch);
            const auto* dry = dryBuffer.getReadPointer (ch);
            for (int i = 0; i < numSamples; ++i)
                d[i] = dry[i] + s.compMix * (d[i] * makeup - dry[i]);
        }
    }

    // 4. Pump: delay and room, both ducked by the dry signal
    // A time of 0 gives no echo (Stacker: Sync off with the control at 0).
    const bool useDelay = s.delayMix > 0.001f && s.delaySeconds > 0.0005;
    const bool useRoom = s.roomMix > 0.001f;
    if (useDelay || useRoom)
    {
        wetBuffer.clear (0, numSamples);
        auto* wetL = wetBuffer.getWritePointer (0);
        auto* wetR = wetBuffer.getWritePointer (1);

        const float duckRelCoef = std::exp (-1.0f / (float) (s.duckReleaseMs * 0.001 * sampleRate));
        const float duckAtkCoef = std::exp (-1.0f / (float) (0.001 * sampleRate));
        const int delayLen = delayLine.getNumSamples();
        // The tone control at its top (20 kHz) is no filter, as the low pass of Stacker at 1 (package 25: the echos
        // lose only the feedback factor).
        const bool toneOn = s.delayTone < 19999.0f;
        const float toneCoef = toneOn ? std::exp (-juce::MathConstants<float>::twoPi * s.delayTone / (float) sampleRate) : 0.0f;
        delayTimeSmoothed.setTargetValue ((float) juce::jlimit (0.001, maxDelaySeconds, s.delaySeconds));

        // Echo count mode (VERIFIED, ERGEBNIS-OFFEN-46, -48, -49): N echoes, each at the full level, then silence.
        // The history only counts from the start of the mode, so older input never comes back.
        EchoHistory* history = echoHistory.load (std::memory_order_acquire);
        const bool countMode = useDelay && s.delayEchoes > 0;
        const int echoes = juce::jlimit (1, maxDelayEchoes, s.delayEchoes);
        if (countMode && ! countWasRunning)
        {
            historyValid = 0;
            countTone.fill (0.0f);
        }
        countWasRunning = countMode;

        if (useDelay && ! countMode)
            delayLineSilent = false;

        float* dlL = delayLine.getWritePointer (0);
        float* dlR = delayLine.getWritePointer (1);
        float* dlW = delayLine.getWritePointer (2);

        // Room input is the dry signal; the room runs in its own buffer.
        if (useRoom && impulseLoaded.load())
        {
            for (int ch = 0; ch < 2; ++ch)
                dryBuffer.copyFrom (ch, 0, buffer, ch, 0, numSamples);
            juce::dsp::AudioBlock<float> roomBlock (dryBuffer.getArrayOfWritePointers(), 2, (size_t) numSamples);
            juce::dsp::ProcessContextReplacing<float> roomCtx (roomBlock);
            convolution.process (roomCtx);
        }
        else if (useRoom)
        {
            juce::Reverb::Parameters rp;
            rp.roomSize = s.roomSize;
            rp.damping = s.roomDamp;
            rp.wetLevel = 1.0f;
            rp.dryLevel = 0.0f;
            rp.width = 1.0f;
            reverb.setParameters (rp);
            for (int ch = 0; ch < 2; ++ch)
                dryBuffer.copyFrom (ch, 0, buffer, ch, 0, numSamples);
            reverb.processStereo (dryBuffer.getWritePointer (0), dryBuffer.getWritePointer (1), numSamples);
        }

        for (int i = 0; i < numSamples; ++i)
        {
            const float inL = left[i], inR = right[i];

            // Envelope follower for ducking
            const float level = juce::jmax (std::abs (inL), std::abs (inR));
            const float coef = level > duckEnv ? duckAtkCoef : duckRelCoef;
            duckEnv = level + coef * (duckEnv - level);
            const float duckGain = 1.0f - s.duck * juce::jmin (1.0f, duckEnv * 2.0f);

            if (countMode)
            {
                // VERIFIED: as in the fade mode, each pass reads the exact delay with a 4-point Catmull-Rom
                // interpolation, so echo k is that kernel k times (taps from the delay k (whole - 1) to k (whole + 2); taps
                // below 1e-7 of the peak are left out).
                const float delaySamples = delayTimeSmoothed.getNextValue() * (float) sampleRate;
                const int whole = (int) delaySamples;
                if (delaySamples != countKernelDelay)
                {
                    countKernelDelay = delaySamples;
                    const float f = 1.0f - (delaySamples - (float) whole), f2 = f * f, f3 = f2 * f;
                    const float h[4] = { 0.5f * (f3 - f2), 0.5f * (-3.0f * f3 + 4.0f * f2 + f),        // delay whole - 1, whole
                                         0.5f * (3.0f * f3 - 5.0f * f2 + 2.0f), 0.5f * (-f3 + 2.0f * f2 - f) };   // whole + 1, + 2
                    std::copy (h, h + 4, countKernels.begin());
                    for (int k = 2; k <= maxDelayEchoes; ++k)
                    {
                        const float* prev = countKernels.data() + countKernelStart (k - 1);
                        float* next = countKernels.data() + countKernelStart (k);
                        const int prevLen = 3 * (k - 1) + 1;
                        std::fill (next, next + 3 * k + 1, 0.0f);
                        for (int j = 0; j < prevLen; ++j)
                            for (int m = 0; m < 4; ++m)
                                next[j + m] += prev[j] * h[m];
                    }
                    // The outer taps of the higher echoes are tiny; only those above 1e-7 of the peak are read.
                    for (int k = 1; k <= maxDelayEchoes; ++k)
                    {
                        const float* kernel = countKernels.data() + countKernelStart (k);
                        const int len = 3 * k + 1;
                        float peak = 0.0f;
                        for (int j = 0; j < len; ++j)
                            peak = std::max (peak, std::abs (kernel[j]));
                        int lo = 0, hi = len - 1;
                        while (lo < hi && std::abs (kernel[lo]) < 1.0e-7f * peak)
                            ++lo;
                        while (hi > lo && std::abs (kernel[hi]) < 1.0e-7f * peak)
                            --hi;
                        countKernelRange[(size_t) k] = { lo, hi };
                    }
                }
                if (history != nullptr)
                {
                    const int size = history->size;
                    history->left[(size_t) historyWrite] = inL;
                    history->right[(size_t) historyWrite] = inR;
                    ++historyValid;
                    const juce::int64 limit = juce::jmin (historyValid, (juce::int64) size);
                    float sumL = 0.0f, sumR = 0.0f;
                    int stage = 0;
                    for (int k = 1; k <= echoes; ++k)
                    {
                        float eL = 0.0f, eR = 0.0f;
                        const float* kernel = countKernels.data() + countKernelStart (k);
                        const int first = k * (whole - 1);
                        const auto [lo, hi] = countKernelRange[(size_t) k];
                        for (int j = lo; j <= hi && first + j < limit; ++j)
                        {
                            // Whole-sample index; first + j < size keeps it inside the history.
                            int pos = historyWrite - (first + j);
                            if (pos < 0)
                                pos += size;
                            eL += kernel[j] * history->left[(size_t) pos];
                            eR += kernel[j] * history->right[(size_t) pos];
                        }
                        // The tone filter k times, as in k passes through the feedback.
                        for (int j = 0; j < k; ++j, ++stage)
                        {
                            if (! toneOn)
                                continue;
                            auto& sl = countTone[(size_t) (2 * stage)];
                            auto& sr = countTone[(size_t) (2 * stage + 1)];
                            sl = eL + toneCoef * (sl - eL);
                            sr = eR + toneCoef * (sr - eR);
                            eL = sl;
                            eR = sr;
                        }
                        // VERIFIED (ERGEBNIS-OFFEN-49): only the quiet side gets quieter, 1 - w; the first echo is
                        // quiet on the left, then the sides alternate.
                        if ((k & 1) != 0)
                            eL *= 1.0f - s.delayWidth;
                        else
                            eR *= 1.0f - s.delayWidth;
                        sumL += eL;
                        sumR += eR;
                    }
                    historyWrite = (historyWrite + 1) % size;
                    wetL[i] += sumL * s.delayMix;
                    wetR[i] += sumR * s.delayMix;
                }
            }
            else if (useDelay)
            {
                // VERIFIED: Stacker reads the exact delay, not a whole sample, with a 4-point Catmull-Rom
                // interpolation in each pass, so echo k is the kernel k times. The echoes match within -35 dB, mostly
                // below -50 dB; the rest is the float precision of the delay time, which grows over many passes.
                const float delaySamples = delayTimeSmoothed.getNextValue() * (float) sampleRate;
                const int whole = (int) delaySamples;
                const float frac = 1.0f - (delaySamples - (float) whole);     // read position (write - whole - 1) + frac
                const int i0 = (delayWrite - whole - 1 + 2 * delayLen) % delayLen;
                const int im = (i0 + delayLen - 1) % delayLen;
                const int i1 = (i0 + 1) % delayLen;
                const int i2 = (i0 + 2) % delayLen;
                const float f2 = frac * frac, f3 = f2 * frac;
                const float wm = 0.5f * (-f3 + 2.0f * f2 - frac);
                const float w0 = 0.5f * (3.0f * f3 - 5.0f * f2 + 2.0f);
                const float w1 = 0.5f * (-3.0f * f3 + 4.0f * f2 + frac);
                const float w2 = 0.5f * (f3 - f2);
                auto read = [&] (const float* d) { return wm * d[im] + w0 * d[i0] + w1 * d[i1] + w2 * d[i2]; };
                const float dL = read (dlL);
                const float dR = read (dlR);
                const float dW = read (dlW);

                // Tone filter in the feedback path (one-pole low pass)
                toneState[0] = dL + toneCoef * (toneState[0] - dL);
                toneState[1] = dR + toneCoef * (toneState[1] - dR);
                toneState[2] = dW + toneCoef * (toneState[2] - dW);

                // Width (calibration, packages 23, 24, 39, 40): echo k is L = M (1 - w c), R = M (1 + w c) with
                // c = +1, -1, +1 ... (the first echo is louder on the right); the middle stays the same. The side
                // part runs in its own line and changes its sign with each pass.
                dlL[delayWrite] = inL + toneState[0] * s.delayFeedback;
                dlR[delayWrite] = inR + toneState[1] * s.delayFeedback;
                dlW[delayWrite] = s.delayWidth * 0.5f * (inL + inR) - toneState[2] * s.delayFeedback;
                delayWrite = (delayWrite + 1) % delayLen;

                wetL[i] += (toneState[0] - toneState[2]) * s.delayMix;
                wetR[i] += (toneState[1] + toneState[2]) * s.delayMix;
            }

            if (useRoom)
            {
                wetL[i] += dryBuffer.getSample (0, i) * s.roomMix;
                wetR[i] += dryBuffer.getSample (1, i) * s.roomMix;
            }

            wetL[i] *= duckGain;
            wetR[i] *= duckGain;
        }

        buffer.addFrom (0, 0, wetBuffer, 0, 0, numSamples);
        buffer.addFrom (1, 0, wetBuffer, 1, 0, numSamples);
    }
    else
    {
        // Keep the delay line silent so old echoes do not return when the mix goes up again.
        if (! delayLineSilent)
        {
            delayLine.clear();
            delayLineSilent = true;
        }
        countWasRunning = false;
        duckEnv = 0.0f;
    }

    // 5. Output gain
    // The first block starts at the target gain. A ramp from 0 would fade in the first hit.
    if (! outputGainStarted)
    {
        outputGain.setCurrentAndTargetValue (juce::Decibels::decibelsToGain (s.outputDb));
        outputGainStarted = true;
    }
    outputGain.setTargetValue (juce::Decibels::decibelsToGain (s.outputDb));
    for (int i = 0; i < numSamples; ++i)
    {
        const float g = outputGain.getNextValue();
        left[i] *= g;
        right[i] *= g;
    }
}

void FxChain::ensureEchoHistory()
{
    if (echoHistory.load (std::memory_order_acquire) != nullptr)
        return;
    auto h = std::make_unique<EchoHistory>();
    h->size = echoHistorySize();
    h->left.assign ((size_t) h->size, 0.0f);
    h->right.assign ((size_t) h->size, 0.0f);
    echoHistoryStore = std::move (h);
    echoHistory.store (echoHistoryStore.get(), std::memory_order_release);
}
} // namespace ds
