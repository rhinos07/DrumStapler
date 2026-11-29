#pragma once

#include "Parameters.h"
#include "SampleData.h"
#include <juce_dsp/juce_dsp.h>
#include <array>

namespace ds
{
// Settings for one sample layer, latched at note-on (one-shot drum behaviour).
struct SampleLayerSetup
{
    bool active = false;
    SampleDataPtr data;
    float gainL = 0.0f, gainR = 0.0f;   // includes level, velocity, pan and scatter
    double rate = 1.0;                  // file samples per host sample
    double startPos = 0.0;              // in file samples
    int delaySamples = 0;               // host samples before the layer starts
    int attackSamples = 0;
    int holdSamples = 0;
    int decaySamples = 1;
    bool reverse = false;
    int filterType = 0;                 // 0 off, 1 LP, 2 HP, 3 BP
    float cutoff = 20000.0f;
    float reso = 0.707f;
};

// Settings for the synth layer, latched at note-on.
struct SynthLayerSetup
{
    bool active = false;
    float gainL = 0.0f, gainR = 0.0f;
    int wave = 0;
    float startFreq = 220.0f, endFreq = 50.0f;
    float pitchDecaySamples = 1000.0f;
    int attackSamples = 0;
    int decaySamples = 1000;
    float noise = 0.0f;
    float noiseDecaySamples = 1000.0f;
    float noiseTone = 4000.0f;
    float click = 0.0f;
    float drive = 0.0f;
    int delaySamples = 0;
};

struct VoiceSetup
{
    std::array<SampleLayerSetup, numSampleLayers> layers;
    SynthLayerSetup synth;
};

class DrumVoice
{
public:
    void prepare (double sampleRate, int maxBlockSize);
    void start (int note, const VoiceSetup& setup, juce::uint32 seed);
    void choke();                      // short fade out
    void kill();                       // immediate stop
    bool isActive() const noexcept { return active; }
    int getNote() const noexcept { return note; }
    juce::uint64 getAge() const noexcept { return age; }
    void setAge (juce::uint64 a) noexcept { age = a; }

    // Adds the voice output to the buffer (stereo).
    void render (juce::AudioBuffer<float>& out, int startSample, int numSamples);

private:
    struct SampleLayerState
    {
        SampleLayerSetup setup;
        double pos = 0.0;
        int t = 0;                     // host samples since layer start (after delay)
        int delay = 0;
        float env = 0.0f;
        float decayCoef = 0.0f;
        bool running = false;
        juce::dsp::StateVariableTPTFilter<float> filter;
    };

    struct SynthLayerState
    {
        SynthLayerSetup setup;
        double phase = 0.0;
        int t = 0;
        int delay = 0;
        bool running = false;
        float ampDecayCoef = 0.0f, ampEnv = 1.0f;
        float noiseCoef = 0.0f, noiseEnv = 1.0f;
        float pitchCoef = 0.0f, pitchEnv = 1.0f;
        float clickEnv = 1.0f, clickCoef = 0.0f;
        double clickPhase = 0.0;
        juce::dsp::StateVariableTPTFilter<float> noiseFilter;
        juce::Random random;
    };

    bool renderSampleLayer (SampleLayerState& s, float* left, float* right, int numSamples);
    bool renderSynthLayer (SynthLayerState& s, float* left, float* right, int numSamples);

    double sampleRate = 44100.0;
    bool active = false;
    int note = -1;
    juce::uint64 age = 0;

    float fadeGain = 1.0f;
    float fadeStep = 0.0f;
    bool fading = false;

    std::array<SampleLayerState, numSampleLayers> sampleLayers;
    SynthLayerState synthLayer;
    juce::AudioBuffer<float> scratch;   // per-voice mix before fade
};
} // namespace ds
