#include "PluginEditor.h"
#include "ValueText.h"
#include "FileNames.h"
#include <BinaryData.h>

// An export without some media of the sound (a missing sample or impulse response) is written, but not silently.
static void showIncompleteRender()
{
    juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "DrumStapler",
                                            "The rendered hit is incomplete: a sample or the impulse response of this sound "
                                            "was not found. Load the missing files to render the full sound.");
}

using namespace ds;
using namespace ds::ui;

namespace
{
    // Colours: see Theme.h
    const juce::Colour& darkBg      = theme::background;
    const juce::Colour& stripColour = theme::panel;
    const juce::Colour& textColour  = theme::text;
    const juce::Colour& dimText     = theme::dimText;
    const juce::Colour& wellColour  = theme::background;

    // Layout: mixer and master on top, the selected channel in the middle, tabs and panels below
    constexpr int leftWidth = 870;          // channel strips and the content of the tabs
    constexpr int mixerHeight = 268;
    constexpr int headingHeight = 26;
    constexpr int lowerY = 534;
    constexpr int macroWidth = 190;         // macros at the right of the lower content
    constexpr int tabBarHeight = 30;
    constexpr int filterWidth = 220;

    const juce::Identifier styleProp ("dsStyle");
    const juce::Identifier bipolarProp ("dsBipolar");

    juce::Font uiFont (float size, bool bold = false) { return theme::font (size, bold); }

    // Compact value text with unit.
    juce::String formatValue (double v, const juce::String& unit)
    {
        if (std::abs (v) < 0.005)
            v = 0.0;        // not "-0.00"
        const double a = std::abs (v);
        if (unit == "Hz" && a >= 1000.0)
            return juce::String (v / 1000.0, a >= 10000.0 ? 1 : 2) + " kHz";
        if (unit == "ms" && a >= 1000.0)
            return juce::String (v / 1000.0, 2) + " s";
        juce::String text;
        if (a >= 100.0)      text = juce::String (juce::roundToInt (v));
        else if (a >= 10.0)  text = juce::String (v, 1);
        else                 text = juce::String (v, 2);
        return unit.isEmpty() ? text : text + " " + unit;
    }

    void installFormatter (juce::Slider& slider, juce::AudioProcessorValueTreeState& state, const juce::String& paramId)
    {
        juce::String unit;
        if (auto* p = state.getParameter (paramId))
        {
            unit = p->getLabel();
            slider.setTooltip (p->getName (64));

            // Choice parameters show the name of the choice; typing a name (or its number) selects it.
            if (auto* choice = dynamic_cast<juce::AudioParameterChoice*> (p))
            {
                const auto names = choice->choices;
                slider.textFromValueFunction = [names] (double v) { return names[juce::jlimit (0, names.size() - 1, juce::roundToInt (v))]; };
                slider.valueFromTextFunction = [names, &slider] (const juce::String& text)
                {
                    if (ds::isShownText (slider, text))
                        return slider.getValue();
                    for (int i = 0; i < names.size(); ++i)
                        if (names[i].equalsIgnoreCase (text.trim()))
                            return (double) i;
                    juce::String suffix;
                    if (const auto v = ds::parseLeadingNumber (text, suffix); v.has_value() && suffix.isEmpty() && ! std::isinf (*v))
                        return (double) juce::jlimit (0, names.size() - 1, juce::roundToInt (*v));
                    return slider.getValue();
                };
                slider.updateText();
                return;
            }
            const auto range = state.getParameterRange (paramId);
            slider.getProperties().set (bipolarProp, range.start < 0.0f && range.end > 0.0f);

            // Sends store the control position of Stacker and show their gain in dB (the text of the parameter);
            // the rate of the delay modulation shows Hz.
            if (paramId.endsWith (ds::ids::sendDelay) || paramId.endsWith (ds::ids::sendRoom) || paramId == ds::ids::pDelayModRate
                || paramId.endsWith (ds::ids::loopRepeats))
            {
                auto* param = dynamic_cast<juce::RangedAudioParameter*> (p);
                slider.textFromValueFunction = [param, range] (double v) { return param->getText (range.convertTo0to1 ((float) v), 0); };
                if (paramId.endsWith (ds::ids::loopRepeats))
                    slider.valueFromTextFunction = [&slider] (const juce::String& text)
                    {
                        if (ds::isShownText (slider, text))
                            return slider.getValue();
                        if (text.trim().startsWithIgnoreCase ("endless"))
                            return 0.0;
                        juce::String suffix;
                        const auto v = ds::parseLeadingNumber (text, suffix);
                        return v.has_value() && ! std::isinf (*v) ? (double) juce::roundToInt (*v) : slider.getValue();
                    };
                else
                    // The text (dB of a send, Hz of the rate) rises with the value: find the value that shows it.
                    slider.valueFromTextFunction = [param, range, &slider] (const juce::String& text)
                    {
                        if (ds::isShownText (slider, text))
                            return slider.getValue();
                        const auto x = ds::normalisedForText ([param] (float n) { return param->getText (n, 0); }, text);
                        return x.has_value() ? (double) range.convertFrom0to1 (*x) : slider.getValue();
                    };
                slider.updateText();
                return;
            }
        }
        slider.textFromValueFunction = [unit] (double v) { return formatValue (v, unit); };
        // Typed text is read in the unit it is shown in ("3 kHz", "1.5 s"); text without a number changes nothing.
        slider.valueFromTextFunction = [unit, &slider] (const juce::String& text)
        {
            if (ds::isShownText (slider, text))
                return slider.getValue();
            const auto v = ds::parseValueInUnit (text, unit);
            return v.has_value() ? *v : slider.getValue();
        };
        slider.updateText();
    }

    // Meter mapping: -60 dB .. +6 dB -> 0 .. 1
    float meterPosition (float level)
    {
        const float db = juce::Decibels::gainToDecibels (level, -60.0f);
        return juce::jlimit (0.0f, 1.0f, (db + 60.0f) / 66.0f);
    }

    void drawMeterBar (juce::Graphics& g, juce::Rectangle<float> r, float level, juce::Colour colour)
    {
        g.setColour (wellColour);
        g.fillRect (r);
        const float h = r.getHeight() * meterPosition (level);
        g.setColour (colour);
        g.fillRect (r.removeFromBottom (h));
    }
}

juce::Colour ds::ui::channelColour (int channel)
{
    return theme::channel (juce::jlimit (0, 3, channel));
}

juce::String ds::ui::channelShortName (int channel)
{
    static const char* names[] = { "S1", "S2", "S3", "SY", "MASTER" };
    return names[juce::jlimit (0, EditorViewState::master, channel)];
}

//==============================================================================
DrumLookAndFeel::DrumLookAndFeel()
{
    setColourScheme (getDarkColourScheme());
    setColour (juce::TextButton::buttonColourId, theme::control);
    setColour (juce::TextButton::textColourOffId, theme::text);
    setColour (juce::TextButton::textColourOnId, theme::darkText);
    setColour (juce::ComboBox::backgroundColourId, theme::background);
    setColour (juce::ComboBox::outlineColourId, theme::line);
    setColour (juce::ComboBox::textColourId, theme::text);
    setColour (juce::PopupMenu::backgroundColourId, theme::section);
    setColour (juce::PopupMenu::textColourId, theme::text);
    setColour (juce::PopupMenu::headerTextColourId, theme::dimText);
    setColour (juce::PopupMenu::highlightedBackgroundColourId, theme::accent);
    setColour (juce::PopupMenu::highlightedTextColourId, theme::darkText);
    setColour (juce::TabbedButtonBar::tabOutlineColourId, theme::separator);
    setColour (juce::TabbedComponent::outlineColourId, juce::Colours::transparentBlack);
    setColour (juce::TooltipWindow::backgroundColourId, theme::section);
    setColour (juce::TooltipWindow::textColourId, theme::text);
    setColour (juce::TooltipWindow::outlineColourId, theme::line);
    setColour (juce::BubbleComponent::backgroundColourId, theme::section);
    setColour (juce::BubbleComponent::outlineColourId, theme::accent);
    setColour (juce::Label::textColourId, theme::text);
    setColour (juce::TextEditor::backgroundColourId, theme::background);
    setColour (juce::TextEditor::textColourId, theme::text);
    setColour (juce::TextEditor::highlightColourId, theme::accent.withAlpha (0.35f));
    setColour (juce::CaretComponent::caretColourId, theme::accent);
    setColour (juce::ScrollBar::thumbColourId, theme::line);
}

