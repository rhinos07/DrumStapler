#include "UnitInput.h"

using namespace ds::ui;

//==============================================================================
UnitSwitch::UnitSwitch (juce::AudioProcessorValueTreeState& state, const juce::String& powerParamId)
    : paramId (powerParamId), param (state.getParameter (powerParamId))
{
    jassert (param != nullptr);
}

bool UnitSwitch::isOn() const { return param != nullptr && param->getValue() >= 0.5f; }

void UnitSwitch::switchOn()
{
    if (! isOn())
        set (true);
}

void UnitSwitch::toggle() { set (! isOn()); }

void UnitSwitch::set (bool on)
{
    if (param == nullptr)
        return;
    param->beginChangeGesture();
    param->setValueNotifyingHost (on ? 1.0f : 0.0f);
    param->endChangeGesture();
}

//==============================================================================
UnitSlider::UnitSlider() { watchTextBox(); }

// mouseDown() itself never switches the unit on. With Alt, it sets the default value. A double-click
// sets it too. JUCE then ignores movements until the button is released, so they cannot switch the
// unit on (testAutoSwitchOn() checks this).
void UnitSlider::mouseDown (const juce::MouseEvent& e)
{
    input.beginGesture();
    juce::Slider::mouseDown (e);
}

void UnitSlider::mouseDrag (const juce::MouseEvent& e)
{
    input.run ([this] { return getValue(); }, [&] { juce::Slider::mouseDrag (e); });
}

void UnitSlider::mouseUp (const juce::MouseEvent& e)
{
    juce::Slider::mouseUp (e);
    input.cancelGesture();
}

void UnitSlider::mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel)
{
    // After the fingers leave a trackpad, the system sends more events. They are not direct input.
    if (wheel.isInertial)
        input.cancelGesture();
    else
        input.beginGesture();
    input.run ([this] { return getValue(); }, [&] { juce::Slider::mouseWheelMove (e, wheel); });
    input.cancelGesture();
}

bool UnitSlider::keyPressed (const juce::KeyPress& key)
{
    bool used = false;
    input.beginGesture();
    input.run ([this] { return getValue(); }, [&] { used = juce::Slider::keyPressed (key); });
    input.cancelGesture();
    return used;
}

void UnitSlider::lookAndFeelChanged()
{
    juce::Slider::lookAndFeelChanged();     // creates a new text box
    watchTextBox();
}

void UnitSlider::watchTextBox()
{
    static const juce::Identifier watched ("dsWatched");
    for (auto* child : getChildren())
        if (auto* label = dynamic_cast<juce::Label*> (child))
            if (label->onTextChange != nullptr && ! label->getProperties().contains (watched))
            {
                label->getProperties().set (watched, true);
                label->onTextChange = [this, apply = label->onTextChange]
                {
                    input.beginGesture();
                    input.run ([this] { return getValue(); }, apply);
                    input.cancelGesture();
                };
            }
}

//==============================================================================
void UnitComboBox::userSelect (int itemId)
{
    input.beginGesture();
    input.run ([this] { return getSelectedId(); }, [&] { setSelectedId (itemId, juce::sendNotificationSync); });
    input.cancelGesture();
}

// As in juce::ComboBox, but the result goes to userSelect(). ComboBox would set it in a function
// that cannot be told apart from a change by the host.
void UnitComboBox::showPopup()
{
    auto menu = *getRootMenu();
    for (juce::PopupMenu::MenuItemIterator it (menu, true); it.next();)
        if (auto& item = it.getItem(); item.itemID != 0)
            item.isTicked = item.itemID == getSelectedId();

    menu.setLookAndFeel (&getLookAndFeel());
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (this)
                            .withItemThatMustBeVisible (getSelectedId())
                            .withInitiallySelectedItem (getSelectedId())
                            .withMinimumWidth (getWidth())
                            .withMaximumNumColumns (1)
                            .withStandardItemHeight (22),
                        [safe = juce::Component::SafePointer<UnitComboBox> (this)] (int result)
                        {
                            if (safe == nullptr)
                                return;
                            safe->hidePopup();
                            if (result != 0)
                                safe->userSelect (result);
                        });
}

bool UnitComboBox::keyPressed (const juce::KeyPress& key)
{
    bool used = false;
    input.beginGesture();
    input.run ([this] { return getSelectedId(); }, [&] { used = juce::ComboBox::keyPressed (key); });
    input.cancelGesture();
    return used;
}

void UnitComboBox::mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel)
{
    if (wheel.isInertial)
        input.cancelGesture();
    else
        input.beginGesture();
    input.run ([this] { return getSelectedId(); }, [&] { juce::ComboBox::mouseWheelMove (e, wheel); });
    input.cancelGesture();
}

//==============================================================================
void UnitToggle::mouseUp (const juce::MouseEvent& e)
{
    input.beginGesture();
    input.run ([this] { return getToggleState(); }, [&] { juce::TextButton::mouseUp (e); });
    input.cancelGesture();
}

void UnitToggle::handleCommandMessage (int commandId)
{
    input.beginGesture();
    input.run ([this] { return getToggleState(); }, [&] { juce::TextButton::handleCommandMessage (commandId); });
    input.cancelGesture();
}

//==============================================================================
UnitTitle::UnitTitle (UnitSwitchPtr u, const juce::String& text, float fontSize, juce::Colour on, juce::Colour off)
    : juce::Button (text), unit (std::move (u)), font (juce::FontOptions (fontSize, juce::Font::bold)),
      onColour (on), offColour (off)
{
    setComponentID ("title-" + unit->getParamId());
    setButtonText (text);
    setTitle (text);
    setTooltip ("Click: switch " + text + " on or off");
    setMouseCursor (juce::MouseCursor::PointingHandCursor);
    onClick = [this] { unit->toggle(); };
}

int UnitTitle::getIdealWidth() const
{
    return (int) std::ceil (juce::GlyphArrangement::getStringWidth (font, getButtonText())) + 8;
}

void UnitTitle::mouseDown (const juce::MouseEvent& e)
{
    if (e.mods.isLeftButtonDown() && ! e.mods.isPopupMenu())
        juce::Button::mouseDown (e);
}

void UnitTitle::paintButton (juce::Graphics& g, bool highlighted, bool)
{
    const auto colour = unit->isOn() ? onColour : offColour;
    g.setColour (highlighted ? colour.brighter (0.3f) : colour);
    g.setFont (font);
    g.drawText (getButtonText(), getLocalBounds().withTrimmedLeft (2), juce::Justification::centredLeft);
}
