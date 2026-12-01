#include "ChannelPages.h"
#include "PluginEditor.h"

using namespace ds;
using namespace ds::ui;

namespace
{
    const juce::Colour pageBg     { 0xff26282c };
    const juce::Colour wellColour { 0xff1c1e21 };
    const juce::Colour textColour { 0xffdfe3ea };
    const juce::Colour dimText    { 0xff9198a3 };

    constexpr int titleHeight = 28;
    constexpr int sectionGap = 6;

    juce::Font uiFont (float size, bool bold = false)
    {
        return juce::Font (juce::FontOptions (size, bold ? juce::Font::bold : juce::Font::plain));
    }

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
            label.setFont (uiFont (10.5f, true));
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
    auto* knob = new Knob (processor.apvts, paramId, name, colour, true, textColour);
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
}

//==============================================================================
SampleEditPage::SampleEditPage (DrumStaplerProcessor& p, int ch)
    : processor (p), channel (ch),
      sample (p, "SAMPLE", channelColour (ch), 4),
      tuning (p, "PAN AND TUNING", channelColour (ch), 3),
      timing (p, "TIMING", channelColour (ch), 1)
{
    sample.addKnob (layerId (ch, ids::start), "Start");
    sample.addKnob (layerId (ch, ids::velSens), "Velocity");
    sample.addToggle (layerId (ch, ids::reverse), "Reverse");
    sample.addToggle (channelId (ch, ids::channelKeyTrack), "Key Track");
    sample.setHeaderHeight (32);

    tuning.addKnob (layerId (ch, ids::pan), "Pan");
    tuning.addKnob (layerId (ch, ids::tune), "Tune");
    tuning.addKnob (layerId (ch, ids::fine), "Fine");

    // Until step 6 moves it to SCATTER
    timing.addKnob (layerId (ch, ids::offset), "Offset");

    for (auto* s : { &sample, &tuning, &timing })
        addAndMakeVisible (s);

    fileLabel.setFont (uiFont (12.0f, true));
    fileLabel.setColour (juce::Label::textColourId, channelColour (ch));
    fileLabel.setMinimumHorizontalScale (0.8f);
    addAndMakeVisible (fileLabel);

    struct Action { juce::TextButton* button; const char* id; const char* tip; std::function<void()> SampleEditPage::* callback; };
    for (const auto& a : { Action { &loadButton, "sample-load", "Load a sample", &SampleEditPage::onLoad },
                           Action { &prevButton, "sample-previous", "Previous sample in the folder", &SampleEditPage::onPrevious },
                           Action { &nextButton, "sample-next", "Next sample in the folder", &SampleEditPage::onNext },
                           Action { &randomButton, "sample-random", "Random sample from the folder", &SampleEditPage::onRandom } })
    {
        a.button->setComponentID (a.id);
        a.button->setTooltip (a.tip);
        a.button->setTitle (a.tip);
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
    fileLabel.setText (data != nullptr ? data->file.getFileName() : juce::String ("No sample"), juce::dontSendNotification);
    fileLabel.setTooltip (data != nullptr ? data->file.getFullPathName() : juce::String());
}

void SampleEditPage::resized()
{
    auto area = getLocalBounds().reduced (10, 6);
    const int w = area.getWidth() - 2 * sectionGap;
    sample.setBounds (area.removeFromLeft (w * 48 / 100));
    area.removeFromLeft (sectionGap);
    tuning.setBounds (area.removeFromLeft (w * 38 / 100));
    area.removeFromLeft (sectionGap);
    timing.setBounds (area);

    auto bar = sample.getHeaderArea().translated (sample.getX(), sample.getY()).withSizeKeepingCentre (sample.getWidth() - 20, 26);
    randomButton.setBounds (bar.removeFromRight (46));
    nextButton.setBounds (bar.removeFromRight (34).reduced (2, 0));
    prevButton.setBounds (bar.removeFromRight (34).reduced (2, 0));
    loadButton.setBounds (bar.removeFromRight (56).reduced (2, 0));
    fileLabel.setBounds (bar);
}

//==============================================================================
SynthEditPage::SynthEditPage (DrumStaplerProcessor& p)
    : processor (p),
      unit (std::make_shared<UnitSwitch> (p.apvts, ids::synOn)),
      title (unit, "SYNTH", 13.0f, textColour, dimText),
      osc (p, "OSC", channelColour (synthChannel), 2),
      noise (p, "NOISE", channelColour (synthChannel), 2),
      tuning (p, "PAN, TUNING AND TIMING", channelColour (synthChannel), 3)
{
    auto powerButton = std::make_unique<PowerButton> (p.apvts, ids::synOn, channelColour (synthChannel));
    powerButton->setComponentID (controlId (ids::synOn));
    powerButton->setTitle ("SYNTH");
    powerButton->onStateChange = [this] { title.repaint(); };
    addAndMakeVisible (*powerButton);
    power = std::move (powerButton);
    addAndMakeVisible (title);

    // OSC and NOISE switch the synth on. Pan, tuning, velocity, key track and offset do not.
    osc.setUnit (unit);
    noise.setUnit (unit);

    // Two columns, so that the names in the lists fit
    osc.addChoice (ids::synWave, "Wave", waveNames());
    osc.addKnob (ids::synOsc, "Osc");
    osc.addKnob (ids::synDrive, "Drive");
    osc.addKnob (ids::synClick, "Click");

    noise.addKnob (ids::synNoise, "Noise");
    noiseDecay = &noise.addKnob (ids::synNoiseDecay, "Decay");
    noise.addChoice (ids::synNoiseMode, "Filter", noiseModeNames());
    noise.addKnob (ids::synNoiseTone, "Tone");

    tuning.addKnob (ids::synPan, "Pan");
    tuning.addKnob (ids::synTune, "Tune");
    tuning.addKnob (ids::synVelSens, "Velocity");
    tuning.addToggle (channelId (synthChannel, ids::channelKeyTrack), "Key Track");
    tuning.addKnob (ids::synOffset, "Offset");      // until step 6 moves it to SCATTER

    for (auto* s : { &osc, &noise, &tuning })
        addAndMakeVisible (s);
    refresh();
}

void SynthEditPage::refresh()
{
    // With a multi-point amp envelope, the noise follows this envelope (see DrumVoice.cpp).
    const bool followsEnvelope = processor.getEnvelopes().amp[(size_t) synthChannel].usesShape();
    noiseDecay->setAvailable (! followsEnvelope, "Noise follows the AMP envelope in SHAPE mode");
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
    osc.setBounds (area.removeFromLeft ((area.getWidth() - sectionGap) / 2));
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
