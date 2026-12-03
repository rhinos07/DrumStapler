#pragma once

#include <juce_dsp/juce_dsp.h>
#include <atomic>
#include <cmath>
#include <array>
#include <memory>
#include <vector>

namespace ds
{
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
    float duck = 0.5f, duckReleaseMs = 150.0f;
    float roomSize = 0.3f, roomDamp = 0.5f, roomMix = 0.0f;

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

// Master effect chain: Drive -> EQ -> Compressor -> Pump (ducked delay + room) -> Output.
class FxChain
{
public:
    // The longest delay. VERIFIED (ERGEBNIS-OFFEN-53): Stacker limits the echo distance to 4000 ms, also for slow
    // note values.
    static constexpr double maxDelaySeconds = 4.0;
    static constexpr int maxDelayEchoes = 20;

    void prepare (double sampleRate, int maxBlockSize);
    void reset();
    void process (juce::AudioBuffer<float>& buffer, int numSamples, const FxSettings& settings);

    // Impulse response for the room. Call from the message thread.
    // An empty file removes the impulse; the algorithmic room is then used.
    bool loadImpulse (const juce::File& file);
    bool hasImpulse() const noexcept { return impulseLoaded.load(); }

    // Size of the impulse that the audio thread currently uses (0 = not loaded yet).
    int currentImpulseSize() const { return convolution.getCurrentIRSize(); }

    // The echo count mode keeps the input of the last 20 x 4 s. That memory is only taken when a preset uses the
    // mode: call this from the message thread (not while prepare runs). The mode stays silent until it is there.
    void ensureEchoHistory();

private:
    void updateEq (const FxSettings& s);
    void processChunk (juce::AudioBuffer<float>& buffer, int numSamples, const FxSettings& settings);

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

    // Echo count mode: the input history (left, right) and a low pass cascade per echo (echo k passes the tone
    // filter k times, as it would with feedback).
    struct EchoHistory
    {
        std::vector<float> left, right;
        int size = 0;
    };
    std::unique_ptr<EchoHistory> echoHistoryStore;           // owned and replaced only on the message thread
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
    int echoHistorySize() const noexcept { return (int) (sampleRate * maxDelaySeconds * maxDelayEchoes) + 2 * maxDelayEchoes + 8; }

    juce::Reverb reverb;
    juce::dsp::Convolution convolution;
    std::atomic<bool> impulseLoaded { false };
    juce::SmoothedValue<float> outputGain;
    bool outputGainStarted = false;   // false until the first block after prepare
};
} // namespace ds
