#include "FxChain.h"
#include <juce_audio_formats/juce_audio_formats.h>
#include "StackerCalibration.h"

namespace ds
{
void FxChain::prepare (double newSampleRate, int maxBlockSize)
{
    // The rate and the echo history change together: ensureEchoHistory() waits until both are consistent.
    const juce::ScopedLock historyLock (echoHistoryLock);
    {
        const juce::ScopedLock lock (impulseSourceLock);
        const bool rateChanged = ! juce::exactlyEqual (sampleRate, newSampleRate);
        sampleRate = newSampleRate;
        // The impulse is played sample by sample at the host rate.
        if (rateChanged && impulseRequested.load())
            queueImpulseShape();
    }
    maxBlock = maxBlockSize;

    juce::dsp::ProcessSpec spec { sampleRate, (juce::uint32) maxBlockSize, 2 };
    lowShelf.prepare (spec);
    midPeak.prepare (spec);
    highShelf.prepare (spec);
    compressor.prepare (spec);

    dryBuffer.setSize (2, maxBlockSize);
    wetBuffer.setSize (2, maxBlockSize);
    duckGains.assign ((size_t) maxBlockSize, 1.0f);
    for (auto& r : returnStrips)
    {
        r.filter.prepare (spec);
        r.configured = false;
    }

    delayLine.setSize (3, (int) (sampleRate * (maxDelaySeconds + maxDelayModSeconds)) + 4);
    // A history of another sample rate does not fit; ensureEchoHistory makes a new one when needed.
    if (echoHistoryStore != nullptr && echoHistoryStore->size != echoHistorySize())
    {
        echoHistory.store (nullptr, std::memory_order_release);
        echoHistoryStore.reset();
    }
    delayTimeSmoothed.reset (sampleRate, 0.05);
    delayModHubSmoothed.reset (sampleRate, 0.05);
    outputGain.reset (sampleRate, 0.02);
    outputGainStarted = false;

    reverb.setSampleRate (sampleRate);
    // JUCE makes the most recently submitted impulse available during prepare.
    applyPendingImpulse();
    convolution.prepare (spec);
    impulseHighPass.prepare (spec);
    impulseHighPassStep = -1;
    impulseDelay.setSize (2, stacker::impulseLatencySamples);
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
    cascadeWrite = 0;
    cascadeValid = 0;
    countWasModulated = false;
    delayModPhase = 0.0;
    delayModHubSmoothed.setCurrentAndTargetValue (0.0f);
    duckEnv = 0.0f;
    reverb.reset();
    convolution.reset();
    impulseHighPass.reset();
    impulseDelay.clear();
    impulseDelayPos = 0;
    delayLineSilent = true;
    for (auto& r : returnStrips)
    {
        r.configured = false;
        r.pumpPos = 0;
    }
    numNoteStarts = 0;
}

void FxChain::noteStarted (int samplePosition) noexcept
{
    if (numNoteStarts < maxNoteStarts)
        noteStarts[(size_t) numNoteStarts++] = samplePosition;
}

void FxChain::advancePump (ReturnStrip& strip, int numSamples) noexcept
{
    strip.pumpPos += numSamples;
    for (int k = 0; k < numNoteStarts; ++k)
        if (noteStarts[(size_t) k] >= chunkOffset && noteStarts[(size_t) k] < chunkOffset + numSamples)
            strip.pumpPos = chunkOffset + numSamples - noteStarts[(size_t) k];
}

void FxChain::processReturn (ReturnStrip& strip, float* left, float* right, int numSamples, const ReturnSettings& r)
{
    // New settings keep the filter state, so that a moving control does not click.
    if (! strip.configured || r.filter != strip.filterSetup)
    {
        if (! strip.configured)
            strip.filter.start (r.filter, sampleRate);
        else
            strip.filter.update (r.filter, sampleRate);
        strip.filterSetup = r.filter;
    }
    if (! strip.configured || r.eqOn != strip.eqOn || r.eq != strip.eqSetup)
    {
        const auto z1 = strip.eq.z1, z2 = strip.eq.z2;
        const bool wasActive = strip.configured && strip.eqOn && strip.eq.active;
        strip.eq.set (r.eq, sampleRate);
        if (wasActive)
        {
            strip.eq.z1 = z1;
            strip.eq.z2 = z2;
        }
        strip.eqOn = r.eqOn;
        strip.eqSetup = r.eq;
    }
    strip.configured = true;

    if (strip.filter.active)
        for (int i = 0; i < numSamples; ++i)
            strip.filter.process (left[i], right[i]);
    if (strip.eqOn && strip.eq.active)
        for (int i = 0; i < numSamples; ++i)
        {
            left[i] = strip.eq.process (left[i], 0);
            right[i] = strip.eq.process (right[i], 1);
        }

    if (! r.pumps())
    {
        advancePump (strip, numSamples);
        return;
    }
    // VERIFIED (RU4, RU8, RU9, RU12, RU16): g = 1 - AmpDepth (1 - e (t)), e as the noise envelope (Division in beats,
    // the last level holds), with LOOP it starts again after its length; a note starts it again.
    const juce::int64 length = juce::jmax (1, r.pumpSamples);
    int next = 0;
    while (next < numNoteStarts && noteStarts[(size_t) next] < chunkOffset)
        ++next;
    for (int i = 0; i < numSamples; ++i)
    {
        while (next < numNoteStarts && noteStarts[(size_t) next] == chunkOffset + i)
        {
            strip.pumpPos = 0;
            ++next;
        }
        const juce::int64 pos = strip.pumpPos++;
        const float phase = r.pumpLoop ? (float) ((double) (pos % length) / (double) length)
                                       : (float) juce::jmin (1.0, (double) pos / (double) length);
        const float g = 1.0f - r.pumpDepth * (1.0f - r.pump.shape.stackerLinearAt (phase));
        left[i] *= g;
        right[i] *= g;
    }
}

bool FxChain::loadImpulse (const juce::File& file, ImpulseShape shape)
{
    juce::AudioBuffer<float> source;
    if (file.existsAsFile())
    {
        juce::AudioFormatManager formats;
        formats.registerBasicFormats();
        std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (file));
        if (reader != nullptr && reader->lengthInSamples > 0)
        {
            const int channels = juce::jlimit (1, 2, (int) reader->numChannels);
            const int length = (int) juce::jmin ((juce::int64) (60 * 192000), reader->lengthInSamples);
            source.setSize (channels, length);
            if (! reader->read (&source, 0, length, 0, true, channels > 1))
                source.setSize (0, 0);
        }
    }

