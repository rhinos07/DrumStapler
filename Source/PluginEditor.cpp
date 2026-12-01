#include "PluginEditor.h"

using namespace ds;
using namespace ds::ui;

namespace
{
    // Palette
    const juce::Colour darkBg      { 0xff26282c };
    const juce::Colour stripTop    { 0xff3b3e43 };
    const juce::Colour stripBottom { 0xff2a2c30 };
    const juce::Colour lightTop    { 0xffeeeeee };
    const juce::Colour lightBottom { 0xffcdcdcd };
    const juce::Colour lightText   { 0xff3c3c3c };
    const juce::Colour textColour  { 0xffdfe3ea };
    const juce::Colour dimText     { 0xff9198a3 };
    const juce::Colour wellColour  { 0xff1c1e21 };

    // Layout: mixer and master on top, the selected channel in the middle, tabs and panels below
    constexpr int leftWidth = 870;          // channel strips and the content of the tabs
    constexpr int mixerHeight = 268;
    constexpr int headingHeight = 26;
    constexpr int lowerY = 534;
    constexpr int tabBarHeight = 30;
    constexpr int filterWidth = 220;

    const juce::Identifier styleProp ("dsStyle");
    const juce::Identifier bipolarProp ("dsBipolar");
    const char* audioWildcard = "*.wav;*.aif;*.aiff;*.flac;*.ogg";

    juce::Font uiFont (float size, bool bold = false)
    {
        return juce::Font (juce::FontOptions (size, bold ? juce::Font::bold : juce::Font::plain));
    }

    // Compact value text with unit.
    juce::String formatValue (double v, const juce::String& unit)
    {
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

            // Choice parameters show the name of the choice.
            if (auto* choice = dynamic_cast<juce::AudioParameterChoice*> (p))
            {
                const auto names = choice->choices;
                slider.textFromValueFunction = [names] (double v) { return names[juce::jlimit (0, names.size() - 1, juce::roundToInt (v))]; };
                slider.updateText();
                return;
            }
            const auto range = state.getParameterRange (paramId);
            slider.getProperties().set (bipolarProp, range.start < 0.0f && range.end > 0.0f);
        }
        slider.textFromValueFunction = [unit] (double v) { return formatValue (v, unit); };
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
    static const juce::Colour colours[] = { juce::Colour (0xffe2566b), juce::Colour (0xffe9a04f),
                                            juce::Colour (0xff50c6b6), juce::Colour (0xff6aa3ea) };
    return colours[juce::jlimit (0, 3, channel)];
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
    setColour (juce::TextButton::buttonColourId, juce::Colour (0xff3a3d42));
    setColour (juce::TextButton::textColourOffId, textColour);
    setColour (juce::ComboBox::backgroundColourId, wellColour);
    setColour (juce::ComboBox::outlineColourId, juce::Colour (0xff4a4e55));
    setColour (juce::PopupMenu::backgroundColourId, juce::Colour (0xff2c2f34));
    setColour (juce::PopupMenu::highlightedBackgroundColourId, juce::Colour (0xff6aa3ea));
    setColour (juce::TabbedButtonBar::tabOutlineColourId, juce::Colour (0xff17181a));
    setColour (juce::TabbedComponent::outlineColourId, juce::Colours::transparentBlack);
    setColour (juce::TooltipWindow::backgroundColourId, juce::Colour (0xff2c2f34));
    setColour (juce::BubbleComponent::backgroundColourId, juce::Colour (0xff2c2f34));
    setColour (juce::BubbleComponent::outlineColourId, juce::Colour (0xff6aa3ea));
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
    g.setColour (juce::Colour (0xff15161a).withAlpha (0.6f));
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

    // Metal body
    const float bodyR = radius * 0.70f;
    const auto body = juce::Rectangle<float> (bodyR * 2.0f, bodyR * 2.0f).withCentre (centre);
    g.setColour (juce::Colours::black.withAlpha (0.35f));
    g.fillEllipse (body.translated (0.0f, 1.5f));
    g.setGradientFill (juce::ColourGradient (juce::Colour (0xfff2f2f2), centre.x, body.getY(),
                                             juce::Colour (0xff9da0a5), centre.x, body.getBottom(), false));
    g.fillEllipse (body);
    g.setColour (juce::Colour (0xff6c6f74));
    g.drawEllipse (body, 1.0f);

    // Pointer
    juce::Path pointer;
    pointer.addRoundedRectangle (-1.3f, -bodyR + 2.0f, 2.6f, bodyR * 0.62f, 1.0f);
    g.setColour (juce::Colour (0xff2b2d31));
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
        g.setColour (juce::Colours::black.withAlpha (0.4f));
        g.fillRoundedRectangle (cap.translated (0.0f, 2.0f), 2.5f);
        g.setGradientFill (juce::ColourGradient (juce::Colour (0xff5a5e64), cap.getX(), cap.getY(),
                                                 juce::Colour (0xff2e3034), cap.getX(), cap.getBottom(), false));
        g.fillRoundedRectangle (cap, 2.5f);
        g.setColour (juce::Colour (0xffe8e8e8));
        g.fillRect (cap.getX() + 2.0f, pos - 1.0f, cap.getWidth() - 4.0f, 2.0f);
        return;
    }

    if (styleName == "filter")
    {
        // Thin track with tick marks; round coloured thumb with a white line.
        g.setColour (juce::Colour (0xffb5b5b5));
        for (int i = 0; i <= 10; ++i)
        {
            const float ty = r.getY() + r.getHeight() * (float) i / 10.0f;
            g.drawHorizontalLine ((int) ty, r.getCentreX() - 8.0f, r.getCentreX() - 4.0f);
        }
        g.setColour (juce::Colour (0xffa8a8a8));
        g.fillRoundedRectangle (juce::Rectangle<float> (3.0f, r.getHeight()).withCentre (r.getCentre()), 1.5f);

        const auto thumb = juce::Rectangle<float> (24.0f, 24.0f).withCentre ({ r.getCentreX(), pos });
        g.setColour (juce::Colours::black.withAlpha (0.25f));
        g.fillEllipse (thumb.translated (0.0f, 2.0f));
        g.setColour (juce::Colours::white);
        g.fillEllipse (thumb);
        g.setGradientFill (juce::ColourGradient (accent.brighter (0.3f), thumb.getCentreX(), thumb.getY(),
                                                 accent.darker (0.3f), thumb.getCentreX(), thumb.getBottom(), false));
        g.fillEllipse (thumb.reduced (2.5f));
        g.setColour (juce::Colours::white);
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
    g.setGradientFill (juce::ColourGradient (colour.brighter (0.08f), 0.0f, r.getY(),
                                             colour.darker (0.12f), 0.0f, r.getBottom(), false));
    g.fillRoundedRectangle (r, 3.0f);
    g.setColour (juce::Colour (0xff17181a));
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
    label.setFont (uiFont (10.5f, true));
    label.setColour (juce::Label::textColourId, labelColour);
    label.setInterceptsMouseClicks (false, false);
    addAndMakeVisible (label);

    attachment = std::make_unique<SliderAttachment> (state, paramId, slider);
    installFormatter (slider, state, paramId);
}

