#include "EnvelopeEditor.h"
#include "PluginEditor.h"

using namespace ds;
using namespace ds::ui;

namespace
{
    const juce::Colour pageBg     { 0xff26282c };
    const juce::Colour wellColour { 0xff1c1e21 };
    const juce::Colour gridColour { 0xff34373c };
    const juce::Colour textColour { 0xffdfe3ea };
    const juce::Colour dimText    { 0xff9198a3 };

    constexpr float pointRadius = 5.0f;
    constexpr float hitRadius = 9.0f;
    constexpr float minLengthMs = 50.0f, maxLengthMs = 10000.0f;

    juce::Font uiFont (float size, bool bold = false)
    {
        return juce::Font (juce::FontOptions (size, bold ? juce::Font::bold : juce::Font::plain));
    }

    juce::String msText (double ms)
    {
        return ms >= 1000.0 ? juce::String (ms / 1000.0, 2) + " s" : juce::String (juce::roundToInt (ms)) + " ms";
    }

    LayerEnvelope defaultEnvelope (bool pitch)
    {
        LayerEnvelope e;
        e.shape.numPoints = 3;
        if (pitch)
        {
            e.shape.level = { 12.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f };
            e.shape.pos   = { 0.0f, 0.25f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f };
            e.shape.curve[0] = 0.35f;
        }
        else
        {
            e.shape.level = { 1.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f };
            e.shape.pos   = { 0.0f, 0.1f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f };
        }
        return e;
    }
}

//==============================================================================
EnvelopeGraph::EnvelopeGraph()
{
    setMouseCursor (juce::MouseCursor::CrosshairCursor);
}

void EnvelopeGraph::setEnvelope (const LayerEnvelope& envelope, bool isPitch, juce::Colour c)
{
    env = envelope;
    env.shape.sanitise();
    pitch = isPitch;
    colour = c;
    repaint();
}

juce::Rectangle<float> EnvelopeGraph::plotArea() const
{
    return getLocalBounds().toFloat().reduced (10.0f, 8.0f).withTrimmedBottom (14.0f).withTrimmedLeft (30.0f);
}

// Amp: 0..1. Pitch: +/-24 semitones, or +/-48 when a point is outside.
float EnvelopeGraph::levelMax() const
{
    if (! pitch)
        return 1.0f;
    float peak = 0.0f;
    for (int i = 0; i < env.shape.numPoints; ++i)
        peak = juce::jmax (peak, std::abs (env.shape.level[(size_t) i]));
    return peak > 24.0f ? 48.0f : 24.0f;
}

float EnvelopeGraph::levelMin() const { return pitch ? -levelMax() : 0.0f; }

juce::Point<float> EnvelopeGraph::pointPosition (int index) const
{
    const auto area = plotArea();
    const float norm = (env.shape.level[(size_t) index] - levelMin()) / (levelMax() - levelMin());
    return { area.getX() + env.shape.pos[(size_t) index] * area.getWidth(), area.getBottom() - norm * area.getHeight() };
}

float EnvelopeGraph::levelAt (float y) const
{
    const auto area = plotArea();
    const float norm = juce::jlimit (0.0f, 1.0f, (area.getBottom() - y) / area.getHeight());
    return levelMin() + norm * (levelMax() - levelMin());
}

float EnvelopeGraph::positionAt (float x) const
{
    const auto area = plotArea();
    return juce::jlimit (0.0f, 1.0f, (x - area.getX()) / area.getWidth());
}

int EnvelopeGraph::pointAt (juce::Point<float> p) const
{
    int best = -1;
    float bestDistance = hitRadius;
    for (int i = 0; i < env.shape.numPoints; ++i)
    {
        const float d = pointPosition (i).getDistanceFrom (p);
        if (d <= bestDistance)
        {
            bestDistance = d;
            best = i;
        }
    }
    return best;
}

int EnvelopeGraph::segmentAt (float x) const
{
    const float position = positionAt (x);
    for (int i = 0; i + 1 < env.shape.numPoints; ++i)
        if (position >= env.shape.pos[(size_t) i] && position < env.shape.pos[(size_t) i + 1])
            return i;
    return -1;
}

