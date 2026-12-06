#include "MacroPage.h"
#include "ValueText.h"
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

    // One assignment. A click opens its editor. A slot that is off is drawn faded.
    class AssignmentRow : public juce::Button
    {
    public:
        AssignmentRow (const ModSlot& slot, const juce::String& rowTitle)
            : juce::Button (rowTitle), channel (juce::jlimit (0, numModChannels - 1, slot.channel)),
              target (modTargetName (slot.target)), amount (amountText (slot)), on (slot.on)
        {
            setTitle (rowTitle);
            setTooltip ("Click to edit this assignment");
        }

        static juce::String amountText (const ModSlot& slot)
        {
            const int percent = juce::roundToInt (slot.amount * 100.0f);
            return juce::String (percent > 0 ? "+" : "") + juce::String (percent) + " %"
                   + (slot.bipolar ? "  (both directions)" : "") + (slot.on ? "" : "  (off)");
        }

        void paintButton (juce::Graphics& g, bool over, bool down) override
        {
            if (over || down)
            {
                g.setColour (theme::section);
                g.fillRoundedRectangle (getLocalBounds().toFloat(), 3.0f);
            }
            const float alpha = on ? 1.0f : 0.4f;
            auto r = getLocalBounds().reduced (0, 2);
            const auto chip = r.removeFromLeft (26);
            g.setColour (slotChannelColour (channel).withMultipliedAlpha (alpha));
            g.fillRoundedRectangle (chip.toFloat(), 3.0f);
            g.setColour (theme::darkText);
            g.setFont (uiFont (11.0f, true));
            g.drawText (slotChannelName (channel), chip, juce::Justification::centred);

            r.removeFromLeft (8);
            g.setColour (textColour.withMultipliedAlpha (alpha));
            g.setFont (uiFont (11.5f));
            g.drawText (target, r.removeFromLeft (104), juce::Justification::centredLeft);
            g.drawText (amount, r.withTrimmedRight (4), juce::Justification::centredRight);
        }

    private:
        int channel;
        juce::String target, amount;
        bool on;
    };

    void styleLabel (juce::Label& l, const juce::String& text)
    {
        l.setText (text, juce::dontSendNotification);
        l.setFont (uiFont (11.0f, true));
        l.setColour (juce::Label::textColourId, dimText);
    }

    constexpr int envelopeSourceId = 11;      // item IDs of the source menu: 1..4 macros, 11..14 mod envelopes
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
    knob.valueFromTextFunction = [this] (const juce::String& text)   // typed in %, as shown
    {
        if (ds::isShownText (knob, text))
            return knob.getValue();
        juce::String suffix;
        const auto v = ds::parseLeadingNumber (text, suffix);
        return v.has_value() && ! std::isinf (*v) ? juce::jlimit (0.0, 1.0, *v / 100.0) : knob.getValue();
    };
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
    emptyLabel.setText ("No assignments. ADD creates one; Stacker presets bring their own.", juce::dontSendNotification);
    emptyLabel.setFont (uiFont (11.5f));
    emptyLabel.setColour (juce::Label::textColourId, dimText);
    emptyLabel.setJustificationType (juce::Justification::topLeft);
    addChildComponent (emptyLabel);

    content.setComponentID ("assignments-rows");
    viewport.setViewedComponent (&content, false);
    viewport.setScrollBarsShown (true, false);
    viewport.setScrollBarThickness (10);
    addAndMakeVisible (viewport);

    countLabel.setComponentID ("assignments-count");
    countLabel.setFont (uiFont (11.0f));
    countLabel.setColour (juce::Label::textColourId, dimText);
    addAndMakeVisible (countLabel);
    addButton.setComponentID ("assignments-add");
    addButton.onClick = [this] { addSlot(); };
    addAndMakeVisible (addButton);

    //--- Editor of one slot
    editor.setComponentID ("assignment-editor");
    addChildComponent (editor);
    editTitle.setComponentID ("assignment-title");
    editTitle.setFont (uiFont (11.5f, true));
    editTitle.setColour (juce::Label::textColourId, macroColour);
    styleLabel (sourceLabel, "SOURCE");
    styleLabel (channelLabel, "CHANNEL");
    styleLabel (targetLabel, "TARGET");
    styleLabel (depthLabel, "DEPTH");
    for (auto* c : std::initializer_list<juce::Component*> { &editTitle, &sourceLabel, &channelLabel, &targetLabel, &depthLabel,
                                                             &sourceBox, &channelBox, &targetBox, &depthSlider, &backButton,
                                                             &deleteButton, &onButton, &polarityButton })
        editor.addAndMakeVisible (c);

    backButton.setComponentID ("assignment-back");
    backButton.setTooltip ("Back to the list of assignments");
    backButton.onClick = [this] { editSlot (-1); };
    deleteButton.setComponentID ("assignment-delete");
    deleteButton.setTooltip ("Delete this assignment");
    deleteButton.onClick = [this]
    {
        auto slots = processor.getModSlots();
        slots.remove (edited);
        edited = -1;
        processor.setModSlots (slots);
        refresh();
    };
    onButton.setComponentID ("assignment-on");
    onButton.setTooltip ("Switch the assignment on or off; off keeps its settings");
    onButton.setColour (juce::TextButton::buttonOnColourId, macroColour);
    onButton.onClick = [this] { changeSlot ([] (ModSlot& s) { s.on = ! s.on; }); };
    polarityButton.setComponentID ("assignment-polarity");
    polarityButton.setTooltip ("UNI: the source moves the target in one direction. BI: in both directions, around its middle");
    polarityButton.onClick = [this] { changeSlot ([] (ModSlot& s) { s.bipolar = ! s.bipolar; }); };

    sourceBox.setComponentID ("assignment-source");
    sourceBox.setTitle ("Source");
    sourceBox.onChange = [this]
    {
        const int id = sourceBox.getSelectedId();
        changeSlot ([id] (ModSlot& s)
        {
            s.envelope = id >= envelopeSourceId ? id - envelopeSourceId : -1;
            if (id >= 1 && id <= numMacros)
                s.macro = id - 1;
        });
    };
    channelBox.setComponentID ("assignment-channel");
    channelBox.setTitle ("Channel");
    channelBox.onChange = [this]
    {
        const int id = channelBox.getSelectedId();
        changeSlot ([id] (ModSlot& s) { if (id >= 1) s.channel = id - 1; });
    };
    targetBox.setComponentID ("assignment-target");
    targetBox.setTitle ("Target");
    targetBox.onChange = [this]
    {
        const int id = targetBox.getSelectedId();
        changeSlot ([id] (ModSlot& s) { if (id >= 1) s.target = (ModTarget) id; });
    };
    depthSlider.setComponentID ("assignment-depth");
    depthSlider.setTitle ("Depth");
    depthSlider.setSliderStyle (juce::Slider::LinearHorizontal);
    depthSlider.setTextBoxStyle (juce::Slider::TextBoxRight, false, 56, 24);
    depthSlider.setRange (-100.0, 100.0, 1.0);
    depthSlider.setTextValueSuffix (" %");
    depthSlider.valueFromTextFunction = [this] (const juce::String& text)
    {
        if (ds::isShownText (depthSlider, text))
            return depthSlider.getValue();
        juce::String suffix;
        const auto v = ds::parseLeadingNumber (text, suffix);
        return v.has_value() && ! std::isinf (*v) ? *v : depthSlider.getValue();
    };
    depthSlider.setDoubleClickReturnValue (true, 0.0);
    depthSlider.setColour (juce::Slider::thumbColourId, macroColour);
    depthSlider.onValueChange = [this]
    {
        const float amount = (float) depthSlider.getValue() / 100.0f;
        changeSlot ([amount] (ModSlot& s) { s.amount = amount; });
    };
    refresh();
}