void Knob::resized()
{
    auto r = getLocalBounds();
    label.setBounds (r.removeFromBottom (13));
    slider.setBounds (r);
}

ParamButton::ParamButton (juce::AudioProcessorValueTreeState& state, const juce::String& paramId,
                          const juce::String& buttonText, juce::Colour onColour)
    : juce::TextButton (buttonText)
{
    setClickingTogglesState (true);
    setColour (juce::TextButton::buttonOnColourId, onColour);
    setColour (juce::TextButton::textColourOnId, juce::Colour (0xff1c1e21));
    attachment = std::make_unique<ButtonAttachment> (state, paramId, *this);
    if (auto* p = state.getParameter (paramId))
        setTooltip (p->getName (64));
}

PowerButton::PowerButton (juce::AudioProcessorValueTreeState& state, const juce::String& paramId, juce::Colour colour)
{
    setColour (juce::ToggleButton::tickColourId, colour);
    setColour (juce::ToggleButton::tickDisabledColourId, juce::Colour (0xff8a8a8a));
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
    g.setColour (selected ? colour.brighter (0.4f) : juce::Colour (0xff17181a));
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
      muteButton (p.apvts, channelId (ch, ids::mute), "M", juce::Colour (0xffd9d9d9)),
      soloButton (p.apvts, channelId (ch, ids::solo), "S", juce::Colour (0xfff0d060)),
      panKnob (p.apvts, channelId (ch, ids::pan), "Pan", channelColour (ch), false, dimText),
      tuneKnob (p.apvts, channelId (ch, ids::tune), "Tune", channelColour (ch), false, dimText),
      nameButton (ch, channelColour (ch))
{
    fader.setSliderStyle (juce::Slider::LinearVertical);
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
        synthPower = std::make_unique<PowerButton> (p.apvts, ids::synOn, colour);
        waveChoice = std::make_unique<Choice> (p.apvts, ids::synWave, waveNames());
        addAndMakeVisible (*synthPower);
        addAndMakeVisible (*waveChoice);
        nameButton.setSampleName ("DRUM SYNTH");
        nameButton.setTooltip ("Click: open the synth. Click again: change between EDIT and FX.");
    }
    else
    {
        for (auto* b : { &menuButton, &browseButton, &prevButton, &nextButton, &randomButton })
            addAndMakeVisible (b);
        showMenu = [this] (juce::PopupMenu menu)
        {
            menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (menuButton).withDeletionCheck (*this));
        };
        menuButton.onClick = [this] { showMenu (createChannelMenu()); };
        nameButton.onMenu  = [this] { showMenu (createChannelMenu()); };
        menuButton.setComponentID ("channel-menu-" + channelShortName (ch));
        menuButton.setTitle ("Menu of " + channelShortName (ch));
        menuButton.setTooltip ("Channel menu");
        browseButton.onClick = [this] { chooseFile(); };
        prevButton.onClick   = [this] { step (-1); };
        nextButton.onClick   = [this] { step (+1); };
        randomButton.onClick = [this] { randomSample(); };
        browseButton.setTooltip ("Load a sample (or drop a file on this channel)");
        prevButton.setTooltip ("Previous sample in the folder");
        nextButton.setTooltip ("Next sample in the folder");
        randomButton.setTooltip ("Random sample from the folder");
        refresh();
    }
}

void ChannelStrip::paint (juce::Graphics& g)
{
    auto r = getLocalBounds().toFloat();
    g.setGradientFill (juce::ColourGradient (stripTop, 0.0f, 0.0f, stripBottom, 0.0f, r.getBottom(), false));
    g.fillRect (r);
    g.setColour (juce::Colour (0xff1b1c1f));
    g.drawVerticalLine (getWidth() - 1, 0.0f, r.getBottom());
    if (selected)
    {
        g.setColour (juce::Colours::white.withAlpha (0.07f));
        g.fillRect (r);
        g.setColour (colour);
        g.fillRect (r.removeFromTop (4.0f));
    }

    // Fader well and meters
    const auto f = fader.getBounds().toFloat();
    const auto well = f.expanded (16.0f, 8.0f);
    g.setColour (juce::Colour (0xff202225));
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
    muteButton.setBounds (cx - 23, 122, 22, 18);
    soloButton.setBounds (cx + 1, 122, 22, 18);
    panKnob.setBounds (cx - 62, 144, 58, 62);
    tuneKnob.setBounds (cx + 4, 144, 58, 62);

    auto nav = juce::Rectangle<int> (8, 210, r.getWidth() - 16, 20);
    if (isSynth())
    {
        synthPower->setBounds (nav.removeFromLeft (24));
        nav.removeFromLeft (4);
        waveChoice->setBounds (nav);
    }
    else
    {
        menuButton.setBounds (nav.removeFromLeft (50));   nav.removeFromLeft (2);
        const int w = (nav.getWidth() - 6) / 4;
        browseButton.setBounds (nav.removeFromLeft (w));  nav.removeFromLeft (2);
        prevButton.setBounds (nav.removeFromLeft (w));    nav.removeFromLeft (2);
        nextButton.setBounds (nav.removeFromLeft (w));    nav.removeFromLeft (2);
        randomButton.setBounds (nav);
    }
    nameButton.setBounds (8, 235, r.getWidth() - 16, 26);
}

void ChannelStrip::refresh()
{
    if (isSynth())
        return;
    auto data = processor.getLayerSample (channel);
    nameButton.setSampleName (data != nullptr ? data->file.getFileNameWithoutExtension().toUpperCase() : "NO SAMPLE");
    nameButton.setTooltip ((data != nullptr ? data->file.getFullPathName() : juce::String ("Drop a sample on this channel"))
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
    menu.addItem ("Remove Sample", processor.getLayerSample (channel) != nullptr, false, [safe]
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
    for (const auto& f : files)
        if (processor.loadSampleIntoLayer (channel, juce::File (f)))
            break;
    repaint();
}

void ChannelStrip::step (int direction)
{
    auto data = processor.getLayerSample (channel);
    const auto folder = data != nullptr ? data->file.getParentDirectory() : processor.getLibraryFolder();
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
    const auto folder = data != nullptr ? data->file.getParentDirectory() : processor.getLibraryFolder();
    const auto files = listAudioFilesInFolder (folder);
    if (! files.isEmpty())
        processor.loadSampleIntoLayer (channel, files[juce::Random::getSystemRandom().nextInt (files.size())]);
}

void ChannelStrip::chooseFile()
{
    auto data = processor.getLayerSample (channel);
    const auto start = data != nullptr ? data->file.getParentDirectory() : processor.getLibraryFolder();
    chooser = std::make_unique<juce::FileChooser> ("Choose a sample for layer " + juce::String (channel + 1), start, audioWildcard);
    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                          [this] (const juce::FileChooser& fc)
                          {
                              const auto file = fc.getResult();
                              if (file.existsAsFile() && ! processor.loadSampleIntoLayer (channel, file))
                                  juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon,
                                                                          "DrumStapler", "Cannot read this file:\n" + file.getFullPathName());
                          });
}