void DrumLookAndFeel::drawRotarySlider (juce::Graphics& g, int x, int y, int w, int h, float pos,
                                        float startAngle, float endAngle, juce::Slider& slider)
{
    const auto bounds = juce::Rectangle<int> (x, y, w, h).toFloat().reduced (2.0f);
    const float radius = juce::jmin (bounds.getWidth(), bounds.getHeight()) * 0.5f;
    const auto centre = bounds.getCentre();
    const float angle = startAngle + pos * (endAngle - startAngle);
    const auto accent = slider.findColour (juce::Slider::rotarySliderFillColourId);

    // Track and value arc
    const float arcRadius = radius - 2.0f;
    juce::Path track;
    track.addCentredArc (centre.x, centre.y, arcRadius, arcRadius, 0.0f, startAngle, endAngle, true);
    g.setColour (theme::line);
    g.strokePath (track, juce::PathStrokeType (3.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

    const bool bipolar = slider.getProperties()[bipolarProp];
    const float from = bipolar ? (startAngle + endAngle) * 0.5f : startAngle;
    if (std::abs (angle - from) > 0.01f)
    {
        juce::Path value;
        value.addCentredArc (centre.x, centre.y, arcRadius, arcRadius, 0.0f,
                             juce::jmin (from, angle), juce::jmax (from, angle), true);
        g.setColour (accent);
        g.strokePath (value, juce::PathStrokeType (3.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    }

    // Flat body
    const float bodyR = radius * 0.70f;
    const auto body = juce::Rectangle<float> (bodyR * 2.0f, bodyR * 2.0f).withCentre (centre);
    g.setColour (theme::control);
    g.fillEllipse (body);
    g.setColour (theme::line);
    g.drawEllipse (body, 1.0f);

    // Pointer
    juce::Path pointer;
    pointer.addRoundedRectangle (-1.3f, -bodyR + 2.0f, 2.6f, bodyR * 0.62f, 1.0f);
    g.setColour (theme::text);
    g.fillPath (pointer, juce::AffineTransform::rotation (angle).translated (centre.x, centre.y));
}

void DrumLookAndFeel::drawLinearSlider (juce::Graphics& g, int x, int y, int w, int h, float pos, float minPos,
                                        float maxPos, juce::Slider::SliderStyle style, juce::Slider& slider)
{
    const auto styleName = slider.getProperties()[styleProp].toString();
    const auto accent = slider.findColour (juce::Slider::thumbColourId);
    const auto r = juce::Rectangle<int> (x, y, w, h).toFloat();

    if (styleName == "fader")
    {
        const auto slot = juce::Rectangle<float> (5.0f, r.getHeight() + 8.0f).withCentre (r.getCentre());
        g.setColour (wellColour);
        g.fillRoundedRectangle (slot, 2.0f);
        // Unity gain mark
        const float unityY = (float) slider.getPositionOfValue (0.0);
        g.setColour (dimText);
        g.drawHorizontalLine ((int) unityY, r.getCentreX() - 14.0f, r.getCentreX() - 6.0f);

        const auto cap = juce::Rectangle<float> (24.0f, 34.0f).withCentre ({ r.getCentreX(), pos });
        g.setColour (theme::control);
        g.fillRoundedRectangle (cap, 2.5f);
        g.setColour (theme::line);
        g.drawRoundedRectangle (cap, 2.5f, 1.0f);
        g.setColour (theme::text);
        g.fillRect (cap.getX() + 2.0f, pos - 1.0f, cap.getWidth() - 4.0f, 2.0f);
        return;
    }

    if (styleName == "filter")
    {
        // Thin track with tick marks; round coloured thumb with a white line.
        g.setColour (theme::line);
        for (int i = 0; i <= 10; ++i)
        {
            const float ty = r.getY() + r.getHeight() * (float) i / 10.0f;
            g.drawHorizontalLine ((int) ty, r.getCentreX() - 8.0f, r.getCentreX() - 4.0f);
        }
        g.setColour (theme::line);
        g.fillRoundedRectangle (juce::Rectangle<float> (3.0f, r.getHeight()).withCentre (r.getCentre()), 1.5f);

        const auto thumb = juce::Rectangle<float> (24.0f, 24.0f).withCentre ({ r.getCentreX(), pos });
        g.setColour (accent);
        g.fillEllipse (thumb);
        g.setColour (theme::darkText);
        g.fillRect (thumb.getX() + 3.0f, pos - 1.0f, thumb.getWidth() - 6.0f, 2.0f);
        return;
    }

    if (style == juce::Slider::LinearBar)
    {
        // Value pill
        auto pill = r.reduced (1.0f);
        const float radius = pill.getHeight() * 0.5f;
        g.setColour (wellColour);
        g.fillRoundedRectangle (pill, radius);
        const float fraction = (pos - (float) x) / (float) juce::jmax (1, w);
        g.setColour (accent.withAlpha (0.18f));
        g.saveState();
        g.reduceClipRegion (pill.withWidth (pill.getWidth() * juce::jlimit (0.0f, 1.0f, fraction)).toNearestInt());
        g.fillRoundedRectangle (pill, radius);
        g.restoreState();
        g.setColour (accent);
        g.drawRoundedRectangle (pill, radius, 1.5f);
        return;
    }

    LookAndFeel_V4::drawLinearSlider (g, x, y, w, h, pos, minPos, maxPos, style, slider);
}

// Keyboard focus: an outline in the accent colour around the part
std::unique_ptr<juce::FocusOutline> DrumLookAndFeel::createFocusOutlineForComponent (juce::Component&)
{
    struct Properties final : public juce::FocusOutline::OutlineWindowProperties
    {
        juce::Rectangle<int> getOutlineBounds (juce::Component& c) override { return c.getScreenBounds().expanded (2); }
        void drawOutline (juce::Graphics& g, int width, int height) override
        {
            g.setColour (theme::accent);
            g.drawRoundedRectangle (juce::Rectangle<float> ((float) width, (float) height).reduced (1.0f), 4.0f, 2.0f);
        }
    };
    return std::make_unique<juce::FocusOutline> (std::make_unique<Properties>());
}

juce::Label* DrumLookAndFeel::createSliderTextBox (juce::Slider& slider)
{
    auto* l = LookAndFeel_V4::createSliderTextBox (slider);
    l->setFont (uiFont (11.0f, true));
    return l;
}

void DrumLookAndFeel::drawToggleButton (juce::Graphics& g, juce::ToggleButton& button, bool highlighted, bool)
{
    // Power symbol
    const auto r = button.getLocalBounds().toFloat();
    const float size = juce::jmin (r.getWidth(), r.getHeight()) - 4.0f;
    const auto c = r.getCentre();
    const auto colour = button.getToggleState() ? button.findColour (juce::ToggleButton::tickColourId)
                                                : button.findColour (juce::ToggleButton::tickDisabledColourId);
    juce::Path p;
    const float rad = size * 0.38f;
    p.addCentredArc (c.x, c.y + 1.0f, rad, rad, 0.0f, 0.6f, juce::MathConstants<float>::twoPi - 0.6f, true);
    p.startNewSubPath (c.x, c.y - rad - 1.5f);
    p.lineTo (c.x, c.y);
    g.setColour (highlighted ? colour.brighter (0.2f) : colour);
    g.strokePath (p, juce::PathStrokeType (2.2f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
}

void DrumLookAndFeel::drawButtonBackground (juce::Graphics& g, juce::Button& button, const juce::Colour& background,
                                            bool highlighted, bool down)
{
    auto r = button.getLocalBounds().toFloat().reduced (0.5f);
    auto colour = button.getToggleState() ? button.findColour (juce::TextButton::buttonOnColourId) : background;
    if (down)             colour = colour.darker (0.2f);
    else if (highlighted) colour = colour.brighter (0.1f);
    g.setColour (colour);
    g.fillRoundedRectangle (r, 3.0f);
    g.setColour (theme::line);
    g.drawRoundedRectangle (r, 3.0f, 1.0f);
}

juce::Font DrumLookAndFeel::getTextButtonFont (juce::TextButton&, int buttonHeight)
{
    return uiFont (juce::jmin (13.0f, (float) buttonHeight * 0.6f), true);
}

//==============================================================================
Knob::Knob (juce::AudioProcessorValueTreeState& state, const juce::String& paramId, const juce::String& name,
            juce::Colour colour, bool show, juce::Colour labelColour)
    : showValue (show)
{
    slider.setSliderStyle (juce::Slider::RotaryHorizontalVerticalDrag);
    slider.setColour (juce::Slider::rotarySliderFillColourId, colour);
    slider.setColour (juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
    slider.setColour (juce::Slider::textBoxTextColourId, labelColour);
    slider.setTextBoxStyle (showValue ? juce::Slider::TextBoxBelow : juce::Slider::NoTextBox, false, 70, 14);
    if (! showValue)
        slider.setPopupDisplayEnabled (true, true, nullptr);
    addAndMakeVisible (slider);

    label.setText (name.toUpperCase(), juce::dontSendNotification);
    label.setJustificationType (juce::Justification::centred);
    label.setFont (uiFont (11.0f, true));
    label.setColour (juce::Label::textColourId, labelColour);
    label.setInterceptsMouseClicks (false, false);
    addAndMakeVisible (label);

    attachment = std::make_unique<SliderAttachment> (state, paramId, slider);
    installFormatter (slider, state, paramId);
    knobName = name;            // the name on the knob, not the name for the host

    // Function and current value, for example "Drive: 0.35", then the extra text if there is one.
    // A disabled knob tells why.
    slider.tooltipText = [this]
    {
        if (! slider.isEnabled())
            return reasonUnavailable;
        const auto dot = juce::String::fromUTF8 (" \xc2\xb7 ");
        return knobName + ": " + slider.getTextFromValue (slider.getValue()) + (tooltip.isNotEmpty() ? dot + tooltip : juce::String());
    };
}

void Knob::setTooltip (const juce::String& text)
{
    tooltip = text;
}

void Knob::setAvailable (bool available, const juce::String& reason)
{
    slider.setEnabled (available);
    reasonUnavailable = reason;
    setAlpha (available ? 1.0f : 0.4f);
}

void Knob::resized()
{
    auto r = getLocalBounds();
    label.setBounds (r.removeFromBottom (13));
    slider.setBounds (r);
}

ParamButton::ParamButton (juce::AudioProcessorValueTreeState& state, const juce::String& paramId,
                          const juce::String& buttonText, juce::Colour onColour)
    : UnitToggle (buttonText)
{
    setClickingTogglesState (true);
    setColour (juce::TextButton::buttonOnColourId, onColour);
    setColour (juce::TextButton::textColourOnId, theme::darkText);
    attachment = std::make_unique<ButtonAttachment> (state, paramId, *this);
    if (auto* p = state.getParameter (paramId))
        setTooltip (p->getName (64));
}

PowerButton::PowerButton (juce::AudioProcessorValueTreeState& state, const juce::String& paramId, juce::Colour colour)
{
    setColour (juce::ToggleButton::tickColourId, colour);
    setColour (juce::ToggleButton::tickDisabledColourId, theme::dimText);
    attachment = std::make_unique<ButtonAttachment> (state, paramId, *this);
    if (auto* p = state.getParameter (paramId))
        setTooltip (p->getName (64));
}

Choice::Choice (juce::AudioProcessorValueTreeState& state, const juce::String& paramId, const juce::StringArray& items)
{
    addItemList (items, 1);
    attachment = std::make_unique<ComboAttachment> (state, paramId, *this);
}

//==============================================================================
ChannelNameButton::ChannelNameButton (int ch, juce::Colour c)
    : juce::Button (channelShortName (ch)), channel (ch), colour (c)
{
    setComponentID ("channel-" + channelShortName (ch));
    setTitle (channelShortName (ch));
}

void ChannelNameButton::setSampleName (const juce::String& newName)
{
    name = newName;
    setTitle ((channelShortName (channel) + " " + name).trim());
    repaint();
}

void ChannelNameButton::setSelected (bool shouldBeSelected)
{
    selected = shouldBeSelected;
    repaint();
}

// juce::Button reacts to every mouse button. Here only the left one selects the channel. Without
// Button::mouseDown(), the button is not down, so mouseUp() does not click.
void ChannelNameButton::mouseDown (const juce::MouseEvent& e)
{
    if (e.mods.isPopupMenu())
    {
        if (onMenu != nullptr)
            onMenu();
    }
    else if (e.mods.isLeftButtonDown())
    {
        juce::Button::mouseDown (e);
    }
}

// The selected name is a filled bar with dark text and an arrow. So it can also be seen without colours.
void ChannelNameButton::paintButton (juce::Graphics& g, bool highlighted, bool down)
{
    const auto r = getLocalBounds().toFloat().reduced (0.5f);
    auto fill = selected ? colour : wellColour;
    if (down || highlighted)
        fill = fill.brighter (down ? 0.2f : 0.1f);
    g.setColour (fill);
    g.fillRoundedRectangle (r, 3.0f);
    g.setColour (selected ? colour.brighter (0.4f) : theme::line);
    g.drawRoundedRectangle (r, 3.0f, 1.0f);

    auto text = getLocalBounds().reduced (8, 0);
    if (selected)
    {
        juce::Path arrow;
        const float y = r.getCentreY();
        arrow.addTriangle ((float) text.getX(), y - 5.0f, (float) text.getX(), y + 5.0f, (float) text.getX() + 7.0f, y);
        g.setColour (wellColour);
        g.fillPath (arrow);
        text.removeFromLeft (12);
    }
    g.setColour (selected ? wellColour : colour);
    g.setFont (uiFont (12.0f, true));
    if (name.isEmpty())
    {
        g.drawText (channelShortName (channel), text, juce::Justification::centred);
        return;
    }
    g.drawText (channelShortName (channel), text.removeFromLeft (24), juce::Justification::centredLeft);
    g.setColour (selected ? wellColour : textColour);
    g.drawText (name, text, juce::Justification::centredLeft);
}

//==============================================================================
ChannelStrip::ChannelStrip (DrumStaplerProcessor& p, int ch)
    : processor (p), channel (ch), colour (channelColour (ch)),
      muteButton (p.apvts, channelId (ch, ids::mute), "M", theme::text),
      soloButton (p.apvts, channelId (ch, ids::solo), "S", theme::accent),
      panKnob (p.apvts, channelId (ch, ids::pan), "Pan", channelColour (ch), false, dimText),
      tuneKnob (p.apvts, channelId (ch, ids::tune), "Tune", channelColour (ch), false, dimText),
      menuButton (IconButton::Icon::menu, IconButton::channelMenuTip),
      prevButton (IconButton::Icon::previous, IconButton::previousSampleTip),
      nextButton (IconButton::Icon::next, IconButton::nextSampleTip),
      randomButton (IconButton::Icon::random, IconButton::randomSampleTip),
      nameButton (ch, channelColour (ch))
{
    fader.setSliderStyle (juce::Slider::LinearVertical);
    fader.setComponentID ("ctl-" + channelId (ch, ids::gain));
    fader.tooltipText = [this] { return channelShortName (channel) + " level: " + fader.getTextFromValue (fader.getValue()); };
    fader.setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
    fader.setPopupDisplayEnabled (true, true, nullptr);
    fader.getProperties().set (styleProp, "fader");
    addAndMakeVisible (fader);
    faderAttachment = std::make_unique<SliderAttachment> (p.apvts, channelId (ch, ids::gain), fader);
    installFormatter (fader, p.apvts, channelId (ch, ids::gain));

    addAndMakeVisible (muteButton);
    addAndMakeVisible (soloButton);
    addAndMakeVisible (panKnob);
    addAndMakeVisible (tuneKnob);

    nameButton.onClick = [this]
    {
        if (onSelect != nullptr)
            onSelect();
    };
    addAndMakeVisible (nameButton);

    if (isSynth())
    {
        nameButton.setSampleName ("DRUM SYNTH");
        nameButton.setTooltip ("Click: open the synth. Click again: change between EDIT and FX.");
    }
    else
    {
        for (auto* b : { &menuButton, &prevButton, &nextButton, &randomButton })
        {
            b->setTitle (channelShortName (ch) + ": " + b->getTooltip());
            addAndMakeVisible (b);
        }
        showMenu = [this] (juce::PopupMenu menu)
        {
            menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (menuButton).withDeletionCheck (*this));
        };
        askForSample = [this] (std::function<void (const juce::File&)> callback)
        {
            auto data = processor.getLayerSample (channel);
            const auto missing = juce::File (processor.getMissingSample (channel).reference);
            const auto start = data != nullptr && data->file != juce::File() ? data->file.getParentDirectory()
                               : missing.getParentDirectory().isDirectory() ? missing.getParentDirectory()
                                                                             : processor.getLibraryFolder();
            chooser = std::make_unique<juce::FileChooser> ("Choose a sample for " + channelShortName (channel), start, audioWildcard);
            chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                                  [callback] (const juce::FileChooser& fc) { callback (fc.getResult()); });
        };
        menuButton.onClick = [this] { showMenu (createChannelMenu()); };
        nameButton.onMenu  = [this] { showMenu (createChannelMenu()); };
        menuButton.setComponentID ("channel-menu-" + channelShortName (ch));
        prevButton.setComponentID ("channel-previous-" + channelShortName (ch));
        nextButton.setComponentID ("channel-next-" + channelShortName (ch));
        randomButton.setComponentID ("channel-random-" + channelShortName (ch));
        prevButton.onClick   = [this] { step (-1); };
        nextButton.onClick   = [this] { step (+1); };
        randomButton.onClick = [this] { randomSample(); };
        refresh();
    }
}

void ChannelStrip::paint (juce::Graphics& g)
{
    auto r = getLocalBounds().toFloat();
    g.setColour (selected ? theme::section : stripColour);
    g.fillRect (r);
    g.setColour (theme::separator);
    g.drawVerticalLine (getWidth() - 1, 0.0f, r.getBottom());
    if (selected)
    {
        g.setColour (colour);
        g.fillRect (r.removeFromTop (4.0f));
    }

    // Fader well and meters
    const auto f = fader.getBounds().toFloat();
    const auto well = f.expanded (16.0f, 8.0f);
    g.setColour (wellColour);
    g.fillRoundedRectangle (well, 3.0f);
    drawMeterBar (g, { well.getX() + 3.0f, f.getY(), 5.0f, f.getHeight() }, meterLevel, colour);
    drawMeterBar (g, { well.getRight() - 8.0f, f.getY(), 5.0f, f.getHeight() }, meterLevel, colour);
}

void ChannelStrip::paintOverChildren (juce::Graphics& g)
{
    if (dragOver)
    {
        g.setColour (colour);
        g.drawRect (getLocalBounds(), 2);
    }
}

void ChannelStrip::resized()
{
    auto r = getLocalBounds();
    const int cx = r.getCentreX();
    fader.setBounds (cx - 14, 18, 28, 92);
    muteButton.setBounds (cx - 26, 116, 24, 24);
    soloButton.setBounds (cx + 2, 116, 24, 24);
    panKnob.setBounds (cx - 62, 142, 58, 62);
    tuneKnob.setBounds (cx + 4, 142, 58, 62);

    auto nav = juce::Rectangle<int> (8, 207, r.getWidth() - 16, 24);
    if (! isSynth())
    {
        const int w = (nav.getWidth() - 6) / 4;
        for (auto* b : { &menuButton, &prevButton, &nextButton })
        {
            b->setBounds (nav.removeFromLeft (w));
            nav.removeFromLeft (2);
        }
        randomButton.setBounds (nav);
    }
    nameButton.setBounds (8, 236, r.getWidth() - 16, 26);
}

void ChannelStrip::refresh()
{
    if (isSynth())
        return;
    auto data = processor.getLayerSample (channel);
    const auto missing = processor.getMissingSample (channel);
    const bool isMissing = data == nullptr && missing.isMissing();
    nameButton.setSampleName (data != nullptr ? data->displayName().toUpperCase()
                              : isMissing ? "MISSING: " + juce::File (missing.reference).getFileNameWithoutExtension().toUpperCase()
                                          : juce::String ("NO SAMPLE"));
    const auto description = isMissing ? (missing.ambiguous ? "Several files of this name are in the library; none was picked: "
                                                            : "Sample not found: ")
                                             + missing.reference + "\nLoad Sample... links a file again."
                            : data == nullptr ? juce::String ("Drop a sample on this channel")
                            : (data->factoryId.isNotEmpty() ? data->displayName() + " (factory sample)"
                                                            : data->file.getFullPathName());
    nameButton.setTooltip (description
                           + "\nClick: open the channel. Click again: change between EDIT and FX.");
}

void ChannelStrip::setSelected (bool shouldBeSelected)
{
    selected = shouldBeSelected;
    nameButton.setSelected (selected);
    repaint();
}

juce::PopupMenu ChannelStrip::createChannelMenu()
{
    juce::PopupMenu menu;
    const juce::Component::SafePointer<ChannelStrip> safe (this);
    menu.addItem ("Load Sample...", [safe]
    {
        if (safe != nullptr)
            safe->chooseFile();
    });
    menu.addSeparator();
    menu.addItem ("Remove Sample", processor.getLayerSample (channel) != nullptr || processor.getMissingSample (channel).isMissing(), false, [safe]
    {
        if (safe != nullptr)
            safe->processor.clearLayer (safe->channel);
    });
    return menu;
}

void ChannelStrip::setMeterLevel (float level)
{
    if (std::abs (meterPosition (level) - meterPosition (meterLevel)) > 0.002f)
    {
        meterLevel = level;
        repaint (fader.getBounds().expanded (18, 10));
    }
}

bool ChannelStrip::isInterestedInFileDrag (const juce::StringArray& files)
{
    if (isSynth())
        return false;
    for (const auto& f : files)
        if (isSupportedAudioFile (juce::File (f)))
            return true;
    return false;
}

void ChannelStrip::filesDropped (const juce::StringArray& files, int, int)
{
    dragOver = false;
    juce::String error, failed;
    bool loaded = false;
    for (const auto& f : files)
    {
        if (! isSupportedAudioFile (juce::File (f)))
            continue;
        if (processor.loadSampleIntoLayer (channel, juce::File (f), &error))
        {
            loaded = true;
            break;
        }
        failed = f;
    }
    if (! loaded && failed.isNotEmpty())
        juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "DrumStapler",
                                                "Cannot load " + juce::File (failed).getFileName() + ":\n" + error);
    repaint();
}

void ChannelStrip::step (int direction)
{
    auto data = processor.getLayerSample (channel);
    const auto folder = data != nullptr && data->file != juce::File() ? data->file.getParentDirectory()
                                                                      : processor.getLibraryFolder();
    const auto files = listAudioFilesInFolder (folder);
    if (files.isEmpty())
        return;

    int index = data != nullptr ? files.indexOf (data->file) : -1;
    index = index < 0 ? (direction > 0 ? 0 : files.size() - 1)
                      : (index + direction + files.size()) % files.size();
    processor.loadSampleIntoLayer (channel, files[index]);
}

void ChannelStrip::randomSample()
{
    auto data = processor.getLayerSample (channel);
    const auto folder = data != nullptr && data->file != juce::File() ? data->file.getParentDirectory()
                                                                      : processor.getLibraryFolder();
    const auto files = listAudioFilesInFolder (folder);
    if (! files.isEmpty())
        processor.loadSampleIntoLayer (channel, files[juce::Random::getSystemRandom().nextInt (files.size())]);
}

void ChannelStrip::chooseFile()
{
    const juce::Component::SafePointer<ChannelStrip> safe (this);
    askForSample ([safe] (const juce::File& file)
    {
        juce::String error;
        if (safe != nullptr && file.existsAsFile() && ! safe->processor.loadSampleIntoLayer (safe->channel, file, &error))
            juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "DrumStapler",
                                                    "Cannot read this file:\n" + file.getFullPathName() + "\n\n" + error);
    });
}

//==============================================================================
FilterStrip::FilterStrip (DrumStaplerProcessor& p, int ch)
    : colour (channelColour (ch)),
      unit (std::make_shared<UnitSwitch> (p.apvts, channelId (ch, ids::filterOn))),
      title (unit, channelShortName (ch) + " FILTERS", 15.0f, theme::text, theme::dimText),
      power (p.apvts, channelId (ch, ids::filterOn), channelColour (ch).darker (0.2f)),
      lowRes (p.apvts, channelId (ch, ids::lowRes), "Rez", channelColour (ch), false, theme::dimText),
      highRes (p.apvts, channelId (ch, ids::highRes), "Rez", channelColour (ch), false, theme::dimText),
      slope (p.apvts, channelId (ch, ids::filterSlope), filterSlopeNames())
{
    power.setColour (juce::ToggleButton::tickDisabledColourId, theme::dimText);
    power.setComponentID ("ctl-" + channelId (ch, ids::filterOn));
    power.onStateChange = [this] { title.repaint(); };
    addAndMakeVisible (power);
    addAndMakeVisible (title);
    lowSlider.setComponentID ("ctl-" + channelId (ch, ids::lowCut));
    highSlider.setComponentID ("ctl-" + channelId (ch, ids::highCut));
    lowRes.setComponentID ("ctl-" + channelId (ch, ids::lowRes));
    highRes.setComponentID ("ctl-" + channelId (ch, ids::highRes));
    lowRes.setUnit (unit);
    highRes.setUnit (unit);

    for (auto* s : { &lowSlider, &highSlider })
    {
        s->setSliderStyle (juce::Slider::LinearVertical);
        s->setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
        s->setPopupDisplayEnabled (true, true, nullptr);
        s->getProperties().set (styleProp, "filter");
        s->setUnit (unit);
        s->setSliderSnapsToMousePosition (false);       // a click alone does not change the value
        s->setColour (juce::Slider::thumbColourId, colour);
        addAndMakeVisible (s);
    }
    lowAttachment = std::make_unique<SliderAttachment> (p.apvts, channelId (ch, ids::lowCut), lowSlider);
    highAttachment = std::make_unique<SliderAttachment> (p.apvts, channelId (ch, ids::highCut), highSlider);
    installFormatter (lowSlider, p.apvts, channelId (ch, ids::lowCut));
    installFormatter (highSlider, p.apvts, channelId (ch, ids::highCut));
    lowSlider.tooltipText  = [this] { return "Low cut: " + lowSlider.getTextFromValue (lowSlider.getValue()); };
    highSlider.tooltipText = [this] { return "High cut: " + highSlider.getTextFromValue (highSlider.getValue()); };

    addAndMakeVisible (lowRes);
    addAndMakeVisible (highRes);

    slope.setComponentID ("ctl-" + channelId (ch, ids::filterSlope));
    slope.setTooltip ("Slope of the low cut and the high cut");
    slope.setUnit (unit);
    addAndMakeVisible (slope);
    if (auto* slopeParam = p.apvts.getParameter (channelId (ch, ids::filterSlope)))
    {
        slopeWatcher = std::make_unique<juce::ParameterAttachment> (*slopeParam, [this] (float index)
        {
            const bool resonance = juce::roundToInt (index) == 0;
            lowRes.setAvailable (resonance, "The resonance acts only with 12 dB");
            highRes.setAvailable (resonance, "The resonance acts only with 12 dB");
        });
        slopeWatcher->sendInitialUpdate();
    }
}

void FilterStrip::paint (juce::Graphics& g)
{
    auto r = getLocalBounds().toFloat();
    g.setColour (theme::section);
    g.fillRect (r);
    g.setColour (theme::separator);
    g.drawVerticalLine (getWidth() - 1, 0.0f, r.getBottom());

    g.setColour (theme::dimText);
    g.setFont (uiFont (11.0f, true));
    g.drawText ("LOW", lowSlider.getBounds().withY (lowSlider.getBottom() + 2).withHeight (14), juce::Justification::centred);
    g.drawText ("HI", highSlider.getBounds().withY (highSlider.getBottom() + 2).withHeight (14), juce::Justification::centred);
}

void FilterStrip::resized()
{
    const int w = getWidth();
    const int h = getHeight();
    power.setBounds (13, 7, 24, 24);
    title.setBounds (power.getRight() + 4, 7, title.getIdealWidth(), 24);
    slope.setBounds (w - 13 - 70, 7, 70, 24);
    const int resY = h - 62, sliderH = resY - 18 - 38;
    lowSlider.setBounds (w / 4 - 15, 38, 30, sliderH);
    highSlider.setBounds (3 * w / 4 - 15, 38, 30, sliderH);
    lowRes.setBounds (w / 4 - 30, resY, 60, 58);
    highRes.setBounds (3 * w / 4 - 30, resY, 60, 58);
}

//==============================================================================
//==============================================================================
GlobalPage::GlobalPage (DrumStaplerProcessor& p)
    : chokeButton (p.apvts, ids::choke, "CHOKE", theme::text),
      gateButton (p.apvts, ids::gate, "GATE", theme::text),
      keyTrackButton (p.apvts, ids::keyTrack, "ALL LAYERS", theme::text)
{
    chokeButton.setComponentID ("ctl-" + ids::choke);
    gateButton.setComponentID ("ctl-" + ids::gate);
    gateButton.setTooltip ("Note-off fades all sounding voices out in 50 ms");
    addAndMakeVisible (gateButton);
    keyTrackButton.setComponentID ("ctl-" + ids::keyTrack);
    addAndMakeVisible (chokeButton);
    addAndMakeVisible (keyTrackButton);
    keyTrackButton.setTooltip ("All layers and the synth follow the MIDI note");
    keyTrackButton.onStateChange = [this] { updateKeyTrackButtons(); };

    for (int ch = 0; ch < numChannels; ++ch)
    {
        const auto keyId = channelId (ch, ids::channelKeyTrack);
        auto* b = channelKeyTrackButtons.add (new ParamButton (p.apvts, keyId, channelShortName (ch), channelColour (ch)));
        b->setComponentID ("ctl-" + keyId);
        b->setTooltip ("Key track of " + channelShortName (ch));
        addAndMakeVisible (b);

        const auto velId = ch == synthChannel ? ids::synVelSens : layerId (ch, ids::velSens);
        auto* k = velocityKnobs.add (new Knob (p.apvts, velId, channelShortName (ch), channelColour (ch), true, textColour));
        k->setComponentID ("ctl-" + velId);
        k->setTooltip ("Velocity of " + channelShortName (ch) + ": how much the MIDI velocity changes the level");
        addAndMakeVisible (k);
    }
    updateKeyTrackButtons();

    for (auto* l : { &keyTrackLabel, &rootLabel, &velocityLabel })
    {
        l->setFont (uiFont (10.5f, true));
        l->setColour (juce::Label::textColourId, dimText);
        addAndMakeVisible (l);
    }
    keyTrackLabel.setText ("KEYTRACK", juce::dontSendNotification);
    rootLabel.setText ("ROOT NOTE (PLAY + KEYTRACK)", juce::dontSendNotification);
    velocityLabel.setText ("VELOCITY", juce::dontSendNotification);

    rootSlider.setComponentID ("ctl-" + ids::rootNote);
    rootSlider.setSliderStyle (juce::Slider::IncDecButtons);
    rootSlider.setTextBoxStyle (juce::Slider::TextBoxLeft, false, 44, 22);
    addAndMakeVisible (rootSlider);
    rootAttachment = std::make_unique<SliderAttachment> (p.apvts, ids::rootNote, rootSlider);
    rootSlider.textFromValueFunction = [] (double v) { return juce::MidiMessage::getMidiNoteName ((int) v, true, true, 3); };
    rootSlider.valueFromTextFunction = [this] (const juce::String& text)
    {
        if (ds::isShownText (rootSlider, text))
            return rootSlider.getValue();
        const auto n = ds::parseNoteName (text);
        return n.has_value() ? (double) *n : rootSlider.getValue();
    };
    rootSlider.updateText();
}

void GlobalPage::paint (juce::Graphics& g)
{
    g.fillAll (theme::panel);
    g.setColour (theme::section);
    g.fillRoundedRectangle (getLocalBounds().reduced (10, 8).toFloat(), 6.0f);
}

void GlobalPage::resized()
{
    auto r = getLocalBounds().reduced (24, 20);
    auto left = r.removeFromLeft (190);
    {
        auto top = left.removeFromTop (28);
        chokeButton.setBounds (top.removeFromLeft (84));
        top.removeFromLeft (6);
        gateButton.setBounds (top.removeFromLeft (84));
    }
    left.removeFromTop (12);
    keyTrackLabel.setBounds (left.removeFromTop (16));
    keyTrackButton.setBounds (left.removeFromTop (28).withWidth (110));
    left.removeFromTop (6);
    auto row = left.removeFromTop (28);
    for (auto* b : channelKeyTrackButtons)
    {
        b->setBounds (row.removeFromLeft (42));
        row.removeFromLeft (4);
    }

    auto mid = r.removeFromLeft (170);
    rootLabel.setBounds (mid.removeFromTop (16));
    rootSlider.setBounds (mid.removeFromTop (26).withWidth (110));

    velocityLabel.setBounds (r.removeFromTop (16));
    auto knobs = r.withHeight (juce::jmin (100, r.getHeight()));
    const int w = knobs.getWidth() / velocityKnobs.size();
    for (auto* k : velocityKnobs)
        k->setBounds (knobs.removeFromLeft (w));
}

// The switch for all layers overrides the four switches: they are dimmed but keep their values.
void GlobalPage::updateKeyTrackButtons()
{
    for (auto* b : channelKeyTrackButtons)
        b->setAlpha (keyTrackButton.getToggleState() ? 0.4f : 1.0f);
}

void GearButton::paintButton (juce::Graphics& g, bool highlighted, bool down)
{
    const auto area = getLocalBounds().toFloat().reduced (1.0f);
    g.setColour (theme::control.brighter (down ? 0.25f : highlighted ? 0.15f : 0.0f));
    g.fillRoundedRectangle (area, 4.0f);

    const auto c = area.getCentre();
    const float outer = juce::jmin (area.getWidth(), area.getHeight()) * 0.36f, inner = outer * 0.72f;
    juce::Path gear;
    constexpr int teeth = 8;
    for (int i = 0; i < 2 * teeth; ++i)
    {
        const float a0 = juce::MathConstants<float>::twoPi * (float) i / (2 * teeth);
        const float a1 = juce::MathConstants<float>::twoPi * (float) (i + 1) / (2 * teeth);
        const float radius = i % 2 == 0 ? outer : inner;
        const auto p0 = c.getPointOnCircumference (radius, a0), p1 = c.getPointOnCircumference (radius, a1);
        if (i == 0) gear.startNewSubPath (p0); else gear.lineTo (p0);
        gear.lineTo (p1);
    }
    gear.closeSubPath();
    gear.addEllipse (c.x - outer * 0.35f, c.y - outer * 0.35f, outer * 0.7f, outer * 0.7f);
    gear.setUsingNonZeroWinding (false);
    g.setColour (highlighted ? textColour : dimText);
    g.fillPath (gear);
}

//==============================================================================
ScopeView::ScopeView (DrumStaplerProcessor& p) : processor (p)
{
    setMouseCursor (juce::MouseCursor::PointingHandCursor);
    setTooltip ("Click: play the sound (like PLAY)");
    setTitle ("Scope: click to play the sound");
}

void ScopeView::mouseDown (const juce::MouseEvent& e)
{
    pressed = e.mods.isLeftButtonDown() && ! e.mods.isPopupMenu() && onClick != nullptr;
    if (pressed)
        onClick();
}

void ScopeView::mouseUp (const juce::MouseEvent&)
{
    if (std::exchange (pressed, false) && onRelease != nullptr)
        onRelease();
}

void ScopeView::paint (juce::Graphics& g)
{
    auto r = getLocalBounds().toFloat();
    g.setColour (theme::background);
    g.fillRoundedRectangle (r, 4.0f);
    g.setColour (theme::line);
    g.drawRoundedRectangle (r.reduced (0.5f), 4.0f, 1.0f);

    const auto inner = r.reduced (6.0f);
    const float mid = inner.getCentreY();
    const int n = DrumStaplerProcessor::scopeBins;
    juce::Path upper;
    upper.startNewSubPath (inner.getX(), mid);
    for (int i = 0; i < n; ++i)
    {
        const float level = juce::jmin (1.0f, processor.getScopeBin (i));
        const float x = inner.getX() + inner.getWidth() * (float) i / (float) (n - 1);
        upper.lineTo (x, mid - level * inner.getHeight() * 0.48f);
    }
    upper.lineTo (inner.getRight(), mid);
    juce::Path shape (upper);
    shape.applyTransform (juce::AffineTransform::verticalFlip (mid * 2.0f));
    shape.addPath (upper);

    g.setColour (theme::accent.withAlpha (0.3f));
    g.fillPath (shape);
    g.setColour (theme::accent);
    g.strokePath (shape, juce::PathStrokeType (1.0f));
}

void DragHitBox::paint (juce::Graphics& g)
{
    auto r = getLocalBounds().toFloat().reduced (0.5f);
    g.setColour (dragging ? theme::accent : wellColour);
    g.fillRoundedRectangle (r, 3.0f);
    g.setColour (theme::accent);
    g.drawRoundedRectangle (r, 3.0f, 1.0f);
    g.setColour (dragging ? wellColour : textColour);
    g.setFont (uiFont (11.0f, true));
    g.drawText ("DRAG HIT", getLocalBounds(), juce::Justification::centred);
}

void DragHitBox::mouseDrag (const juce::MouseEvent& e)
{
    if (dragging || attemptedThisGesture || e.getDistanceFromDragStart() < 6)
        return;

    attemptedThisGesture = true;
    dragging = true;
    repaint();

    juce::MemoryBlock state;
    processor.getStateInformation (state);
    const double sr = processor.getSampleRate() > 0.0 ? processor.getSampleRate() : 48000.0;
    bool complete = true;
    const auto hit = DrumStaplerProcessor::renderHitOffline (state, sr, std::nullopt, 110, processor.getTempo(), &processor, &complete);
    if (! complete)
        showIncompleteRender();

    const auto folder = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("DrumStapler");
    folder.createDirectory();
    const auto file = folder.getNonexistentChildFile (juce::File::createLegalFileName (processor.getPresetName()), ".wav");

    const auto finish = [safe = juce::Component::SafePointer<DragHitBox> (this)]
    {
        if (safe != nullptr)
        {
            safe->dragging = false;
            safe->repaint();
        }
    };
    if (! DrumStaplerProcessor::writeWavFile (hit, sr, file)
        || ! juce::DragAndDropContainer::performExternalDragDropOfFiles ({ file.getFullPathName() }, false, this, finish))
        finish();
}

//==============================================================================
juce::String HelpPage::helpText()
{
    const auto dot = juce::String::fromUTF8 ("\xc2\xb7");
    return juce::String()
        + "The places follow Stacker: the mixer at the top, the selected channel in the middle, the time-based editors at the bottom.\n\n"
        + "CHANNELS\nClick a channel name to open it, click again to change between EDIT and FX. Right-click or the menu button opens the channel menu (Load Sample..., Remove Sample).\n\n"
        + "MASTER\nClick MASTER to see the master effects: Drive, EQ and Compressor. Stacker has none of them. After a Stacker import they are off. FX ACTIVE below the preset name shows when they change the sound.\n\n"
        + "SPACE AND RETURNS\nDelay, ducking, room and the impulse response are on the MASTER page for now. In Stacker they are the return channels DL and RV. Each channel has its Delay Send and Room Send on its EDIT page, as in Stacker; Delay Mix and Room Mix are the faders of the returns. DEPTH and RATE in SPACE are the modulation of the delay time (Mod Depth and Mod Rate in Stacker): a sine that runs freely from the start of the plugin. MASTER " + dot + " FX has the filter, EQ and pump of both returns, as in Stacker behind the delay and the impulse. The pump envelopes are in MOD ENV (Delay Pump, Room Pump); they restart with each note.\n\n"
        + "SCATTER AND HUMANIZE\nSCATTER has the fixed start offset of each channel, as in Stacker; with SYNC in beats of the host tempo (Scatter with tempo sync). HUMANIZE is new: variation per hit, added to the fixed offsets. After a Stacker import it is off.\n\n"
        + "AMP AND PITCH: SIMPLE " + dot + " SHAPE " + dot + " OFF\nSIMPLE has a few knobs (attack, hold, decay or the pitch sweep of the synth). SHAPE is the multi-point envelope of Stacker. OFF: a sample plays to its end, or there is no pitch envelope. The synth has no OFF.\n\n"
        + "NOISE " + dot + " SY\nThe own envelope of the synth noise, as in Stacker. Its length is a note value of the host tempo (T = triplet). OFF: the noise uses DECAY, or follows the AMP shape of the synth.\n\n"
        + "MOD ENV\nMod envelopes 1-4, as MOD 1-4 in Stacker: they restart with each note and move filters, Clip Filter and synth like a macro with their running value. The length is a note value of the host tempo; with LOOP an envelope starts again after its length. ASSIGNMENTS lists and edits what they move. A Stacker import brings them along. Delay Pump and Room Pump are the envelopes of the return pumps.\n\n"
        + "ASSIGNMENTS\nWhat the macros and mod envelopes move. Click a row to edit it: source, channel, target, depth, UNI or BI, on or off. ADD creates one, up to 9 as in Stacker. Each channel offers only its own targets; mod envelopes move only filters, Clip Filter and synth.\n\n"
        + "MOVING A CONTROL SWITCHES ITS UNIT ON\nAs in Stacker, the filter, EQ, Clip Filter and the synth switch on when you move one of their controls. Automation and loading do not switch anything on.\n\n"
        + "STACKER IMPORT\nThe line below the preset name shows the import status. Click it to see the notes by channel: not converted, approximated or missing file. Click a note to open its channel. Every import is an approximation, also without notes. The notes are not saved with a project.\n\n"
        + "DIGITIZE\nOn the MOD page, first in the effects of each channel: fewer bits, a lower sample rate (Rate), noise that follows the level, and mix, as in Stacker.\n\n"
        + "GLOBAL LENGTH AND TUNE\nStacker's Global Length and Global Tune have no control here: the import applies them to the envelope lengths and the tune of each channel.\n\n"
        + "NOT THERE YET\nThe waveform editor (end point and loop are knobs on EDIT), scatter blocks with snap, and random values per note.";
}

HelpPage::HelpPage()
{
    title.setText ("Coming from Stacker", juce::dontSendNotification);
    title.setFont (uiFont (18.0f, true));
    title.setColour (juce::Label::textColourId, textColour);
    addAndMakeVisible (title);

    text.setMultiLine (true);
    text.setReadOnly (true);
    text.setCaretVisible (false);
    text.setScrollbarsShown (true);
    text.setFont (uiFont (13.0f));
    text.setColour (juce::TextEditor::backgroundColourId, wellColour);
    text.setColour (juce::TextEditor::textColourId, textColour);
    text.setColour (juce::TextEditor::outlineColourId, juce::Colours::transparentBlack);
    text.setColour (juce::TextEditor::focusedOutlineColourId, juce::Colours::transparentBlack);
    // Headings in bold: a section starts after an empty line, its first line is the heading.
    bool heading = false;
    for (const auto& line : juce::StringArray::fromLines (helpText()))
    {
        text.setFont (uiFont (heading ? 13.5f : 13.0f, heading));
        text.insertTextAtCaret (line + "\n");
        heading = line.isEmpty();
    }
    text.setCaretPosition (0);
    text.setComponentID ("help-text");
    addAndMakeVisible (text);

    closeButton.setComponentID ("help-close");
    closeButton.onClick = [this] { setVisible (false); };
    addAndMakeVisible (closeButton);
    setWantsKeyboardFocus (true);
}

void HelpPage::paint (juce::Graphics& g)
{
    g.fillAll (juce::Colours::black.withAlpha (0.6f));
    const auto panel = getLocalBounds().withSizeKeepingCentre (760, 600).toFloat();
    g.setColour (darkBg);
    g.fillRoundedRectangle (panel, 8.0f);
    g.setColour (theme::line);
    g.drawRoundedRectangle (panel, 8.0f, 1.0f);
}

void HelpPage::resized()
{
    auto panel = getLocalBounds().withSizeKeepingCentre (760, 600).reduced (20, 16);
    auto top = panel.removeFromTop (32);
    closeButton.setBounds (top.removeFromRight (80).reduced (0, 2));
    title.setBounds (top);
    panel.removeFromTop (8);
    text.setBounds (panel);
}

bool HelpPage::keyPressed (const juce::KeyPress& key)
{
    if (key == juce::KeyPress::escapeKey)
    {
        setVisible (false);
        return true;
    }
    return false;
}

void StatusButton::paintButton (juce::Graphics& g, bool highlighted, bool)
{
    const auto area = getLocalBounds().toFloat();
    if (highlighted)
    {
        g.setColour (juce::Colours::white.withAlpha (0.06f));
        g.fillRoundedRectangle (area, 3.0f);
    }
    juce::Path triangle;
    triangle.addTriangle (8.0f, area.getCentreY() - 6.0f, 15.0f, area.getCentreY() + 6.0f, 1.0f, area.getCentreY() + 6.0f);
    g.setColour (theme::accent);
    g.strokePath (triangle, juce::PathStrokeType (1.3f));
    g.setFont (uiFont (11.5f, true));
    g.drawText (getButtonText(), area.withTrimmedLeft (22), juce::Justification::centredLeft);
    g.setColour (theme::accent.withAlpha (highlighted ? 0.9f : 0.5f));
    g.drawHorizontalLine ((int) area.getBottom() - 3, 22.0f, juce::jmin (area.getRight(), 22.0f + juce::GlyphArrangement::getStringWidth (uiFont (11.5f, true), getButtonText())));
}

//==============================================================================
DrumStaplerEditor::DrumStaplerEditor (DrumStaplerProcessor& p)
    : AudioProcessorEditor (&p), processor (p), masterButton (EditorViewState::master, textColour), scopeView (p),
      presetMenuButton (IconButton::Icon::menu, "Preset menu: Save Preset..., Export WAV..."),
      prevPreset (IconButton::Icon::previous, "Previous preset"), nextPreset (IconButton::Icon::next, "Next preset"),
      helpButton (IconButton::Icon::help, "Help: coming from Stacker"), dragHit (p)
{
    setLookAndFeel (&lookAndFeel);

    // All parts live in 'root' at 1200 x 800; resized() scales it as one piece.
    root.setComponentID ("root");
    root.onPaint     = [this] (juce::Graphics& g) { paintContent (g); };
    root.onPaintOver = [this] (juce::Graphics& g) { paintContentOver (g); };
    root.onResize    = [this] { layoutContent(); };
    this->addAndMakeVisible (root);
    logo = juce::Drawable::createFromImageData (BinaryData::logofuerdunkel_svg, (size_t) BinaryData::logofuerdunkel_svgSize);

    for (int ch = 0; ch < numChannels; ++ch)
    {
        root.addAndMakeVisible (strips.add (new ChannelStrip (p, ch)));
        root.addChildComponent (filters.add (new FilterStrip (p, ch)));
        filters[ch]->setComponentID ("filter-" + channelShortName (ch));
        strips[ch]->onSelect = [this, ch] { changeView ([ch] (EditorViewState& v) { v.clickChannel (ch); }); };
    }

    for (int ch = 0; ch < numChannels; ++ch)
    {
        if (ch == synthChannel)
        {
            editPages.add (synthEditPage = new SynthEditPage (p));
        }
        else
        {
            auto* page = new SampleEditPage (p, ch);
            auto* strip = strips[ch];
            page->onMenu     = [strip] { strip->showMenu (strip->createChannelMenu()); };
            page->onPrevious = [strip] { strip->step (-1); };
            page->onNext     = [strip] { strip->step (+1); };
            page->onRandom   = [strip] { strip->randomSample(); };
            editPages.add (page);
            sampleEditPages.add (page);
        }
        fxPages.add (new ChannelFxPage (p, ch));
        modPages.add (new ChannelModPage (p, ch));
        editPages[ch]->setComponentID ("edit-" + channelShortName (ch));
        fxPages[ch]->setComponentID ("fx-" + channelShortName (ch));
        modPages[ch]->setComponentID ("mod-" + channelShortName (ch));
        root.addChildComponent (editPages[ch]);
        root.addChildComponent (fxPages[ch]);
        root.addChildComponent (modPages[ch]);
    }

    masterPage = std::make_unique<MasterPage> (p);
    masterPage->setComponentID ("master-page");
    root.addChildComponent (*masterPage);
    returnsPage = std::make_unique<ReturnsPage> (p);
    returnsPage->setComponentID ("master-returns");
    root.addChildComponent (*returnsPage);

    createNavigation();

    // Right panel
    masterFader.setSliderStyle (juce::Slider::LinearVertical);
    masterFader.setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
    masterFader.setPopupDisplayEnabled (true, true, nullptr);
    masterFader.getProperties().set (styleProp, "fader");
    masterFader.setComponentID ("ctl-" + ids::outGain);
    masterFader.tooltipText = [this] { return "Master level: " + masterFader.getTextFromValue (masterFader.getValue()); };
    root.addAndMakeVisible (masterFader);
    masterAttachment = std::make_unique<ds::ui::SliderAttachment> (p.apvts, ids::outGain, masterFader);
    installFormatter (masterFader, p.apvts, ids::outGain);

    root.addAndMakeVisible (scopeView);

    presetLabel.setJustificationType (juce::Justification::centredLeft);
    presetLabel.setFont (uiFont (13.0f, true));
    presetLabel.setColour (juce::Label::textColourId, textColour);
    presetLabel.setColour (juce::Label::backgroundColourId, wellColour);
    presetLabel.setColour (juce::Label::outlineColourId, theme::line);
    root.addAndMakeVisible (presetLabel);

    for (auto* b : { (juce::Button*) &presetMenuButton, (juce::Button*) &prevPreset, (juce::Button*) &nextPreset,
                     (juce::Button*) &savePresetButton, (juce::Button*) &playButton })
        root.addAndMakeVisible (b);
    presetMenuButton.setComponentID ("preset-menu");
    prevPreset.setComponentID ("preset-previous");
    nextPreset.setComponentID ("preset-next");
    playButton.setColour (juce::TextButton::buttonColourId, theme::accent);
    playButton.setColour (juce::TextButton::textColourOffId, wellColour);
    saveAction   = [this] { savePreset(); };
    exportAction = [this] { exportWav(); };
    showPresetMenu = [this] (juce::PopupMenu menu)
    {
        menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (presetMenuButton));
    };
    presetMenuButton.onClick = [this] { showPresetMenu (createPresetMenu()); };
    prevPreset.onClick       = [this] { stepPreset (-1); };
    nextPreset.onClick       = [this] { stepPreset (+1); };
    savePresetButton.onClick = [this] { saveAction(); };
    // PLAY is a key: the note starts on press and is released with the mouse (a note-off, heard with Gate on).
    // From the keyboard (Space/Return) it plays without a note-off, as before.
    playButton.setTriggeredOnMouseDown (true);
    playButton.onClick       = [this] { processor.triggerAudition (110); };
    playButton.onStateChange = [this]
    {
        const bool down = playButton.isDown();
        if (std::exchange (playButtonDown, down) && ! down)
            processor.releaseAudition();
    };
    scopeView.onClick        = [this] { processor.triggerAudition (110); };     // the same sound as PLAY
    scopeView.onRelease      = [this] { processor.releaseAudition(); };
    scopeView.setComponentID ("scope");
    masterPage->onExport     = [this] { exportAction(); };
    root.addAndMakeVisible (dragHit);

    fxActiveButton.setComponentID ("master-fx-active");
    fxActiveButton.setTooltip ("Drive, EQ or Compressor of the master change the sound. Click: open MASTER");
    fxActiveButton.setColour (juce::TextButton::buttonColourId, theme::accent);
    fxActiveButton.setColour (juce::TextButton::textColourOffId, wellColour);
    fxActiveButton.onClick = [this] { changeView ([] (EditorViewState& v) { v.clickChannel (EditorViewState::master); }); };
    root.addChildComponent (fxActiveButton);

    gearButton.setComponentID ("gear");
    gearButton.setTooltip ("Folders: sample library and Stacker installation");
    gearButton.setTitle ("Settings");
    showGearMenu = [this] (juce::PopupMenu menu)
    {
        menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (gearButton));
    };
    showMessage = [] (const juce::String& text)
    {
        juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "DrumStapler", text);
    };
    gearButton.onClick = [this] { showGearMenu (createGearMenu()); };
    root.addAndMakeVisible (gearButton);

    importStatus.setComponentID ("import-status");
    showImportMenu = [this] (juce::PopupMenu menu)
    {
        menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (importStatus));
    };
    importStatus.onClick = [this] { showImportMenu (createImportMenu()); };
    root.addChildComponent (importStatus);

    helpButton.setComponentID ("help-button");
    helpButton.onClick = [this]
    {
        helpPage.setVisible (true);
        helpPage.toFront (true);
    };
    root.addAndMakeVisible (helpButton);
    helpPage.setComponentID ("help-page");
    root.addChildComponent (helpPage);

    createPresetPanel();

    processor.addChangeListener (this);
    refreshAll();
    showFocusOutlines (root);
    root.setBounds (0, 0, baseWidth, baseHeight);       // lays out all parts

    // Proportional size from 75 to 200 %. The size stays in memory (view state), not in the project.
    // Read it first: setResizeLimits() resizes the still empty editor to the minimum.
    const float wantedScale = processor.getEditorViewState().scale;
    setResizable (true, true);
    setResizeLimits (juce::roundToInt (baseWidth * minScale), juce::roundToInt (baseHeight * minScale),
                     juce::roundToInt (baseWidth * maxScale), juce::roundToInt (baseHeight * maxScale));
    if (auto* c = getConstrainer())
        c->setFixedAspectRatio ((double) baseWidth / (double) baseHeight);
    setScale (wantedScale);
    applyView();
    startTimerHz (30);
}