void EnvelopeGraph::changed()
{
    env.shape.sanitise();
    repaint();
    if (onChange != nullptr)
        onChange();
}

bool EnvelopeGraph::insertPoint (float position, float level)
{
    auto& s = env.shape;
    if (s.numPoints >= maxEnvPoints)
        return false;

    position = juce::jlimit (0.0f, 1.0f, position);
    int index = s.numPoints;                       // behind the last point by default
    for (int i = 1; i < s.numPoints; ++i)
        if (position < s.pos[(size_t) i])
        {
            index = i;
            break;
        }

    for (int i = s.numPoints; i > index; --i)
    {
        s.level[(size_t) i] = s.level[(size_t) i - 1];
        s.pos[(size_t) i]   = s.pos[(size_t) i - 1];
        s.curve[(size_t) i] = s.curve[(size_t) i - 1];
    }
    s.level[(size_t) index] = juce::jlimit (levelMin(), levelMax(), level);
    s.pos[(size_t) index] = position;
    s.curve[(size_t) index] = 0.5f;
    ++s.numPoints;
    changed();
    return true;
}

bool EnvelopeGraph::removePoint (int index)
{
    auto& s = env.shape;
    if (index <= 0 || index >= s.numPoints || s.numPoints <= 2)
        return false;

    for (int i = index; i + 1 < s.numPoints; ++i)
    {
        s.level[(size_t) i] = s.level[(size_t) i + 1];
        s.pos[(size_t) i]   = s.pos[(size_t) i + 1];
        s.curve[(size_t) i] = s.curve[(size_t) i + 1];
    }
    --s.numPoints;
    // Unused entries keep valid positions.
    for (int i = s.numPoints; i < maxEnvPoints; ++i)
        s.pos[(size_t) i] = 1.0f;
    changed();
    return true;
}

