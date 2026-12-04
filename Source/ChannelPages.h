#pragma once

#include "PluginProcessor.h"
#include "IconButton.h"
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
    Knob& addKnob (const juce::String& paramId, const juce::String& name, juce::Colour knobColour);
    void addChoice (const juce::String& paramId, const juce::String& name, const juce::StringArray& items);
    void addToggle (const juce::String& paramId, const juce::String& name);
    // A knob in the cell of another control (its index in the grid); it starts hidden, the page shows one of them.
    Knob& addOverlayKnob (const juce::String& paramId, const juce::String& name, int cell, juce::Colour knobColour);
    // Gives the overlay knobs the bounds of their cells (after a page moved the cells).
    void placeOverlays();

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
    juce::OwnedArray<juce::Component> overlays;
    std::vector<int> overlayCells;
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

    // Actions of the sample bar: the channel menu (Load Sample..., Remove Sample), previous, next, random
    std::function<void()> onMenu, onPrevious, onNext, onRandom;

private:
    DrumStaplerProcessor& processor;
    int channel;
    // Stereo tools as in Stacker: STEREO (matrix, phase), WIDTH (with mono limit), DELAY (one side, no switch)
    ControlSection sample, tuning, stereo, width, delay, loop;
    juce::Label fileLabel;
    IconButton menuButton, prevButton, nextButton, randomButton;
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

// MOD of every sound channel: Digitize, the Flanger and Mod Shift.
class ChannelModPage : public juce::Component
{
public:
    ChannelModPage (DrumStaplerProcessor& p, int channel);
    void resized() override;

private:
    ControlSection digitize, flanger, modShift;
};
// Middle area of MASTER: Drive, EQ, Compressor, SPACE (delay, ducking, room, impulse response) and
// Export WAV. These effects have no on/off parameter.
class MasterPage : public juce::Component
{
public:
    explicit MasterPage (DrumStaplerProcessor& p);
    void resized() override;
    void refresh();

    std::function<void()> onExport;

    // Asks for an impulse response and calls the function with the file (empty file: cancelled).
    // The test program replaces it.
    using FileCallback = std::function<void (const juce::File&)>;
    std::function<void (FileCallback)> chooseImpulse;

private:
    DrumStaplerProcessor& processor;
    ControlSection drive, eq, compressor, exportSection, space, impulse;
    Knob* delayFree = nullptr;
    std::unique_ptr<juce::ParameterAttachment> syncWatcher;   // Sync on: note value; off: time in ms
    Knob* delayFb = nullptr;
    Knob* delayEchoes = nullptr;
    Knob* delayShape = nullptr;                                // in the cell of Feedback, shown in Count mode
    std::unique_ptr<juce::ParameterAttachment> modeWatcher;   // Fade: feedback; Count: number of echos
    juce::Label impulseLabel;
    juce::TextButton loadImpulseButton { "Load IR..." }, removeImpulseButton { "Remove" }, exportButton { "Export WAV..." };
    std::unique_ptr<juce::FileChooser> chooser;
};

// FX of MASTER: the return channels of the delay and the room (Stacker: channels 5 and 6), each with the layer
// filter, EQ band 1 and the pump (depth and loop; its envelope is in MOD ENV).
class ReturnsPage : public juce::Component
{
public:
    explicit ReturnsPage (DrumStaplerProcessor& p);
    void resized() override;

    std::function<void (int)> onEditPump;   // 0 = delay, 1 = room: show the envelope of the pump

private:
    struct Row
    {
        Row (DrumStaplerProcessor& p, int ret);
        ControlSection filter, eq, pump;
        juce::TextButton shapeButton { "Envelope..." };
    };
    std::array<std::unique_ptr<Row>, 2> rows;
};

// Lower area of SCATTER: the fixed offset of each channel, and HUMANIZE (variation per hit).
class ScatterPage : public juce::Component
{
public:
    explicit ScatterPage (DrumStaplerProcessor& p);
    void resized() override;

private:
    ControlSection offsets, humanize;
    juce::Label humanizeText;
    juce::Array<Knob*> syncKnobs;                               // offsets in beats, shown with SYNC
    std::unique_ptr<juce::ParameterAttachment> syncWatcher;
};
} // namespace ds::ui