void DrumStaplerEditor::paint (juce::Graphics& g)
{
    g.fillAll (darkBg);
}

void DrumStaplerEditor::resized()
{
    const float scale = (float) getWidth() / (float) baseWidth;
    root.setTransform (juce::AffineTransform::scale (scale));
    processor.getEditorViewState().scale = scale;
}

void DrumStaplerEditor::setScale (float scale)
{
    scale = juce::jlimit (minScale, maxScale, scale);
    processor.getEditorViewState().scale = scale;
    setSize (juce::roundToInt (baseWidth * scale), juce::roundToInt (baseHeight * scale));
}

// Every part that takes the keyboard focus shows a visible outline when it has it.
void DrumStaplerEditor::showFocusOutlines (juce::Component& c)
{
    if (c.getWantsKeyboardFocus())
        c.setHasFocusOutline (true);
    for (auto* child : c.getChildren())
        showFocusOutlines (*child);
}

DrumStaplerEditor::~DrumStaplerEditor()
{
    stopTimer();
    presetTree.removeListener (this);
    processor.removeChangeListener (this);
    directoryThread.stopThread (2000);
    setLookAndFeel (nullptr);
}

void DrumStaplerEditor::paintContent (juce::Graphics& g)
{
    g.fillAll (darkBg);

    // Right panel background
    const juce::Rectangle<float> right ((float) leftWidth, 0.0f, (float) (root.getWidth() - leftWidth), (float) mixerHeight);
    g.setColour (stripColour);
    g.fillRect (right);

    // Master meters beside the fader
    const auto f = masterFader.getBounds().toFloat();
    const auto well = f.expanded (16.0f, 8.0f);
    g.setColour (wellColour);
    g.fillRoundedRectangle (well, 3.0f);
    drawMeterBar (g, { well.getX() + 3.0f, f.getY(), 5.0f, f.getHeight() }, masterLevel[0], theme::meter);
    drawMeterBar (g, { well.getRight() - 8.0f, f.getY(), 5.0f, f.getHeight() }, masterLevel[1], theme::meter);

    // Logo "Klammer-D" (ui-konzept/logo/final): 28 px high, aspect ratio of the SVG, free space around it
    if (logo != nullptr)
        logo->drawWithin (g, logoArea.toFloat(), juce::RectanglePlacement::centred, 1.0f);

    // Line in the colour of the selected channel
    const auto& view = processor.getEditorViewState();
    g.setColour (view.isGlobal() || view.isMaster() ? textColour : channelColour (view.selected));
    g.fillRect (0, mixerHeight, root.getWidth(), 3);
    if (view.isMaster())
        g.fillRect (leftWidth, 0, root.getWidth() - leftWidth, 4);

    // Lower right panel and the bar of the tabs
    g.setColour (theme::panel);
    g.fillRect (leftWidth, lowerY, root.getWidth() - leftWidth, root.getHeight() - lowerY);
    g.fillRect (0, lowerY, root.getWidth(), tabBarHeight);
}