void EnvelopeGraph::paint (juce::Graphics& g)
{
    g.setColour (wellColour);
    g.fillRoundedRectangle (getLocalBounds().toFloat(), 6.0f);

    const auto area = plotArea();
    const auto line = env.usesShape() ? colour : colour.withSaturation (0.15f).withAlpha (0.55f);

    // Grid: quarters of the time and of the level range
    g.setColour (gridColour);
    for (int i = 0; i <= 4; ++i)
    {
        const float x = area.getX() + area.getWidth() * (float) i / 4.0f;
        const float y = area.getY() + area.getHeight() * (float) i / 4.0f;
        g.drawVerticalLine (juce::roundToInt (x), area.getY(), area.getBottom());
        g.drawHorizontalLine (juce::roundToInt (y), area.getX(), area.getRight());
    }

    // Axis labels
    g.setFont (uiFont (10.0f));
    g.setColour (dimText);
    for (int i = 0; i <= 4; i += 2)
    {
        // The labels at the left and right end stay inside the plot.
        const float x = area.getX() + area.getWidth() * (float) i / 4.0f;
        const auto box = i == 0 ? juce::Rectangle<float> (x, area.getBottom() + 1.0f, 80.0f, 13.0f)
                       : i == 4 ? juce::Rectangle<float> (x - 80.0f, area.getBottom() + 1.0f, 80.0f, 13.0f)
                                : juce::Rectangle<float> (x - 40.0f, area.getBottom() + 1.0f, 80.0f, 13.0f);
        g.drawText (msText (env.lengthMs * (double) i / 4.0), box,
                    i == 0 ? juce::Justification::centredLeft
                           : (i == 4 ? juce::Justification::centredRight : juce::Justification::centred));
    }
    for (int i = 0; i <= 4; i += 2)
    {
        const float value = levelMax() - (levelMax() - levelMin()) * (float) i / 4.0f;
        const auto text = pitch ? (value > 0.0f ? "+" : "") + juce::String (juce::roundToInt (value))
                                : juce::String (juce::roundToInt (value * 100.0f)) + "%";
        g.drawText (text, juce::Rectangle<float> (0.0f, area.getY() + area.getHeight() * (float) i / 4.0f - 7.0f, area.getX() - 4.0f, 14.0f),
                    juce::Justification::centredRight);
    }

    // Curve, one value per pixel
    juce::Path path;
    const int steps = juce::jmax (2, juce::roundToInt (area.getWidth()));
    for (int i = 0; i <= steps; ++i)
    {
        const float phase = (float) i / (float) steps;
        const float norm = (env.shape.valueAt (phase) - levelMin()) / (levelMax() - levelMin());
        const float x = area.getX() + phase * area.getWidth();
        const float y = area.getBottom() - juce::jlimit (0.0f, 1.0f, norm) * area.getHeight();
        if (i == 0) path.startNewSubPath (x, y);
        else        path.lineTo (x, y);
    }

    const float baseY = pitch ? area.getCentreY() : area.getBottom();
    juce::Path fill (path);
    fill.lineTo (area.getRight(), baseY);
    fill.lineTo (area.getX(), baseY);
    fill.closeSubPath();
    g.setColour (line.withAlpha (env.usesShape() ? 0.18f : 0.08f));
    g.fillPath (fill);
    g.setColour (line);
    g.strokePath (path, juce::PathStrokeType (1.8f));

    for (int i = 0; i < env.shape.numPoints; ++i)
    {
        const auto p = pointPosition (i);
        const bool active = i == dragPoint || i == hoverPoint;
        g.setColour (wellColour);
        g.fillEllipse (juce::Rectangle<float> (pointRadius * 2.0f, pointRadius * 2.0f).withCentre (p));
        g.setColour (active ? line.brighter (0.5f) : line);
        g.drawEllipse (juce::Rectangle<float> (pointRadius * 2.0f, pointRadius * 2.0f).withCentre (p), active ? 2.4f : 1.6f);
    }

    if (! env.usesShape())
    {
        const juce::String text = env.mode == EnvelopeMode::simple ? "SIMPLE - THE SIMPLE CONTROLS ARE ACTIVE"
                                  : pitch ? "OFF - NO PITCH ENVELOPE" : "OFF - THE SAMPLE PLAYS TO ITS END";
        g.setColour (dimText);
        g.setFont (uiFont (11.0f, true));
        g.drawText (text, area.reduced (6.0f), juce::Justification::topRight);
    }
}

void EnvelopeGraph::mouseMove (const juce::MouseEvent& e)
{
    const int hover = pointAt (e.position);
    if (hover != hoverPoint)
    {
        hoverPoint = hover;
        repaint();
    }
}

void EnvelopeGraph::mouseExit (const juce::MouseEvent&)
{
    hoverPoint = -1;
    repaint();
}

void EnvelopeGraph::mouseDown (const juce::MouseEvent& e)
{
    dragPoint = pointAt (e.position);
    dragSegment = dragPoint < 0 ? segmentAt (e.position.x) : -1;
    if (dragSegment >= 0)
        dragStartCurve = env.shape.curve[(size_t) dragSegment];
    repaint();
}

void EnvelopeGraph::mouseDrag (const juce::MouseEvent& e)
{
    auto& s = env.shape;
    if (dragPoint >= 0)
    {
        const auto i = (size_t) dragPoint;
        s.level[i] = levelAt (e.position.y);
        if (dragPoint > 0)
        {
            const float upper = dragPoint + 1 < s.numPoints ? s.pos[i + 1] : 1.0f;
            s.pos[i] = juce::jlimit (s.pos[i - 1], upper, positionAt (e.position.x));
        }
        changed();
    }
    else if (dragSegment >= 0)
    {
        // The middle of the line follows the mouse: down = lower values in the middle.
        const auto i = (size_t) dragSegment;
        const float direction = s.level[i + 1] >= s.level[i] ? 1.0f : -1.0f;
        const float delta = (float) e.getDistanceFromDragStartY() / 160.0f;
        s.curve[i] = juce::jlimit (0.0f, 1.0f, dragStartCurve + direction * delta);
        changed();
    }
}

