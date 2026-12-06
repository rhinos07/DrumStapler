#pragma once

#include "Envelope.h"
#include "LayerFx.h"
#include "Modulation.h"
#include "StereoTools.h"
#include "Parameters.h"
#include "SampleData.h"
#include <juce_dsp/juce_dsp.h>
#include <array>

namespace ds
{
// Low cut (high pass) and high cut (low pass) filter of one channel.
struct ChannelFilterSetup
{
    bool on = false;
    float lowCut = 20.0f, lowRes = 0.707f;
    float highCut = 20000.0f, highRes = 0.707f;
    int stages = 1;     // 1, 2 or 4 second-order stages per cut (12, 24 or 48 dB per octave)

    bool operator== (const ChannelFilterSetup& o) const noexcept
    {
        return on == o.on && stages == o.stages && juce::exactlyEqual (lowCut, o.lowCut) && juce::exactlyEqual (lowRes, o.lowRes)
               && juce::exactlyEqual (highCut, o.highCut) && juce::exactlyEqual (highRes, o.highRes);
    }
    bool operator!= (const ChannelFilterSetup& o) const noexcept { return ! (*this == o); }
};

// High pass (low cut), then low pass (high cut), stereo. Each cut is a cascade of 1, 2 or 4 second-order
// stages on the same frequency. With 24 and 48 dB all stages are Butterworth and the resonance has no effect.
struct ChannelFilter
{
    static constexpr int maxStages = 4;

    void prepare (const juce::dsp::ProcessSpec& spec);
    void start (const ChannelFilterSetup& setup, double sampleRate);
    void setCutoffs (float lowCut, float highCut, double sampleRate) noexcept;   // while the note plays (mod envelopes)
    // New settings while the filter runs (return channels): keeps the state unless the slope or On changes.
    void update (const ChannelFilterSetup& setup, double sampleRate);
    void process (float& left, float& right) noexcept;

    bool active = false;
    int stages = 1;
    std::array<juce::dsp::StateVariableTPTFilter<float>, maxStages> highPass, lowPass;
};

// Settings for one sample layer, latched at note-on (one-shot drum behaviour).
struct SampleLayerSetup
{
    bool active = false;
    SampleDataPtr data;
    float gainL = 0.0f, gainR = 0.0f;   // includes level, velocity, pan and scatter
    float pan = 0.0f, level = 0.0f;     // the Pan control (-1..1, without macros) and the gain before the pan law
    float sendDelay = 0.0f, sendRoom = 0.0f;   // gains of the sends (after the fader)
    double rate = 1.0;                  // file samples per host sample
    double startPos = 0.0;              // in file samples
    double endPos = 1.0e300;            // end point in file samples (beyond the last frame: the end of the file)
    // Loop, VERIFIED (ERGEBNIS-OFFEN-10 to -12): from the start to the loop end, then back to the start, 'loopRepeats'
    // times (0 = endless); the end point is passed over while the loop runs and holds again after the last jump.
    bool loopOn = false;
    double loopEndPos = 0.0;            // in file samples; may lie beyond the file (silence until the jump)
    int loopRepeats = 0;
    int delaySamples = 0;               // host samples before the layer starts
    int attackSamples = 0;
    int holdSamples = 0;
    int decaySamples = 1;
    bool reverse = false;
    ChannelFilterSetup filter;
    LayerEnvelope ampEnv;               // shape: replaces attack / hold / decay; off: full level to the sample end
    LayerEnvelope pitchEnv;             // shape: semitones added to the pitch
    LayerFxSetup fx;                    // insert effects: after the amp envelope, before the layer filter
    StereoSetup stereo;                 // stereo tools: after the layer filter, before pan and fader
};

// Settings for the synth layer, latched at note-on.
struct SynthLayerSetup
{
    bool active = false;
    float gainL = 0.0f, gainR = 0.0f;
    float sendDelay = 0.0f, sendRoom = 0.0f;   // gains of the sends (after the fader)
    float waveHarmonics = 1.0f;         // number of odd harmonics H (1 = sine); see stacker::synthWaveHarmonics
    bool waveSquare = false;            // square series 1/h, else triangle series (-1)^k/h^2
    float startFreq = 220.0f, endFreq = 50.0f;
    float pitchDecaySamples = 1000.0f;
    int attackSamples = 0;
    int decaySamples = 1000;
    float noise = 0.0f;
    float noiseDecaySamples = 1000.0f;
    float noiseTone = 4000.0f;
    int noiseMode = 2;                  // 0 = off, 1 = low pass, 2 = band pass, 3 = high pass
    float noiseResonance = 0.7071f;     // Q of the noise filter
    int noiseHold = 1;                  // COLOUR: samples each noise value is held (1 = none)
    float noiseWidth = 0.0f;            // WIDTH: level of an independent side noise, L = M + w S, R = M - w S
    float oscLevel = 1.0f;              // level of the oscillator; 0 = noise and click only
    float oscOutGain = 1.0f;            // 'SynthAmp' after the drive (oscillator + click)
    float click = 0.0f;
    float drive = 0.0f;
    int delaySamples = 0;
    ChannelFilterSetup filter;
    LayerEnvelope ampEnv;               // shape: replaces attack / decay of the body
    LayerEnvelope pitchEnv;             // shape: semitones relative to endFreq; replaces the sweep
    NoiseEnvelope noiseEnvelope;        // shape: the noise follows it instead of its decay or the amp envelope
    int noiseEnvSamples = 1;            // length of the noise envelope (from the host tempo)
    LayerFxSetup fx;                    // insert effects: after the filter, before the fader
};

// Mod envelopes of a note: the envelopes, their slots and what the targets are without them.
struct ModEnvelopeSetup
{
    std::array<ModEnvelope, numModEnvelopes> envelopes;
    std::array<int, numModEnvelopes> lengthSamples { 1, 1, 1, 1 };   // from the host tempo
    ModSlots slots;              // only slots with a mod envelope as source and an envelope target (isEnvelopeTarget)
    ModValues macros;            // the macro sums at note-on; the envelopes add to them

