#include "ChannelPages.h"
#include "PluginEditor.h"

// Tooltip of a sample or impulse response that the project names but that could not be opened.
static juce::String missingMediaTooltip (const juce::String& reference, bool ambiguous, const juce::String& loadCommand)
{
    return juce::String (ambiguous ? "Several files of this name are in the library; none was picked.\n" : "The file was not found.\n")
           + reference + "\nThe project keeps this reference. " + loadCommand + " links a file again.";
}

using namespace ds;
using namespace ds::ui;

namespace
{
    // Colours and sizes: see Theme.h
    const juce::Colour& wellColour = theme::section;       // background of a section
    const juce::Colour& textColour = theme::text;
    const juce::Colour& dimText    = theme::dimText;

    constexpr int titleHeight = theme::titleHeight;
    constexpr int sectionGap = theme::sectionGap;

    juce::Font uiFont (float size, bool bold = false) { return theme::font (size, bold); }

    juce::String controlId (const juce::String& paramId) { return "ctl-" + paramId; }

    // Drop-down list with a name below
    class NamedChoice : public juce::Component
    {
    public:
        NamedChoice (juce::AudioProcessorValueTreeState& state, const juce::String& paramId, const juce::String& name,
                     const juce::StringArray& items, UnitSwitchPtr unit)
            : box (state, paramId, items)
        {
            box.setUnit (std::move (unit));
            if (auto* p = state.getParameter (paramId))
                box.setTooltip (p->getName (64));
            addAndMakeVisible (box);
            label.setText (name.toUpperCase(), juce::dontSendNotification);
            label.setFont (uiFont (11.0f, true));
            label.setJustificationType (juce::Justification::centred);
            label.setColour (juce::Label::textColourId, textColour);
            label.setInterceptsMouseClicks (false, false);
            addAndMakeVisible (label);
        }
        void resized() override
        {
            auto r = getLocalBounds().withSizeKeepingCentre (getWidth() - 6, 42);
            box.setBounds (r.removeFromTop (26));
            label.setBounds (r);
        }
    private:
        Choice box;
        juce::Label label;
    };

    // Switch that keeps its height inside a larger cell
    class ToggleCell : public juce::Component
    {
    public:
        ToggleCell (juce::AudioProcessorValueTreeState& state, const juce::String& paramId, const juce::String& name, juce::Colour colour,
                    UnitSwitchPtr unit)
            : button (state, paramId, name.toUpperCase(), colour)
        {
            button.setUnit (std::move (unit));
            addAndMakeVisible (button);
        }
        void resized() override { button.setBounds (getLocalBounds().withSizeKeepingCentre (juce::jmin (getWidth() - 6, 100), 26)); }
    private:
        ParamButton button;
    };
}

//==============================================================================
ControlSection::ControlSection (DrumStaplerProcessor& p, const juce::String& t, juce::Colour c, int cols, const juce::String& powerParamId)
    : processor (p), title (t), colour (c), columns (cols)
{
    if (powerParamId.isNotEmpty())
    {
        unit = std::make_shared<UnitSwitch> (p.apvts, powerParamId);
        titleButton = std::make_unique<UnitTitle> (unit, title, 12.0f, textColour, dimText);
        addAndMakeVisible (*titleButton);

        auto powerButton = std::make_unique<PowerButton> (p.apvts, powerParamId, colour);
        powerButton->setComponentID (controlId (powerParamId));
        powerButton->setTitle (title);
        powerButton->onStateChange = [this] { titleButton->repaint(); };
        addAndMakeVisible (*powerButton);
        power = std::move (powerButton);
    }
}

ControlSection::~ControlSection() = default;

void ControlSection::add (juce::Component* control, const juce::String& paramId)
{
    control->setComponentID (controlId (paramId));
    addAndMakeVisible (controls.add (control));
}

Knob& ControlSection::addKnob (const juce::String& paramId, const juce::String& name)
{
    return addKnob (paramId, name, colour);
}

Knob& ControlSection::addKnob (const juce::String& paramId, const juce::String& name, juce::Colour knobColour)
{
    auto* knob = new Knob (processor.apvts, paramId, name, knobColour, true, textColour);
    knob->setUnit (unit);
    add (knob, paramId);
    return *knob;
}

void ControlSection::addChoice (const juce::String& paramId, const juce::String& name, const juce::StringArray& items)
{
    add (new NamedChoice (processor.apvts, paramId, name, items, unit), paramId);
}

void ControlSection::addToggle (const juce::String& paramId, const juce::String& name)
{
    add (new ToggleCell (processor.apvts, paramId, name, colour, unit), paramId);
}

Knob& ControlSection::addOverlayKnob (const juce::String& paramId, const juce::String& name, int cell, juce::Colour knobColour)
{
    auto* knob = new Knob (processor.apvts, paramId, name, knobColour, true, textColour);
    knob->setUnit (unit);
    knob->setComponentID (controlId (paramId));
    knob->getProperties().set ("dsOverlay", true);
    addChildComponent (overlays.add (knob));
    overlayCells.push_back (cell);
    return *knob;
}