void EnvelopeGraph::mouseUp (const juce::MouseEvent&)
{
    dragPoint = dragSegment = -1;
    repaint();
}

void EnvelopeGraph::mouseDoubleClick (const juce::MouseEvent& e)
{
    const int hit = pointAt (e.position);
    if (hit >= 0)
        removePoint (hit);
    else if (plotArea().expanded (4.0f).contains (e.position))
        insertPoint (positionAt (e.position.x), levelAt (e.position.y));
}

//==============================================================================
EnvelopePage::EnvelopePage (DrumStaplerProcessor& p) : processor (p)
{
    const juce::StringArray names { "LAYER 1", "LAYER 2", "LAYER 3", "SYNTH" };
    for (int ch = 0; ch < numChannels; ++ch)
    {
        auto* b = channelButtons.add (new juce::TextButton (names[ch]));
        b->setColour (juce::TextButton::buttonOnColourId, channelColour (ch));
        b->setColour (juce::TextButton::textColourOnId, wellColour);
        b->onClick = [this, ch] { userSelect (ch, pitch); };
        addAndMakeVisible (b);
    }

    for (auto* b : { &ampButton, &pitchButton })
    {
        b->setColour (juce::TextButton::buttonOnColourId, textColour);
        b->setColour (juce::TextButton::textColourOnId, wellColour);
        addAndMakeVisible (b);
    }
    ampButton.onClick = [this] { userSelect (channel, false); };
    pitchButton.onClick = [this] { userSelect (channel, true); };

    const juce::StringArray modeNames { "SIMPLE", "SHAPE", "OFF" };
    const juce::StringArray modeTips { "The simple controls set the envelope", "The points and lines in the graph set the envelope",
                                       "Amp: the sample plays to its end. Pitch: no pitch envelope." };
    for (const auto mode : { EnvelopeMode::simple, EnvelopeMode::shape, EnvelopeMode::off })
    {
        auto* b = modeButtons.add (new juce::TextButton (modeNames[(int) mode]));
        b->setComponentID ("env-mode-" + modeNames[(int) mode].toLowerCase());
        b->setTooltip (modeTips[(int) mode]);
        b->setColour (juce::TextButton::textColourOnId, wellColour);
        b->onClick = [this, mode] { store ([mode] (LayerEnvelope& e) { e.mode = mode; }); };
        addChildComponent (b);
    }

    resetButton.setTooltip ("Sets the shape back to the default");
    resetButton.onClick = [this]
    {
        const bool isPitch = pitch;
        store ([isPitch] (LayerEnvelope& e)
        {
            const auto mode = e.mode;
            const float length = e.lengthMs;
            e = defaultEnvelope (isPitch);
            e.mode = mode;
            e.lengthMs = length;
        });
    };
    addAndMakeVisible (resetButton);

    lengthSlider.setRange (minLengthMs, maxLengthMs, 1.0);
    lengthSlider.setSkewFactorFromMidPoint (500.0);
    lengthSlider.setVelocityBasedMode (false);
    lengthSlider.textFromValueFunction = [] (double v) { return "Length " + msText (v); };
    lengthSlider.setColour (juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
    lengthSlider.setColour (juce::Slider::textBoxBackgroundColourId, juce::Colours::transparentBlack);
    lengthSlider.setTooltip ("Total length of the envelope");
    lengthSlider.onValueChange = [this]
    {
        const float ms = (float) lengthSlider.getValue();
        store ([ms] (LayerEnvelope& e) { e.lengthMs = ms; });
    };
    addAndMakeVisible (lengthSlider);

    hintLabel.setText ("Drag points and lines. Double-click adds or deletes a point.", juce::dontSendNotification);
    hintLabel.setFont (uiFont (10.0f));
    hintLabel.setColour (juce::Label::textColourId, dimText);
    hintLabel.setJustificationType (juce::Justification::centredRight);
    addAndMakeVisible (hintLabel);

    graph.onChange = [this]
    {
        const auto shape = graph.getEnvelope().shape;
        store ([shape] (LayerEnvelope& e) { e.shape = shape; });
    };
    addAndMakeVisible (graph);

    refresh();
}

LayerEnvelope& EnvelopePage::current (EnvelopeSet& set) const
{
    return pitch ? set.pitch[(size_t) channel] : set.amp[(size_t) channel];
}

void EnvelopePage::store (const std::function<void (LayerEnvelope&)>& edit)
{
    auto set = processor.getEnvelopes();
    edit (current (set));
    processor.setEnvelopes (set);
    processor.updateHostDisplay (juce::AudioProcessor::ChangeDetails().withNonParameterStateChanged (true));
    refresh();
}

void EnvelopePage::userSelect (int newChannel, bool pitchEnvelope)
{
    if (onSelect != nullptr)
        onSelect (newChannel, pitchEnvelope);
    else
        select (newChannel, pitchEnvelope);
}

void EnvelopePage::select (int newChannel, bool pitchEnvelope)
{
    channel = juce::jlimit (0, numChannels - 1, newChannel);
    pitch = pitchEnvelope;
    refresh();
}

void EnvelopePage::refresh()
{
    auto set = processor.getEnvelopes();
    const auto& e = current (set);
    const auto colour = channelColour (channel);

    for (int ch = 0; ch < channelButtons.size(); ++ch)
        channelButtons[ch]->setToggleState (ch == channel, juce::dontSendNotification);
    ampButton.setToggleState (! pitch, juce::dontSendNotification);
    pitchButton.setToggleState (pitch, juce::dontSendNotification);
    for (int i = 0; i < modeButtons.size(); ++i)
    {
        auto* b = modeButtons[i];
        b->setColour (juce::TextButton::buttonOnColourId, colour);
        b->setToggleState (i == (int) e.mode, juce::dontSendNotification);
        b->setVisible (isEnvelopeModeAllowed (pitch, channel, (EnvelopeMode) i));
    }
    resized();      // the number of visible mode buttons can change
    lengthSlider.setColour (juce::Slider::thumbColourId, colour);
    lengthSlider.setColour (juce::Slider::textBoxTextColourId, colour);
    lengthSlider.setValue (e.lengthMs, juce::dontSendNotification);

    // While the user drags, the graph has the newest values.
    if (! graph.isDragging())
        graph.setEnvelope (e, pitch, colour);
    else
        graph.repaint();
}

void EnvelopePage::paint (juce::Graphics& g)
{
    g.fillAll (pageBg);
}

void EnvelopePage::resized()
{
    auto area = getLocalBounds().reduced (14, 10);
    auto left = area.removeFromLeft (150);
    area.removeFromLeft (10);

    const int rowH = 22;
    for (auto* b : channelButtons)
        b->setBounds (left.removeFromTop (rowH).reduced (0, 2));
    left.removeFromTop (4);
    auto typeRow = left.removeFromTop (rowH).reduced (0, 2);
    ampButton.setBounds (typeRow.removeFromLeft (typeRow.getWidth() / 2).withTrimmedRight (2));
    pitchButton.setBounds (typeRow.withTrimmedLeft (2));
    left.removeFromTop (4);
    auto modeRow = left.removeFromTop (rowH).reduced (0, 2);
    int visible = 0;
    for (auto* b : modeButtons)
        visible += b->isVisible() ? 1 : 0;
    for (auto* b : modeButtons)
        if (b->isVisible())
            b->setBounds (modeRow.removeFromLeft (modeRow.getWidth() / visible--).reduced (1, 0));
    left.removeFromTop (6);
    auto lengthRow = left.removeFromTop (26);
    resetButton.setBounds (lengthRow.removeFromRight (48).reduced (0, 2));
    lengthSlider.setBounds (lengthRow.withTrimmedRight (4));

    hintLabel.setBounds (area.removeFromBottom (14));
    graph.setBounds (area);
}