//==============================================================================
FilterStrip::FilterStrip (DrumStaplerProcessor& p, int ch)
    : colour (channelColour (ch)),
      title (channelShortName (ch) + " FILTERS"),
      power (p.apvts, channelId (ch, ids::filterOn), channelColour (ch).darker (0.2f)),
      lowRes (p.apvts, channelId (ch, ids::lowRes), "Rez", channelColour (ch), false, lightText),
      highRes (p.apvts, channelId (ch, ids::highRes), "Rez", channelColour (ch), false, lightText)
{
    power.setColour (juce::ToggleButton::tickDisabledColourId, juce::Colour (0xff9a9a9a));
    addAndMakeVisible (power);

    for (auto* s : { &lowSlider, &highSlider })
    {
        s->setSliderStyle (juce::Slider::LinearVertical);
        s->setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
        s->setPopupDisplayEnabled (true, true, nullptr);
        s->getProperties().set (styleProp, "filter");
        s->setColour (juce::Slider::thumbColourId, colour);
        addAndMakeVisible (s);
    }
    lowAttachment = std::make_unique<SliderAttachment> (p.apvts, channelId (ch, ids::lowCut), lowSlider);
    highAttachment = std::make_unique<SliderAttachment> (p.apvts, channelId (ch, ids::highCut), highSlider);
    installFormatter (lowSlider, p.apvts, channelId (ch, ids::lowCut));
    installFormatter (highSlider, p.apvts, channelId (ch, ids::highCut));

    addAndMakeVisible (lowRes);
    addAndMakeVisible (highRes);
}

void FilterStrip::paint (juce::Graphics& g)
{
    auto r = getLocalBounds().toFloat();
    g.setGradientFill (juce::ColourGradient (lightTop, 0.0f, 0.0f, lightBottom, 0.0f, r.getBottom(), false));
    g.fillRect (r);
    g.setColour (juce::Colour (0xffb8b8b8));
    g.drawVerticalLine (getWidth() - 1, 0.0f, r.getBottom());

    g.setColour (power.getToggleState() ? lightText : juce::Colour (0xff9a9a9a));
    g.setFont (uiFont (15.0f, true));
    g.drawText (title, power.getRight() + 6, 8, 100, 22, juce::Justification::centredLeft);

    g.setColour (lightText);
    g.setFont (uiFont (10.5f, true));
    g.drawText ("LOW", lowSlider.getBounds().withY (lowSlider.getBottom() + 2).withHeight (14), juce::Justification::centred);
    g.drawText ("HI", highSlider.getBounds().withY (highSlider.getBottom() + 2).withHeight (14), juce::Justification::centred);
}

void FilterStrip::resized()
{
    const int w = getWidth();
    const int h = getHeight();
    power.setBounds (14, 8, 22, 22);
    const int resY = h - 62, sliderH = resY - 18 - 38;
    lowSlider.setBounds (w / 4 - 15, 38, 30, sliderH);
    highSlider.setBounds (3 * w / 4 - 15, 38, 30, sliderH);
    lowRes.setBounds (w / 4 - 30, resY, 60, 58);
    highRes.setBounds (3 * w / 4 - 30, resY, 60, 58);
}

//==============================================================================
ChannelGridPage::ChannelGridPage (DrumStaplerProcessor& p, std::vector<Row> r) : rows (std::move (r))
{
    for (int row = 0; row < (int) rows.size(); ++row)
    {
        for (int ch = 0; ch < numChannels; ++ch)
        {
            const auto& id = rows[(size_t) row].paramIds[(size_t) ch];
            if (id.isEmpty() || p.apvts.getParameter (id) == nullptr)
                continue;

            juce::Component* comp = nullptr;
            if (rows[(size_t) row].isToggle)
            {
                auto* b = toggles.add (new juce::TextButton (rows[(size_t) row].label.toUpperCase()));
                b->setClickingTogglesState (true);
                b->setColour (juce::TextButton::buttonOnColourId, channelColour (ch));
                b->setColour (juce::TextButton::textColourOnId, wellColour);
                buttonAttachments.add (new ButtonAttachment (p.apvts, id, *b));
                comp = b;
            }
            else
            {
                auto* s = pills.add (new juce::Slider (juce::Slider::LinearBar, juce::Slider::TextBoxAbove));
                s->setColour (juce::Slider::thumbColourId, channelColour (ch));
                s->setColour (juce::Slider::textBoxTextColourId, channelColour (ch));
                s->setColour (juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
                s->setColour (juce::Slider::textBoxBackgroundColourId, juce::Colours::transparentBlack);
                s->setVelocityBasedMode (false);
                sliderAttachments.add (new SliderAttachment (p.apvts, id, *s));
                installFormatter (*s, p.apvts, id);
                comp = s;
            }
            addAndMakeVisible (comp);
            cells.push_back ({ comp, { row, ch } });
        }
    }
}

void ChannelGridPage::paint (juce::Graphics& g)
{
    g.fillAll (darkBg);
    auto area = getLocalBounds().reduced (14, 10);
    g.setColour (wellColour);
    g.fillRoundedRectangle (area.toFloat(), 6.0f);

    const int labelW = 110;
    const int rowH = juce::jmin (30, (area.getHeight() - 10) / juce::jmax (1, (int) rows.size()));
    g.setFont (uiFont (11.0f, true));
    for (int row = 0; row < (int) rows.size(); ++row)
    {
        g.setColour (juce::Colour (0xff6aa3ea).withAlpha (0.85f));
        g.drawText (rows[(size_t) row].label.toUpperCase(),
                    area.getRight() - labelW, area.getY() + 5 + row * rowH, labelW - 12, rowH,
                    juce::Justification::centredLeft);
    }
}

void ChannelGridPage::resized()
{
    auto area = getLocalBounds().reduced (14, 10);
    const int labelW = 110;
    const int colW = (area.getWidth() - labelW - 10) / numChannels;
    const int rowH = juce::jmin (30, (area.getHeight() - 10) / juce::jmax (1, (int) rows.size()));
    for (auto& [comp, cell] : cells)
    {
        // Pages with many rows have less space between the rows.
        const int gap = rowH < 24 ? 1 : 3;
        comp->setBounds (area.getX() + 10 + cell.y * colW + 6, area.getY() + 5 + cell.x * rowH + gap, colW - 12, rowH - 2 * gap);
    }
}

//==============================================================================
KnobPage::KnobPage (DrumStaplerProcessor& p, std::vector<std::pair<juce::String, juce::String>> list, int cols)
    : columns (cols)
{
    for (auto& [id, name] : list)
        addAndMakeVisible (knobs.add (new Knob (p.apvts, id, name, juce::Colour (0xff6aa3ea), true, textColour)));
}

void KnobPage::paint (juce::Graphics& g)
{
    g.fillAll (darkBg);
    g.setColour (wellColour);
    g.fillRoundedRectangle (getLocalBounds().reduced (14, 10).toFloat(), 6.0f);
}

void KnobPage::resized()
{
    auto area = getLocalBounds().reduced (22, 16);
    extraArea = area.removeFromLeft (leftWidth);
    if (knobs.isEmpty())
        return;
    const int rows = (knobs.size() + columns - 1) / columns;
    const int w = area.getWidth() / columns;
    const int h = juce::jmin (90, area.getHeight() / rows);
    const int y0 = area.getY() + (area.getHeight() - rows * h) / 2;
    for (int i = 0; i < knobs.size(); ++i)
        knobs[i]->setBounds (area.getX() + (i % columns) * w, y0 + (i / columns) * h, w, h);
}

//==============================================================================
PumpPage::PumpPage (DrumStaplerProcessor& p)
    : KnobPage (p, { { ids::pDelayFb, "Feedback" }, { ids::pDelayTone, "Tone" }, { ids::pDelayMix, "Delay Mix" },
                     { ids::pDuck, "Duck" }, { ids::pDuckRel, "Duck Rel" }, { ids::pRoomSize, "Size" },
                     { ids::pRoomDamp, "Damp" }, { ids::pRoomMix, "Room Mix" } }, 4),
      processor (p),
      syncChoice (p.apvts, ids::pDelaySync, delaySyncNames())
{
    leftWidth = 200;
    syncLabel.setText ("DELAY TIME", juce::dontSendNotification);
    syncLabel.setFont (uiFont (10.5f, true));
    syncLabel.setColour (juce::Label::textColourId, dimText);
    addAndMakeVisible (syncLabel);
    addAndMakeVisible (syncChoice);

    impulseLabel.setFont (uiFont (11.0f));
    impulseLabel.setColour (juce::Label::textColourId, textColour);
    impulseLabel.setColour (juce::Label::backgroundColourId, darkBg);
    addAndMakeVisible (impulseLabel);
    addAndMakeVisible (impulseButton);
    addAndMakeVisible (impulseClear);

    impulseButton.onClick = [this]
    {
        const auto start = processor.getImpulseFile().existsAsFile() ? processor.getImpulseFile().getParentDirectory()
                                                                     : processor.getLibraryFolder();
        chooser = std::make_unique<juce::FileChooser> ("Choose an impulse response", start, audioWildcard);
        chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                              [this] (const juce::FileChooser& fc)
                              {
                                  if (fc.getResult().existsAsFile())
                                      processor.loadImpulse (fc.getResult());
                              });
    };
    impulseClear.onClick = [this] { processor.loadImpulse ({}); };
    refresh();
}