void DrumStaplerEditor::paintContentOver (juce::Graphics& g)
{
    if (helpPage.isVisible())
        return;                 // the help page covers the window
    g.setColour (theme::separator);
    g.drawVerticalLine (leftWidth, 0.0f, (float) mixerHeight);
    g.drawVerticalLine (leftWidth, (float) lowerY, (float) root.getHeight());
    g.drawHorizontalLine (lowerY, 0.0f, (float) root.getWidth());
}

void DrumStaplerEditor::layoutContent()
{
    for (int ch = 0; ch < numChannels; ++ch)
    {
        const int x = ch * leftWidth / numChannels;
        strips[ch]->setBounds (x, 0, (ch + 1) * leftWidth / numChannels - x, mixerHeight);
    }

    // Master
    const int mx = leftWidth;
    masterFader.setBounds (mx + 34, 18, 28, 128);
    masterButton.setBounds (mx + 8, 164, 84, 26);
    scopeView.setBounds (mx + 104, 12, root.getWidth() - mx - 114, 84);
    logoArea = { mx + 104, 106, root.getWidth() - mx - 114, 28 };
    playButton.setBounds (mx + 104, 164, 96, 26);
    dragHit.setBounds (mx + 208, 164, 112, 26);
    presetMenuButton.setBounds (mx + 8, 202, 24, 24);
    prevPreset.setBounds (mx + 36, 202, 24, 24);
    nextPreset.setBounds (mx + 64, 202, 24, 24);
    gearButton.setBounds (root.getWidth() - 10 - 24, 202, 24, 24);
    helpButton.setBounds (root.getWidth() - 10 - 24 - 28, 202, 24, 24);
    presetLabel.setBounds (mx + 92, 202, helpButton.getX() - 4 - (mx + 92), 24);
    importStatus.setBounds (mx + 8, 232, root.getWidth() - mx - 18 - 86, 24);
    fxActiveButton.setBounds (root.getWidth() - 10 - 80, 232, 80, 24);
    helpPage.setBounds (root.getLocalBounds());

    // Middle
    heading.setBounds (8, mixerHeight + 3, root.getWidth() - 16, headingHeight);
    middleArea = { 0, mixerHeight + 3 + headingHeight, root.getWidth(), lowerY - mixerHeight - 3 - headingHeight };

    // Lower area
    auto bar = juce::Rectangle<int> (0, lowerY, leftWidth, tabBarHeight).reduced (0, 2);
    const int pageWidth = 80;                // EDIT, FX, MOD
    const int pagesWidth = pageWidth * pageButtons.size();
    const int tabWidth = juce::jmin (140, (bar.getWidth() - pagesWidth - 8) / juce::jmax (1, tabButtons.size()));
    for (auto* b : tabButtons)
        b->setBounds (bar.removeFromLeft (tabWidth).reduced (1, 0));
    bar.removeFromLeft (bar.getWidth() - pagesWidth);
    for (auto* b : pageButtons)
        b->setBounds (bar.removeFromLeft (pageWidth).reduced (1, 0));
    juce::Rectangle<int> content (0, lowerY + tabBarHeight, leftWidth, root.getHeight() - lowerY - tabBarHeight);
    macroPanel->setBounds (content.removeFromRight (macroWidth));
    for (auto* c : { (juce::Component*) scatterPage.get(), (juce::Component*) globalPage.get(), (juce::Component*) envelopePage.get() })
        c->setBounds (content);

    auto rightBar = juce::Rectangle<int> (mx, lowerY, root.getWidth() - mx, tabBarHeight).reduced (0, 2);
    const int rightTabWidth = rightBar.getWidth() / rightButtons.size();
    for (auto* b : rightButtons)
        b->setBounds (rightBar.removeFromLeft (rightTabWidth).reduced (1, 0));
    auto panel = juce::Rectangle<int> (mx, lowerY + tabBarHeight, root.getWidth() - mx, root.getHeight() - lowerY - tabBarHeight);
    assignmentList->setBounds (panel);
    panel.reduce (8, 6);
    auto presetRow = panel.removeFromTop (24);
    savePresetButton.setBounds (presetRow.removeFromRight (64));
    presetSource.setBounds (presetRow.removeFromLeft (150));
    panel.removeFromTop (6);
    presetContentBounds = panel;
    factoryPresetButton.setBounds (panel.withHeight (24));
    panel.removeFromTop (8);
    stackerFolderButton.setBounds (panel.removeFromTop (28).withWidth (200));
    panel.removeFromTop (8);
    stackerFolderHint.setBounds (panel);

    applyView();
}