void AssignmentList::addSlot()
{
    auto slots = processor.getModSlots();
    if (slots.num >= maxEditableModSlots)
        return;
    ModSlot s;
    s.target = ModTarget::tune;
    s.amount = 0.25f;
    slots.add (s);
    processor.setModSlots (slots);
    written = slots;
    edited = slots.num - 1;
    refresh();
}

void AssignmentList::editSlot (int index)
{
    written = processor.getModSlots();
    edited = index >= 0 && index < written.num ? index : -1;
    refresh();
}

void AssignmentList::changeSlot (const std::function<void (ModSlot&)>& change)
{
    auto slots = processor.getModSlots();
    if (edited < 0 || edited >= slots.num)
        return;
    auto& s = slots.slots[(size_t) edited];
    change (s);
    // A mod envelope does not move the master delay, and a channel has only its own targets.
    const bool envelope = s.envelope >= 0;
    if (envelope && s.channel == delayModChannel)
        s.channel = 0;
    if (! isValidSlot (s.channel, s.target, envelope))
        for (const auto t : editorModTargets)
            if (isValidSlot (s.channel, t, envelope))
            {
                s.target = t;
                break;
            }
    if (slots == processor.getModSlots())
        return updateEditor();
    processor.setModSlots (slots);
    written = slots;
    refresh();
}

