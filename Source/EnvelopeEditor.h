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

    void setEnvelope (const LayerEnvelope& envelope, bool isPitch, juce::Colour colour);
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
    juce::Colour colour { juce::Colours::white };
    int dragPoint = -1, dragSegment = -1, hoverPoint = -1;
    float dragStartCurve = 0.5f;
};

// Tab page: choice of layer, envelope type and mode (only the allowed modes are visible), length, and the graph.
// The mode buttons have the component IDs "env-mode-simple", "env-mode-shape" and "env-mode-off".
class EnvelopePage : public juce::Component
{
public:
    explicit EnvelopePage (DrumStaplerProcessor& p);
    void paint (juce::Graphics&) override;
    void resized() override;
    void refresh();

    void select (int channel, bool pitchEnvelope);

    // Called when the user selects a channel or an envelope on this page. Without it, the page
    // selects it directly.
    std::function<void (int channel, bool pitchEnvelope)> onSelect;

    EnvelopeGraph& getGraph() noexcept { return graph; }

private:
    void userSelect (int channel, bool pitchEnvelope);
    LayerEnvelope& current (EnvelopeSet& set) const;
    void store (const std::function<void (LayerEnvelope&)>& edit);

    DrumStaplerProcessor& processor;
    int channel = 0;
    bool pitch = false;

    juce::OwnedArray<juce::TextButton> channelButtons;
    juce::TextButton ampButton { "AMP" }, pitchButton { "PITCH" }, resetButton { "RESET" };
    juce::OwnedArray<juce::TextButton> modeButtons;     // in the order of EnvelopeMode
    juce::Slider lengthSlider { juce::Slider::LinearBar, juce::Slider::TextBoxAbove };
    juce::Label hintLabel;
    EnvelopeGraph graph;
};
} // namespace ds::ui