//==============================================================================
void DrumStaplerEditor::createNavigation()
{
    using View = EditorViewState;

    heading.setComponentID ("heading");
    heading.setFont (uiFont (13.0f, true));
    root.addAndMakeVisible (heading);

    masterButton.onClick = [this] { changeView ([] (View& v) { v.clickChannel (View::master); }); };
    masterButton.setTooltip ("Click: open the master effects");
    root.addAndMakeVisible (masterButton);

    auto addButton = [this] (juce::OwnedArray<juce::TextButton>& list, const juce::String& id, const juce::String& text,
                             std::function<void (View&)> change)
    {
        auto* b = list.add (new juce::TextButton (text));
        b->setComponentID (id);
        b->setColour (juce::TextButton::textColourOnId, wellColour);
        b->setColour (juce::TextButton::buttonOnColourId, textColour);
        b->onClick = [this, change] { changeView (change); };
        root.addAndMakeVisible (b);
    };
    addButton (tabButtons, "tab-scatter", "SCATTER", [] (View& v) { v.clickTab (View::Tab::scatter); });
    addButton (tabButtons, "tab-global",  "GLOBAL",  [] (View& v) { v.clickTab (View::Tab::global); });
    addButton (tabButtons, "tab-amp",     "AMP",     [] (View& v) { v.clickTab (View::Tab::amp); });
    addButton (tabButtons, "tab-pitch",   "PITCH",   [] (View& v) { v.clickTab (View::Tab::pitch); });
    addButton (tabButtons, "tab-noise",   "NOISE",   [] (View& v) { v.clickTab (View::Tab::noise); });
    addButton (tabButtons, "tab-modenv",  "MOD ENV", [] (View& v) { v.clickTab (View::Tab::modEnv); });
    addButton (pageButtons, "page-edit",  "EDIT",    [] (View& v) { v.clickPage (View::Page::edit); });
    addButton (pageButtons, "page-fx",    "FX",      [] (View& v) { v.clickPage (View::Page::fx); });
    addButton (pageButtons, "page-mod",   "MOD",     [] (View& v) { v.clickPage (View::Page::mod); });
    addButton (rightButtons, "right-assignments", "ASSIGNMENTS", [] (View& v) { v.right = View::RightPanel::assignments; });
    addButton (rightButtons, "right-presets",     "PRESETS",     [] (View& v) { v.right = View::RightPanel::presets; });

    scatterPage = std::make_unique<ScatterPage> (processor);
    scatterPage->setComponentID ("lower-scatter");
    globalPage = std::make_unique<GlobalPage> (processor);
    globalPage->setComponentID ("lower-global");
    envelopePage = std::make_unique<EnvelopePage> (processor);
    envelopePage->setComponentID ("lower-envelope");
    envelopePage->onModEnvelopeChosen = [this] (int k) { changeView ([k] (View& v) { v.modEnvelope = juce::jlimit (0, numEnvelopePageSlots - 1, k); }); };
    returnsPage->onEditPump = [this] (int r)
    {
        changeView ([r] (View& v)
        {
            v.clickTab (View::Tab::modEnv);
            v.modEnvelope = numModEnvelopes + juce::jlimit (0, numReturns - 1, r);
        });
    };
    macroPanel = std::make_unique<MacroPanel> (processor);
    macroPanel->setComponentID ("macros");
    assignmentList = std::make_unique<AssignmentList> (processor);
    assignmentList->setComponentID ("right-assignment-list");
    presetTree.setComponentID ("right-preset-tree");
    root.addChildComponent (*scatterPage);
    root.addChildComponent (*globalPage);
    root.addChildComponent (*envelopePage);
    root.addAndMakeVisible (*macroPanel);
    root.addChildComponent (*assignmentList);
}

