#pragma once

#include <juce_dsp/juce_dsp.h>
#include "DrumVoice.h"
#include <atomic>
#include <cmath>
#include <array>
#include <memory>
#include <vector>

namespace ds
{
// Return channel of the delay (0) or the room (1), as the channels 5 and 6 of Stacker. VERIFIED (ERGEBNIS-OFFEN-63,
// -64): the filter is the layer filter and EQ band 1 the layer EQ band, both on the output of the return (behind the
// delay feedback and behind the impulse); band 2 of Stacker has no effect on the returns. The pump multiplies the
// return by 1 - depth (1 - e (t)); its envelope starts again with each note.
struct ReturnSettings
{
    ChannelFilterSetup filter;
    bool eqOn = false;
    EqBandSetup eq;
    PumpEnvelope pump;                  // OFF: no pump
    float pumpDepth = 0.0f;             // 0..1 (Stacker: 'AmpDepth')
    bool pumpLoop = false;
    int pumpSamples = 1;                // length of the envelope (Division, host tempo)

    bool pumps() const noexcept { return pump.usesShape() && pumpDepth > 0.0005f; }
};

struct FxSettings
{
    float drive = 0.0f, driveMix = 1.0f;
    float lowDb = 0.0f, midDb = 0.0f, midFreq = 1000.0f, highDb = 0.0f;
    float compThreshold = 0.0f, compRatio = 4.0f, compAttack = 10.0f, compRelease = 120.0f;
    float compMakeupDb = 0.0f, compMix = 1.0f;

    double delaySeconds = 0.125;        // 0 = no echo
    int delayEchoes = 0;                // 0 = echoes fade with the feedback; 1 to 20 = this many echoes at full level
    float delayFeedback = 0.3f, delayTone = 6000.0f, delayMix = 0.0f;
    float delayWidth = 0.0f;            // 0 = echos in the middle, 1 = each echo on one side only
    float delayShape = 0.5f;            // echo count mode: level ramp over the echoes (stacker::delayShapeFactor)
    float delayModHub = 0.0f;           // modulation of the delay time: peak to peak in seconds (0 = off)
    float delayModRateHz = 0.01f;       // its rate
    float duck = 0.5f, duckReleaseMs = 150.0f;
    float roomSize = 0.3f, roomDamp = 0.5f, roomMix = 0.0f;
    int impulseHighPass = 0;            // 0 = off, 1 = 252 Hz, 2 = 813 Hz (stacker::impulseHighPassHz)
    std::array<ReturnSettings, numReturns> returns;   // filter, EQ and pump of the delay and room return

    float outputDb = 0.0f;
};

// When the master effects run. The chain and the display FX ACTIVE use the same thresholds.
inline bool driveRuns (const FxSettings& s) noexcept      { return s.drive > 0.001f && s.driveMix > 0.0f; }
inline bool eqBandRuns (float gainDb) noexcept            { return std::abs (gainDb) > 0.01f; }
inline bool compressorRuns (const FxSettings& s) noexcept { return s.compThreshold < -0.05f || s.compMakeupDb > 0.05f; }

// True if Drive, EQ or Compressor change the sound. The compressor runs without Mix, but then it
// does not change the sound. Delay and room (SPACE) do not count: the Stacker import uses them.
inline bool masterFxChangesSound (const FxSettings& s) noexcept
{
    return driveRuns (s) || eqBandRuns (s.lowDb) || eqBandRuns (s.midDb) || eqBandRuns (s.highDb)
           || (compressorRuns (s) && s.compMix > 0.0f);
}

// How the impulse response is played: speed step (0 = half, 1 = normal, 2 = double) and the part of the file
// from start to end (shares of its length).
struct ImpulseShape
{
    int tuneStep = 1;
    float start = 0.0f, end = 1.0f;
    bool operator== (const ImpulseShape& o) const noexcept
    {
        return tuneStep == o.tuneStep && juce::exactlyEqual (start, o.start) && juce::exactlyEqual (end, o.end);
    }
    bool operator!= (const ImpulseShape& o) const noexcept { return ! (*this == o); }
};

// Master effect chain: Drive -> EQ -> Compressor on the dry mix, then the returns: the delay gets send A and the
// room send B (channels 0, 1 = send A left, right; 2, 3 = send B). Each return has filter -> EQ -> pump -> mix
// (ESTIMATE: the pump after filter and EQ, not measured), both are ducked by the dry signal; -> Output.
class FxChain
{
public:
    // The longest delay. VERIFIED (ERGEBNIS-OFFEN-53): Stacker limits the echo distance to 4000 ms, also for slow
    // note values.
    static constexpr double maxDelaySeconds = 4.0;
    static constexpr int maxDelayEchoes = 20;
    // The largest swing of the delay modulation (fade mode, depth 1: 62.5 ms, ERGEBNIS-OFFEN-66).
    static constexpr double maxDelayModSeconds = 0.0625;

