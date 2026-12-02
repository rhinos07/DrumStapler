#pragma once

#include "PluginProcessor.h"
#include "UnitInput.h"
#include <juce_gui_extra/juce_gui_extra.h>
#include <functional>

namespace ds::ui
{
class Knob;

// Group of controls with a title. If there is a parameter for it, the section is a unit: it has a power
// button, a click on the title switches it on or off, and direct input at a control switches it on.
// The controls are in a grid. The component ID of each control is "ctl-" and the ID of its parameter.
class ControlSection : public juce::Component
{
public:
    ControlSection (DrumStaplerProcessor& p, const juce::String& title, juce::Colour colour, int columns,
                    const juce::String& powerParamId = {});
    ~ControlSection() override;

    // Controls that are added after this call switch this unit on (for a section without its own switch).
    void setUnit (UnitSwitchPtr newUnit) { unit = std::move (newUnit); }

    Knob& addKnob (const juce::String& paramId, const juce::String& name);
    void addChoice (const juce::String& paramId, const juce::String& name, const juce::StringArray& items);
    void addToggle (const juce::String& paramId, const juce::String& name);

    // Free area between the title and the controls
    void setHeaderHeight (int height) { headerHeight = height; }
    juce::Rectangle<int> getHeaderArea() const;

    void paint (juce::Graphics&) override;
    void resized() override;

private:
    void add (juce::Component* control, const juce::String& paramId);

    DrumStaplerProcessor& processor;
    juce::String title;
    juce::Colour colour;
    int columns;
    int headerHeight = 0;
    UnitSwitchPtr unit;
    std::unique_ptr<juce::Component> power;
    std::unique_ptr<UnitTitle> titleButton;
    juce::OwnedArray<juce::Component> controls;
};

// Each page belongs to one channel for its whole life. A change of the channel only shows another page,
// so a control can never be connected to the wrong channel.

// EDIT of S1, S2 and S3
class SampleEditPage : public juce::Component
{
public:
    SampleEditPage (DrumStaplerProcessor& p, int channel);
    void resized() override;
    void refresh();

    // Actions of the sample bar
    std::function<void()> onLoad, onPrevious, onNext, onRandom;

private:
    DrumStaplerProcessor& processor;
    int channel;
    ControlSection sample, tuning, timing;
    juce::Label fileLabel;
    juce::TextButton loadButton { "LOAD" }, prevButton { "<" }, nextButton { ">" }, randomButton { "RND" };
};

// EDIT of SY. The power button switches the complete synth layer, not only the oscillator.
class SynthEditPage : public juce::Component
{
public:
    explicit SynthEditPage (DrumStaplerProcessor& p);
    void paint (juce::Graphics&) override;
    void resized() override;
    void refresh();

private:
    DrumStaplerProcessor& processor;
    UnitSwitchPtr unit;
    std::unique_ptr<juce::Component> power;
    UnitTitle title;
    ControlSection osc, noise, tuning;
    Knob* noiseDecay = nullptr;
};

// FX of all four channels, in the order of Stacker: Clip Filter, EQ (and the filter next to the page)
class ChannelFxPage : public juce::Component
{
public:
    ChannelFxPage (DrumStaplerProcessor& p, int channel);
    void resized() override;

private:
    ControlSection clip, eq;
};
} // namespace ds::ui