void DrumStaplerEditor::changeView (const std::function<void (EditorViewState&)>& change)
{
    change (processor.getEditorViewState());
    applyView();
}

void DrumStaplerEditor::applyView()
{
    using View = EditorViewState;
    const auto& view = processor.getEditorViewState();
    const bool isPitch = view.tab == View::Tab::pitch;

    for (int ch = 0; ch < numChannels; ++ch)
        strips[ch]->setSelected (view.isSelected (ch));
    masterButton.setSelected (view.isMaster());

    // Tabs, EDIT and FX
    const juce::String soundOnly ("Only for S1-S3 and SY. Click a channel name to go back.");
    const auto dot = juce::String::fromUTF8 (" \xc2\xb7 ");
    const juce::StringArray tabNames { "SCATTER", "GLOBAL", "AMP" + dot + channelShortName (view.lastSound),
                                       "PITCH" + dot + channelShortName (view.lastSound), "NOISE" + dot + "SY",
                                       "MOD ENV" + dot + (view.modEnvelope < numModEnvelopes ? juce::String (view.modEnvelope + 1)
                                                                 : view.modEnvelope == numModEnvelopes ? juce::String ("DL PUMP") : juce::String ("RM PUMP")) };
    for (int i = 0; i < tabButtons.size(); ++i)
    {
        auto* b = tabButtons[i];
        const bool envelope = i == (int) View::Tab::amp || i == (int) View::Tab::pitch || i == (int) View::Tab::noise;
        b->setButtonText (tabNames[i]);
        b->setColour (juce::TextButton::buttonOnColourId, envelope ? channelColour (view.lastSound) : textColour);
        b->setToggleState (i == (int) view.tab, juce::dontSendNotification);
        b->setEnabled (view.isTabEnabled ((View::Tab) i));
        b->setTooltip (b->isEnabled() ? juce::String() : i == (int) View::Tab::noise ? juce::String ("Only for SY: the own envelope of the noise.") : soundOnly);
    }
    for (int i = 0; i < pageButtons.size(); ++i)
    {
        auto* b = pageButtons[i];
        b->setToggleState (view.isPageActive ((View::Page) i), juce::dontSendNotification);
        b->setEnabled (view.isPageEnabled ((View::Page) i));
        b->setTooltip (b->isEnabled() ? juce::String()
                       : view.isGlobal() ? juce::String ("GLOBAL shows the filters of all channels. Click a channel name to go back.")
                                         : soundOnly);
    }
    for (int i = 0; i < rightButtons.size(); ++i)
        rightButtons[i]->setToggleState (i == (int) view.right, juce::dontSendNotification);

    // Content of the lower area and the right panel
    scatterPage->setVisible (view.tab == View::Tab::scatter);
    globalPage->setVisible (view.isGlobal());
    envelopePage->setVisible (view.isEnvelopeTab());
    if (envelopePage->isVisible())
        envelopePage->select (view.lastSound, isPitch, view.tab == View::Tab::noise,
                              view.tab == View::Tab::modEnv ? view.modEnvelope : -1);
    assignmentList->setVisible (view.right == View::RightPanel::assignments);
    updatePresetPanel();

    // Middle: GLOBAL has the filters of all channels. A sound channel has its filter next to EDIT and FX.
    for (int ch = 0; ch < numChannels; ++ch)
    {
        const bool visible = view.isGlobal() || view.isSelected (ch);
        filters[ch]->setVisible (visible);
        if (view.isGlobal())
        {
            const int x = ch * middleArea.getWidth() / numChannels;
            filters[ch]->setBounds (x, middleArea.getY(), (ch + 1) * middleArea.getWidth() / numChannels - x, middleArea.getHeight());
        }
        else if (visible)
        {
            filters[ch]->setBounds (middleArea.withLeft (middleArea.getRight() - filterWidth));
        }
    }
    for (int ch = 0; ch < numChannels; ++ch)
    {
        const bool shown = view.isSelected (ch);
        editPages[ch]->setVisible (shown && view.page == View::Page::edit);
        fxPages[ch]->setVisible (shown && view.page == View::Page::fx);
        modPages[ch]->setVisible (shown && view.page == View::Page::mod);
        editPages[ch]->setBounds (middleArea.withTrimmedRight (filterWidth));
        fxPages[ch]->setBounds (middleArea.withTrimmedRight (filterWidth));
        modPages[ch]->setBounds (middleArea.withTrimmedRight (filterWidth));
    }
    masterPage->setVisible (view.isMaster() && view.masterPage != View::Page::fx);
    masterPage->setBounds (middleArea);
    returnsPage->setVisible (view.isMaster() && view.masterPage == View::Page::fx);
    returnsPage->setBounds (middleArea);

    updateHeading();
    root.repaint();
}

