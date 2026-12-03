#pragma once

#include "PluginProcessor.h"
#include <juce_gui_extra/juce_gui_extra.h>
#include <functional>

namespace ds::ui
{
// Graph of one multi-point envelope.
//   Drag a point: level and position. The first point stays at the start.
//   Drag a line: curve of that segment.
//   Double-click on a free place: new point. Double-click on a point: delete it.
class EnvelopeGraph : public juce::Component
{
public:
    EnvelopeGraph();

    // 'stackerCurves' and 'synth': the line shows the curves of Stacker (EnvelopeSet::stackerCurves),
    // as the sound uses them.
    void setEnvelope (const LayerEnvelope& envelope, bool isPitch, juce::Colour colour,
                      bool stackerCurves = false, bool synth = false);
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
    bool stacker = false, synthEnvelope = false;
    float dragLevelMax = 0.0f;        // range while a point is dragged (it must not change then)
    juce::Colour colour { juce::Colours::white };
    int dragPoint = -1, dragSegment = -1, hoverPoint = -1;
    float dragStartCurve = 0.5f;
};

class Knob;

// AMP or PITCH of one channel. The editor selects the channel and the envelope. The page shows the
// allowed modes and only what belongs to the mode:
//   SIMPLE: simple controls. SHAPE: graph, length and reset (and End Freq for the pitch of the synth).
//   OFF: a short text.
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

    void select (int channel, bool pitchEnvelope);
    int getChannel() const noexcept { return channel; }
    bool isPitch() const noexcept { return pitch; }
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
    const LayerEnvelope& current (const EnvelopeSet& set) const;
    void store (const std::function<void (LayerEnvelope&)>& edit);

    DrumStaplerProcessor& processor;
    int channel = 0;
    bool pitch = false;
    EnvelopeMode shownMode = EnvelopeMode::simple;

    std::vector<SimpleControl> simpleControls;
    juce::TextButton resetButton { "RESET" };
    juce::OwnedArray<juce::TextButton> modeButtons;     // in the order of EnvelopeMode
    juce::Slider lengthSlider { juce::Slider::LinearBar, juce::Slider::TextBoxAbove };
    juce::Label hintLabel, offLabel;
    EnvelopeGraph graph;
};
} // namespace ds::ui