    // Control values of the envelope targets (the values before macros and envelopes).
    struct Channel
    {
        float lowCutHz = 20.0f, highCutHz = 20000.0f;
        float clipCutoffHz = 2000.0f, clipDrive = 0.0f;
    };
    std::array<Channel, numChannels> channels;
    float synthWave = 0.5f, synthDrive = 0.0f, noiseColour = 0.0f, noiseToneHz = 4000.0f;

    bool any() const noexcept { return slots.num > 0; }
};

struct VoiceSetup
{
    std::array<SampleLayerSetup, numSampleLayers> layers;
    SynthLayerSetup synth;
    ModEnvelopeSetup modEnv;
};

class DrumVoice
{
public:
    void prepare (double sampleRate, int maxBlockSize);
    void start (int note, const VoiceSetup& setup, juce::uint32 seed);
    void choke();                      // short fade out
    void gate();                       // note-off with the gate on: fades every layer out in 50 ms (stacker::gateSamples)
    void kill();                       // immediate stop
    bool isActive() const noexcept { return active; }
    bool isFading() const noexcept { return active && fading; }
    int getNote() const noexcept { return note; }
    juce::uint64 getAge() const noexcept { return age; }
    void setAge (juce::uint64 a) noexcept { age = a; }

    // Adds the voice output to the buffer (stereo).
    // 'channelPeaks' receives the maximum absolute level of each channel (for the meters).
    // Adds the voice to 'out' and its sends to 'sends' (channels 0, 1: delay; 2, 3: room).
    void render (juce::AudioBuffer<float>& out, juce::AudioBuffer<float>& sends, int startSample, int numSamples,
                 float* channelPeaks);

private:
    struct SampleLayerState
    {
        SampleLayerSetup setup;
        double pos = 0.0;
        int loopJumps = 0;             // jumps back to the start so far
        int t = 0;                     // host samples since layer start (after delay)
        int delay = 0;
        float env = 0.0f;
        float decayCoef = 0.0f;
        int ampEnvSamples = 1;         // length of the amp envelope in host samples
        float pitchEnvStep = 0.0f;     // phase step of the pitch envelope per host sample
        bool running = false;
        bool ending = false;           // the source has ended; the delayed side of the stereo tools still sounds
        int tail = 0;
        int gateN = -1;                // samples since the start of the gate, -1 = no gate
        float gateLevel = 0.0f;        // envelope gain at the start of the gate
        double gateE = 0.0;            // its value on the 60 dB curve
        ChannelFilter filter;
        LayerFx fx;
        StereoTools stereo;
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
        int ampEnvSamples = 1;
        float pitchEnvStep = 0.0f;
        int gateN = -1;                // samples since the start of the gate, -1 = no gate
        float gateLevel = 0.0f;        // oscillator envelope (squared gain) at the start of the gate
        double gateE = 0.0;
        bool ending = false;           // the source has ended; the inserts ring out for 'tail' samples
        int tail = 0;
        juce::dsp::StateVariableTPTFilter<float> noiseFilter;   // channel 0: mid noise, channel 1: side noise
        juce::Random sideRandom;
        int holdLeft = 0;
        float heldMid = 0.0f, heldSide = 0.0f;
        ChannelFilter filter;
        LayerFx fx;
        juce::Random random;
    };

    bool renderSampleLayer (SampleLayerState& s, float* left, float* right, int numSamples, float& peak);
    // Mod envelopes: the value of each envelope for the samples of this block, then the targets of a channel
    // at sample 'index' of the block.
    void computeModEnvelopes (int numSamples);
    void applyModEnvelopes (int channel, int index);
    bool renderSynthLayer (SynthLayerState& s, float* left, float* right, int numSamples, float& peak);

    double sampleRate = 44100.0;
    bool active = false;
    int note = -1;
    juce::uint64 age = 0;

    int gateLength = 2400;              // samples of the gate at the current sample rate
    float fadeGain = 1.0f;
    float fadeStep = 0.0f;
    bool fading = false;

    ModEnvelopeSetup modEnv;
    int modEnvT = 0;                                    // samples since the note
    std::array<float, numModEnvelopes> modEnvValue {};  // after the start smoothing
    float modEnvSmoothCoef = 0.0f;
    std::array<bool, numModEnvelopes> modEnvUsed {};
    juce::AudioBuffer<float> modEnvBuffer;              // envelope k at sample i of the block

    std::array<SampleLayerState, numSampleLayers> sampleLayers;
    SynthLayerState synthLayer;
    juce::AudioBuffer<float> scratch;   // per-voice mix before fade: 0, 1 = out; 2, 3 = delay send; 4, 5 = room send
    juce::AudioBuffer<float> layerScratch;   // one layer before it goes to the mix and the sends
};
} // namespace ds