    void prepare (double sampleRate, int maxBlockSize);
    void reset();
    // 'sends' has 4 channels and at least numSamples samples.
    void process (juce::AudioBuffer<float>& buffer, const juce::AudioBuffer<float>& sends, int numSamples,
                  const FxSettings& settings);
    // A note starts at this sample of the next process() block: the pump envelopes start again.
    void noteStarted (int samplePosition) noexcept;

    // Impulse response for the room. Call from the message thread.
    // An empty file removes the impulse; the algorithmic room is then used.
    // As in Stacker the file is played sample by sample at the host rate (no rate conversion, no normalising).
    bool loadImpulse (const juce::File& file, ImpulseShape shape = {});
    // Loads the impulse again when the shape changed. Call from the message thread.
    void setImpulseShape (ImpulseShape shape);
    bool hasImpulse() const noexcept { return impulseRequested.load(); }
    // Samples of the shaped impulse last handed to the convolution (0 without one). Any thread.
    int impulseLength() const noexcept { return queuedImpulseSamples.load(); }
    // Offline (non-realtime) rendering: a new impulse is taken at the next process() call, without the background
    // load and the 0.05 s crossfade of the convolution, so a render does not depend on thread timing.
    void setSynchronousImpulse (bool shouldBeSynchronous) noexcept { synchronousImpulse.store (shouldBeSynchronous); }

    // Call on the processing thread or while processing is stopped.
    int currentImpulseSize() const { return usingImpulse ? convolution.getCurrentIRSize() : 0; }

    // The echo count mode keeps the input of the last 20 x 4 s. That memory is only taken when a preset uses the
    // mode. Call from any thread except the audio thread; it is serialised with prepare(). The mode stays silent
    // until the memory is there.
    void ensureEchoHistory();
    // For tests: the size of the published history in samples (0 without one). Not for the audio thread.
    int echoHistorySamples() const;

    // Offline rendering (issue #68): true while the delay still holds input above 'level' that can come back as an
    // echo, even if the output is silent now (a tap muted by Width and pan, or by a pump). Scans the delay memory:
    // call on the processing thread between process() calls, not per block in real time.
    bool delayHoldsSignal (float level) const;

private:
    void updateEq (const FxSettings& s);
    void processChunk (juce::AudioBuffer<float>& buffer, const float* const* sends, int numSamples, const FxSettings& settings);
    void queueImpulseShape();
    void queueImpulse (juce::AudioBuffer<float>&&);
    void applyPendingImpulse();

    // Filter, EQ band and pump of one return channel.
    struct ReturnStrip
    {
        ChannelFilter filter;
        EqBand eq;
        ChannelFilterSetup filterSetup;
        EqBandSetup eqSetup;
        bool eqOn = false, configured = false;
        juce::int64 pumpPos = 0;        // samples since the last note
    };
    void processReturn (ReturnStrip& strip, float* left, float* right, int numSamples, const ReturnSettings& settings);
    void advancePump (ReturnStrip& strip, int numSamples) noexcept;
    std::array<ReturnStrip, numReturns> returnStrips;
    std::vector<float> duckGains;
    static constexpr int maxNoteStarts = 256;
    std::array<int, maxNoteStarts> noteStarts {};   // sample positions in the current block, in order
    int numNoteStarts = 0;
    int chunkOffset = 0;                            // position of the current chunk in the block

    using StereoIIR = juce::dsp::ProcessorDuplicator<juce::dsp::IIR::Filter<float>, juce::dsp::IIR::Coefficients<float>>;

    double sampleRate = 44100.0;
    int maxBlock = 512;

    StereoIIR lowShelf, midPeak, highShelf;
    float lastLow = 1000.0f, lastMid = 1000.0f, lastMidFreq = -1.0f, lastHigh = 1000.0f;

    juce::dsp::Compressor<float> compressor;
    juce::AudioBuffer<float> dryBuffer;
    juce::AudioBuffer<float> wetBuffer;