void ControlSection::placeOverlays()
{
    for (int i = 0; i < overlays.size(); ++i)
        if (juce::isPositiveAndBelow (overlayCells[(size_t) i], controls.size()))
            overlays[i]->setBounds (controls[overlayCells[(size_t) i]]->getBounds());
}

juce::Rectangle<int> ControlSection::getHeaderArea() const
{
    return getLocalBounds().withTrimmedTop (titleHeight).withHeight (headerHeight).reduced (10, 0);
}

void ControlSection::paint (juce::Graphics& g)
{
    g.setColour (wellColour);
    g.fillRoundedRectangle (getLocalBounds().toFloat(), 6.0f);
    if (titleButton == nullptr)
    {
        g.setColour (textColour);
        g.setFont (uiFont (12.0f, true));
        g.drawText (title, 12, 0, getWidth() - 24, titleHeight, juce::Justification::centredLeft);
    }
}

void ControlSection::resized()
{
    if (power != nullptr)
    {
        power->setBounds (8, 3, 24, 24);
        titleButton->setBounds (34, 3, titleButton->getIdealWidth(), 24);
    }
    if (controls.isEmpty())
        return;

    const auto area = getLocalBounds().withTrimmedTop (titleHeight + headerHeight).reduced (6, 2);
    const int rows = (controls.size() + columns - 1) / columns;
    const int w = area.getWidth() / columns;
    const int h = juce::jmin (100, area.getHeight() / rows);
    const int y0 = area.getY() + (area.getHeight() - rows * h) / 2;
    for (int i = 0; i < controls.size(); ++i)
        controls[i]->setBounds (area.getX() + (i % columns) * w, y0 + (i / columns) * h, w, h);
    placeOverlays();
}

//==============================================================================
SampleEditPage::SampleEditPage (DrumStaplerProcessor& p, int ch)
    : processor (p), channel (ch),
      sample (p, "SAMPLE", channelColour (ch), 3),
      tuning (p, "MIX AND TUNING", channelColour (ch), 3),
      stereo (p, "STEREO", channelColour (ch), 3, layerId (ch, ids::stereoOn)),
      width (p, "WIDTH", channelColour (ch), 2, layerId (ch, ids::widthOn)),
      delay (p, "DELAY", channelColour (ch), 1),
      loop (p, "LOOP", channelColour (ch), 2, layerId (ch, ids::loopOn)),
      menuButton (IconButton::Icon::menu, IconButton::channelMenuTip),
      prevButton (IconButton::Icon::previous, IconButton::previousSampleTip),
      nextButton (IconButton::Icon::next, IconButton::nextSampleTip),
      randomButton (IconButton::Icon::random, IconButton::randomSampleTip)
{
    sample.addKnob (layerId (ch, ids::start), "Start");
    sample.addKnob (layerId (ch, ids::end), "End").setTooltip ("End point in % of the file; passed over while the loop runs");
    sample.addKnob (layerId (ch, ids::velSens), "Velocity");
    sample.addToggle (layerId (ch, ids::reverse), "Reverse");
    sample.addToggle (channelId (ch, ids::channelKeyTrack), "Key Track");
    sample.setHeaderHeight (32);

    tuning.addKnob (layerId (ch, ids::pan), "Pan");
    tuning.addKnob (layerId (ch, ids::tune), "Tune");
    tuning.addKnob (layerId (ch, ids::fine), "Fine");
    // Sends to the delay and the room of MASTER (Stacker: send A and B of the mixer)
    tuning.addKnob (channelId (ch, ids::sendDelay), "Delay Send");
    tuning.addKnob (channelId (ch, ids::sendRoom), "Room Send");
    tuning.addToggle (layerId (ch, ids::normalise), "Normalise");

    stereo.addChoice (layerId (ch, ids::stereoMode), "Mode", stereoModeNames());
    stereo.addToggle (layerId (ch, ids::phaseLeft), "Phase L");
    stereo.addToggle (layerId (ch, ids::phaseRight), "Phase R");
    width.addKnob (layerId (ch, ids::width), "Width");
    width.addKnob (layerId (ch, ids::monoFreq), "Mono Below");
    delay.addKnob (layerId (ch, ids::sampleDelay), "L / R");
    // Loop as in Stacker: from the start to the loop end, back to the start, then on to the end point.
    loop.addKnob (layerId (ch, ids::loopEnd), "Loop End").setTooltip ("Loop end in % of the file; the loop jumps back to the start");
    loop.addKnob (layerId (ch, ids::loopRepeats), "Repeats").setTooltip ("Jumps back to the start; 0 = endless");

    for (auto* s : { &sample, &tuning, &stereo, &width, &delay, &loop })
        addAndMakeVisible (s);

    fileLabel.setFont (uiFont (12.0f, true));
    fileLabel.setColour (juce::Label::textColourId, channelColour (ch));
    fileLabel.setMinimumHorizontalScale (0.8f);
    fileLabel.setComponentID ("sample-file");
    addAndMakeVisible (fileLabel);

    struct Action { IconButton* button; const char* id; std::function<void()> SampleEditPage::* callback; };
    for (const auto& a : { Action { &menuButton, "sample-menu", &SampleEditPage::onMenu },
                           Action { &prevButton, "sample-previous", &SampleEditPage::onPrevious },
                           Action { &nextButton, "sample-next", &SampleEditPage::onNext },
                           Action { &randomButton, "sample-random", &SampleEditPage::onRandom } })
    {
        a.button->setComponentID (a.id);
        a.button->setTitle (channelShortName (ch) + ": " + a.button->getTooltip());
        a.button->onClick = [this, callback = a.callback]
        {
            if (this->*callback != nullptr)
                (this->*callback)();
        };
        addAndMakeVisible (a.button);
    }
    refresh();
}