    const juce::ScopedLock lock (impulseSourceLock);
    impulseShape = shape;
    impulseSource = std::move (source);
    const bool loaded = impulseSource.getNumSamples() > 0;
    if (loaded)
        queueImpulseShape();
    else if (impulseRequested.load())
        queueImpulse ({});
    return loaded;
}

void FxChain::setImpulseShape (ImpulseShape shape)
{
    const juce::ScopedLock lock (impulseSourceLock);
    if (shape == impulseShape)
        return;
    impulseShape = shape;
    if (impulseRequested.load())
        queueImpulseShape();
}

void FxChain::queueImpulseShape()
{
    // VERIFIED (RH6 to RH12): the part from floor (start N) to floor (end N) of the file (N = its samples), at full
    // level from there on. The file is played sample by sample at the host rate, without rate conversion.
    // Tune, fitted from RH13 and RH14 (single click, 48 kHz; rest -31 dB at half speed, -15 to -17 dB at double speed,
    // about Stacker's own fluctuation): half speed keeps every sample and puts between h[i] and h[i+1] a 5-point
    // interpolation (coefficients below, sum 1, measured, not a known formula) and starts 4 samples later, so the
    // taps that reach ahead are heard before the first sample; double speed takes the odd samples
    // h[2j - 1], so it starts one sample later. No level change. The right channel comes one sample earlier than the
    // left in every measurement (RH, RT), so its first sample is dropped.
    constexpr float halfTaps[5] { 0.025f, -0.155f, 0.703f, 0.467f, -0.040f };   // h[i-2] .. h[i+2]
    const int n = impulseSource.getNumSamples();
    const int first = juce::jlimit (0, n, (int) std::floor ((double) juce::jlimit (0.0f, 1.0f, impulseShape.start) * n));
    const int last = juce::jlimit (first, n, (int) std::floor ((double) juce::jlimit (0.0f, 1.0f, impulseShape.end) * n));
    const int length = last - first;
    const int step = impulseShape.tuneStep;
    const int outLength = step <= 0 ? 2 * length + 4 : (step >= 2 ? (length + 2) / 2 : length);
    const int channels = juce::jmax (1, impulseSource.getNumChannels());
    juce::AudioBuffer<float> part (channels, juce::jmax (1, outLength));
    part.clear();
    for (int ch = 0; ch < impulseSource.getNumChannels() && length > 0; ++ch)
    {
        const float* src = impulseSource.getReadPointer (ch, first);
        auto at = [&] (int i) { return i >= 0 && i < length ? src[i] : 0.0f; };
        float* dst = part.getWritePointer (ch);
        if (step <= 0)
        {
            for (int i = -2; i < length; ++i)
            {
                dst[4 + 2 * i] = at (i);
                float v = 0.0f;
                for (int k = 0; k < 5; ++k)
                    v += halfTaps[k] * at (i - 2 + k);
                dst[5 + 2 * i] = v;
            }
        }
        else if (step >= 2)
        {
            for (int j = 0; j < outLength; ++j)
                dst[j] = at (2 * j - 1);
        }
        else
        {
            std::copy (src, src + length, dst);
        }
        if (ch == 1)
        {
            std::copy (dst + 1, dst + part.getNumSamples(), dst);
            dst[part.getNumSamples() - 1] = 0.0f;
        }
    }

    queueImpulse (std::move (part));
}

