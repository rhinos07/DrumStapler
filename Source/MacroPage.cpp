#include "MacroPage.h"
#include "PluginEditor.h"

using namespace ds;
using namespace ds::ui;

namespace
{
    // Colours: see Theme.h
    const juce::Colour& pageBg      = theme::panel;
    const juce::Colour& wellColour  = theme::background;
    const juce::Colour& textColour  = theme::text;
    const juce::Colour& dimText     = theme::dimText;
    const juce::Colour& macroColour = theme::accent;

    juce::Font uiFont (float size, bool bold = false) { return theme::font (size, bold); }

    // Slot channels 0..3 are the layers, 4 the master delay ("DL", in the light text colour).
    juce::String slotChannelName (int channel)   { return channel == delayModChannel ? juce::String ("DL") : channelShortName (channel); }
    juce::Colour slotChannelColour (int channel) { return channel == delayModChannel ? theme::text : channelColour (channel); }

    // Name of a macro above its assignments
    class MacroRow : public juce::Component
    {
    public:
        explicit MacroRow (const juce::String& macroName) : name (macroName) { setTitle (name); }

        void paint (juce::Graphics& g) override
        {
            g.setColour (macroColour);
            g.setFont (uiFont (11.5f, true));
            g.drawText (name, getLocalBounds(), juce::Justification::bottomLeft);
        }

    private:
        juce::String name;
    };

    class AssignmentRow : public juce::Component
    {
    public:
        AssignmentRow (const ModSlot& slot, const juce::String& rowTitle)
            : channel (juce::jlimit (0, numModChannels - 1, slot.channel)), target (modTargetName (slot.target)),
              amount (amountText (slot))
        {
            setTitle (rowTitle);
        }

        static juce::String amountText (const ModSlot& slot)
        {
            const int percent = juce::roundToInt (slot.amount * 100.0f);
            return juce::String (percent > 0 ? "+" : "") + juce::String (percent) + " %"
                   + (slot.bipolar ? "  (both directions)" : "");
        }

        void paint (juce::Graphics& g) override
        {
            auto r = getLocalBounds().reduced (0, 2);
            const auto chip = r.removeFromLeft (26);
            g.setColour (slotChannelColour (channel));
            g.fillRoundedRectangle (chip.toFloat(), 3.0f);
            g.setColour (theme::darkText);
            g.setFont (uiFont (11.0f, true));
            g.drawText (slotChannelName (channel), chip, juce::Justification::centred);

            r.removeFromLeft (8);
            g.setColour (textColour);
            g.setFont (uiFont (11.5f));
            g.drawText (target, r.removeFromLeft (104), juce::Justification::centredLeft);
            g.drawText (amount, r, juce::Justification::centredRight);
        }

    private:
        int channel;
        juce::String target, amount;
    };
}

//==============================================================================
void MacroKnob::mouseDown (const juce::MouseEvent& e)
{
    ignoreGesture = e.mods.isPopupMenu();
    if (! ignoreGesture)
        UnitSlider::mouseDown (e);
}

void MacroKnob::mouseDrag (const juce::MouseEvent& e)
{
    if (! ignoreGesture)
        UnitSlider::mouseDrag (e);
}

void MacroKnob::mouseUp (const juce::MouseEvent& e)
{
    if (! ignoreGesture)
        UnitSlider::mouseUp (e);
}

void MacroKnob::mouseDoubleClick (const juce::MouseEvent& e)
{
    if (! ignoreGesture)
        UnitSlider::mouseDoubleClick (e);
}

void MacroMenuButton::paintButton (juce::Graphics& g, bool highlighted, bool down)
{
    const auto area = getLocalBounds().toFloat();
    g.setColour (wellColour.brighter (down ? 0.3f : highlighted ? 0.2f : 0.08f));
    g.fillRoundedRectangle (area, 3.0f);

    juce::Path triangle;
    const auto t = area.withSizeKeepingCentre (8.0f, 5.0f);
    triangle.addTriangle (t.getTopLeft(), t.getTopRight(), { t.getCentreX(), t.getBottom() });
    g.setColour (highlighted ? textColour : dimText);
    g.fillPath (triangle);
}