void SampleEditPage::refresh()
{
    const auto data = processor.getLayerSample (channel);
    const auto missing = processor.getMissingSample (channel);
    if (data == nullptr && missing.isMissing())
    {
        fileLabel.setText ("Missing: " + juce::File (missing.reference).getFileName(), juce::dontSendNotification);
        fileLabel.setTooltip (missingMediaTooltip (missing.reference, missing.ambiguous, "Load Sample..."));
        return;
    }
    // A factory sample has no file: show its name, as the channel strip does.
    const bool factory = data != nullptr && data->factoryId.isNotEmpty();
    fileLabel.setText (data == nullptr ? juce::String ("No sample") : factory ? data->displayName() : data->file.getFileName(),
                       juce::dontSendNotification);
    fileLabel.setTooltip (data == nullptr ? juce::String()
                                          : factory ? data->displayName() + " (factory sample)" : data->file.getFullPathName());
}

void SampleEditPage::resized()
{
    auto area = getLocalBounds().reduced (10, 6);
    const int w = area.getWidth() - 2 * sectionGap;
    sample.setBounds (area.removeFromLeft (w * 26 / 100));
    area.removeFromLeft (sectionGap);
    tuning.setBounds (area.removeFromLeft (w * 30 / 100));
    area.removeFromLeft (sectionGap);
    // Stereo tools: STEREO and DELAY on top, WIDTH and LOOP below
    auto top = area.removeFromTop ((area.getHeight() - sectionGap) / 2);
    area.removeFromTop (sectionGap);
    delay.setBounds (top.removeFromRight (top.getWidth() / 4));
    top.removeFromRight (sectionGap);
    stereo.setBounds (top);
    loop.setBounds (area.removeFromRight ((area.getWidth() - sectionGap) / 2));
    area.removeFromRight (sectionGap);
    width.setBounds (area);

    auto bar = sample.getHeaderArea().translated (sample.getX(), sample.getY()).withSizeKeepingCentre (sample.getWidth() - 20, 26);
    for (auto* b : { &randomButton, &nextButton, &prevButton, &menuButton })
        b->setBounds (bar.removeFromRight (34).reduced (2, 0));
    fileLabel.setBounds (bar);
}

//==============================================================================
SynthEditPage::SynthEditPage (DrumStaplerProcessor& p)
    : processor (p),
      unit (std::make_shared<UnitSwitch> (p.apvts, ids::synOn)),
      title (unit, "SYNTH", 13.0f, textColour, dimText),
      osc (p, "OSC", channelColour (synthChannel), 2),
      noise (p, "NOISE", channelColour (synthChannel), 3),
      tuning (p, "MIX AND TUNING", channelColour (synthChannel), 3)
{
    auto powerButton = std::make_unique<PowerButton> (p.apvts, ids::synOn, channelColour (synthChannel));
    powerButton->setComponentID (controlId (ids::synOn));
    powerButton->setTitle ("SYNTH");
    powerButton->onStateChange = [this] { title.repaint(); };
    addAndMakeVisible (*powerButton);
    power = std::move (powerButton);
    addAndMakeVisible (title);

    // OSC and NOISE switch the synth on. Pan, tuning, velocity and key track do not.
    osc.setUnit (unit);
    noise.setUnit (unit);

    // Two columns, so that the names in the lists fit
    osc.addKnob (ids::synWave, "Wave");
    osc.addKnob (ids::synOsc, "Osc");
    osc.addKnob (ids::synDrive, "Drive");
    osc.addKnob (ids::synClick, "Click");

    noise.addKnob (ids::synNoise, "Noise");
    noiseDecay = &noise.addKnob (ids::synNoiseDecay, "Decay");
    noise.addChoice (ids::synNoiseMode, "Filter", noiseModeNames());
    noise.addKnob (ids::synNoiseTone, "Tone");
    noise.addKnob (ids::synNoiseRes, "Resonance");
    noise.addKnob (ids::synNoiseColour, "Colour");
    noise.addKnob (ids::synNoiseWidth, "Width");

    tuning.addKnob (ids::synPan, "Pan");
    tuning.addKnob (ids::synTune, "Tune");
    tuning.addKnob (ids::synVelSens, "Velocity");
    tuning.addKnob (channelId (synthChannel, ids::sendDelay), "Delay Send");
    tuning.addKnob (channelId (synthChannel, ids::sendRoom), "Room Send");
    tuning.addToggle (channelId (synthChannel, ids::channelKeyTrack), "Key Track");

    for (auto* s : { &osc, &noise, &tuning })
        addAndMakeVisible (s);
    refresh();
}

