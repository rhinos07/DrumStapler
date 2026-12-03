#pragma once

#include <juce_dsp/juce_dsp.h>
#include <atomic>
#include <cmath>

namespace ds
{
struct FxSettings
{
    float drive = 0.0f, driveMix = 1.0f;
    float lowDb = 0.0f, midDb = 0.0f, midFreq = 1000.0f, highDb = 0.0f;
    float compThreshold = 0.0f, compRatio = 4.0f, compAttack = 10.0f, compRelease = 120.0f;
    float compMakeupDb = 0.0f, compMix = 1.0f;

    double delaySeconds = 0.125;        // 0 = no echo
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
    // The longest delay: 8/3 quarter notes at 20 BPM (the slowest tempo) are 8 s.
    static constexpr double maxDelaySeconds = 8.1;

    void prepare (double sampleRate, int maxBlockSize);
    void reset();
    void process (juce::AudioBuffer<float>& buffer, int numSamples, const FxSettings& settings);

    // Impulse response for the room. Call from the message thread.
    // An empty file removes the impulse; the algorithmic room is then used.
    bool loadImpulse (const juce::File& file);
    bool hasImpulse() const noexcept { return impulseLoaded.load(); }

    // Size of the impulse that the audio thread currently uses (0 = not loaded yet).
    int currentImpulseSize() const { return convolution.getCurrentIRSize(); }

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

    juce::Reverb reverb;
    juce::dsp::Convolution convolution;
    std::atomic<bool> impulseLoaded { false };
    juce::SmoothedValue<float> outputGain;
    bool outputGainStarted = false;   // false until the first block after prepare
};
} // namespace ds