//==============================================================================
MacroControl::MacroControl (DrumStaplerProcessor& p, int m) : processor (p), macro (m)
{
    const juce::String number (macro + 1);

    knob.setComponentID ("macro-knob-" + number);
    knob.setSliderStyle (juce::Slider::RotaryHorizontalVerticalDrag);
    knob.setColour (juce::Slider::rotarySliderFillColourId, macroColour);
    knob.setColour (juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
    knob.setColour (juce::Slider::textBoxTextColourId, textColour);
    knob.setTextBoxStyle (juce::Slider::TextBoxBelow, false, 60, 14);
    knob.setTooltip ("Right-click to rename the macro");
    addAndMakeVisible (knob);
    attachment = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (p.apvts, macroId (macro), knob);
    knob.textFromValueFunction = [] (double v) { return juce::String (juce::roundToInt (v * 100.0)) + " %"; };
    knob.updateText();

    name.setComponentID ("macro-name-" + number);
    name.setJustificationType (juce::Justification::centred);
    name.setFont (uiFont (11.0f, true));
    name.setBorderSize ({ 1, 1, 1, 1 });
    name.setColour (juce::Label::textColourId, macroColour);
    name.setColour (juce::Label::backgroundWhenEditingColourId, wellColour);
    name.setEditable (false, true, false);          // double-click to rename
    name.onTextChange = [this] { processor.setMacroName (macro, name.getText()); };
    // The name in the processor can change during the edit, for example with a new preset. If the user
    // does not enter another name (Esc), the label must show the name of the processor after the edit.
    // JUCE calls onEditorHide before onTextChange: a new name must stay in the label until it is saved.
    name.onEditorShow = [this] { nameBeforeEdit = name.getText(); };
    name.onEditorHide = [this]
    {
        if (name.getText() == nameBeforeEdit)
            refresh();
    };
    addAndMakeVisible (name);

    showMenu = [this] (juce::PopupMenu menu)
    {
        menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (menuButton).withDeletionCheck (*this));
    };
    menuButton.setComponentID ("macro-menu-" + number);
    menuButton.setTooltip ("Macro menu");
    menuButton.onClick = [this] { showMenu (createMenu()); };
    addAndMakeVisible (menuButton);

    knob.addMouseListener (this, true);
    name.addMouseListener (this, true);
    refresh();
}

juce::PopupMenu MacroControl::createMenu()
{
    juce::PopupMenu menu;
    const juce::Component::SafePointer<MacroControl> safe (this);
    menu.addItem ("Rename...", [safe]
    {
        if (safe != nullptr)
            safe->name.showEditor();
    });
    return menu;
}

void MacroControl::mouseDown (const juce::MouseEvent& e)
{
    // A text editor has its own menu.
    auto* source = e.originalComponent;
    const bool inTextEditor = dynamic_cast<juce::TextEditor*> (source) != nullptr
                              || source->findParentComponentOfClass<juce::TextEditor>() != nullptr;
    if (e.mods.isPopupMenu() && ! inTextEditor)
        showMenu (createMenu());
}

void MacroControl::refresh()
{
    const auto current = processor.getMacroName (macro);
    if (! name.isBeingEdited())
        name.setText (current, juce::dontSendNotification);
    name.setTooltip (current + ": double-click to rename the macro");
    knob.setTitle (current);
    menuButton.setTitle ("Menu of " + current);
}

void MacroControl::resized()
{
    auto area = getLocalBounds().reduced (2, 1);
    name.setBounds (area.removeFromBottom (24));
    // The round knob leaves its upper corners free; the menu button lies on the right one, above the knob.
    knob.setBounds (area.reduced (4, 0));
    menuButton.setBounds (area.getRight() - 24, area.getY(), 24, 24);
}

//==============================================================================
MacroPanel::MacroPanel (DrumStaplerProcessor& p)
{
    for (int m = 0; m < numMacros; ++m)
        addAndMakeVisible (controls.add (new MacroControl (p, m)));
}

void MacroPanel::refresh()
{
    for (auto* c : controls)
        c->refresh();
}