void PumpPage::resized()
{
    KnobPage::resized();
    auto r = extraArea.reduced (0, 6);
    syncLabel.setBounds (r.removeFromTop (16));
    syncChoice.setBounds (r.removeFromTop (24).withWidth (100));
    r.removeFromTop (14);
    auto irRow = r.removeFromTop (24);
    impulseClear.setBounds (irRow.removeFromRight (24));
    impulseButton.setBounds (irRow.removeFromLeft (80));
    r.removeFromTop (6);
    impulseLabel.setBounds (r.removeFromTop (40));
}

void PumpPage::refresh()
{
    const auto f = processor.getImpulseFile();
    impulseLabel.setText (f.existsAsFile() ? "IR: " + f.getFileNameWithoutExtension()
                                           : "No IR: algorithmic room", juce::dontSendNotification);
    impulseLabel.setTooltip (f.getFullPathName());
}

//==============================================================================
GlobalPage::GlobalPage (DrumStaplerProcessor& p)
    : processor (p),
      chokeButton (p.apvts, ids::choke, "CHOKE", juce::Colour (0xffd9d9d9)),
      keyTrackButton (p.apvts, ids::keyTrack, "ALL LAYERS", juce::Colour (0xffd9d9d9))
{
    addAndMakeVisible (chokeButton);
    addAndMakeVisible (keyTrackButton);
    keyTrackButton.setTooltip ("All layers and the synth follow the MIDI note");
    keyTrackButton.onStateChange = [this] { updateKeyTrackButtons(); };

    const juce::StringArray names { "1", "2", "3", "SYN" };
    for (int ch = 0; ch < numChannels; ++ch)
        addAndMakeVisible (channelKeyTrackButtons.add (new ParamButton (p.apvts, channelId (ch, ids::channelKeyTrack),
                                                                        names[ch], channelColour (ch))));
    updateKeyTrackButtons();

    keyTrackLabel.setText ("KEYTRACK", juce::dontSendNotification);
    keyTrackLabel.setFont (uiFont (10.5f, true));
    keyTrackLabel.setColour (juce::Label::textColourId, dimText);
    addAndMakeVisible (keyTrackLabel);

    rootSlider.setSliderStyle (juce::Slider::IncDecButtons);
    rootSlider.setTextBoxStyle (juce::Slider::TextBoxLeft, false, 44, 22);
    addAndMakeVisible (rootSlider);
    rootAttachment = std::make_unique<SliderAttachment> (p.apvts, ids::rootNote, rootSlider);
    rootSlider.textFromValueFunction = [] (double v) { return juce::MidiMessage::getMidiNoteName ((int) v, true, true, 3); };
    rootSlider.updateText();

    rootLabel.setText ("ROOT NOTE (PLAY + KEYTRACK)", juce::dontSendNotification);
    rootLabel.setFont (uiFont (10.5f, true));
    rootLabel.setColour (juce::Label::textColourId, dimText);
    addAndMakeVisible (rootLabel);

    libraryLabel.setFont (uiFont (11.0f));
    libraryLabel.setColour (juce::Label::textColourId, textColour);
    addAndMakeVisible (libraryLabel);
    addAndMakeVisible (libraryButton);
    libraryButton.onClick = [this]
    {
        chooser = std::make_unique<juce::FileChooser> ("Choose the sample library folder", processor.getLibraryFolder());
        chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
                              [this] (const juce::FileChooser& fc)
                              {
                                  if (fc.getResult().isDirectory())
                                      processor.setLibraryFolder (fc.getResult());
                              });
    };
    stackerLabel.setFont (uiFont (11.0f));
    stackerLabel.setColour (juce::Label::textColourId, textColour);
    addAndMakeVisible (stackerLabel);
    addAndMakeVisible (stackerButton);
    stackerButton.setTooltip ("Folder of the Stacker installation (contains AudioFiles and Presets)");
    stackerButton.onClick = [this]
    {
        chooser = std::make_unique<juce::FileChooser> ("Choose the Stacker folder (contains AudioFiles and Presets)",
                                                       processor.getStackerFolder());
        chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
                              [this] (const juce::FileChooser& fc)
                              {
                                  if (fc.getResult().isDirectory())
                                      processor.setStackerFolder (fc.getResult());
                              });
    };
    refresh();
}

void GlobalPage::paint (juce::Graphics& g)
{
    g.fillAll (darkBg);
    g.setColour (wellColour);
    g.fillRoundedRectangle (getLocalBounds().reduced (14, 10).toFloat(), 6.0f);
}

