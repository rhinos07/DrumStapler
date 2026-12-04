#pragma once

#include <juce_dsp/juce_dsp.h>
#include <algorithm>
#include <array>
#include "Flanger.h"
#include "ModShift.h"
#include "Digitize.h"

// Insert effects of one layer: Digitize, 2-band EQ, Clip Filter (multi-mode filter + distortion), Flanger and Mod Shift.
// Signal order: Digitize (packages 43, 44: before all others), Clip Filter, EQ, Flanger, Mod Shift (calibration, packages 41 and 42: the EQ is behind the Clip Filter;
// package 47: the Flanger follows the EQ; packages 45 and 46: Mod Shift after the Flanger, before the layer filter).
namespace ds
{
enum class EqMode { lowShelf = 0, highShelf, peak };
enum class ClipModel { tube = 0, softClip, fold };
enum class ClipFilterMode { off = 0, lowPass, bandPass, highPass };

struct EqBandSetup
{
    EqMode mode = EqMode::peak;
    float freq = 1000.0f;
    float gainDb = 0.0f;
    float q = 1.0f;

    bool operator== (const EqBandSetup& o) const noexcept
    {
        return mode == o.mode && juce::exactlyEqual (freq, o.freq) && juce::exactlyEqual (gainDb, o.gainDb) && juce::exactlyEqual (q, o.q);
    }
    bool operator!= (const EqBandSetup& o) const noexcept { return ! (*this == o); }
};

// Settings of the insert effects, latched at note-on.
struct LayerFxSetup
{
    bool eqOn = false;
    std::array<EqBandSetup, 2> bands;

    bool clipOn = false;
    float drive = 0.0f;                 // 0..1
    ClipModel model = ClipModel::tube;
    ClipFilterMode filterMode = ClipFilterMode::off;
    float cutoff = 2000.0f;
    float resonance = 0.707f;
    bool filterPost = false;            // filter after the distortion
    float mix = 1.0f;                   // 0 = dry, 1 = wet

    DigitizeSetup digitize;
    FlangerSetup flanger;
    ModShiftSetup modShift;
};

// Biquad for one EQ band (transposed direct form 2), stereo.
struct EqBand
{
    void set (const EqBandSetup& setup, double sampleRate) noexcept;
    void reset() noexcept { z1 = {}; z2 = {}; }

    float process (float x, size_t channel) noexcept
    {
        const float y = b0 * x + z1[channel];
        z1[channel] = b1 * x - a1 * y + z2[channel];
        z2[channel] = b2 * x - a2 * y;
        return y;
    }

    bool active = false;
    float b0 = 1.0f, b1 = 0.0f, b2 = 0.0f, a1 = 0.0f, a2 = 0.0f;
    std::array<float, 2> z1 {}, z2 {};
};

class LayerFx
{
public:
    void prepare (const juce::dsp::ProcessSpec& spec);
    void start (const LayerFxSetup& setup, double sampleRate);
    void setClip (float drive, float cutoff, double sampleRate) noexcept;   // while the note plays (mod envelopes)
    void process (float& left, float& right) noexcept;
    bool isActive() const noexcept { return digitize.isActive() || eqActive || clipActive || flanger.isActive() || modShift.isActive(); }
    // Samples the effects keep sounding after the input ends (the flanger echoes).
    int tailSamples() const noexcept { return std::max (flanger.tailSamples(), digitize.tailSamples()); }

    // Distortion curve of a model for the input x and the drive 0..1 (also used by the editor and tests).
    // For the tube this is the static curve only, without its two high passes.
    static float shape (ClipModel model, float x, float drive) noexcept;

private:
    void processClip (float& left, float& right) noexcept;
    float tube (float x, size_t channel) noexcept;
    void updateClipActive() noexcept;

    // First-order high passes around the tube curve (bilinear): b0 (x - x1) - a1 y1.
    struct HighPass
    {
        void set (double hz, double sampleRate) noexcept;
        float process (float x, size_t channel) noexcept
        {
            const float y = b0 * (x - x1[channel]) - a1 * y1[channel];
            x1[channel] = x;
            y1[channel] = y;
            return y;
        }
        float b0 = 1.0f, a1 = 0.0f;
        std::array<float, 2> x1 {}, y1 {};
    };
    HighPass tubePre, tubePost;

    bool eqActive = false, clipActive = false, filterActive = false;
    LayerFxSetup setup;
    std::array<EqBand, 2> bands;
    juce::dsp::StateVariableTPTFilter<float> filter;
    Digitize digitize;
    Flanger flanger;
    ModShift modShift;
};
} // namespace ds