void FxChain::queueImpulse (juce::AudioBuffer<float>&& part)
{
    const juce::SpinLock::ScopedLockType lock (pendingImpulseLock);
    impulseRequested.store (part.getNumSamples() > 0);
    queuedImpulseSamples.store (part.getNumSamples());
    std::swap (pendingImpulse, part);
    impulseUpdatePending = true;
}

void FxChain::applyPendingImpulse()
{
    juce::AudioBuffer<float> part;
    {
        // The producer can replace a pending buffer. Wait for the next block if it is publishing now.
        const juce::SpinLock::ScopedTryLockType lock (pendingImpulseLock);
        if (! lock.isLocked() || ! impulseUpdatePending)
            return;

        part = std::move (pendingImpulse);
        impulseUpdatePending = false;
    }

    if (part.getNumSamples() == 0)
    {
        usingImpulse = false;
        convolution.reset();
        impulseDelay.clear();
        impulseDelayPos = 0;
        return;
    }

    const auto stereo = part.getNumChannels() > 1 ? juce::dsp::Convolution::Stereo::yes : juce::dsp::Convolution::Stereo::no;
    convolution.loadImpulseResponse (std::move (part), sampleRate, stereo,
                                     juce::dsp::Convolution::Trim::no, juce::dsp::Convolution::Normalise::no);
    // prepare() runs the queued load on this thread and starts the new impulse at once (offline only: it allocates).
    if (synchronousImpulse.load())
        convolution.prepare ({ sampleRate, (juce::uint32) maxBlock, 2 });
    usingImpulse = true;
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

void FxChain::process (juce::AudioBuffer<float>& buffer, const juce::AudioBuffer<float>& sends, int numSamples,
                       const FxSettings& s)
{
    if (buffer.getNumChannels() < 2 || numSamples <= 0)
        return;
    jassert (sends.getNumChannels() >= 4 && sends.getNumSamples() >= numSamples);
    applyPendingImpulse();

    // Internal buffers have the prepared block size. Larger host blocks are split.
    for (int start = 0; start < numSamples; start += maxBlock)
    {
        const int n = juce::jmin (maxBlock, numSamples - start);
        juce::AudioBuffer<float> view (buffer.getArrayOfWritePointers(), 2, start, n);
        const float* sendPtrs[4];
        for (int ch = 0; ch < 4; ++ch)
            sendPtrs[ch] = sends.getReadPointer (ch, start);
        chunkOffset = start;
        processChunk (view, sendPtrs, n, s);
    }
    numNoteStarts = 0;
    chunkOffset = 0;
}

void FxChain::processChunk (juce::AudioBuffer<float>& buffer, const float* const* sends, int numSamples, const FxSettings& s)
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
    // The processor turns a time of 0 into 4000 ms (Stacker, DT0); a time of 0 here gives no echo.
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
        if (history != nullptr && history->size != echoHistorySize())
            history = nullptr;   // never expected (prepare drops it); a history of another rate would read past its end
        const bool countMode = useDelay && s.delayEchoes > 0;
        const int echoes = juce::jlimit (1, maxDelayEchoes, s.delayEchoes);
        delayModHubSmoothed.setTargetValue (juce::jlimit (0.0f, (float) maxDelayModSeconds, s.delayModHub));
        const double modStep = juce::jmax (0.0, (double) s.delayModRateHz) / sampleRate;
        // The cascade runs while the modulation moves; without it the kernels of one pass give the same echoes.
        const bool countModulated = countMode && (delayModHubSmoothed.isSmoothing() || delayModHubSmoothed.getTargetValue() > 0.0f);
        if (countMode && (! countWasRunning || countModulated != countWasModulated))
        {
            historyValid = 0;
            cascadeValid = 0;
            countTone.fill (0.0f);
        }
        countWasRunning = countMode;
        countWasModulated = countModulated;
        lastDelayRun = ! useDelay ? DelayRun::none
                     : ! countMode ? DelayRun::fade
                     : history == nullptr ? DelayRun::none
                     : countModulated ? DelayRun::cascade : DelayRun::count;
        lastCountEchoes = echoes;
        // Echo k reads up to k (whole + 2) samples back (see the kernels below).
        lastCountSpan = echoes * ((int) (delayTimeSmoothed.getTargetValue() * (float) sampleRate) + 3) + 1;
        // VERIFIED (ERGEBNIS-OFFEN-66, DH2 to DH6): DelayShape is a level ramp over the echoes of the count mode.
        std::array<float, (size_t) maxDelayEchoes + 1> shapeGain {};
        if (countMode)
            for (int k = 1; k <= echoes; ++k)
                shapeGain[(size_t) k] = stacker::delayShapeFactor (s.delayShape, k, echoes);

        if (useDelay && ! countMode)
            delayLineSilent = false;
        // The loop gain stays below 1 for every control and macro position (issue #85).
        const float feedback = juce::jlimit (0.0f, stacker::maxDelayFeedback(), s.delayFeedback);

        float* dlL = delayLine.getWritePointer (0);
        float* dlR = delayLine.getWritePointer (1);
        float* dlW = delayLine.getWritePointer (2);

        // Room input is send B; the room runs in its own buffer.
        if (useRoom && usingImpulse)
        {
            // VERIFIED (RH): the return starts stacker::impulseLatencySamples after the dry signal.
            const int latency = impulseDelay.getNumSamples();
            for (int ch = 0; ch < 2; ++ch)
            {
                const float* in = sends[2 + ch];
                float* d = dryBuffer.getWritePointer (ch);
                float* line = impulseDelay.getWritePointer (ch);
                int pos = impulseDelayPos;
                for (int i = 0; i < numSamples; ++i)
                {
                    d[i] = line[pos];
                    line[pos] = in[i];
                    if (++pos == latency)
                        pos = 0;
                }
            }
            impulseDelayPos = (impulseDelayPos + numSamples) % juce::jmax (1, latency);
            juce::dsp::AudioBlock<float> roomBlock (dryBuffer.getArrayOfWritePointers(), 2, (size_t) numSamples);
            juce::dsp::ProcessContextReplacing<float> roomCtx (roomBlock);
            convolution.process (roomCtx);
            // VERIFIED (RH1 to RH5): 'ReverbHiPass' is a 2nd order Butterworth high pass on the return.
            if (s.impulseHighPass != impulseHighPassStep)
            {
                impulseHighPassStep = s.impulseHighPass;
                const double hz = stacker::impulseHighPassHz (impulseHighPassStep);
                if (hz > 0.0)
                    *impulseHighPass.state = *juce::dsp::IIR::Coefficients<float>::makeHighPass (sampleRate, (float) hz, 0.70710678f);
                impulseHighPass.reset();
            }
            if (stacker::impulseHighPassHz (impulseHighPassStep) > 0.0)
                impulseHighPass.process (roomCtx);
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
                dryBuffer.copyFrom (ch, 0, sends[2 + ch], numSamples);
            reverb.processStereo (dryBuffer.getWritePointer (0), dryBuffer.getWritePointer (1), numSamples);
        }

        for (int i = 0; i < numSamples; ++i)
        {
            // The delay gets send A.
            const float inL = sends[0][i], inR = sends[1][i];

            // Envelope follower for ducking (the dry signal)
            const float level = juce::jmax (std::abs (left[i]), std::abs (right[i]));
            const float coef = level > duckEnv ? duckAtkCoef : duckRelCoef;
            duckEnv = level + coef * (duckEnv - level);
            duckGains[(size_t) i] = 1.0f - s.duck * juce::jmin (1.0f, duckEnv * 2.0f);

            // Delay modulation in samples: hub / 2 (1 + sin), only upwards from the set time.
            const float hub = delayModHubSmoothed.getNextValue();
            const float modSamples = hub > 0.0f
                ? (float) (0.5 * (double) hub * sampleRate * (1.0 + std::sin (juce::MathConstants<double>::twoPi * delayModPhase)))
                : 0.0f;
            delayModPhase += modStep;
            delayModPhase -= std::floor (delayModPhase);

            if (countModulated)
            {
                if (history != nullptr)
                {
                    // Each echo reads the line before it at the modulated delay (Catmull-Rom, as in the fade mode),
                    // then passes the tone filter once.
                    const float delaySamples = juce::jmin (delayTimeSmoothed.getNextValue() * (float) sampleRate + modSamples,
                                                           (float) (cascadeLength() - 4));
                    const int whole = (int) delaySamples;
                    const float frac = 1.0f - (delaySamples - (float) whole);
                    const float f2 = frac * frac, f3 = f2 * frac;
                    const float w[4] = { 0.5f * (-f3 + 2.0f * f2 - frac), 0.5f * (3.0f * f3 - 5.0f * f2 + 2.0f),     // age whole + 2, + 1
                                         0.5f * (-3.0f * f3 + 4.0f * f2 + frac), 0.5f * (f3 - f2) };          // age whole, whole - 1
                    const int len = cascadeLength();
                    float* hl = history->left.data();
                    float* hr = history->right.data();
                    float sumL = 0.0f, sumR = 0.0f;
                    float prevL = inL, prevR = inR;
                    for (int k = 1; k <= echoes; ++k)
                    {
                        // Line k - 1 gets the value of this sample (the input or echo k - 1) after it was read.
                        const int base = (k - 1) * len;
                        float eL = 0.0f, eR = 0.0f;
                        for (int m = 0; m < 4; ++m)
                        {
                            const int age = whole + 2 - m;
                            if (age < 1 || age > cascadeValid)
                                continue;
                            int pos = cascadeWrite - age;
                            if (pos < 0)
                                pos += len;
                            eL += w[m] * hl[base + pos];
                            eR += w[m] * hr[base + pos];
                        }
                        hl[base + cascadeWrite] = prevL;
                        hr[base + cascadeWrite] = prevR;
                        if (toneOn)
                        {
                            auto& sl = countTone[(size_t) (2 * (k - 1))];
                            auto& sr = countTone[(size_t) (2 * (k - 1) + 1)];
                            sl = eL + toneCoef * (sl - eL);
                            sr = eR + toneCoef * (sr - eR);
                            eL = sl;
                            eR = sr;
                        }
                        prevL = eL;
                        prevR = eR;
                        eL *= shapeGain[(size_t) k];
                        eR *= shapeGain[(size_t) k];
                        if ((k & 1) != 0)
                            eL *= 1.0f - s.delayWidth;
                        else
                            eR *= 1.0f - s.delayWidth;
                        sumL += eL;
                        sumR += eR;
                    }
                    cascadeWrite = (cascadeWrite + 1) % len;
                    ++cascadeValid;
                    wetL[i] += sumL * s.delayMix;
                    wetR[i] += sumR * s.delayMix;
                }
            }
            else if (countMode)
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
                        eL *= shapeGain[(size_t) k];
                        eR *= shapeGain[(size_t) k];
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
                const float delaySamples = juce::jmin (delayTimeSmoothed.getNextValue() * (float) sampleRate + modSamples,
                                                       (float) (delayLen - 4));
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
                dlL[delayWrite] = inL + toneState[0] * feedback;
                dlR[delayWrite] = inR + toneState[1] * feedback;
                dlW[delayWrite] = s.delayWidth * 0.5f * (inL + inR) - toneState[2] * feedback;
                delayWrite = (delayWrite + 1) % delayLen;

                wetL[i] += (toneState[0] - toneState[2]) * s.delayMix;
                wetR[i] += (toneState[1] + toneState[2]) * s.delayMix;
            }

        }

        // Return channels: filter, EQ and pump on each return, then the room level, then the ducking.
        if (useDelay)
            processReturn (returnStrips[0], wetL, wetR, numSamples, s.returns[0]);
        else
            advancePump (returnStrips[0], numSamples);
        if (useRoom)
        {
            auto* roomL = dryBuffer.getWritePointer (0);
            auto* roomR = dryBuffer.getWritePointer (1);
            processReturn (returnStrips[1], roomL, roomR, numSamples, s.returns[1]);
            for (int i = 0; i < numSamples; ++i)
            {
                wetL[i] += roomL[i] * s.roomMix;
                wetR[i] += roomR[i] * s.roomMix;
            }
        }
        else
        {
            advancePump (returnStrips[1], numSamples);
        }
        for (int i = 0; i < numSamples; ++i)
        {
            wetL[i] *= duckGains[(size_t) i];
            wetR[i] *= duckGains[(size_t) i];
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
        lastDelayRun = DelayRun::none;
        duckEnv = 0.0f;
        for (auto& r : returnStrips)
            advancePump (r, numSamples);
        // The modulation runs on (free from prepare()).
        delayModHubSmoothed.setTargetValue (juce::jlimit (0.0f, (float) maxDelayModSeconds, s.delayModHub));
        delayModHubSmoothed.skip (numSamples);
        delayModPhase += (double) numSamples * juce::jmax (0.0, (double) s.delayModRateHz) / sampleRate;
        delayModPhase -= std::floor (delayModPhase);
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
    const juce::ScopedLock historyLock (echoHistoryLock);
    if (echoHistory.load (std::memory_order_acquire) != nullptr)
        return;
    auto h = std::make_unique<EchoHistory>();
    h->size = echoHistorySize();
    h->left.assign ((size_t) h->size, 0.0f);
    h->right.assign ((size_t) h->size, 0.0f);
    echoHistoryStore = std::move (h);
    echoHistory.store (echoHistoryStore.get(), std::memory_order_release);
}