void GlobalPage::resized()
{
    auto r = getLocalBounds().reduced (30, 24);
    auto left = r.removeFromLeft (180);
    chokeButton.setBounds (left.removeFromTop (28).withWidth (110));
    left.removeFromTop (8);
    keyTrackLabel.setBounds (left.removeFromTop (16));
    keyTrackButton.setBounds (left.removeFromTop (28).withWidth (110));
    left.removeFromTop (6);
    auto row = left.removeFromTop (28);
    for (auto* b : channelKeyTrackButtons)
    {
        b->setBounds (row.removeFromLeft (38));
        row.removeFromLeft (4);
    }

    auto mid = r.removeFromLeft (230);
    rootLabel.setBounds (mid.removeFromTop (16));
    rootSlider.setBounds (mid.removeFromTop (26).withWidth (110));

    libraryButton.setBounds (r.removeFromTop (26).withWidth (150));
    libraryLabel.setBounds (r.removeFromTop (34));
    r.removeFromTop (8);
    stackerButton.setBounds (r.removeFromTop (26).withWidth (150));
    stackerLabel.setBounds (r.removeFromTop (34));
}

// The switch for all layers overrides the four switches: they are dimmed but keep their values.
void GlobalPage::updateKeyTrackButtons()
{
    for (auto* b : channelKeyTrackButtons)
        b->setAlpha (keyTrackButton.getToggleState() ? 0.4f : 1.0f);
}

void GlobalPage::refresh()
{
    const auto lib = processor.getLibraryFolder();
    libraryLabel.setText (lib.isDirectory() ? lib.getFullPathName() : "No library folder set", juce::dontSendNotification);
    const auto sk = processor.getStackerFolder();
    stackerLabel.setText (sk.isDirectory() ? sk.getFullPathName() : "No Stacker folder set", juce::dontSendNotification);
}

//==============================================================================
void ScopeView::paint (juce::Graphics& g)
{
    auto r = getLocalBounds().toFloat();
    g.setColour (juce::Colour (0xff17181a));
    g.fillRoundedRectangle (r, 4.0f);
    g.setGradientFill (juce::ColourGradient (juce::Colour (0xff2d3035), 0.0f, r.getY(),
                                             juce::Colour (0xff1e2023), 0.0f, r.getBottom(), false));
    g.fillRoundedRectangle (r.reduced (3.0f), 3.0f);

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

    g.setColour (juce::Colour (0xff6aa3ea).withAlpha (0.35f));
    g.fillPath (shape);
    g.setColour (juce::Colour (0xffb7d4f7));
    g.strokePath (shape, juce::PathStrokeType (1.0f));
}

void DragHitBox::paint (juce::Graphics& g)
{
    auto r = getLocalBounds().toFloat().reduced (0.5f);
    g.setColour (dragging ? juce::Colour (0xff6aa3ea) : wellColour);
    g.fillRoundedRectangle (r, 3.0f);
    g.setColour (juce::Colour (0xff6aa3ea));
    g.drawRoundedRectangle (r, 3.0f, 1.0f);
    g.setColour (dragging ? wellColour : textColour);
    g.setFont (uiFont (11.0f, true));
    g.drawText ("DRAG HIT", getLocalBounds(), juce::Justification::centred);
}

void DragHitBox::mouseDrag (const juce::MouseEvent& e)
{
    if (dragging || e.getDistanceFromDragStart() < 6)
        return;

    dragging = true;
    repaint();

    juce::MemoryBlock state;
    processor.getStateInformation (state);
    const double sr = processor.getSampleRate() > 0.0 ? processor.getSampleRate() : 48000.0;
    const auto hit = DrumStaplerProcessor::renderHitOffline (state, sr, 4.0, 110);

    const auto folder = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("DrumStapler");
    folder.createDirectory();
    const auto file = folder.getNonexistentChildFile (juce::File::createLegalFileName (processor.getPresetName()), ".wav");

    if (DrumStaplerProcessor::writeWavFile (hit, sr, file))
        juce::DragAndDropContainer::performExternalDragDropOfFiles ({ file.getFullPathName() }, false, this,
                                                                    [this] { dragging = false; repaint(); });
    else
    {
        dragging = false;
        repaint();
    }
}