void SynthEditPage::refresh()
{
    // The noise follows its own envelope, or the amp envelope in SHAPE mode (see DrumVoice.cpp).
    const auto envs = processor.getEnvelopes();
    if (envs.noise.usesShape())
        noiseDecay->setAvailable (false, "Noise follows its own envelope (NOISE tab)");
    else
        noiseDecay->setAvailable (! envs.amp[(size_t) synthChannel].usesShape(), "Noise follows the AMP envelope in SHAPE mode");
}

void SynthEditPage::paint (juce::Graphics& g)
{
    // SYNTH is above OSC and NOISE, because its switch acts on both.
    g.setColour (channelColour (synthChannel).withAlpha (0.6f));
    g.fillRect (osc.getX(), power->getBottom() + 1, noise.getRight() - osc.getX(), 2);
}

void SynthEditPage::resized()
{
    auto area = getLocalBounds().reduced (10, 6);
    auto right = area.removeFromRight (area.getWidth() * 30 / 100);
    area.removeFromRight (sectionGap);
    tuning.setBounds (right);

    const auto titleRow = area.removeFromTop (26);
    power->setBounds (titleRow.withWidth (26));
    title.setBounds (titleRow.withTrimmedLeft (30).withWidth (title.getIdealWidth()));
    area.removeFromTop (6);
    // NOISE has 7 controls in 3 columns, OSC 4 in 2: NOISE gets the larger part.
    osc.setBounds (area.removeFromLeft ((area.getWidth() - sectionGap) * 2 / 5));
    area.removeFromLeft (sectionGap);
    noise.setBounds (area);
}

//==============================================================================
ChannelFxPage::ChannelFxPage (DrumStaplerProcessor& p, int ch)
    : clip (p, "CLIP FILTER", channelColour (ch), 4, channelId (ch, ids::clipOn)),
      eq (p, "EQ", channelColour (ch), 4, channelId (ch, ids::eqOn))
{
    clip.addChoice (channelId (ch, ids::clipFilterMode), "Filter", clipFilterModeNames());
    clip.addKnob (channelId (ch, ids::clipCutoff), "Cutoff");
    clip.addKnob (channelId (ch, ids::clipRes), "Resonance");
    clip.addToggle (channelId (ch, ids::clipPost), "Post");
    clip.addChoice (channelId (ch, ids::clipModel), "Model", clipModelNames());
    clip.addKnob (channelId (ch, ids::clipDrive), "Drive");
    clip.addKnob (channelId (ch, ids::clipMix), "Mix");

    eq.addChoice (channelId (ch, ids::eq1Mode), "1 Type", eqModeNames());
    eq.addKnob (channelId (ch, ids::eq1Freq), "1 Freq");
    eq.addKnob (channelId (ch, ids::eq1Gain), "1 Gain");
    eq.addKnob (channelId (ch, ids::eq1Q), "1 Q");
    eq.addChoice (channelId (ch, ids::eq2Mode), "2 Type", eqModeNames());
    eq.addKnob (channelId (ch, ids::eq2Freq), "2 Freq");
    eq.addKnob (channelId (ch, ids::eq2Gain), "2 Gain");
    eq.addKnob (channelId (ch, ids::eq2Q), "2 Q");

    addAndMakeVisible (clip);
    addAndMakeVisible (eq);
}

void ChannelFxPage::resized()
{
    auto area = getLocalBounds().reduced (10, 6);
    clip.setBounds (area.removeFromLeft ((area.getWidth() - sectionGap) / 2));
    area.removeFromLeft (sectionGap);
    eq.setBounds (area);
}