void AssignmentList::updateEditor()
{
    const auto slots = processor.getModSlots();
    if (edited < 0 || edited >= slots.num)
        return;
    const auto& s = slots.slots[(size_t) edited];
    const bool envelope = s.envelope >= 0;
    editTitle.setText ("ASSIGNMENT " + juce::String (edited + 1), juce::dontSendNotification);

    sourceBox.clear (juce::dontSendNotification);
    for (int m = 0; m < numMacros; ++m)
        sourceBox.addItem (processor.getMacroName (m), m + 1);
    sourceBox.addSeparator();
    for (int e = 0; e < numModEnvelopes; ++e)
        sourceBox.addItem ("Mod Env " + juce::String (e + 1), envelopeSourceId + e);
    for (int e = 0; e < numModEnvelopes; ++e)
        sourceBox.setItemEnabled (envelopeSourceId + e, s.channel != delayModChannel);
    sourceBox.setSelectedId (envelope ? envelopeSourceId + s.envelope : juce::jlimit (0, numMacros - 1, s.macro) + 1,
                             juce::dontSendNotification);

    channelBox.clear (juce::dontSendNotification);
    for (int ch = 0; ch < numModChannels; ++ch)
        channelBox.addItem (slotChannelName (ch), ch + 1);
    channelBox.setItemEnabled (delayModChannel + 1, ! envelope);
    channelBox.setSelectedId (juce::jlimit (0, numModChannels - 1, s.channel) + 1, juce::dontSendNotification);

    targetBox.clear (juce::dontSendNotification);
    for (const auto t : editorModTargets)
        if (isValidSlot (s.channel, t, envelope))
            targetBox.addItem (modTargetName (t), (int) t);
    targetBox.setSelectedId ((int) s.target, juce::dontSendNotification);

    depthSlider.setValue (juce::roundToInt (s.amount * 100.0f), juce::dontSendNotification);
    polarityButton.setButtonText (s.bipolar ? "BI" : "UNI");
    onButton.setToggleState (s.on, juce::dontSendNotification);
}

void AssignmentList::refresh()
{
    const auto slots = processor.getModSlots();
    // The editor stays open only while the slots are the ones it wrote.
    if (edited >= 0 && (edited >= slots.num || slots != written))
        edited = -1;
    const bool editing = edited >= 0;
    editor.setVisible (editing);
    viewport.setVisible (! editing);
    addButton.setVisible (! editing);
    countLabel.setVisible (! editing);
    if (editing)
        updateEditor();

    addButton.setEnabled (slots.num < maxEditableModSlots);
    addButton.setTooltip (slots.num < maxEditableModSlots ? "Add an assignment"
                                                          : "At most " + juce::String (maxEditableModSlots) + " assignments");
    countLabel.setText (juce::String (slots.num) + " / " + juce::String (maxEditableModSlots), juce::dontSendNotification);

    struct Row { int slot; juce::String title; };     // slot: -1 for the name of a macro
    std::vector<Row> newRows;
    juce::StringArray keys;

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
                newRows.push_back ({ -1, envelope ? "Mod Env " + juce::String (m + 1) : processor.getMacroName (m) });
            hasName = true;
            newRows.push_back ({ i, slotChannelName (juce::jlimit (0, numModChannels - 1, s.channel)) + " "
                                    + modTargetName (s.target) + " " + AssignmentRow::amountText (s) });
        }
    }
    for (const auto& row : newRows)
        keys.add (row.slot < 0 ? "macro " + row.title : "row " + juce::String (row.slot) + " " + row.title);

    emptyLabel.setVisible (newRows.empty() && ! editing);
    if (keys == shownRows)
        return;                     // keeps the scroll position

    shownRows = keys;
    rows.clear();
    for (const auto& row : newRows)
    {
        if (row.slot < 0)
        {
            content.addAndMakeVisible (rows.add (new MacroRow (row.title)));
            continue;
        }
        auto* r = new AssignmentRow (slots.slots[(size_t) row.slot], row.title);
        r->setComponentID ("assignment-row-" + juce::String (row.slot + 1));
        r->onClick = [this, index = row.slot] { editSlot (index); };
        content.addAndMakeVisible (rows.add (r));
    }
    viewport.setViewPosition (0, 0);
    layoutRows();
}

void AssignmentList::layoutRows()
{
    constexpr int rowHeight = 24;     // rows are buttons: at least 24 px high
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
    auto area = getLocalBounds().reduced (16, 10);
    editor.setBounds (area);

    auto footer = area.removeFromBottom (24);
    area.removeFromBottom (4);
    addButton.setBounds (footer.removeFromRight (56));
    countLabel.setBounds (footer);
    viewport.setBounds (area);
    emptyLabel.setBounds (area);
    layoutRows();

    // Editor: title with LIST and DELETE, then source, channel, target and depth, one row each.
    auto e = editor.getLocalBounds();
    constexpr int rowH = 24, gap = 5, labelW = 62;
    auto top = e.removeFromTop (rowH);
    deleteButton.setBounds (top.removeFromRight (60));
    top.removeFromRight (4);
    backButton.setBounds (top.removeFromRight (48));
    editTitle.setBounds (top);
    auto row = [&]
    {
        e.removeFromTop (gap);
        return e.removeFromTop (rowH);
    };
    auto r = row();
    sourceLabel.setBounds (r.removeFromLeft (labelW));
    onButton.setBounds (r.removeFromRight (44));
    r.removeFromRight (4);
    sourceBox.setBounds (r);
    r = row();
    channelLabel.setBounds (r.removeFromLeft (labelW));
    channelBox.setBounds (r.removeFromLeft (72));
    r = row();
    targetLabel.setBounds (r.removeFromLeft (labelW));
    targetBox.setBounds (r);
    r = row();
    depthLabel.setBounds (r.removeFromLeft (labelW));
    polarityButton.setBounds (r.removeFromRight (44));
    r.removeFromRight (4);
    depthSlider.setBounds (r);
}
