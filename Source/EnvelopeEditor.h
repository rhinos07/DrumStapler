#pragma once

#include "PluginProcessor.h"
#include <juce_gui_extra/juce_gui_extra.h>
#include <functional>

namespace ds::ui
{
// Envelopes of MOD ENV: mod envelope 1..4, then the pumps of the delay and room return.
constexpr int numEnvelopePageSlots = numModEnvelopes + numReturns;
inline juce::String envelopeSlotName (int slot)
{
    return slot < numModEnvelopes ? juce::String (slot + 1) : slot == numModEnvelopes ? juce::String ("Delay Pump") : juce::String ("Room Pump");
}

// Graph of one multi-point envelope.
//   Drag a point: level and position. The first point stays at the start.
//   Drag a line: curve of that segment.
//   Double-click on a free place: new point. Double-click on a point: delete it.
class EnvelopeGraph : public juce::Component
{
public:
    EnvelopeGraph();

    // The line shows the curves of Stacker, as the sound uses them. 'synth': the pitch envelope of the synth.
    // 'linear': the noise envelope (gains 0..1, straight in the gain).
    void setEnvelope (const LayerEnvelope& envelope, bool isPitch, juce::Colour colour, bool synth = false, bool linear = false);
    // Value of the line at 'phase' in the unit of the levels (gain or semitones).
    float lineValueAt (float phase) const;
    float getLevelMax() const { return levelMax(); }
    const LayerEnvelope& getEnvelope() const noexcept { return env; }
    bool isDragging() const noexcept { return dragPoint >= 0 || dragSegment >= 0; }

    std::function<void()> onChange;   // called after each edit by the user

    void paint (juce::Graphics&) override;
    void mouseMove (const juce::MouseEvent&) override;
    void mouseExit (const juce::MouseEvent&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;

    // Used by the tests: the same edits as with the mouse.
    bool insertPoint (float position, float level);
    bool removePoint (int index);

private:
    juce::Rectangle<float> plotArea() const;
    float levelMin() const;
    float levelMax() const;
    juce::Point<float> pointPosition (int index) const;
    float levelAt (float y) const;
    float positionAt (float x) const;
    int pointAt (juce::Point<float> p) const;
    int segmentAt (float x) const;
    void changed();

    LayerEnvelope env;
    bool pitch = false;
    bool synthEnvelope = false;
    bool linearGain = false;
    float dragLevelMax = 0.0f;        // range while a point is dragged (it must not change then)
    juce::Colour colour { juce::Colours::white };
    int dragPoint = -1, dragSegment = -1, hoverPoint = -1;
    float dragStartCurve = 0.5f;
};

class Knob;

// AMP or PITCH of one channel, or NOISE of the synth. The editor selects the channel and the envelope. The page
// shows the allowed modes and only what belongs to the mode:
//   SIMPLE: simple controls. SHAPE: graph, length and reset (and End Freq for the pitch of the synth).
//   OFF: a short text.
// NOISE has SHAPE and OFF; its length is a note value of the host tempo (the slider has 11 steps).
// A change of the mode keeps the shape and the simple values.
// The mode buttons have the component IDs "env-mode-simple", "env-mode-shape" and "env-mode-off".
class EnvelopePage : public juce::Component
{
public:
    explicit EnvelopePage (DrumStaplerProcessor& p);
    ~EnvelopePage() override;
    void paint (juce::Graphics&) override;
    void resized() override;
    void refresh();

    // modEnvelope 0..3: mod envelope 1..4, 4 and 5: pump of the delay and room return (the channel is then not
    // used); -1: the envelope of the channel.
    void select (int channel, bool pitchEnvelope, bool noiseEnvelope = false, int modEnvelope = -1);
    std::function<void (int)> onModEnvelopeChosen;      // a click on 1..4 (0..3) or a pump (4, 5)
    int getChannel() const noexcept { return channel; }
    bool isPitch() const noexcept { return pitch; }
    bool isNoise() const noexcept { return noise; }
    int getModEnvelope() const noexcept { return modEnvelope; }
    EnvelopeGraph& getGraph() noexcept { return graph; }

private:
    // Simple control. It belongs to one channel and one envelope for its whole life.
    struct SimpleControl
    {
        int channel;
        bool pitch;
        bool alsoInShape;
        std::unique_ptr<Knob> knob;
    };

    void addSimple (int channel, bool pitch, const juce::String& paramId, const juce::String& name, bool alsoInShape = false);
    // The shown envelope. For NOISE: its mode and shape, and the length at the tempo of the host.
    LayerEnvelope current (const EnvelopeSet& set) const;
    void store (const std::function<void (LayerEnvelope&)>& edit);
    void setLengthRange();

    DrumStaplerProcessor& processor;
    int channel = 0;
    bool pitch = false;
    bool noise = false;
    int modEnvelope = -1;
    bool lengthIsDivision = false;
    // NOISE and MOD ENV: a length as note value, modes SHAPE and OFF, levels 0..1.
    bool isDivisionEnvelope() const noexcept { return noise || modEnvelope >= 0; }
    bool isPump() const noexcept { return modEnvelope >= numModEnvelopes; }
    NoiseEnvelope& divisionEnvelope (EnvelopeSet& set) const
    {
        return isPump() ? set.pump[(size_t) (modEnvelope - numModEnvelopes)] : modEnvelope >= 0 ? set.mod[(size_t) modEnvelope] : set.noise;
    }
    const NoiseEnvelope& divisionEnvelope (const EnvelopeSet& set) const
    {
        return isPump() ? set.pump[(size_t) (modEnvelope - numModEnvelopes)] : modEnvelope >= 0 ? set.mod[(size_t) modEnvelope] : set.noise;
    }
    EnvelopeMode shownMode = EnvelopeMode::simple;

    std::vector<SimpleControl> simpleControls;
    juce::TextButton resetButton { "RESET" };
    juce::TextButton loopButton { "LOOP" };            // mod envelopes 1..4 (the pumps have Loop on MASTER FX)
    bool showsLoop() const noexcept { return modEnvelope >= 0 && ! isPump(); }   // in the row of SHAPE / OFF
    juce::OwnedArray<juce::TextButton> modeButtons;     // in the order of EnvelopeMode
    juce::OwnedArray<juce::TextButton> modEnvButtons;   // 1..4, Delay Pump, Room Pump in MOD ENV
    juce::Slider lengthSlider { juce::Slider::LinearBar, juce::Slider::TextBoxAbove };
    juce::Label hintLabel, offLabel;
    EnvelopeGraph graph;
};
} // namespace ds::ui