//==============================================================================
ChannelModPage::ChannelModPage (DrumStaplerProcessor& p, int ch)
    : digitize (p, "DIGITIZE", channelColour (ch), 2, channelId (ch, ids::dgOn)),
      flanger (p, "FLANGER", channelColour (ch), 7, channelId (ch, ids::flOn)),
      modShift (p, "MOD SHIFT", channelColour (ch), 3, channelId (ch, ids::msOn))
{
    // In the order of the chain: Digitize (first of all inserts), Flanger, Mod Shift.
    digitize.addKnob (channelId (ch, ids::dgBits), "Bits");
    digitize.addKnob (channelId (ch, ids::dgRate), "Rate");
    digitize.addKnob (channelId (ch, ids::dgNoise), "Noise");
    digitize.addKnob (channelId (ch, ids::dgMix), "Mix");
    addAndMakeVisible (digitize);

    flanger.addChoice (channelId (ch, ids::flMode), "Mode", flangerModeNames());
    flanger.addKnob (channelId (ch, ids::flDelay), "Delay");
    flanger.addKnob (channelId (ch, ids::flDepth), "Depth");
    flanger.addKnob (channelId (ch, ids::flFeedback), "Feedback");
    flanger.addToggle (channelId (ch, ids::flNegative), "Negative");
    flanger.addKnob (channelId (ch, ids::flMix), "Mix");
    flanger.addToggle (channelId (ch, ids::flRetrig), "Retrigger");
    flanger.addChoice (channelId (ch, ids::flShape), "Shape", flangerShapeNames());
    flanger.addKnob (channelId (ch, ids::flPeriod), "Period");
    flanger.addToggle (channelId (ch, ids::flSync), "Sync");
    flanger.addChoice (channelId (ch, ids::flNote), "Note", flangerNoteNames());
    flanger.addToggle (channelId (ch, ids::flTriplet), "Triplet");
    flanger.addKnob (channelId (ch, ids::flPhase), "Phase");
    addAndMakeVisible (flanger);

    modShift.addChoice (channelId (ch, ids::msMode), "Mode", modShiftModeNames());
    modShift.addChoice (channelId (ch, ids::msSource), "Carrier", modShiftSourceNames());
    modShift.addKnob (channelId (ch, ids::msMix), "Mix");
    modShift.addKnob (channelId (ch, ids::msFreq), "Freq");
    modShift.addKnob (channelId (ch, ids::msNote), "Note");
    addAndMakeVisible (modShift);
}

void ChannelModPage::resized()
{
    auto area = getLocalBounds().reduced (10, 6);
    // Digitize has 2 columns, the flanger 7, Mod Shift 3: split the width in that ratio.
    const int columnWidth = (area.getWidth() - 2 * sectionGap) / 12;
    digitize.setBounds (area.removeFromLeft (2 * columnWidth));
    area.removeFromLeft (sectionGap);
    flanger.setBounds (area.removeFromLeft (7 * columnWidth));
    area.removeFromLeft (sectionGap);
    modShift.setBounds (area);
}

//==============================================================================
namespace
{
    const juce::Colour& masterColour = theme::text;
}