bool FxChain::delayHoldsSignal (float level) const
{
    // The newest 'count' samples before 'write' of a ring of 'size' samples starting at 'base'.
    auto loud = [level] (const float* d, int base, int size, int write, juce::int64 count)
    {
        const int n = (int) juce::jlimit ((juce::int64) 0, (juce::int64) size, count);
        for (int j = 1; j <= n; ++j)
        {
            int pos = write - j;
            if (pos < 0)
                pos += size;
            if (std::abs (d[base + pos]) > level)
                return true;
        }
        return false;
    };
    switch (lastDelayRun)
    {
        case DelayRun::fade:
            for (int ch = 0; ch < delayLine.getNumChannels(); ++ch)
                if (juce::FloatVectorOperations::findMaximum (delayLine.getReadPointer (ch), delayLine.getNumSamples()) > level
                    || juce::FloatVectorOperations::findMinimum (delayLine.getReadPointer (ch), delayLine.getNumSamples()) < -level)
                    return true;
            return false;
        case DelayRun::count:
        case DelayRun::cascade:
        {
            const auto* history = echoHistory.load (std::memory_order_acquire);
            if (history == nullptr)
                return false;
            if (lastDelayRun == DelayRun::count)
            {
                const auto count = juce::jmin (historyValid, (juce::int64) lastCountSpan);
                return loud (history->left.data(), 0, history->size, historyWrite, count)
                       || loud (history->right.data(), 0, history->size, historyWrite, count);
            }
            // Line k - 1 feeds echo k; only the samples written since the cascade started count.
            const int len = cascadeLength();
            for (int k = 0; k < lastCountEchoes; ++k)
                if (loud (history->left.data(), k * len, len, cascadeWrite, cascadeValid)
                    || loud (history->right.data(), k * len, len, cascadeWrite, cascadeValid))
                    return true;
            return false;
        }
        case DelayRun::none:
            break;
    }
    return false;
}

int FxChain::echoHistorySamples() const
{
    const juce::ScopedLock historyLock (echoHistoryLock);
    return echoHistoryStore != nullptr ? echoHistoryStore->size : 0;
}
} // namespace ds
