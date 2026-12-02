#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_basics/juce_gui_basics.h>
#include <memory>

// A unit (filter, EQ, Clip Filter, synth) switches on when the user moves one of its controls.
//
// Only direct input may do this: dragging, the mouse wheel, keys, text or a selection in a menu, and
// only if this input changes the value. Automation, loading, import, macros and undo must not switch
// anything on. They change the controls too, and JUCE then calls the same listeners as for the user
// (buttons even report a click). So the controls below do not use listeners. They compare the value
// before and after the input functions of JUCE, which only run for direct input.
namespace ds::ui
{
// Power parameter of a unit
class UnitSwitch
{
public:
    UnitSwitch (juce::AudioProcessorValueTreeState& state, const juce::String& powerParamId);

    bool isOn() const;
    void switchOn();
    void toggle();
    const juce::String& getParamId() const noexcept { return paramId; }

private:
    void set (bool on);

    juce::String paramId;
    juce::RangedAudioParameter* param;
};

using UnitSwitchPtr = std::shared_ptr<UnitSwitch>;

// Input state of one control. One gesture (for example one drag) can switch the unit on only once, and
// only if the unit was off at its start. So a unit that is switched off during a drag stays off, and
// there is no feedback with automation of the power parameter.
class DirectInput
{
public:
    void setUnit (UnitSwitchPtr newUnit) { unit = std::move (newUnit); }

    void beginGesture() { maySwitchOn = unit != nullptr && ! unit->isOn(); }
    void cancelGesture() { maySwitchOn = false; }

    // Calls 'action' and switches the unit on if 'getValue' returns another value after it.
    template <typename GetValue, typename Action>
    void run (GetValue&& getValue, Action&& action)
    {
        const auto before = getValue();
        action();
        if (maySwitchOn && ! juce::exactlyEqual (getValue(), before))
        {
            maySwitchOn = false;
            unit->switchOn();
        }
    }

private:
    UnitSwitchPtr unit;
    bool maySwitchOn = false;
};

class UnitSlider : public juce::Slider
{
public:
    UnitSlider();
    void setUnit (UnitSwitchPtr unit) { input.setUnit (std::move (unit)); }

    // Text of the tooltip, made when it appears (for example with the current value)
    std::function<juce::String()> tooltipText;
    juce::String getTooltip() override { return tooltipText != nullptr ? tooltipText() : juce::Slider::getTooltip(); }

    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;
    bool keyPressed (const juce::KeyPress&) override;
    void lookAndFeelChanged() override;

    // Shift + drag moves the value this many times more finely.
    static constexpr double fineFactor = 5.0;

private:
    void watchTextBox();
    DirectInput input;

    // Shift + drag. Once Shift is pressed during a drag, the fine mode stays until the button is
    // released: JUCE measures a normal drag from its start, so a change back would make the value jump.
    bool fineAllowed = false, fineDrag = false;
    double fineProportion = 0.0;
    juce::Point<float> lastDragPosition;
};

class UnitComboBox : public juce::ComboBox
{
public:
    void setUnit (UnitSwitchPtr unit) { input.setUnit (std::move (unit)); }

    // Selection in the menu
    void userSelect (int itemId);

    void showPopup() override;
    bool keyPressed (const juce::KeyPress&) override;
    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;

private:
    DirectInput input;
};

class UnitToggle : public juce::TextButton
{
public:
    using juce::TextButton::TextButton;
    void setUnit (UnitSwitchPtr unit) { input.setUnit (std::move (unit)); }

    void mouseUp (const juce::MouseEvent&) override;
    void handleCommandMessage (int commandId) override;      // keys and screen readers

private:
    DirectInput input;
};

// Title of a unit. A left click switches the unit on or off. The component ID is "title-" and the ID of
// the power parameter.
class UnitTitle : public juce::Button
{
public:
    UnitTitle (UnitSwitchPtr unit, const juce::String& text, float fontSize, juce::Colour onColour, juce::Colour offColour);

    int getIdealWidth() const;
    void mouseDown (const juce::MouseEvent&) override;
    void paintButton (juce::Graphics&, bool highlighted, bool down) override;

private:
    UnitSwitchPtr unit;
    juce::Font font;
    juce::Colour onColour, offColour;
};
} // namespace ds::ui