MasterPage::MasterPage (DrumStaplerProcessor& p)
    : processor (p),
      drive (p, "DRIVE", masterColour, 2),
      eq (p, "EQ", masterColour, 4),
      compressor (p, "COMPRESSOR", masterColour, 6),
      exportSection (p, "EXPORT", masterColour, 1),
      space (p, "SPACE", masterColour, 16),
      impulse (p, "IMPULSE RESPONSE", masterColour, 4)
{
    drive.addKnob (ids::fxDrive, "Drive");
    drive.addKnob (ids::fxDriveMix, "Mix");

    eq.addKnob (ids::fxLow, "Low");
    eq.addKnob (ids::fxMid, "Mid");
    eq.addKnob (ids::fxMidFreq, "Mid Freq");
    eq.addKnob (ids::fxHigh, "High");

    compressor.addKnob (ids::fxCompThr, "Threshold");
    compressor.addKnob (ids::fxCompRatio, "Ratio");
    compressor.addKnob (ids::fxCompAtk, "Attack");
    compressor.addKnob (ids::fxCompRel, "Release");
    compressor.addKnob (ids::fxCompMakeup, "Makeup");
    compressor.addKnob (ids::fxCompMix, "Mix");

    // Delay, ducking and room: the Stacker import uses them, so they are not part of FX ACTIVE.
    space.addToggle (ids::pDelaySyncOn, "Sync");
    space.addChoice (ids::pDelaySync, "Delay Time", delaySyncNames());
    delayFree = &space.addKnob (ids::pDelayFree, "Time Free");
    space.addChoice (ids::pDelayMode, "Mode", delayModeNames());
    delayFb = &space.addKnob (ids::pDelayFb, "Feedback");
    delayShape = &space.addOverlayKnob (ids::pDelayShape, "Shape", 4, masterColour);
    delayShape->setTooltip ("Count mode: the level of the echoes falls (left) or rises (right); middle: all at full level");
    delayEchoes = &space.addKnob (ids::pDelayEchoes, "Echoes");
    space.addKnob (ids::pDelayWidth, "Width");
    space.addKnob (ids::pDelayTone, "Tone");
    space.addKnob (ids::pDelayModDepth, "Depth").setTooltip ("Delay modulation: depth (swing up to 62.5 ms in Fade, 25 ms in Count)");
    space.addKnob (ids::pDelayModRate, "Rate").setTooltip ("Delay modulation: rate (0.01 to 10 Hz, free running)");
    space.addKnob (ids::pDelayMix, "Delay Mix");
    space.addKnob (ids::pDuck, "Ducking");
    space.addKnob (ids::pDuckRel, "Duck Release");
    space.addKnob (ids::pRoomSize, "Size");
    space.addKnob (ids::pRoomDamp, "Damp");
    space.addKnob (ids::pRoomMix, "Room Mix");

    // How the impulse response is played (Stacker: Hi Pass, Tune, Start and End of the impulse)
    impulse.addChoice (ids::pRoomHiPass, "High Pass", impulseHighPassNames());
    impulse.addChoice (ids::pRoomTune, "Speed", impulseTuneNames());
    impulse.addKnob (ids::pRoomStart, "Start");
    impulse.addKnob (ids::pRoomEnd, "End");

    if (auto* syncParam = p.apvts.getParameter (ids::pDelaySyncOn))
    {
        syncWatcher = std::make_unique<juce::ParameterAttachment> (*syncParam, [this] (float value)
        {
            const bool sync = value > 0.5f;
            delayFree->setAvailable (! sync, "Sync is on: the delay uses the note value");
            if (auto* noteValue = space.findChildWithID ("ctl-" + ids::pDelaySync))
            {
                noteValue->setEnabled (sync);
                noteValue->setAlpha (sync ? 1.0f : 0.4f);
                noteValue->setHelpText (sync ? juce::String() : "Sync is off: the delay uses the free time");
            }
        });
        syncWatcher->sendInitialUpdate();
    }

    if (auto* modeParam = p.apvts.getParameter (ids::pDelayMode))
    {
        modeWatcher = std::make_unique<juce::ParameterAttachment> (*modeParam, [this] (float value)
        {
            const bool count = (int) std::lround (value) == 1;
            // Count: SHAPE takes the place of FEEDBACK.
            delayFb->setVisible (! count);
            delayShape->setVisible (count);
            delayEchoes->setAvailable (count, "Fade mode: the feedback sets how the echos fade");
        });
        modeWatcher->sendInitialUpdate();
    }

    impulse.setHeaderHeight (30);
    exportSection.setHeaderHeight (40);
    for (auto* s : { &drive, &eq, &compressor, &exportSection, &space, &impulse })
        addAndMakeVisible (s);

    exportButton.setComponentID ("master-export");
    exportButton.setTooltip ("Export the current hit as a WAV file");
    exportButton.onClick = [this]
    {
        if (onExport != nullptr)
            onExport();
    };
    addAndMakeVisible (exportButton);

    chooseImpulse = [this] (FileCallback callback)
    {
        const auto current = processor.getImpulseFile();
        chooser = std::make_unique<juce::FileChooser> ("Choose an impulse response",
                                                       current.existsAsFile() ? current.getParentDirectory() : processor.getLibraryFolder(),
                                                       audioWildcard);
        chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                              [callback] (const juce::FileChooser& fc) { callback (fc.getResult()); });
    };
    loadImpulseButton.setComponentID ("master-ir-load");
    loadImpulseButton.setTooltip ("Load an impulse response for the room");
    loadImpulseButton.onClick = [this]
    {
        chooseImpulse ([this] (const juce::File& file)
        {
            if (file.existsAsFile())
                processor.loadImpulse (file);
        });
    };
    removeImpulseButton.setComponentID ("master-ir-remove");
    removeImpulseButton.setTooltip ("Remove the impulse response: the algorithmic room is used");
    removeImpulseButton.onClick = [this] { processor.loadImpulse ({}); };
    impulseLabel.setComponentID ("master-ir-name");
    impulseLabel.setFont (uiFont (11.5f));
    impulseLabel.setColour (juce::Label::textColourId, textColour);
    impulseLabel.setJustificationType (juce::Justification::topLeft);
    for (auto* c : { (juce::Component*) &loadImpulseButton, (juce::Component*) &removeImpulseButton, (juce::Component*) &impulseLabel })
        addAndMakeVisible (c);
    refresh();
}

void MasterPage::refresh()
{
    const auto f = processor.getImpulseFile();
    const bool loaded = f.existsAsFile();
    const auto missing = processor.getMissingImpulse();
    if (! loaded && missing.isMissing())
    {
        impulseLabel.setText ("Missing IR: " + juce::File (missing.reference).getFileNameWithoutExtension(), juce::dontSendNotification);
        impulseLabel.setTooltip (missingMediaTooltip (missing.reference, missing.ambiguous, "Load IR"));
        removeImpulseButton.setEnabled (true);   // removing ends the missing reference
        return;
    }
    impulseLabel.setText (loaded ? f.getFileNameWithoutExtension() : juce::String ("No IR: algorithmic room"), juce::dontSendNotification);
    impulseLabel.setTooltip (loaded ? f.getFullPathName() : juce::String());
    removeImpulseButton.setEnabled (loaded);
}