//==============================================================================
DrumStaplerEditor::DrumStaplerEditor (DrumStaplerProcessor& p)
    : AudioProcessorEditor (&p), processor (p), masterButton (EditorViewState::master, textColour), scopeView (p), dragHit (p)
{
    setLookAndFeel (&lookAndFeel);

    for (int ch = 0; ch < numChannels; ++ch)
    {
        addAndMakeVisible (strips.add (new ChannelStrip (p, ch)));
        addChildComponent (filters.add (new FilterStrip (p, ch)));
        filters[ch]->setComponentID ("filter-" + channelShortName (ch));
        strips[ch]->onSelect = [this, ch] { changeView ([ch] (EditorViewState& v) { v.clickChannel (ch); }); };
    }

    // Former control pages. Their names must not be the same as the names of the new navigation.
    auto ids4 = [] (const juce::String& id) -> std::array<juce::String, numChannels>
    {
        return { layerId (0, id), layerId (1, id), layerId (2, id), juce::String() };
    };
    auto withSynth = [] (std::array<juce::String, numChannels> a, const juce::String& synthId)
    {
        a[(size_t) synthChannel] = synthId;
        return a;
    };

    using Row = ChannelGridPage::Row;
    const auto tabColour = juce::Colour (0xff303338);
    pages.addTab ("CONTROLS", tabColour, new ChannelGridPage (p, {
        Row { "Start",    ids4 (ids::start) },
        Row { "Attack",   withSynth (ids4 (ids::attack), ids::synAttack) },
        Row { "Hold",     ids4 (ids::hold) },
        Row { "Decay",    withSynth (ids4 (ids::decay), ids::synDecay) },
        Row { "Velocity", withSynth (ids4 (ids::velSens), ids::synVelSens) },
        Row { "Offset",   withSynth (ids4 (ids::offset), ids::synOffset) },
        Row { "Reverse",  ids4 (ids::reverse), true } }), true);
    pages.addTab ("TUNING", tabColour, new ChannelGridPage (p, {
        Row { "Fine",        ids4 (ids::fine) },
        Row { "Start Freq",  withSynth ({}, ids::synStartFreq) },
        Row { "End Freq",    withSynth ({}, ids::synEndFreq) },
        Row { "Pitch Decay", withSynth ({}, ids::synPitchDecay) } }), true);
    auto all4 = [] (const juce::String& id) -> std::array<juce::String, numChannels>
    {
        return { channelId (0, id), channelId (1, id), channelId (2, id), channelId (3, id) };
    };
    pages.addTab ("EQ", tabColour, new ChannelGridPage (p, {
        Row { "EQ",       all4 (ids::eqOn), true },
        Row { "1 Type",   all4 (ids::eq1Mode) },
        Row { "1 Freq",   all4 (ids::eq1Freq) },
        Row { "1 Gain",   all4 (ids::eq1Gain) },
        Row { "1 Q",      all4 (ids::eq1Q) },
        Row { "2 Type",   all4 (ids::eq2Mode) },
        Row { "2 Freq",   all4 (ids::eq2Freq) },
        Row { "2 Gain",   all4 (ids::eq2Gain) },
        Row { "2 Q",      all4 (ids::eq2Q) } }), true);
    pages.addTab ("CLIP", tabColour, new ChannelGridPage (p, {
        Row { "Clip",      all4 (ids::clipOn), true },
        Row { "Drive",     all4 (ids::clipDrive) },
        Row { "Model",     all4 (ids::clipModel) },
        Row { "Filter",    all4 (ids::clipFilterMode) },
        Row { "Cutoff",    all4 (ids::clipCutoff) },
        Row { "Resonance", all4 (ids::clipRes) },
        Row { "Post",      all4 (ids::clipPost), true },
        Row { "Mix",       all4 (ids::clipMix) } }), true);
    pages.addTab ("SYNTH", tabColour, new KnobPage (p, {
        { ids::synOsc, "Osc" }, { ids::synNoise, "Noise" }, { ids::synNoiseDecay, "Noise Decay" },
        { ids::synNoiseMode, "Noise Filter" }, { ids::synNoiseTone, "Noise Tone" },
        { ids::synClick, "Click" }, { ids::synDrive, "Drive" } }, 7), true);
    pages.addTab ("MASTER FX", tabColour, new KnobPage (p, {
        { ids::fxDrive, "Drive" }, { ids::fxDriveMix, "Drive Mix" }, { ids::fxLow, "EQ Low" }, { ids::fxMid, "EQ Mid" },
        { ids::fxMidFreq, "Mid Freq" }, { ids::fxHigh, "EQ High" }, { ids::fxCompThr, "Threshold" },
        { ids::fxCompRatio, "Ratio" }, { ids::fxCompAtk, "Attack" }, { ids::fxCompRel, "Release" },
        { ids::fxCompMakeup, "Makeup" }, { ids::fxCompMix, "Comp Mix" } }, 6), true);
    pumpPage = new PumpPage (p);
    pages.addTab ("SPACE", tabColour, pumpPage, true);
    pages.setComponentID ("middle-pages");
    pages.setTabBarDepth (26);
    pages.setOutline (0);
    addChildComponent (pages);

    createNavigation();

    // Right panel
    masterFader.setSliderStyle (juce::Slider::LinearVertical);
    masterFader.setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
    masterFader.setPopupDisplayEnabled (true, true, nullptr);
    masterFader.getProperties().set (styleProp, "fader");
    addAndMakeVisible (masterFader);
    masterAttachment = std::make_unique<ds::ui::SliderAttachment> (p.apvts, ids::outGain, masterFader);
    installFormatter (masterFader, p.apvts, ids::outGain);

    addAndMakeVisible (scopeView);

    presetLabel.setJustificationType (juce::Justification::centredLeft);
    presetLabel.setFont (uiFont (13.0f, true));
    presetLabel.setColour (juce::Label::textColourId, textColour);
    presetLabel.setColour (juce::Label::backgroundColourId, wellColour);
    presetLabel.setColour (juce::Label::outlineColourId, juce::Colour (0xff17181a));
    addAndMakeVisible (presetLabel);

    for (auto* b : { &prevPreset, &nextPreset, &savePresetButton, &playButton, &exportButton })
        addAndMakeVisible (b);
    playButton.setColour (juce::TextButton::buttonColourId, juce::Colour (0xff6aa3ea));
    playButton.setColour (juce::TextButton::textColourOffId, wellColour);
    prevPreset.onClick       = [this] { stepPreset (-1); };
    nextPreset.onClick       = [this] { stepPreset (+1); };
    savePresetButton.onClick = [this] { savePreset(); };
    playButton.onClick       = [this] { processor.triggerAudition (110); };
    exportButton.onClick     = [this] { exportWav(); };
    exportButton.setTooltip ("Export WAV");
    addAndMakeVisible (dragHit);

    presetSource.addItem ("DrumStapler", 1);
    presetSource.addItem ("Stacker", 2);
    presetSource.setSelectedId (1, juce::dontSendNotification);
    presetSource.setTooltip ("Show DrumStapler presets or the presets of your Stacker installation");
    presetSource.onChange = [this]
    {
        if (presetSource.getSelectedId() == 2 && ! processor.getStackerFolder().getChildFile ("Presets").isDirectory())
        {
            chooser = std::make_unique<juce::FileChooser> ("Choose the Stacker folder (contains AudioFiles and Presets)",
                                                           juce::File::getSpecialLocation (juce::File::commonApplicationDataDirectory));
            chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
                                  [this] (const juce::FileChooser& fc)
                                  {
                                      if (fc.getResult().isDirectory())
                                          processor.setStackerFolder (fc.getResult());
                                      else
                                          presetSource.setSelectedId (1, juce::dontSendNotification);
                                      updatePresetRoot();
                                  });
            return;
        }
        updatePresetRoot();
    };
    addAndMakeVisible (presetSource);

    importInfo.setFont (uiFont (11.0f));
    importInfo.setColour (juce::Label::textColourId, juce::Colour (0xfff0d060));
    addAndMakeVisible (importInfo);

    directoryThread.startThread (juce::Thread::Priority::low);
    presetList.setDirectory (DrumStaplerProcessor::getPresetFolder(), true, true);
    presetTree.setColour (juce::FileTreeComponent::backgroundColourId, juce::Colour (0xff1f2a38));
    presetTree.setColour (juce::FileTreeComponent::linesColourId, juce::Colour (0xff3a4a60));
    presetTree.setColour (juce::FileTreeComponent::highlightColourId, juce::Colour (0xff6aa3ea));
    presetTree.setColour (juce::FileTreeComponent::textColourId, textColour);
    presetTree.setColour (juce::TreeView::oddItemsColourId, juce::Colour (0xff22303f));
    presetTree.setColour (juce::TreeView::evenItemsColourId, juce::Colour (0xff1f2a38));
    presetTree.setItemHeight (20);
    presetTree.addListener (this);
    addAndMakeVisible (presetTree);

    processor.addChangeListener (this);
    refreshAll();
    setSize (1200, 800);
    applyView();
    startTimerHz (30);
}

DrumStaplerEditor::~DrumStaplerEditor()
{
    stopTimer();
    presetTree.removeListener (this);
    processor.removeChangeListener (this);
    directoryThread.stopThread (2000);
    setLookAndFeel (nullptr);
}