void DrumStaplerEditor::updateHeading()
{
    const auto& view = processor.getEditorViewState();
    const auto dot = juce::String::fromUTF8 (" \xc2\xb7 ");
    juce::String text;
    auto colour = textColour;
    if (view.isGlobal())
        text = "GLOBAL" + dot + "FILTERS OF ALL CHANNELS";
    else if (view.isMaster())
        text = "MASTER" + dot + (view.masterPage == EditorViewState::Page::fx ? "RETURNS" : "MASTER FX");
    else
    {
        juce::String name ("DRUM SYNTH");
        if (view.selected != synthChannel)
        {
            const auto data = processor.getLayerSample (view.selected);
            name = data != nullptr ? data->displayName().toUpperCase() : juce::String ("NO SAMPLE");
        }
        text = channelShortName (view.selected) + dot + name + dot + (view.page == EditorViewState::Page::fx ? "FX" : view.page == EditorViewState::Page::mod ? "MOD" : "EDIT");
        colour = channelColour (view.selected);
    }
    heading.setText (text, juce::dontSendNotification);
    heading.setColour (juce::Label::textColourId, colour);
}

void DrumStaplerEditor::changeListenerCallback (juce::ChangeBroadcaster*) { refreshAll(); }

void DrumStaplerEditor::refreshAll()
{
    for (auto* s : strips)
        s->refresh();
    for (auto* page : sampleEditPages)
        page->refresh();
    synthEditPage->refresh();
    envelopePage->refresh();
    macroPanel->refresh();
    assignmentList->refresh();
    updatePresetPanel();
    masterPage->refresh();
    updateFxActive();
    updateHeading();
    presetLabel.setText (processor.getPresetName().toUpperCase(), juce::dontSendNotification);

    updateImportStatus();
}

// Never "exact", "1:1" or "no known differences": every import is an approximation.
void DrumStaplerEditor::updateImportStatus()
{
    const bool show = processor.hasImportStatus();
    const auto notes = processor.getLastImportNoteRecords();
    const auto dot = juce::String::fromUTF8 (" \xc2\xb7 ");
    const juce::String text = notes.empty() ? "Stacker import" + dot + "approximate"
                                            : "Stacker import" + dot + juce::String ((int) notes.size()) + (notes.size() == 1 ? " note" : " notes");
    importStatus.setButtonText (text);
    importStatus.setTitle (text);
    importStatus.setTooltip (notes.empty() ? juce::String ("The import is an approximation. Compare it with Stacker by ear.")
                                           : "Click: show the notes");
    importStatus.setVisible (show);
}

namespace
{
    // Symbol of a note: not converted (crossed circle), approximated (wave), missing file (triangle with !)
    std::unique_ptr<juce::Drawable> noteIcon (ds::ImportNote::Kind kind)
    {
        juce::Path p;
        juce::Colour colour;
        switch (kind)
        {
            case ds::ImportNote::Kind::notConverted:
                p.addEllipse (1.0f, 1.0f, 12.0f, 12.0f);
                p.addLineSegment ({ 3.0f, 11.0f, 11.0f, 3.0f }, 1.6f);
                colour = theme::dimText;
                break;
            case ds::ImportNote::Kind::approximated:
                p.startNewSubPath (1.0f, 6.0f);
                p.quadraticTo (4.0f, 2.0f, 7.0f, 6.0f);
                p.quadraticTo (10.0f, 10.0f, 13.0f, 6.0f);
                p.startNewSubPath (1.0f, 10.0f);
                p.quadraticTo (4.0f, 6.0f, 7.0f, 10.0f);
                p.quadraticTo (10.0f, 14.0f, 13.0f, 10.0f);
                colour = theme::accent;
                break;
            case ds::ImportNote::Kind::missingFile:
            default:
                p.addTriangle (7.0f, 1.0f, 13.0f, 13.0f, 1.0f, 13.0f);
                p.addLineSegment ({ 7.0f, 5.0f, 7.0f, 9.5f }, 1.6f);
                p.addEllipse (6.2f, 10.6f, 1.6f, 1.6f);
                colour = theme::warning;
                break;
        }
        auto d = std::make_unique<juce::DrawablePath>();
        d->setPath (p);
        const bool filled = kind == ds::ImportNote::Kind::missingFile;
        d->setFill (filled ? juce::FillType (colour) : juce::FillType (juce::Colours::transparentBlack));
        d->setStrokeFill (colour);
        d->setStrokeType (juce::PathStrokeType (filled ? 0.0f : 1.5f));
        return d;
    }

    juce::String kindName (ds::ImportNote::Kind kind)
    {
        switch (kind)
        {
            case ds::ImportNote::Kind::notConverted: return "Not converted";
            case ds::ImportNote::Kind::approximated: return "Approximated";
            case ds::ImportNote::Kind::missingFile:  return "Missing file";
        }
        return {};
    }
}

// Sorted by channel: S1, S2, S3, SY, delay, impulse, general. A click on a note of S1 to SY opens the
// channel; a note of the delay or the impulse opens MASTER (SPACE).
juce::PopupMenu DrumStaplerEditor::createImportMenu()
{
    const auto notes = processor.getLastImportNoteRecords();
    const auto dot = juce::String::fromUTF8 (" \xc2\xb7 ");
    juce::PopupMenu menu;
    const juce::Component::SafePointer<DrumStaplerEditor> safe (this);
    for (const int group : { 0, 1, 2, 3, ds::ImportNote::delay, ds::ImportNote::impulse, ds::ImportNote::general })
    {
        bool header = false;
        for (const auto& note : notes)
        {
            if (note.channel != group)
                continue;
            if (! header)
                menu.addSectionHeader (group >= 0 && group < numChannels ? channelShortName (group)
                                       : group == ds::ImportNote::delay   ? "Delay" + dot + "MASTER, SPACE"
                                       : group == ds::ImportNote::impulse ? "Impulse" + dot + "MASTER, SPACE"
                                                                           : juce::String ("General"));
            header = true;
            juce::PopupMenu::Item item (kindName (note.kind) + ": " + note.text);
            item.image = noteIcon (note.kind);
            if (group >= 0 && group < numChannels)
                item.action = [safe, group] { if (safe != nullptr) safe->changeView ([group] (EditorViewState& v) { v.openChannel (group); }); };
            else if (group == ds::ImportNote::delay || group == ds::ImportNote::impulse)
                item.action = [safe] { if (safe != nullptr) safe->changeView ([] (EditorViewState& v) { v.clickChannel (EditorViewState::master); }); };
            menu.addItem (std::move (item));
        }
    }
    if (notes.empty())
        menu.addItem ("No notes. The import is still an approximation.", false, false, nullptr);
    return menu;
}

juce::PopupMenu DrumStaplerEditor::createPresetMenu()
{
    juce::PopupMenu menu;
    const juce::Component::SafePointer<DrumStaplerEditor> safe (this);
    menu.addItem ("Save Preset...", [safe] { if (safe != nullptr) safe->saveAction(); });
    menu.addItem ("Export WAV...", [safe] { if (safe != nullptr) safe->exportAction(); });
    menu.addSeparator();
    menu.addItem ("Show Preset List", [safe]
    {
        if (safe != nullptr)
            safe->changeView ([] (EditorViewState& v) { v.right = EditorViewState::RightPanel::presets; });
    });
    return menu;
}