void MasterPage::resized()
{
    auto area = getLocalBounds().reduced (10, 6);
    auto top = area.removeFromTop ((area.getHeight() - sectionGap) / 2);
    area.removeFromTop (sectionGap);

    // 2 + 4 + 6 knobs and the export button
    const int unit = (top.getWidth() - 3 * sectionGap - 150) / 12;
    drive.setBounds (top.removeFromLeft (2 * unit));
    top.removeFromLeft (sectionGap);
    eq.setBounds (top.removeFromLeft (4 * unit));
    top.removeFromLeft (sectionGap);
    compressor.setBounds (top.removeFromLeft (6 * unit));
    top.removeFromLeft (sectionGap);
    exportSection.setBounds (top);

    impulse.setBounds (area.removeFromRight (296));
    area.removeFromRight (sectionGap);
    space.setBounds (area);

    // In the even SPACE grid the note value ("1/128D") and the mode ("Count") do not fit:
    // these two menus get 1.5 columns, the knobs share the rest. Rows and heights stay as they are.
    {
        juce::Array<juce::Component*> cells;
        for (auto* c : space.getChildren())
            if (c->getComponentID().startsWith ("ctl-") && ! c->getProperties().contains ("dsOverlay"))
                cells.add (c);
        const auto isMenu = [] (const juce::Component* c)
        {
            return c->getComponentID() == "ctl-" + ids::pDelaySync || c->getComponentID() == "ctl-" + ids::pDelayMode;
        };
        if (! cells.isEmpty())
        {
            float units = 0.0f;
            for (auto* c : cells)
                units += isMenu (c) ? 1.5f : 1.0f;
            const int x0 = cells.getFirst()->getX();
            const float unitWidth = (float) (cells.getLast()->getRight() - x0) / units;
            float x = (float) x0;
            for (auto* c : cells)
            {
                const float w = unitWidth * (isMenu (c) ? 1.5f : 1.0f);
                c->setBounds (juce::roundToInt (x), c->getY(), juce::roundToInt (x + w) - juce::roundToInt (x), c->getHeight());
                x += w;
            }
        }
    }

    space.placeOverlays();

    // IMPULSE RESPONSE: the two menus get 1.5 columns as well.
    {
        juce::Array<juce::Component*> cells;
        for (auto* c : impulse.getChildren())
            if (c->getComponentID().startsWith ("ctl-"))
                cells.add (c);
        const auto isMenu = [] (const juce::Component* c)
        {
            return c->getComponentID() == "ctl-" + ids::pRoomHiPass || c->getComponentID() == "ctl-" + ids::pRoomTune;
        };
        if (! cells.isEmpty())
        {
            float units = 0.0f;
            for (auto* c : cells)
                units += isMenu (c) ? 1.5f : 1.0f;
            const int x0 = cells.getFirst()->getX();
            const float unitWidth = (float) (cells.getLast()->getRight() - x0) / units;
            float x = (float) x0;
            for (auto* c : cells)
            {
                const float w = unitWidth * (isMenu (c) ? 1.5f : 1.0f);
                c->setBounds (juce::roundToInt (x), c->getY(), juce::roundToInt (x + w) - juce::roundToInt (x), c->getHeight());
                x += w;
            }
        }
    }

    exportButton.setBounds (exportSection.getHeaderArea().translated (exportSection.getX(), exportSection.getY())
                                .withSizeKeepingCentre (exportSection.getWidth() - 24, 28));
    // One row: load, remove and the name of the file; the controls below.
    auto buttons = impulse.getHeaderArea().translated (impulse.getX(), impulse.getY()).withHeight (28);
    loadImpulseButton.setBounds (buttons.removeFromLeft (84));
    buttons.removeFromLeft (6);
    removeImpulseButton.setBounds (buttons.removeFromLeft (72));
    buttons.removeFromLeft (8);
    impulseLabel.setBounds (buttons.withTrimmedTop (7));
}

//==============================================================================
ReturnsPage::Row::Row (DrumStaplerProcessor& p, int r)
    : filter (p, returnName (r).toUpperCase() + " FILTER", masterColour, 5, returnId (r, ids::filterOn)),
      eq (p, returnName (r).toUpperCase() + " EQ", masterColour, 4, returnId (r, ids::eqOn)),
      pump (p, r == 0 ? "DELAY PUMP" : "ROOM PUMP", masterColour, 2)
{
    filter.addKnob (returnId (r, ids::lowCut), "Low Cut");
    filter.addKnob (returnId (r, ids::lowRes), "Low Rez");
    filter.addKnob (returnId (r, ids::highCut), "High Cut");
    filter.addKnob (returnId (r, ids::highRes), "High Rez");
    filter.addChoice (returnId (r, ids::filterSlope), "Slope", filterSlopeNames());

    eq.addChoice (returnId (r, ids::eq1Mode), "Type", eqModeNames());
    eq.addKnob (returnId (r, ids::eq1Freq), "Freq");
    eq.addKnob (returnId (r, ids::eq1Gain), "Gain");
    eq.addKnob (returnId (r, ids::eq1Q), "Q");

    pump.addKnob (returnId (r, ids::pumpDepth), "Depth")
        .setTooltip ("Pump: the return follows its envelope (MOD ENV). 0 = no pump, 1 = the full envelope");
    pump.addToggle (returnId (r, ids::pumpLoop), "Loop");
    shapeButton.setComponentID (r == 0 ? "returns-pump-delay" : "returns-pump-room");
    shapeButton.setTooltip ("Show the envelope of this pump in MOD ENV");
}