void DrumStaplerEditor::paint (juce::Graphics& g)
{
    g.fillAll (darkBg);

    // Right panel background
    const juce::Rectangle<float> right ((float) leftWidth, 0.0f, (float) (getWidth() - leftWidth), (float) mixerHeight);
    g.setGradientFill (juce::ColourGradient (stripTop, 0.0f, 0.0f, stripBottom, 0.0f, right.getBottom(), false));
    g.fillRect (right);

    // Master meters beside the fader
    const auto f = masterFader.getBounds().toFloat();
    const auto well = f.expanded (16.0f, 8.0f);
    g.setColour (juce::Colour (0xff202225));
    g.fillRoundedRectangle (well, 3.0f);
    drawMeterBar (g, { well.getX() + 3.0f, f.getY(), 5.0f, f.getHeight() }, masterLevel[0], juce::Colour (0xff8fc0f5));
    drawMeterBar (g, { well.getRight() - 8.0f, f.getY(), 5.0f, f.getHeight() }, masterLevel[1], juce::Colour (0xff8fc0f5));

    // Logo: four channel bars and the name
    const int lx = leftWidth + 108, ly = 112;
    for (int ch = 0; ch < numChannels; ++ch)
    {
        g.setColour (channelColour (ch));
        g.fillRoundedRectangle ((float) lx, (float) (ly + ch * 7), 26.0f, 4.0f, 2.0f);
    }
    g.setColour (juce::Colour (0xffd8dbe0));
    g.setFont (uiFont (24.0f, true));
    g.drawText ("DRUM", lx + 34, ly - 6, 80, 22, juce::Justification::centredLeft);
    g.setColour (juce::Colour (0xff6aa3ea));
    g.drawText ("STAPLER", lx + 34, ly + 13, 120, 22, juce::Justification::centredLeft);

    // Line in the colour of the selected channel
    const auto& view = processor.getEditorViewState();
    g.setColour (view.isGlobal() || view.isMaster() ? textColour : channelColour (view.selected));
    g.fillRect (0, mixerHeight, getWidth(), 3);
    if (view.isMaster())
        g.fillRect (leftWidth, 0, getWidth() - leftWidth, 4);

    // Lower right panel and the bar of the tabs
    g.setColour (juce::Colour (0xff1d1f22));
    g.fillRect (leftWidth, lowerY, getWidth() - leftWidth, getHeight() - lowerY);
    g.fillRect (0, lowerY, getWidth(), tabBarHeight);
}

void DrumStaplerEditor::paintOverChildren (juce::Graphics& g)
{
    g.setColour (juce::Colour (0xff111214));
    g.drawVerticalLine (leftWidth, 0.0f, (float) mixerHeight);
    g.drawVerticalLine (leftWidth, (float) lowerY, (float) getHeight());
    g.drawHorizontalLine (lowerY, 0.0f, (float) getWidth());
}

void DrumStaplerEditor::resized()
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
    scopeView.setBounds (mx + 104, 12, getWidth() - mx - 114, 84);
    playButton.setBounds (mx + 104, 164, 64, 26);
    dragHit.setBounds (mx + 172, 164, 76, 26);
    exportButton.setBounds (mx + 252, 164, 68, 26);
    prevPreset.setBounds (mx + 8, 202, 24, 24);
    nextPreset.setBounds (mx + 36, 202, 24, 24);
    presetLabel.setBounds (mx + 64, 202, getWidth() - mx - 74, 24);
    importInfo.setBounds (mx + 8, 232, getWidth() - mx - 18, 24);

    // Middle
    heading.setBounds (8, mixerHeight + 3, getWidth() - 16, headingHeight);
    middleArea = { 0, mixerHeight + 3 + headingHeight, getWidth(), lowerY - mixerHeight - 3 - headingHeight };

    // Lower area
    auto bar = juce::Rectangle<int> (0, lowerY, leftWidth, tabBarHeight).reduced (0, 2);
    for (auto* b : tabButtons)
        b->setBounds (bar.removeFromLeft (140).reduced (1, 0));
    bar.removeFromLeft (bar.getWidth() - 2 * 120);
    for (auto* b : pageButtons)
        b->setBounds (bar.removeFromLeft (120).reduced (1, 0));
    const juce::Rectangle<int> content (0, lowerY + tabBarHeight, leftWidth, getHeight() - lowerY - tabBarHeight);
    for (auto* c : { (juce::Component*) scatterPage.get(), (juce::Component*) globalPage.get(), (juce::Component*) envelopePage.get() })
        c->setBounds (content);

    auto rightBar = juce::Rectangle<int> (mx, lowerY, getWidth() - mx, tabBarHeight).reduced (0, 2);
    const int rightTabWidth = rightBar.getWidth() / rightButtons.size();
    for (auto* b : rightButtons)
        b->setBounds (rightBar.removeFromLeft (rightTabWidth).reduced (1, 0));
    auto panel = juce::Rectangle<int> (mx, lowerY + tabBarHeight, getWidth() - mx, getHeight() - lowerY - tabBarHeight);
    macroPage->setBounds (panel);
    panel.reduce (8, 6);
    auto presetRow = panel.removeFromTop (24);
    savePresetButton.setBounds (presetRow.removeFromRight (64));
    presetSource.setBounds (presetRow.removeFromLeft (150));
    panel.removeFromTop (6);
    presetTree.setBounds (panel);

    applyView();
}