void MacroPanel::paint (juce::Graphics& g)
{
    g.fillAll (pageBg);
    g.setColour (theme::separator);
    g.drawVerticalLine (0, 0.0f, (float) getHeight());
    g.setColour (dimText);
    g.setFont (uiFont (11.0f, true));
    g.drawText ("MACROS", getLocalBounds().withHeight (20).withTrimmedLeft (8), juce::Justification::centredLeft);
}

void MacroPanel::resized()
{
    const auto area = getLocalBounds().withTrimmedTop (20).reduced (4, 4);
    const int w = area.getWidth() / 2, h = area.getHeight() / 2;
    for (int m = 0; m < controls.size(); ++m)
        controls[m]->setBounds (area.getX() + (m % 2) * w, area.getY() + (m / 2) * h, w, h);
}

//==============================================================================
AssignmentList::AssignmentList (DrumStaplerProcessor& p) : processor (p)
{
    emptyLabel.setComponentID ("assignments-empty");
    emptyLabel.setText ("No assignments. Stacker presets bring their assignments with them.", juce::dontSendNotification);
    emptyLabel.setFont (uiFont (11.5f));
    emptyLabel.setColour (juce::Label::textColourId, dimText);
    emptyLabel.setJustificationType (juce::Justification::topLeft);
    addChildComponent (emptyLabel);

    content.setComponentID ("assignments-rows");
    viewport.setViewedComponent (&content, false);
    viewport.setScrollBarsShown (true, false);
    viewport.setScrollBarThickness (10);
    addAndMakeVisible (viewport);
    refresh();
}

void AssignmentList::refresh()
{
    struct Row { const ModSlot* slot; juce::String title; };     // slot: nullptr for the name of a macro
    std::vector<Row> newRows;
    juce::StringArray titles;

    const auto slots = processor.getModSlots();
    // The four macros, then the four mod envelopes (MOD ENV).
    for (int source = 0; source < numMacros + numModEnvelopes; ++source)
    {
        const bool envelope = source >= numMacros;
        const int m = envelope ? source - numMacros : source;
        bool hasName = false;
        for (int i = 0; i < slots.num; ++i)
        {
            const auto& s = slots.slots[(size_t) i];
            if (envelope ? s.envelope != m : (s.envelope >= 0 || s.macro != m))
                continue;
            if (! hasName)
                newRows.push_back ({ nullptr, envelope ? "Mod Env " + juce::String (m + 1) : processor.getMacroName (m) });
            hasName = true;
            newRows.push_back ({ &s, slotChannelName (juce::jlimit (0, numModChannels - 1, s.channel)) + " "
                                     + modTargetName (s.target) + " " + AssignmentRow::amountText (s) });
        }
    }
    for (const auto& row : newRows)
        titles.add ((row.slot == nullptr ? "macro " : "row ") + row.title);

    emptyLabel.setVisible (newRows.empty());
    if (titles == shownRows)
        return;                     // keeps the scroll position

    shownRows = titles;
    rows.clear();
    for (const auto& row : newRows)
        content.addAndMakeVisible (rows.add (row.slot == nullptr ? static_cast<juce::Component*> (new MacroRow (row.title))
                                                                 : new AssignmentRow (*row.slot, row.title)));
    viewport.setViewPosition (0, 0);
    layoutRows();
}

void AssignmentList::layoutRows()
{
    constexpr int rowHeight = 20;
    content.setSize (juce::jmax (0, viewport.getWidth() - viewport.getScrollBarThickness() - 4), rows.size() * rowHeight);
    for (int i = 0; i < rows.size(); ++i)
        rows[i]->setBounds (0, i * rowHeight, content.getWidth(), rowHeight);
}

void AssignmentList::paint (juce::Graphics& g)
{
    g.fillAll (pageBg);
    g.setColour (wellColour);
    g.fillRoundedRectangle (getLocalBounds().reduced (8, 6).toFloat(), 4.0f);
}

void AssignmentList::resized()
{
    const auto area = getLocalBounds().reduced (16, 10);
    viewport.setBounds (area);
    emptyLabel.setBounds (area);
    layoutRows();
}