ReturnsPage::ReturnsPage (DrumStaplerProcessor& p)
{
    for (int r = 0; r < 2; ++r)
    {
        rows[(size_t) r] = std::make_unique<Row> (p, r);
        auto& row = *rows[(size_t) r];
        for (auto* c : { (juce::Component*) &row.filter, (juce::Component*) &row.eq, (juce::Component*) &row.pump,
                         (juce::Component*) &row.shapeButton })
            addAndMakeVisible (c);
        row.shapeButton.onClick = [this, r]
        {
            if (onEditPump != nullptr)
                onEditPump (r);
        };
    }
}

void ReturnsPage::resized()
{
    auto area = getLocalBounds().reduced (10, 6);
    const int rowHeight = (area.getHeight() - sectionGap) / 2;
    for (auto& rowPtr : rows)
    {
        auto& row = *rowPtr;
        auto line = area.removeFromTop (rowHeight);
        area.removeFromTop (sectionGap);
        // 5 + 4 + 2 columns
        const int unit = (line.getWidth() - 2 * sectionGap) / 11;
        row.filter.setBounds (line.removeFromLeft (5 * unit));
        line.removeFromLeft (sectionGap);
        row.eq.setBounds (line.removeFromLeft (4 * unit));
        line.removeFromLeft (sectionGap);
        row.pump.setBounds (line);
        // In the title row, on the right
        row.shapeButton.setBounds (row.pump.getRight() - 8 - 92, row.pump.getY() + 4, 92, 22);
    }
}

//==============================================================================
ScatterPage::ScatterPage (DrumStaplerProcessor& p)
    : offsets (p, "SCATTER", textColour, 5),
      humanize (p, "HUMANIZE", masterColour, 4)
{
    for (int ch = 0; ch < numChannels; ++ch)
    {
        const auto id = ch == synthChannel ? ids::synOffset : layerId (ch, ids::offset);
        offsets.addKnob (id, channelShortName (ch), channelColour (ch)).setTooltip (channelShortName (ch) + ": fixed start offset of this channel");
    }
    // SYNC: the offsets in beats of the host tempo, as Scatter with tempo sync in Stacker. Its knobs take the cells.
    offsets.addToggle (ids::scSync, "Sync");
    for (int ch = 0; ch < numChannels; ++ch)
    {
        const auto id = ch == synthChannel ? ids::synOffsetBeats : layerId (ch, ids::offsetBeats);
        syncKnobs.add (&offsets.addOverlayKnob (id, channelShortName (ch), ch, channelColour (ch)));
        syncKnobs.getLast()->setTooltip (channelShortName (ch) + ": fixed start offset in beats of the host tempo");
    }
    if (auto* syncParam = p.apvts.getParameter (ids::scSync))
    {
        syncWatcher = std::make_unique<juce::ParameterAttachment> (*syncParam, [this] (float value)
        {
            const bool sync = value > 0.5f;
            for (int ch = 0; ch < numChannels; ++ch)
            {
                const auto id = ch == synthChannel ? ids::synOffset : layerId (ch, ids::offset);
                if (auto* msKnob = offsets.findChildWithID ("ctl-" + id))
                    msKnob->setVisible (! sync);
                syncKnobs[ch]->setVisible (sync);
            }
        });
        syncWatcher->sendInitialUpdate();
    }

    // Spread can also give an ordered pattern, so the text must not say that everything is random.
    const juce::String tip ("HUMANIZE: variation per hit, added to the fixed offsets");
    humanize.addKnob (ids::scTime, "Time").setTooltip (tip);
    humanize.addKnob (ids::scSpread, "Spread").setTooltip (tip);
    humanize.addKnob (ids::scGain, "Level").setTooltip (tip);
    humanize.addKnob (ids::scPitch, "Pitch").setTooltip (tip);
    humanize.setHeaderHeight (18);

    humanizeText.setText ("Variation per hit, added to the fixed offsets", juce::dontSendNotification);
    humanizeText.setFont (uiFont (11.0f));
    humanizeText.setColour (juce::Label::textColourId, dimText);
    humanizeText.setInterceptsMouseClicks (false, false);

    addAndMakeVisible (offsets);
    addAndMakeVisible (humanize);
    addAndMakeVisible (humanizeText);
}

void ScatterPage::resized()
{
    auto area = getLocalBounds().reduced (10, 8);
    offsets.setBounds (area.removeFromLeft ((area.getWidth() - sectionGap) / 2));
    area.removeFromLeft (sectionGap);
    humanize.setBounds (area);
    humanizeText.setBounds (humanize.getHeaderArea().translated (humanize.getX(), humanize.getY()));
}