void DrumStaplerEditor::createPresetPanel()
{
    presetSource.setComponentID ("right-preset-source");
    presetSource.addItem ("DrumStapler", 1);
    presetSource.addItem ("Stacker", 2);
    presetSource.setSelectedId (1, juce::dontSendNotification);
    presetSource.setTooltip ("Show DrumStapler presets or the presets of your Stacker installation");
    presetSource.onChange = [this]
    {
        rejectedFolder = juce::File();
        updatePresetPanel();
    };
    root.addChildComponent (presetSource);

    factoryPresetButton.setComponentID ("right-factory-presets");
    factoryPresetButton.onClick = [this]
    {
        juce::PopupMenu menu;
        const juce::Component::SafePointer<DrumStaplerEditor> safe (this);
        for (const auto& name : DrumStaplerProcessor::getFactoryPresetNames())
            menu.addItem (name, [safe, name] { if (safe != nullptr) safe->processor.loadFactoryPreset (name); });
        menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (factoryPresetButton).withDeletionCheck (*this));
    };
    root.addChildComponent (factoryPresetButton);

    askForFolder = [this] (const juce::String& title, const juce::File& start, FolderCallback callback)
    {
        chooser = std::make_unique<juce::FileChooser> (title, start);
        chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
                              [callback] (const juce::FileChooser& fc) { callback (fc.getResult()); });
    };
    stackerFolderButton.setComponentID ("right-stacker-folder");
    stackerFolderButton.onClick = [this] { chooseStackerFolder (false); };
    root.addChildComponent (stackerFolderButton);

    stackerFolderHint.setComponentID ("right-stacker-hint");
    stackerFolderHint.setFont (uiFont (11.5f));
    stackerFolderHint.setColour (juce::Label::textColourId, dimText);
    stackerFolderHint.setJustificationType (juce::Justification::topLeft);
    stackerFolderHint.setMinimumHorizontalScale (1.0f);
    root.addChildComponent (stackerFolderHint);

    directoryThread.startThread (juce::Thread::Priority::low);
    presetTree.setColour (juce::FileTreeComponent::backgroundColourId, theme::background);
    presetTree.setColour (juce::FileTreeComponent::linesColourId, theme::line);
    presetTree.setColour (juce::FileTreeComponent::highlightColourId, theme::accent);
    presetTree.setColour (juce::DirectoryContentsDisplayComponent::highlightedTextColourId, theme::darkText);
    presetTree.setColour (juce::FileTreeComponent::textColourId, textColour);
    presetTree.setColour (juce::TreeView::oddItemsColourId, theme::panel);
    presetTree.setColour (juce::TreeView::evenItemsColourId, theme::background);
    presetTree.setItemHeight (24);
    presetTree.addListener (this);
    root.addChildComponent (presetTree);
}

bool DrumStaplerEditor::showsStackerPresets() const { return presetSource.getSelectedId() == 2; }

juce::File DrumStaplerEditor::currentPresetRoot() const
{
    if (! showsStackerPresets())
        return userPresetFolder();

    const auto folder = processor.getStackerFolder();
    const auto presets = folder.getChildFile ("Presets");
    return folder.isDirectory() && presets.isDirectory() ? presets : juce::File();
}

void DrumStaplerEditor::updatePresetPanel()
{
    const bool shown = processor.getEditorViewState().right == EditorViewState::RightPanel::presets;
    const auto presetRoot = currentPresetRoot();
    const bool hasRoot = presetRoot != juce::File();
    if (hasRoot)
        presetList.setDirectory (presetRoot, true, true);

    presetSource.setVisible (shown);
    savePresetButton.setVisible (shown);
    factoryPresetButton.setVisible (shown && ! showsStackerPresets());
    presetTree.setBounds (showsStackerPresets() ? presetContentBounds : presetContentBounds.withTrimmedTop (30));
    presetTree.setVisible (shown && hasRoot);
    stackerFolderButton.setVisible (shown && ! hasRoot);
    stackerFolderHint.setVisible (shown && ! hasRoot);
    if (! hasRoot)
    {
        const auto folder = processor.getStackerFolder();
        const juce::String expected ("Choose the folder of your Stacker installation. It contains AudioFiles and Presets.");
        const auto problem = rejectedFolder != juce::File() ? rejectedFolder : folder;
        stackerFolderHint.setText (problem == juce::File() ? expected
                                       : "No Presets folder in " + problem.getFullPathName() + "\n\n" + expected,
                                   juce::dontSendNotification);
    }
}

void DrumStaplerEditor::chooseStackerFolder (bool fromMenu)
{
    const auto current = processor.getStackerFolder();
    askForFolder ("Choose the Stacker folder (contains AudioFiles and Presets)",
                  current.isDirectory() ? current : juce::File::getSpecialLocation (juce::File::commonApplicationDataDirectory),
                  [this, fromMenu] (const juce::File& folder) { useStackerFolder (folder, fromMenu); });
}

// A folder without presets is not saved: it must not replace a folder that is only not available now,
// for example on another drive. The preset area names the folder; the gear menu shows a message.
void DrumStaplerEditor::useStackerFolder (const juce::File& folder, bool fromMenu)
{
    if (folder == juce::File())
        return;                                 // cancelled

    const bool hasPresets = folder.getChildFile ("Presets").isDirectory();
    rejectedFolder = hasPresets ? juce::File() : folder;
    if (hasPresets)
        processor.setStackerFolder (folder);
    else if (fromMenu)
        showMessage ("No Presets folder in " + folder.getFullPathName()
                     + ". The Stacker folder is not changed. Choose the folder that contains AudioFiles and Presets.");
    updatePresetPanel();
}

juce::PopupMenu DrumStaplerEditor::createGearMenu()
{
    const auto lib = processor.getLibraryFolder();
    const auto sk = processor.getStackerFolder();
    juce::PopupMenu menu;
    const juce::Component::SafePointer<DrumStaplerEditor> safe (this);
    menu.addSectionHeader ("Sample library");
    menu.addItem (lib.isDirectory() ? lib.getFullPathName() : juce::String ("No folder set"), false, false, nullptr);
    menu.addItem ("Choose Sample Library...", [safe]
    {
        if (safe == nullptr)
            return;
        safe->askForFolder ("Choose the sample library folder", safe->processor.getLibraryFolder(), [safe] (const juce::File& folder)
        {
            if (safe != nullptr && folder.isDirectory())
                safe->processor.setLibraryFolder (folder);
        });
    });
    menu.addSectionHeader ("Stacker installation");
    menu.addItem (sk.isDirectory() ? sk.getFullPathName() : juce::String ("No folder set"), false, false, nullptr);
    menu.addItem ("Choose Stacker Folder...", [safe]
    {
        if (safe != nullptr)
            safe->chooseStackerFolder (true);
    });
    menu.addSectionHeader ("Window size");
    for (const int percent : { 75, 100, 125, 150, 200 })
        menu.addItem (juce::String (percent) + " %", true, std::abs (getWidth() - baseWidth * percent / 100) <= 1, [safe, percent]
        {
            if (safe != nullptr)
                safe->setScale ((float) percent / 100.0f);
        });
    return menu;
}

void DrumStaplerEditor::updateFxActive()
{
    const bool active = ds::masterFxChangesSound (processor.readMasterFxSettings());
    if (fxActiveButton.isVisible() != active)
        fxActiveButton.setVisible (active);
}

void DrumStaplerEditor::timerCallback()
{
    constexpr float decay = 0.82f;
    for (int ch = 0; ch < numChannels; ++ch)
    {
        channelLevels[(size_t) ch] = juce::jmax (processor.takeChannelPeak (ch), channelLevels[(size_t) ch] * decay);
        strips[ch]->setMeterLevel (channelLevels[(size_t) ch]);
    }
    for (int side = 0; side < 2; ++side)
        masterLevel[side] = juce::jmax (processor.takeOutputPeak (side), masterLevel[side] * decay);

    root.repaint (masterFader.getBounds().expanded (18, 10));
    scopeView.repaint();
    updateFxActive();       // automation of the master effects does not send a change message
}

void DrumStaplerEditor::fileDoubleClicked (const juce::File& file)
{
    if (file.existsAsFile() && ! processor.loadPresetFile (file))
        showMessage ("Cannot read the preset " + file.getFileName() + ".");
}

void DrumStaplerEditor::stepPreset (int direction)
{
    const auto presetRoot = currentPresetRoot();
    if (presetRoot == juce::File())
        return;

    juce::Array<juce::File> presets;
    for (const auto& entry : juce::RangedDirectoryIterator (presetRoot, true, "*.dspreset;*.sk"))
        presets.add (entry.getFile());
    const auto factory = showsStackerPresets() ? juce::StringArray() : DrumStaplerProcessor::getFactoryPresetNames();
    const int count = factory.size() + presets.size();
    if (count == 0)
        return;

    struct ByPath
    {
        static int compareElements (const juce::File& a, const juce::File& b)
        {
            return a.getFullPathName().compareNatural (b.getFullPathName());
        }
    } sorter;
    presets.sort (sorter);

    const auto selection = processor.getPresetSelection();
    int index = -1;
    if (selection.factory)
    {
        index = factory.indexOf (selection.name);
    }
    else if (juce::File::isAbsolutePath (selection.filePath))
    {
        if (const int fileIndex = presets.indexOf (juce::File (selection.filePath)); fileIndex >= 0)
            index = factory.size() + fileIndex;
    }
    else if (selection.filePath.isEmpty())
    {
        // Older projects only store the name. Use it when it identifies a single entry.
        index = factory.indexOf (selection.name);
        for (int i = 0; i < presets.size(); ++i)
        {
            if (presets[i].getFileNameWithoutExtension() != selection.name)
                continue;
            if (index >= 0)
            {
                index = -1;
                break;
            }
            index = factory.size() + i;
        }
    }

    const int currentIndex = index;
    for (int attempts = 0; attempts < count; ++attempts)
    {
        index = index < 0 ? (direction < 0 ? count - 1 : 0) : (index + direction + count) % count;
        if (index == currentIndex)
            return; // keep the current edits when the other entries could not be loaded
        if (index < factory.size() ? processor.loadFactoryPreset (factory[index])
                                   : processor.loadPresetFile (presets[index - factory.size()]))
            return;
    }
    showMessage ("No readable presets in this source.");
}

void DrumStaplerEditor::savePreset()
{
    const auto start = userPresetFolder().getChildFile (processor.getPresetName() + ".dspreset");
    chooser = std::make_unique<juce::FileChooser> ("Save preset", start, "*.dspreset");
    chooser->launchAsync (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::warnAboutOverwriting,
                          [this] (const juce::FileChooser& fc)
                          {
                              const auto chosen = fc.getResult();
                              if (chosen == juce::File())
                                  return;
                              confirmOverwrite (chosen, ds::withExtensionIfMissing (chosen, "dspreset"), [this] (const juce::File& file)
                              {
                                  if (! processor.savePresetFile (file))
                                      juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon,
                                                                              "DrumStapler", "Cannot save the preset.");
                                  presetList.refresh();
                              });
                          });
}

void DrumStaplerEditor::confirmOverwrite (const juce::File& checkedByDialog, const juce::File& file,
                                          std::function<void (const juce::File&)> write)
{
    if (! ds::needsOverwriteQuestion (checkedByDialog, file))
    {
        write (file);
        return;
    }
    // The dialog asked about another name: ask again for the file that would be replaced.
    const juce::Component::SafePointer<DrumStaplerEditor> safe (this);
    juce::AlertWindow::showOkCancelBox (juce::MessageBoxIconType::QuestionIcon, "DrumStapler",
                                        file.getFileName() + " already exists. Replace it?", "Replace", "Cancel", nullptr,
                                        juce::ModalCallbackFunction::create ([safe, file, write] (int result)
                                        {
                                            if (safe != nullptr && result != 0)
                                                write (file);
                                        }));
}

void DrumStaplerEditor::exportWav()
{
    const auto start = juce::File::getSpecialLocation (juce::File::userDocumentsDirectory)
                           .getChildFile ("DrumStapler").getChildFile (juce::File::createLegalFileName (processor.getPresetName()) + ".wav");
    chooser = std::make_unique<juce::FileChooser> ("Export hit as WAV", start, "*.wav");
    chooser->launchAsync (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::warnAboutOverwriting,
                          [this] (const juce::FileChooser& fc)
                          {
                              const auto chosen = fc.getResult();
                              if (chosen == juce::File())
                                  return;
                              confirmOverwrite (chosen, ds::withExtensionIfMissing (chosen, "wav"), [this] (const juce::File& file)
                              {
                                  file.getParentDirectory().createDirectory();
                                  juce::MemoryBlock state;
                                  processor.getStateInformation (state);
                                  const double sr = processor.getSampleRate() > 0.0 ? processor.getSampleRate() : 48000.0;
                                  bool complete = true;
                                  const auto hit = DrumStaplerProcessor::renderHitOffline (state, sr, std::nullopt, 110, processor.getTempo(),
                                                                                           &processor, &complete);
                                  if (! DrumStaplerProcessor::writeWavFile (hit, sr, file))
                                      juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon,
                                                                              "DrumStapler", "Cannot write the WAV file.");
                                  else if (! complete)
                                      showIncompleteRender();
                              });
                          });
}
