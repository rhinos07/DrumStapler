#pragma once

#include "PluginProcessor.h"
#include "UnitInput.h"
#include <juce_gui_extra/juce_gui_extra.h>

namespace ds::ui
{
// Macro knob. The right mouse button opens the menu of the macro and must not change the value.
// It has no unit to switch on; UnitSlider gives it Shift + drag for fine adjustment.
class MacroKnob : public UnitSlider
{
public:
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;

private:
    bool ignoreGesture = false;
};

// Small button with a triangle
class MacroMenuButton : public juce::Button
{
public:
    MacroMenuButton() : juce::Button ({}) {}
    void paintButton (juce::Graphics&, bool highlighted, bool down) override;
};

// One macro: knob, name and menu. There are three ways to rename it: a double-click on the name,
// a right click on the knob or the name, and the menu button.
class MacroControl : public juce::Component
{
public:
    MacroControl (DrumStaplerProcessor& p, int macro);
    void resized() override;
    void mouseDown (const juce::MouseEvent&) override;

    // Shows the current name. Does not touch a name that the user is editing.
    void refresh();

    // The test program replaces 'showMenu'.
    juce::PopupMenu createMenu();
    std::function<void (juce::PopupMenu)> showMenu;

private:
    DrumStaplerProcessor& processor;
    int macro;
    MacroKnob knob;
    juce::Label name;
    juce::String nameBeforeEdit;
    MacroMenuButton menuButton;
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> attachment;
};

// The four macros. They are visible in each view.
class MacroPanel : public juce::Component
{
public:
    explicit MacroPanel (DrumStaplerProcessor& p);
    void paint (juce::Graphics&) override;
    void resized() override;
    void refresh();

private:
    juce::OwnedArray<MacroControl> controls;
};

// List of the assignments of the macros (read only). Each row with an assignment has the short name
// and the colour of its channel. The title of a row is its text for screen readers.
class AssignmentList : public juce::Component
{
public:
    explicit AssignmentList (DrumStaplerProcessor& p);
    void paint (juce::Graphics&) override;
    void resized() override;
    void refresh();

private:
    void layoutRows();

    DrumStaplerProcessor& processor;
    juce::StringArray shownRows;
    juce::OwnedArray<juce::Component> rows;
    juce::Component content;
    juce::Viewport viewport;
    juce::Label emptyLabel;
};
} // namespace ds::ui