//==============================================================================
void DrumStaplerEditor::createNavigation()
{
    using View = EditorViewState;

    heading.setComponentID ("heading");
    heading.setFont (uiFont (13.0f, true));
    addAndMakeVisible (heading);

    masterButton.onClick = [this] { changeView ([] (View& v) { v.clickChannel (View::master); }); };
    masterButton.setTooltip ("Click: open the master effects");
    addAndMakeVisible (masterButton);

    auto addButton = [this] (juce::OwnedArray<juce::TextButton>& list, const juce::String& id, const juce::String& text,
                             std::function<void (View&)> change)
    {
        auto* b = list.add (new juce::TextButton (text));
        b->setComponentID (id);
        b->setColour (juce::TextButton::textColourOnId, wellColour);
        b->setColour (juce::TextButton::buttonOnColourId, textColour);
        b->onClick = [this, change] { changeView (change); };
        addAndMakeVisible (b);
    };
    addButton (tabButtons, "tab-scatter", "SCATTER", [] (View& v) { v.clickTab (View::Tab::scatter); });
    addButton (tabButtons, "tab-global",  "GLOBAL",  [] (View& v) { v.clickTab (View::Tab::global); });
    addButton (tabButtons, "tab-amp",     "AMP",     [] (View& v) { v.clickTab (View::Tab::amp); });
    addButton (tabButtons, "tab-pitch",   "PITCH",   [] (View& v) { v.clickTab (View::Tab::pitch); });
    addButton (pageButtons, "page-edit",  "EDIT",    [] (View& v) { v.clickPage (View::Page::edit); });
    addButton (pageButtons, "page-fx",    "FX",      [] (View& v) { v.clickPage (View::Page::fx); });
    addButton (rightButtons, "right-assignments", "ASSIGNMENTS", [] (View& v) { v.right = View::RightPanel::assignments; });
    addButton (rightButtons, "right-presets",     "PRESETS",     [] (View& v) { v.right = View::RightPanel::presets; });

    scatterPage = std::make_unique<KnobPage> (processor, std::vector<std::pair<juce::String, juce::String>> {
        { ids::scTime, "Time" }, { ids::scSpread, "Spread" }, { ids::scGain, "Level" }, { ids::scPitch, "Pitch" } }, 4);
    scatterPage->setComponentID ("lower-scatter");
    globalPage = std::make_unique<GlobalPage> (processor);
    globalPage->setComponentID ("lower-global");
    envelopePage = std::make_unique<EnvelopePage> (processor);
    envelopePage->setComponentID ("lower-envelope");
    envelopePage->onSelect = [this] (int channel, bool pitch)
    {
        changeView ([channel, pitch] (View& v) { v.openEnvelope (channel, pitch); });
    };
    macroPage = std::make_unique<MacroPage> (processor);
    macroPage->setComponentID ("right-macros");
    presetTree.setComponentID ("right-preset-tree");
    addChildComponent (*scatterPage);
    addChildComponent (*globalPage);
    addChildComponent (*envelopePage);
    addChildComponent (*macroPage);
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
                                       "PITCH" + dot + channelShortName (view.lastSound) };
    for (int i = 0; i < tabButtons.size(); ++i)
    {
        auto* b = tabButtons[i];
        const bool envelope = i == (int) View::Tab::amp || i == (int) View::Tab::pitch;
        b->setButtonText (tabNames[i]);
        b->setColour (juce::TextButton::buttonOnColourId, envelope ? channelColour (view.lastSound) : textColour);
        b->setToggleState (i == (int) view.tab, juce::dontSendNotification);
        b->setEnabled (view.isTabEnabled ((View::Tab) i));
        b->setTooltip (b->isEnabled() ? juce::String() : soundOnly);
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
    envelopePage->setVisible (view.tab == View::Tab::amp || isPitch);
    if (envelopePage->isVisible())
        envelopePage->select (view.lastSound, isPitch);
    const bool showPresets = view.right == View::RightPanel::presets;
    macroPage->setVisible (! showPresets);
    presetTree.setVisible (showPresets);
    presetSource.setVisible (showPresets);
    savePresetButton.setVisible (showPresets);

    // Middle: GLOBAL has the filters of all channels. A sound channel has its filter next to the pages.
    auto area = middleArea;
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
            filters[ch]->setBounds (area.removeFromRight (filterWidth));
        }
    }
    pages.setVisible (! view.isGlobal());
    pages.setBounds (area);

    // A new selection opens the page that fits. After that, the user can open every page.
    const int selection = view.isGlobal() ? -1 : 2 * view.selected + (view.isPageActive (View::Page::fx) ? 1 : 0);
    if (selection >= 0 && selection != shownSelection)
    {
        const juce::String page = view.isMaster() ? "MASTER FX" : view.page == View::Page::fx ? "EQ"
                                  : view.selected == synthChannel ? "SYNTH" : "CONTROLS";
        pages.setCurrentTabIndex (pages.getTabNames().indexOf (page));
        shownSelection = selection;
    }

    updateHeading();
    repaint();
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
        text = "MASTER" + dot + "MASTER FX";
    else
    {
        juce::String name ("DRUM SYNTH");
        if (view.selected != synthChannel)
        {
            const auto data = processor.getLayerSample (view.selected);
            name = data != nullptr ? data->file.getFileNameWithoutExtension().toUpperCase() : juce::String ("NO SAMPLE");
        }
        text = channelShortName (view.selected) + dot + name + dot + (view.page == EditorViewState::Page::fx ? "FX" : "EDIT");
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
    envelopePage->refresh();
    macroPage->refresh();
    pumpPage->refresh();
    globalPage->refresh();
    updateHeading();
    presetLabel.setText (processor.getPresetName().toUpperCase(), juce::dontSendNotification);

    const auto& notes = processor.getLastImportNotes();
    importInfo.setText (notes.isEmpty() ? juce::String()
                                        : "Stacker import: " + juce::String (notes.size()) + " note(s) - hover for details",
                        juce::dontSendNotification);
    importInfo.setTooltip (notes.joinIntoString ("\n"));
}

juce::File DrumStaplerEditor::currentPresetRoot() const
{
    return presetSource.getSelectedId() == 2 ? processor.getStackerFolder().getChildFile ("Presets")
                                             : DrumStaplerProcessor::getPresetFolder();
}

void DrumStaplerEditor::updatePresetRoot()
{
    presetList.setDirectory (currentPresetRoot(), true, true);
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

    repaint (masterFader.getBounds().expanded (18, 10));
    scopeView.repaint();
}

void DrumStaplerEditor::fileDoubleClicked (const juce::File& file)
{
    if (file.existsAsFile() && ! processor.loadPresetFile (file))
        juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "DrumStapler", "Cannot read the preset.");
}

void DrumStaplerEditor::stepPreset (int direction)
{
    juce::Array<juce::File> presets;
    for (const auto& entry : juce::RangedDirectoryIterator (currentPresetRoot(), true, "*.dspreset;*.sk"))
        presets.add (entry.getFile());
    if (presets.isEmpty())
        return;

    struct ByPath
    {
        static int compareElements (const juce::File& a, const juce::File& b)
        {
            return a.getFullPathName().compareNatural (b.getFullPathName());
        }
    } sorter;
    presets.sort (sorter);

    int index = -1;
    for (int i = 0; i < presets.size(); ++i)
        if (presets[i].getFileNameWithoutExtension() == processor.getPresetName())
            index = i;
    index = index < 0 ? 0 : (index + direction + presets.size()) % presets.size();
    processor.loadPresetFile (presets[index]);
}

void DrumStaplerEditor::savePreset()
{
    const auto start = DrumStaplerProcessor::getPresetFolder().getChildFile (processor.getPresetName() + ".dspreset");
    chooser = std::make_unique<juce::FileChooser> ("Save preset", start, "*.dspreset");
    chooser->launchAsync (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::warnAboutOverwriting,
                          [this] (const juce::FileChooser& fc)
                          {
                              auto file = fc.getResult();
                              if (file == juce::File())
                                  return;
                              file = file.withFileExtension ("dspreset");
                              if (! processor.savePresetFile (file))
                                  juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon,
                                                                          "DrumStapler", "Cannot save the preset.");
                              presetList.refresh();
                          });
}

void DrumStaplerEditor::exportWav()
{
    const auto start = juce::File::getSpecialLocation (juce::File::userDocumentsDirectory)
                           .getChildFile ("DrumStapler").getChildFile (juce::File::createLegalFileName (processor.getPresetName()) + ".wav");
    chooser = std::make_unique<juce::FileChooser> ("Export hit as WAV", start, "*.wav");
    chooser->launchAsync (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::warnAboutOverwriting,
                          [this] (const juce::FileChooser& fc)
                          {
                              auto file = fc.getResult();
                              if (file == juce::File())
                                  return;
                              file = file.withFileExtension ("wav");
                              file.getParentDirectory().createDirectory();

                              juce::MemoryBlock state;
                              processor.getStateInformation (state);
                              const double sr = processor.getSampleRate() > 0.0 ? processor.getSampleRate() : 48000.0;
                              const auto hit = DrumStaplerProcessor::renderHitOffline (state, sr, 4.0, 110);
                              if (! DrumStaplerProcessor::writeWavFile (hit, sr, file))
                                  juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon,
                                                                          "DrumStapler", "Cannot write the WAV file.");
                          });
}
