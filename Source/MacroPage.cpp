#include "MacroPage.h"
#include "PluginEditor.h"

using namespace ds;
using namespace ds::ui;

namespace
{
    const juce::Colour pageBg     { 0xff26282c };
    const juce::Colour wellColour { 0xff1c1e21 };
    const juce::Colour textColour { 0xffdfe3ea };
    const juce::Colour dimText    { 0xff9198a3 };
    const juce::Colour macroColour { 0xfff0d060 };

    juce::Font uiFont (float size, bool bold = false)
    {
        return juce::Font (juce::FontOptions (size, bold ? juce::Font::bold : juce::Font::plain));
    }
}

MacroPage::MacroPage (DrumStaplerProcessor& p) : processor (p)
{
    for (int m = 0; m < numMacros; ++m)
    {
        auto& knob = knobs[(size_t) m];
        knob.setSliderStyle (juce::Slider::RotaryHorizontalVerticalDrag);
        knob.setColour (juce::Slider::rotarySliderFillColourId, macroColour);
        knob.setColour (juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
        knob.setColour (juce::Slider::textBoxTextColourId, textColour);
        knob.setTextBoxStyle (juce::Slider::TextBoxBelow, false, 70, 14);
        addAndMakeVisible (knob);
        attachments[(size_t) m] = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (p.apvts, macroId (m), knob);
        knob.textFromValueFunction = [] (double v) { return juce::String (juce::roundToInt (v * 100.0)) + " %"; };
        knob.updateText();

        auto& name = names[(size_t) m];
        name.setJustificationType (juce::Justification::centred);
        name.setFont (uiFont (11.0f, true));
        name.setColour (juce::Label::textColourId, macroColour);
        name.setColour (juce::Label::backgroundWhenEditingColourId, wellColour);
        name.setEditable (false, true, false);          // double-click to rename
        name.setTooltip ("Double-click to rename the macro");
        name.onTextChange = [this, m] { processor.setMacroName (m, names[(size_t) m].getText()); };
        addAndMakeVisible (name);
    }

    listTitle.setText ("ASSIGNMENTS", juce::dontSendNotification);
    listTitle.setFont (uiFont (10.0f, true));
    listTitle.setColour (juce::Label::textColourId, dimText);
    addAndMakeVisible (listTitle);

    list.setMultiLine (true);
    list.setReadOnly (true);
    list.setScrollbarsShown (true);
    list.setCaretVisible (false);
    list.setFont (uiFont (11.5f));
    list.setColour (juce::TextEditor::backgroundColourId, wellColour);
    list.setColour (juce::TextEditor::outlineColourId, juce::Colours::transparentBlack);
    list.setColour (juce::TextEditor::focusedOutlineColourId, juce::Colours::transparentBlack);
    list.setColour (juce::TextEditor::textColourId, textColour);
    addAndMakeVisible (list);

    refresh();
}

juce::String MacroPage::describeSlots() const
{
    const juce::StringArray channelNames { "Layer 1", "Layer 2", "Layer 3", "Synth" };
    const auto slots = processor.getModSlots();
    juce::StringArray lines;
    for (int m = 0; m < numMacros; ++m)
        for (int i = 0; i < slots.num; ++i)
        {
            const auto& s = slots.slots[(size_t) i];
            if (s.macro != m)
                continue;
            const int percent = juce::roundToInt (s.amount * 100.0f);
            lines.add (processor.getMacroName (m) + "  ->  " + channelNames[juce::jlimit (0, 3, s.channel)] + " "
                       + modTargetName (s.target) + "   " + (percent > 0 ? "+" : "") + juce::String (percent) + " %"
                       + (s.bipolar ? "  (both directions)" : ""));
        }
    return lines.isEmpty() ? juce::String ("No assignments. Stacker presets bring their assignments with them.")
                           : lines.joinIntoString ("\n");
}

void MacroPage::refresh()
{
    for (int m = 0; m < numMacros; ++m)
        if (! names[(size_t) m].isBeingEdited())
            names[(size_t) m].setText (processor.getMacroName (m), juce::dontSendNotification);

    const auto text = describeSlots();
    if (list.getText() != text)
        list.setText (text, false);
}

void MacroPage::paint (juce::Graphics& g)
{
    g.fillAll (pageBg);
}

void MacroPage::resized()
{
    // In a narrow panel, the list is below the knobs.
    const bool narrow = getWidth() < 500;
    auto area = getLocalBounds().reduced (narrow ? 8 : 14, narrow ? 6 : 10);
    auto knobArea = narrow ? area.removeFromTop (96) : area.removeFromLeft (4 * 84);
    if (narrow)
        area.removeFromTop (4);
    else
        area.removeFromLeft (12);
    const int cellWidth = knobArea.getWidth() / numMacros;

    for (int m = 0; m < numMacros; ++m)
    {
        auto cell = knobArea.removeFromLeft (cellWidth).reduced (narrow ? 2 : 4, 0);
        names[(size_t) m].setBounds (cell.removeFromBottom (18));
        knobs[(size_t) m].setBounds (cell.withSizeKeepingCentre (cell.getWidth(), juce::jmin (cell.getHeight(), 96)));
    }

    listTitle.setBounds (area.removeFromTop (14));
    list.setBounds (area);
}
