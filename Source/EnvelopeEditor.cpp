#include "EnvelopeEditor.h"
#include "ValueText.h"
#include "PluginEditor.h"
#include "StackerCalibration.h"

using namespace ds;
using namespace ds::ui;

namespace
{
    // Colours: see Theme.h
    const juce::Colour& pageBg     = theme::panel;
    const juce::Colour& wellColour = theme::background;
    const juce::Colour& gridColour = theme::line;
    const juce::Colour& textColour = theme::text;
    const juce::Colour& dimText    = theme::dimText;

    constexpr float pointRadius = 5.0f;
    constexpr float hitRadius = 9.0f;
    constexpr float minLengthMs = 50.0f, maxLengthMs = 10000.0f;

    juce::Font uiFont (float size, bool bold = false) { return theme::font (size, bold); }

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

void EnvelopeGraph::setEnvelope (const LayerEnvelope& envelope, bool isPitch, juce::Colour c, bool synth, bool linear)
{
    env = envelope;
    env.shape.sanitise();
    pitch = isPitch;
    synthEnvelope = synth;
    linearGain = linear && ! isPitch;
    colour = c;
    repaint();
}

juce::Rectangle<float> EnvelopeGraph::plotArea() const
{
    return getLocalBounds().toFloat().reduced (10.0f, 8.0f).withTrimmedBottom (14.0f).withTrimmedLeft (30.0f);
}

// Amp: 0..1. Pitch: +/-24 semitones, or +/-48 when a point is outside; above 48 (imported synth
// pitch) the next multiple of 24. While a point is dragged the range stays as it was at the start.
float EnvelopeGraph::levelMax() const
{
    if (! pitch)
        return 1.0f;
    if (dragPoint >= 0 && dragLevelMax > 0.0f)
        return dragLevelMax;
    float peak = 0.0f;
    for (int i = 0; i < env.shape.numPoints; ++i)
        peak = juce::jmax (peak, std::abs (env.shape.level[(size_t) i]));
    if (peak <= 24.0f)
        return 24.0f;
    if (peak <= 48.0f)
        return 48.0f;
    return std::ceil (peak / 24.0f) * 24.0f;
}

float EnvelopeGraph::lineValueAt (float phase) const
{
    if (linearGain)
        return env.shape.stackerLinearAt (phase);
    if (! pitch)
        return env.shape.stackerGainAt (phase);
    if (synthEnvelope)
        return env.shape.stackerSemitonesAt (phase);
    return (float) (12.0 * std::log2 (env.shape.stackerSpeedAt (phase)));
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
    const auto line = colour;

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
    g.setFont (uiFont (11.0f));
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
        const float norm = (lineValueAt (phase) - levelMin()) / (levelMax() - levelMin());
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
    g.setColour (line.withAlpha (0.18f));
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
    dragPoint = -1;
    dragLevelMax = 0.0f;
    const float range = levelMax();    // the range before the drag; it stays until mouseUp
    dragPoint = pointAt (e.position);
    dragLevelMax = range;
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
    dragLevelMax = 0.0f;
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
    for (int ch = 0; ch < numSampleLayers; ++ch)
    {
        addSimple (ch, false, layerId (ch, ids::attack), "Attack");
        addSimple (ch, false, layerId (ch, ids::hold), "Hold");
        addSimple (ch, false, layerId (ch, ids::decay), "Decay");
    }
    addSimple (synthChannel, false, ids::synAttack, "Attack");
    addSimple (synthChannel, false, ids::synDecay, "Decay");
    addSimple (synthChannel, true, ids::synStartFreq, "Start Freq");
    // The semitones of the pitch shape are relative to End Freq.
    addSimple (synthChannel, true, ids::synEndFreq, "End Freq", true);
    addSimple (synthChannel, true, ids::synPitchDecay, "Pitch Decay");

    const juce::StringArray modeNames { "SIMPLE", "SHAPE", "OFF" };
    const juce::StringArray modeTips { "The simple controls set the envelope", "The points and lines in the graph set the envelope",
                                       "Amp: the sample plays to its end. Pitch: no pitch envelope." };
    for (const auto mode : { EnvelopeMode::simple, EnvelopeMode::shape, EnvelopeMode::off })
    {
        auto* b = modeButtons.add (new juce::TextButton (modeNames[(int) mode]));
        b->setComponentID ("env-mode-" + modeNames[(int) mode].toLowerCase());
        b->setTooltip (modeTips[(int) mode]);
        b->setColour (juce::TextButton::textColourOnId, theme::darkText);
        b->onClick = [this, mode] { store ([mode] (LayerEnvelope& e) { e.mode = mode; }); };
        if (mode == EnvelopeMode::off)
            b->setTooltip ("Amp: the sample plays to its end. Pitch: no pitch envelope. Noise: the noise uses DECAY or the AMP shape.");
        addChildComponent (b);
    }

    for (int k = 0; k < numEnvelopePageSlots; ++k)
    {
        auto* b = modEnvButtons.add (new juce::TextButton (envelopeSlotName (k)));
        b->setComponentID (k < numModEnvelopes ? "env-mod-" + juce::String (k + 1) : k == numModEnvelopes ? juce::String ("env-pump-delay")
                                                                                                         : juce::String ("env-pump-room"));
        b->setTooltip (k < numModEnvelopes ? "Mod envelope " + juce::String (k + 1) + ": a source of the modulation slots, restarts with each note"
                                           : envelopeSlotName (k) + ": the level of the " + returnName (k - numModEnvelopes).toLowerCase()
                                                 + " follows it (depth and loop: MASTER FX), restarts with each note");
        b->setColour (juce::TextButton::textColourOnId, theme::darkText);
        b->setColour (juce::TextButton::buttonOnColourId, textColour);
        b->onClick = [this, k] { if (onModEnvelopeChosen) onModEnvelopeChosen (k); };
        addChildComponent (b);
    }

    resetButton.setTooltip ("Sets the shape back to the default");
    resetButton.onClick = [this]
    {
        const bool isPitch = pitch, isNoiseEnvelope = noise || isPump(), isModEnvelope = modEnvelope >= 0 && ! isPump();
        store ([isPitch, isNoiseEnvelope, isModEnvelope] (LayerEnvelope& e)
        {
            const auto mode = e.mode;
            const float length = e.lengthMs;
            e = defaultEnvelope (isPitch);
            if (isNoiseEnvelope)
                e.shape = NoiseEnvelope().shape;     // also the pumps: Default.sk of Stacker, 1 -> 0.5 -> 0
            if (isModEnvelope)
            {
                // Default.sk of Stacker: 0 -> 1 at the middle -> 0.
                e.shape.numPoints = 3;
                e.shape.level = { 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f };
                e.shape.pos = { 0.0f, 0.5f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f };
                e.shape.curve.fill (0.5f);
            }
            e.mode = mode;
            e.lengthMs = length;
        });
    };
    addChildComponent (resetButton);

    loopButton.setClickingTogglesState (false);
    loopButton.setTooltip ("Starts the envelope again after its length, as long as the note plays");
    loopButton.setComponentID ("env-loop");
    loopButton.onClick = [this]
    {
        if (modEnvelope < 0 || isPump())
            return;
        auto set = processor.getEnvelopes();
        auto& m = set.mod[(size_t) modEnvelope];
        m.loop = ! m.loop;
        processor.setEnvelopes (set);
        processor.updateHostDisplay (juce::AudioProcessor::ChangeDetails().withNonParameterStateChanged (true));
        refresh();
    };
    addChildComponent (loopButton);

    lengthSlider.setVelocityBasedMode (false);
    setLengthRange();
    lengthSlider.textFromValueFunction = [this] (double v)
    {
        if (! lengthIsDivision)
            return "Length " + msText (v);
        const int step = juce::roundToInt (v);
        return "Length " + juce::String (stacker::noiseDivisionName (step)) + " "
               + msText (stacker::noiseEnvelopeBeats (step) * 60000.0 / processor.getTempo());
    };
    lengthSlider.valueFromTextFunction = [this] (const juce::String& text)
    {
        if (ds::isShownText (lengthSlider, text))
            return lengthSlider.getValue();
        // A time in ms or s; in the division mode the steps are chosen with the mouse.
        if (lengthIsDivision)
            return lengthSlider.getValue();
        auto typed = text.trim();
        if (typed.startsWithIgnoreCase ("length"))
            typed = typed.substring (6);
        const auto v = ds::parseValueInUnit (typed, "ms");
        return v.has_value() ? *v : lengthSlider.getValue();
    };
    lengthSlider.setColour (juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
    lengthSlider.setColour (juce::Slider::textBoxBackgroundColourId, juce::Colours::transparentBlack);
    lengthSlider.setTooltip ("Total length of the envelope");
    lengthSlider.onValueChange = [this]
    {
        if (lengthIsDivision)
        {
            const int step = juce::roundToInt (lengthSlider.getValue());
            auto set = processor.getEnvelopes();
            divisionEnvelope (set).division = step;
            processor.setEnvelopes (set);
            processor.updateHostDisplay (juce::AudioProcessor::ChangeDetails().withNonParameterStateChanged (true));
            refresh();
            return;
        }
        const float ms = (float) lengthSlider.getValue();
        store ([ms] (LayerEnvelope& e) { e.lengthMs = ms; });
    };
    lengthSlider.setComponentID ("env-length");
    resetButton.setComponentID ("env-reset");
    addChildComponent (lengthSlider);

    hintLabel.setText ("Drag points and lines. Double-click adds or deletes a point.", juce::dontSendNotification);
    hintLabel.setFont (uiFont (11.0f));
    hintLabel.setColour (juce::Label::textColourId, dimText);
    hintLabel.setJustificationType (juce::Justification::centredRight);
    addChildComponent (hintLabel);

    offLabel.setComponentID ("env-off-text");
    offLabel.setFont (uiFont (14.0f, true));
    offLabel.setColour (juce::Label::textColourId, textColour);
    offLabel.setJustificationType (juce::Justification::centred);
    addChildComponent (offLabel);

    graph.onChange = [this]
    {
        const auto shape = graph.getEnvelope().shape;
        store ([shape] (LayerEnvelope& e) { e.shape = shape; });
    };
    graph.setComponentID ("env-graph");
    addChildComponent (graph);

    refresh();
}

EnvelopePage::~EnvelopePage() = default;

void EnvelopePage::addSimple (int ch, bool isPitchEnvelope, const juce::String& paramId, const juce::String& name, bool alsoInShape)
{
    auto knob = std::make_unique<Knob> (processor.apvts, paramId, name, channelColour (ch), true, textColour);
    knob->setComponentID ("ctl-" + paramId);
    addChildComponent (*knob);
    simpleControls.push_back ({ ch, isPitchEnvelope, alsoInShape, std::move (knob) });
}

LayerEnvelope EnvelopePage::current (const EnvelopeSet& set) const
{
    if (! isDivisionEnvelope())
        return pitch ? set.pitch[(size_t) channel] : set.amp[(size_t) channel];
    const auto& d = divisionEnvelope (set);
    LayerEnvelope e;
    e.mode = d.mode;
    e.shape = d.shape;
    e.lengthMs = (float) (stacker::noiseEnvelopeBeats (d.division) * 60000.0 / processor.getTempo());
    return e;
}

void EnvelopePage::setLengthRange()
{
    lengthIsDivision = isDivisionEnvelope();
    if (lengthIsDivision)
    {
        lengthSlider.setSkewFactor (1.0);
        lengthSlider.setRange (0.0, (double) (numNoiseDivisions - 1), 1.0);
        lengthSlider.setTooltip ("Length of the envelope as a note value of the host tempo");
    }
    else
    {
        lengthSlider.setRange (minLengthMs, maxLengthMs, 1.0);
        lengthSlider.setSkewFactorFromMidPoint (500.0);
        lengthSlider.setTooltip ("Total length of the envelope");
    }
}

void EnvelopePage::store (const std::function<void (LayerEnvelope&)>& edit)
{
    auto set = processor.getEnvelopes();
    if (isDivisionEnvelope())
    {
        auto e = current (set);
        edit (e);
        auto& d = divisionEnvelope (set);
        d.mode = e.mode == EnvelopeMode::shape ? EnvelopeMode::shape : EnvelopeMode::off;
        d.shape = e.shape;
    }
    else
        edit (pitch ? set.pitch[(size_t) channel] : set.amp[(size_t) channel]);
    processor.setEnvelopes (set);
    processor.updateHostDisplay (juce::AudioProcessor::ChangeDetails().withNonParameterStateChanged (true));
    refresh();
}

void EnvelopePage::select (int newChannel, bool pitchEnvelope, bool noiseEnvelope, int newModEnvelope)
{
    channel = juce::jlimit (0, numChannels - 1, newChannel);
    modEnvelope = newModEnvelope >= 0 && newModEnvelope < numEnvelopePageSlots ? newModEnvelope : -1;
    noise = noiseEnvelope && channel == synthChannel && modEnvelope < 0;
    pitch = pitchEnvelope && ! noise && modEnvelope < 0;
    if (lengthIsDivision != isDivisionEnvelope())
        setLengthRange();
    refresh();
}

void EnvelopePage::refresh()
{
    const auto set = processor.getEnvelopes();
    const auto e = current (set);
    const bool division = isDivisionEnvelope();
    const auto colour = modEnvelope >= 0 ? textColour : channelColour (channel);
    shownMode = e.mode;
    const bool shape = shownMode == EnvelopeMode::shape;

    for (int i = 0; i < modeButtons.size(); ++i)
    {
        auto* b = modeButtons[i];
        b->setColour (juce::TextButton::buttonOnColourId, colour);
        b->setToggleState (i == (int) shownMode, juce::dontSendNotification);
        b->setVisible (division ? (EnvelopeMode) i != EnvelopeMode::simple : isEnvelopeModeAllowed (pitch, channel, (EnvelopeMode) i));
    }
    for (int k = 0; k < modEnvButtons.size(); ++k)
    {
        modEnvButtons[k]->setVisible (modEnvelope >= 0);
        modEnvButtons[k]->setToggleState (k == modEnvelope, juce::dontSendNotification);
    }
    for (auto& c : simpleControls)
        c.knob->setVisible (! division && c.channel == channel && c.pitch == pitch
                            && (shownMode == EnvelopeMode::simple || (shape && c.alsoInShape)));
    for (auto* c : std::initializer_list<juce::Component*> { &graph, &hintLabel, &lengthSlider, &resetButton })
        c->setVisible (shape);
    loopButton.setVisible (showsLoop());
    if (modEnvelope >= 0 && ! isPump())
    {
        loopButton.setColour (juce::TextButton::buttonOnColourId, colour);
        loopButton.setToggleState (set.mod[(size_t) modEnvelope].loop, juce::dontSendNotification);
    }

    const auto dot = juce::String::fromUTF8 (" \xc2\xb7 ");
    offLabel.setText ("OFF" + dot + (isPump() ? "No pump: the return keeps its level"
                                     : modEnvelope >= 0 ? "The slots of this envelope stay at 0"
                                     : noise ? "Noise uses DECAY, or the AMP shape" : pitch ? "No pitch envelope" : "Sample plays to its end"),
                      juce::dontSendNotification);
    offLabel.setVisible (shownMode == EnvelopeMode::off);

    lengthSlider.setColour (juce::Slider::thumbColourId, colour);
    lengthSlider.setColour (juce::Slider::textBoxTextColourId, colour);
    lengthSlider.setValue (division ? (double) divisionEnvelope (set).division : (double) e.lengthMs, juce::dontSendNotification);
    lengthSlider.updateText();
    resized();      // the visible parts depend on the mode

    // While the user drags, the graph has the newest values.
    if (! graph.isDragging())
        graph.setEnvelope (e, pitch, colour, channel == synthChannel && modEnvelope < 0, division);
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
    auto left = area.removeFromLeft (170);
    area.removeFromLeft (10);

    auto modeRow = left.removeFromTop (28).reduced (0, 1);
    int visible = showsLoop() ? 1 : 0;
    for (auto* b : modeButtons)
        visible += b->isVisible() ? 1 : 0;
    if (showsLoop())
        loopButton.setBounds (modeRow.removeFromRight (modeRow.getWidth() / visible--).reduced (1, 0));
    for (auto* b : modeButtons)
        if (b->isVisible())
            b->setBounds (modeRow.removeFromLeft (modeRow.getWidth() / visible--).reduced (1, 0));
    left.removeFromTop (8);
    auto lengthRow = left.removeFromTop (28);
    resetButton.setBounds (lengthRow.removeFromRight (56).reduced (0, 1));
    lengthSlider.setBounds (lengthRow.withTrimmedRight (4).reduced (0, 1));
    left.removeFromTop (8);
    if (modEnvelope >= 0)
    {
        // 1..4 in one row, the two pumps below
        auto row = left.removeFromTop (28).reduced (0, 1);
        const int w = row.getWidth() / numModEnvelopes;
        for (int k = 0; k < numModEnvelopes; ++k)
            modEnvButtons[k]->setBounds (row.removeFromLeft (w).reduced (1, 0));
        left.removeFromTop (4);
        row = left.removeFromTop (28).reduced (0, 1);
        const int pw = row.getWidth() / numReturns;
        for (int k = numModEnvelopes; k < modEnvButtons.size(); ++k)
            modEnvButtons[k]->setBounds (row.removeFromLeft (pw).reduced (1, 0));
        left.removeFromTop (8);
    }

    // SIMPLE has its controls in the main area, SHAPE has End Freq below the length.
    int numKnobs = 0;
    for (auto& c : simpleControls)
        numKnobs += c.knob->isVisible() ? 1 : 0;
    const int knobHeight = juce::jmin (100, area.getHeight());
    auto knobs = area.withSizeKeepingCentre (numKnobs * 120, knobHeight);
    for (auto& c : simpleControls)
        if (c.knob->isVisible())
            c.knob->setBounds (shownMode == EnvelopeMode::shape ? left.withHeight (juce::jmin (100, left.getHeight()))
                                                           : knobs.removeFromLeft (120));
    offLabel.setBounds (area);

    hintLabel.setBounds (area.removeFromBottom (14));
    graph.setBounds (area);
}