    // Delay: channel 0 and 1 are left and right, channel 2 is the side part that Width adds (its sign flips
    // with each echo).
    juce::AudioBuffer<float> delayLine;
    int delayWrite = 0;
    juce::SmoothedValue<float> delayTimeSmoothed;
    float toneState[3] { 0.0f, 0.0f, 0.0f };

    // Ducking envelope
    float duckEnv = 0.0f;

    bool delayLineSilent = true;
    // What the delay ran in the last block, for delayHoldsSignal(): the span of the count history its echoes read.
    enum class DelayRun { none, fade, count, cascade };
    DelayRun lastDelayRun = DelayRun::none;
    int lastCountEchoes = 0, lastCountSpan = 0;

    // Delay modulation (VERIFIED, ERGEBNIS-OFFEN-66): a sine that runs freely from prepare(), phase 0 rising; the
    // delay of each pass is the set time + hub / 2 (1 + sin).
    double delayModPhase = 0.0;                     // in periods, 0..1
    juce::SmoothedValue<float> delayModHubSmoothed;

    // Echo count mode: the input history (left, right) and a low pass cascade per echo (echo k passes the tone
    // filter k times, as it would with feedback).
    struct EchoHistory
    {
        std::vector<float> left, right;
        int size = 0;
    };
    // The store and the published pointer change only under echoHistoryLock (prepare, ensureEchoHistory), never on
    // the audio thread. prepare() runs while processing is stopped, so it may drop a history of another rate.
    juce::CriticalSection echoHistoryLock;
    std::unique_ptr<EchoHistory> echoHistoryStore;
    std::atomic<EchoHistory*> echoHistory { nullptr };
    int historyWrite = 0;
    juce::int64 historyValid = 0;                            // samples written since the mode started
    bool countWasRunning = false;
    std::array<float, 2 * maxDelayEchoes * (maxDelayEchoes + 1) / 2> countTone {};
    // Echo k reads the history with the Catmull-Rom kernel of one pass k times (3 k + 1 taps), from the delay
    // k (whole - 1) on; kernel k starts at countKernelStart (k). Rebuilt when the delay changes.
    static constexpr int countKernelStart (int k) noexcept { return (k - 1) * (3 * k + 2) / 2; }
    std::array<float, (size_t) (maxDelayEchoes * (3 * maxDelayEchoes + 5) / 2)> countKernels {};   // countKernelStart (21)
    std::array<std::pair<int, int>, (size_t) maxDelayEchoes + 1> countKernelRange {};   // taps above 1e-7 of the peak
    float countKernelDelay = -1.0f;
    // With modulation the echo count mode runs as a cascade: line 0 holds the input, line k echo k (k < 20); echo
    // k reads line k - 1 at the modulated delay, so each pass is modulated again (D_k (t) = tau (t) + D_k-1 (t - tau (t))).
    // The lines share the memory of the history.
    int cascadeWrite = 0;
    juce::int64 cascadeValid = 0;                            // samples written since the cascade started
    bool countWasModulated = false;
    int cascadeLength() const noexcept { return (int) (sampleRate * (maxDelaySeconds + 0.025)) + 8; }
    int echoHistorySize() const noexcept
    {
        return juce::jmax ((int) (sampleRate * maxDelaySeconds * maxDelayEchoes) + 2 * maxDelayEchoes + 8, maxDelayEchoes * cascadeLength());
    }

    juce::Reverb reverb;
    juce::dsp::Convolution convolution;
    juce::CriticalSection impulseSourceLock;        // used by file/shape updates and prepare, never by process
    juce::AudioBuffer<float> impulseSource;
    ImpulseShape impulseShape;
    std::atomic<bool> impulseRequested { false };
    std::atomic<int> queuedImpulseSamples { 0 };
    juce::SpinLock pendingImpulseLock;
    juce::AudioBuffer<float> pendingImpulse;        // an empty update removes the impulse
    bool impulseUpdatePending = false;
    bool usingImpulse = false;                     // owned by the processing thread while playback is active
    std::atomic<bool> synchronousImpulse { false };
    // Send B waits stacker::impulseLatencySamples before the convolution.
    juce::AudioBuffer<float> impulseDelay;
    int impulseDelayPos = 0;
    StereoIIR impulseHighPass;
    int impulseHighPassStep = -1;
    juce::SmoothedValue<float> outputGain;
    bool outputGainStarted = false;   // false until the first block after prepare
};
} // namespace ds
