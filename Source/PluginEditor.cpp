#include "PluginEditor.h"

using namespace ds;
using namespace ds::ui;

namespace
{
    const juce::Colour bgColour      { 0xff1b1e23 };
    const juce::Colour panelColour   { 0xff262a31 };
    const juce::Colour accentColour  { 0xffff8a3d };
    const juce::Colour textColour    { 0xffdfe3ea };
    const juce::Colour dimTextColour { 0xff8d94a0 };

    juce::Font uiFont (float size, bool bold = false)
    {
        return juce::Font (juce::FontOptions (size, bold ? juce::Font::bold : juce::Font::plain));
    }

    const char* audioWildcard = "*.wav;*.aif;*.aiff;*.flac;*.ogg";
}

//==============================================================================
Knob::Knob (juce::AudioProcessorValueTreeState& state, const juce::String& paramId, const juce::String& name)
{
    slider.setSliderStyle (juce::Slider::RotaryHorizontalVerticalDrag);
    slider.setTextBoxStyle (juce::Slider::TextBoxBelow, false, 64, 14);
    slider.setColour (juce::Slider::rotarySliderFillColourId, accentColour);
    slider.setColour (juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
    slider.setColour (juce::Slider::textBoxTextColourId, textColour);
    addAndMakeVisible (slider);

    label.setText (name, juce::dontSendNotification);
    label.setJustificationType (juce::Justification::centred);
    label.setFont (uiFont (11.0f));
    label.setColour (juce::Label::textColourId, dimTextColour);
    addAndMakeVisible (label);

    attachment = std::make_unique<SliderAttachment> (state, paramId, slider);

    // Compact value text with unit. Set after the attachment, which installs its own formatter.
    juce::String unit;
    if (auto* p = state.getParameter (paramId))
    {
        slider.setTooltip (p->getName (64));
        unit = p->getLabel();
    }
    slider.textFromValueFunction = [unit] (double v)
    {
        const double a = std::abs (v);
        juce::String text;
        if (unit == "Hz" && a >= 1000.0)
            return juce::String (v / 1000.0, a >= 10000.0 ? 1 : 2) + " kHz";
        if (unit == "ms" && a >= 1000.0)
            return juce::String (v / 1000.0, 2) + " s";
        if (a >= 100.0)      text = juce::String (juce::roundToInt (v));
        else if (a >= 10.0)  text = juce::String (v, 1);
        else                 text = juce::String (v, 2);
        return unit.isEmpty() ? text : text + " " + unit;
    };
    slider.updateText();
}

void Knob::resized()
{
    auto r = getLocalBounds();
    label.setBounds (r.removeFromTop (13));
    slider.setBounds (r.withTrimmedBottom (4));
}

Toggle::Toggle (juce::AudioProcessorValueTreeState& state, const juce::String& paramId, const juce::String& name)
    : juce::ToggleButton (name)
{
    setColour (juce::ToggleButton::tickColourId, accentColour);
    setColour (juce::ToggleButton::textColourId, textColour);
    attachment = std::make_unique<ButtonAttachment> (state, paramId, *this);
}

Choice::Choice (juce::AudioProcessorValueTreeState& state, const juce::String& paramId, const juce::StringArray& items)
{
    addItemList (items, 1);
    attachment = std::make_unique<ComboAttachment> (state, paramId, *this);
}

//==============================================================================
Section::Section (juce::String t) : title (std::move (t)) {}

void Section::paint (juce::Graphics& g)
{
    auto r = getLocalBounds().toFloat().reduced (2.0f);
    g.setColour (panelColour);
    g.fillRoundedRectangle (r, 6.0f);
    g.setColour (accentColour);
    g.setFont (uiFont (13.0f, true));
    g.drawText (title, getLocalBounds().reduced (10, 6).removeFromTop (16), juce::Justification::topLeft);
}

Knob& Section::addKnob (juce::AudioProcessorValueTreeState& state, const juce::String& paramId, const juce::String& name)
{
    auto* k = knobs.add (new Knob (state, paramId, name));
    addAndMakeVisible (k);
    return *k;
}

juce::Rectangle<int> Section::contentArea() const
{
    auto r = getLocalBounds().reduced (8);
    r.removeFromTop (20);
    return r;
}

void Section::layoutKnobs (juce::Rectangle<int> area, int columns)
{
    if (knobs.isEmpty())
        return;
    const int rows = (knobs.size() + columns - 1) / columns;
    const int w = area.getWidth() / columns;
    const int h = juce::jmin (88, area.getHeight() / rows);
    for (int i = 0; i < knobs.size(); ++i)
        knobs[i]->setBounds (area.getX() + (i % columns) * w, area.getY() + (i / columns) * h, w, h);
}

//==============================================================================
void WaveformView::paint (juce::Graphics& g)
{
    auto r = getLocalBounds().toFloat();
    g.setColour (bgColour);
    g.fillRoundedRectangle (r, 4.0f);

    if (sample == nullptr || sample->peaks.empty())
    {
        g.setColour (dimTextColour);
        g.setFont (uiFont (11.0f));
        g.drawText ("Drop a sample here", getLocalBounds(), juce::Justification::centred);
        return;
    }

    g.setColour (accentColour.withAlpha (0.8f));
    const auto n = sample->peaks.size();
    const float binW = r.getWidth() / (float) n;
    const float mid = r.getCentreY();
    for (size_t i = 0; i < n; ++i)
    {
        const float h = sample->peaks[i] * (r.getHeight() * 0.5f - 2.0f);
        g.fillRect (r.getX() + (float) i * binW, mid - h, juce::jmax (1.0f, binW), juce::jmax (1.0f, 2.0f * h));
    }
}

//==============================================================================
SampleLayerPanel::SampleLayerPanel (DrumStaplerProcessor& p, int layerIndex)
    : Section ("Layer " + juce::String (layerIndex + 1)),
      processor (p), layer (layerIndex),
      onButton (p.apvts, layerId (layerIndex, ids::on), "On"),
      filterChoice (p.apvts, layerId (layerIndex, ids::filterType), filterTypeNames()),
      reverseButton (p.apvts, layerId (layerIndex, ids::reverse), "Reverse")
{
    addAndMakeVisible (onButton);

    fileLabel.setFont (uiFont (12.0f));
    fileLabel.setColour (juce::Label::textColourId, textColour);
    fileLabel.setColour (juce::Label::backgroundColourId, bgColour);
    addAndMakeVisible (fileLabel);

    for (auto* b : { &loadButton, &prevButton, &nextButton, &clearButton })
        addAndMakeVisible (b);
    loadButton.onClick  = [this] { chooseFile(); };
    prevButton.onClick  = [this] { step (-1); };
    nextButton.onClick  = [this] { step (+1); };
    clearButton.onClick = [this] { processor.clearLayer (layer); };
    prevButton.setTooltip ("Previous sample in the folder");
    nextButton.setTooltip ("Next sample in the folder");

    addAndMakeVisible (waveform);
    addAndMakeVisible (filterChoice);
    addAndMakeVisible (reverseButton);

    auto& s = p.apvts;
    addKnob (s, layerId (layer, ids::gain),    "Gain");
    addKnob (s, layerId (layer, ids::pan),     "Pan");
    addKnob (s, layerId (layer, ids::tune),    "Tune");
    addKnob (s, layerId (layer, ids::fine),    "Fine");
    addKnob (s, layerId (layer, ids::start),   "Start");
    addKnob (s, layerId (layer, ids::offset),  "Offset");
    addKnob (s, layerId (layer, ids::attack),  "Attack");
    addKnob (s, layerId (layer, ids::hold),    "Hold");
    addKnob (s, layerId (layer, ids::decay),   "Decay");
    addKnob (s, layerId (layer, ids::velSens), "Velocity");
    addKnob (s, layerId (layer, ids::cutoff),  "Cutoff");
    addKnob (s, layerId (layer, ids::reso),    "Reso");

    refresh();
}

void SampleLayerPanel::paint (juce::Graphics& g)
{
    Section::paint (g);
    if (dragOver)
    {
        g.setColour (accentColour);
        g.drawRoundedRectangle (getLocalBounds().toFloat().reduced (2.0f), 6.0f, 2.0f);
    }
}

void SampleLayerPanel::resized()
{
    auto r = getLocalBounds().reduced (8);
    auto header = r.removeFromTop (20);
    onButton.setBounds (header.removeFromRight (60));

    r.removeFromTop (4);
    auto fileRow = r.removeFromTop (22);
    clearButton.setBounds (fileRow.removeFromRight (24));
    nextButton.setBounds (fileRow.removeFromRight (24));
    prevButton.setBounds (fileRow.removeFromRight (24));
    loadButton.setBounds (fileRow.removeFromRight (44));
    fileLabel.setBounds (fileRow.withTrimmedRight (4));

    r.removeFromTop (4);
    waveform.setBounds (r.removeFromTop (46));
    r.removeFromTop (4);
    auto optRow = r.removeFromTop (22);
    filterChoice.setBounds (optRow.removeFromLeft (optRow.getWidth() / 2).withTrimmedRight (4));
    reverseButton.setBounds (optRow);
    r.removeFromTop (4);
    layoutKnobs (r, 4);
}

void SampleLayerPanel::refresh()
{
    auto data = processor.getLayerSample (layer);
    waveform.setSample (data);
    fileLabel.setText (data != nullptr ? data->file.getFileName() : "(no sample)", juce::dontSendNotification);
    fileLabel.setTooltip (data != nullptr ? data->file.getFullPathName() : juce::String());
}

bool SampleLayerPanel::isInterestedInFileDrag (const juce::StringArray& files)
{
    for (const auto& f : files)
        if (isSupportedAudioFile (juce::File (f)))
            return true;
    return false;
}

void SampleLayerPanel::filesDropped (const juce::StringArray& files, int, int)
{
    dragOver = false;
    for (const auto& f : files)
        if (processor.loadSampleIntoLayer (layer, juce::File (f)))
            break;
    repaint();
}

void SampleLayerPanel::step (int direction)
{
    auto data = processor.getLayerSample (layer);
    const auto folder = data != nullptr ? data->file.getParentDirectory() : processor.getLibraryFolder();
    const auto files = listAudioFilesInFolder (folder);
    if (files.isEmpty())
        return;

    int index = data != nullptr ? files.indexOf (data->file) : -1;
    index = index < 0 ? (direction > 0 ? 0 : files.size() - 1)
                      : (index + direction + files.size()) % files.size();
    processor.loadSampleIntoLayer (layer, files[index]);
}

void SampleLayerPanel::chooseFile()
{
    auto data = processor.getLayerSample (layer);
    const auto start = data != nullptr ? data->file.getParentDirectory() : processor.getLibraryFolder();
    chooser = std::make_unique<juce::FileChooser> ("Choose a sample for layer " + juce::String (layer + 1), start, audioWildcard);
    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                          [this] (const juce::FileChooser& fc)
                          {
                              const auto file = fc.getResult();
                              if (file.existsAsFile() && ! processor.loadSampleIntoLayer (layer, file))
                                  juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon,
                                                                          "DrumStapler", "Cannot read this file:\n" + file.getFullPathName());
                          });
}

//==============================================================================
SynthPanel::SynthPanel (DrumStaplerProcessor& p)
    : Section ("Drum Synth"),
      onButton (p.apvts, ids::synOn, "On"),
      waveChoice (p.apvts, ids::synWave, waveNames())
{
    addAndMakeVisible (onButton);
    addAndMakeVisible (waveChoice);

    auto& s = p.apvts;
    addKnob (s, ids::synGain,       "Gain");
    addKnob (s, ids::synPan,        "Pan");
    addKnob (s, ids::synStartFreq,  "Start Hz");
    addKnob (s, ids::synEndFreq,    "End Hz");
    addKnob (s, ids::synPitchDecay, "Pitch Dcy");
    addKnob (s, ids::synAttack,     "Attack");
    addKnob (s, ids::synDecay,      "Decay");
    addKnob (s, ids::synOffset,     "Offset");
    addKnob (s, ids::synNoise,      "Noise");
    addKnob (s, ids::synNoiseDecay, "Noise Dcy");
    addKnob (s, ids::synNoiseTone,  "Noise Tone");
    addKnob (s, ids::synClick,      "Click");
    addKnob (s, ids::synDrive,      "Drive");
    addKnob (s, ids::synVelSens,    "Velocity");
}

void SynthPanel::resized()
{
    auto r = getLocalBounds().reduced (8);
    auto header = r.removeFromTop (20);
    onButton.setBounds (header.removeFromRight (60));
    r.removeFromTop (4);
    waveChoice.setBounds (r.removeFromTop (22));
    r.removeFromTop (4);
    layoutKnobs (r, 4);
}

//==============================================================================
ScatterPanel::ScatterPanel (DrumStaplerProcessor& p) : Section ("Scatter")
{
    auto& s = p.apvts;
    addKnob (s, ids::scTime,   "Time");
    addKnob (s, ids::scSpread, "Spread");
    addKnob (s, ids::scGain,   "Level");
    addKnob (s, ids::scPitch,  "Pitch");
}

void ScatterPanel::resized() { layoutKnobs (contentArea(), 2); }

//==============================================================================
FxPanel::FxPanel (DrumStaplerProcessor& p) : Section ("FX")
{
    auto& s = p.apvts;
    addKnob (s, ids::fxDrive,      "Drive");
    addKnob (s, ids::fxDriveMix,   "Drive Mix");
    addKnob (s, ids::fxLow,        "Low");
    addKnob (s, ids::fxMid,        "Mid");
    addKnob (s, ids::fxMidFreq,    "Mid Freq");
    addKnob (s, ids::fxHigh,       "High");
    addKnob (s, ids::fxCompThr,    "Threshold");
    addKnob (s, ids::fxCompRatio,  "Ratio");
    addKnob (s, ids::fxCompAtk,    "Attack");
    addKnob (s, ids::fxCompRel,    "Release");
    addKnob (s, ids::fxCompMakeup, "Makeup");
    addKnob (s, ids::fxCompMix,    "Comp Mix");
}

void FxPanel::resized() { layoutKnobs (contentArea(), 6); }

//==============================================================================
PumpPanel::PumpPanel (DrumStaplerProcessor& p)
    : Section ("Pump"), processor (p),
      syncChoice (p.apvts, ids::pDelaySync, delaySyncNames())
{
    syncLabel.setText ("Delay", juce::dontSendNotification);
    syncLabel.setFont (uiFont (11.0f));
    syncLabel.setColour (juce::Label::textColourId, dimTextColour);
    addAndMakeVisible (syncLabel);
    addAndMakeVisible (syncChoice);

    impulseLabel.setFont (uiFont (12.0f));
    impulseLabel.setColour (juce::Label::textColourId, textColour);
    impulseLabel.setColour (juce::Label::backgroundColourId, bgColour);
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

    auto& s = p.apvts;
    addKnob (s, ids::pDelayFb,   "Feedback");
    addKnob (s, ids::pDelayTone, "Tone");
    addKnob (s, ids::pDelayMix,  "Delay Mix");
    addKnob (s, ids::pDuck,      "Duck");
    addKnob (s, ids::pDuckRel,   "Duck Rel");
    addKnob (s, ids::pRoomSize,  "Size");
    addKnob (s, ids::pRoomDamp,  "Damp");
    addKnob (s, ids::pRoomMix,   "Room Mix");

    refresh();
}

void PumpPanel::resized()
{
    auto r = contentArea();
    auto row = r.removeFromTop (22);
    syncLabel.setBounds (row.removeFromLeft (40));
    syncChoice.setBounds (row.removeFromLeft (80));
    row.removeFromLeft (10);
    impulseClear.setBounds (row.removeFromRight (24));
    impulseButton.setBounds (row.removeFromRight (64));
    impulseLabel.setBounds (row.withTrimmedRight (4));
    r.removeFromTop (6);
    layoutKnobs (r, 4);
}

void PumpPanel::refresh()
{
    const auto f = processor.getImpulseFile();
    impulseLabel.setText (f.existsAsFile() ? "IR: " + f.getFileName() : "IR: none (algorithmic room)",
                          juce::dontSendNotification);
    impulseLabel.setTooltip (f.getFullPathName());
}

//==============================================================================
void DragHitBox::paint (juce::Graphics& g)
{
    auto r = getLocalBounds().toFloat().reduced (1.0f);
    g.setColour (dragging ? accentColour : panelColour);
    g.fillRoundedRectangle (r, 4.0f);
    g.setColour (accentColour);
    g.drawRoundedRectangle (r, 4.0f, 1.0f);
    g.setColour (dragging ? bgColour : textColour);
    g.setFont (uiFont (12.0f));
    g.drawText ("Drag hit to DAW", getLocalBounds(), juce::Justification::centred);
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
    const auto file = folder.getNonexistentChildFile ("DrumStapler_Hit", ".wav");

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
    : AudioProcessorEditor (&p), processor (p),
      dragHit (p),
      outputKnob (p.apvts, ids::outGain, "Output"),
      chokeButton (p.apvts, ids::choke, "Choke"),
      keyTrackButton (p.apvts, ids::keyTrack, "Key Track"),
      synthPanel (p), scatterPanel (p), fxPanel (p), pumpPanel (p)
{
    lookAndFeel.setColourScheme (juce::LookAndFeel_V4::getDarkColourScheme());
    lookAndFeel.setColour (juce::TextButton::buttonColourId, juce::Colour (0xff353a43));
    lookAndFeel.setColour (juce::ComboBox::backgroundColourId, bgColour);
    lookAndFeel.setColour (juce::PopupMenu::highlightedBackgroundColourId, accentColour);
    setLookAndFeel (&lookAndFeel);

    for (auto* b : { &libraryButton, &loadPresetButton, &savePresetButton, &exportButton, &playButton })
        addAndMakeVisible (b);
    playButton.setColour (juce::TextButton::buttonColourId, accentColour);
    playButton.setColour (juce::TextButton::textColourOffId, bgColour);

    libraryButton.onClick    = [this] { chooseLibraryFolder(); };
    loadPresetButton.onClick = [this] { loadPreset(); };
    savePresetButton.onClick = [this] { savePreset(); };
    exportButton.onClick     = [this] { exportWav(); };
    playButton.onClick       = [this] { processor.triggerAudition (110); };

    libraryLabel.setFont (uiFont (12.0f));
    libraryLabel.setColour (juce::Label::textColourId, dimTextColour);
    addAndMakeVisible (libraryLabel);

    addAndMakeVisible (dragHit);
    addAndMakeVisible (outputKnob);
    addAndMakeVisible (chokeButton);
    addAndMakeVisible (keyTrackButton);

    rootSlider.setSliderStyle (juce::Slider::IncDecButtons);
    rootSlider.setTextBoxStyle (juce::Slider::TextBoxLeft, false, 36, 20);
    rootSlider.textFromValueFunction = [] (double v) { return juce::MidiMessage::getMidiNoteName ((int) v, true, true, 3); };
    addAndMakeVisible (rootSlider);
    rootAttachment = std::make_unique<SliderAttachment> (p.apvts, ids::rootNote, rootSlider);
    rootLabel.setText ("Root", juce::dontSendNotification);
    rootLabel.setFont (uiFont (11.0f));
    rootLabel.setColour (juce::Label::textColourId, dimTextColour);
    addAndMakeVisible (rootLabel);

    for (int i = 0; i < numSampleLayers; ++i)
        addAndMakeVisible (layerPanels.add (new SampleLayerPanel (p, i)));
    addAndMakeVisible (synthPanel);
    addAndMakeVisible (scatterPanel);
    addAndMakeVisible (fxPanel);
    addAndMakeVisible (pumpPanel);

    processor.addChangeListener (this);
    refreshAll();
    setSize (1240, 830);
}

DrumStaplerEditor::~DrumStaplerEditor()
{
    processor.removeChangeListener (this);
    setLookAndFeel (nullptr);
}

void DrumStaplerEditor::paint (juce::Graphics& g)
{
    g.fillAll (bgColour);
    g.setColour (textColour);
    g.setFont (uiFont (20.0f, true));
    g.drawText ("DRUM", 14, 14, 70, 26, juce::Justification::centredLeft);
    g.setColour (accentColour);
    g.drawText ("STAPLER", 76, 14, 100, 26, juce::Justification::centredLeft);
    g.setColour (dimTextColour);
    g.setFont (uiFont (11.0f));
    g.drawText ("drum layering", 14, 40, 150, 14, juce::Justification::centredLeft);
}

void DrumStaplerEditor::resized()
{
    auto r = getLocalBounds().reduced (6);
    auto top = r.removeFromTop (70);
    top.removeFromLeft (180);

    outputKnob.setBounds (top.removeFromRight (70));
    auto toggles = top.removeFromRight (100);
    chokeButton.setBounds (toggles.removeFromTop (28));
    keyTrackButton.setBounds (toggles);
    auto root = top.removeFromRight (110).reduced (2, 22);
    rootLabel.setBounds (root.removeFromLeft (32));
    rootSlider.setBounds (root);

    auto buttons = top.reduced (0, 18);
    playButton.setBounds (buttons.removeFromLeft (70));
    buttons.removeFromLeft (8);
    dragHit.setBounds (buttons.removeFromLeft (120));
    buttons.removeFromLeft (8);
    exportButton.setBounds (buttons.removeFromLeft (90));
    buttons.removeFromLeft (4);
    loadPresetButton.setBounds (buttons.removeFromLeft (90));
    buttons.removeFromLeft (4);
    savePresetButton.setBounds (buttons.removeFromLeft (90));
    buttons.removeFromLeft (8);
    libraryButton.setBounds (buttons.removeFromLeft (80));
    libraryLabel.setBounds (buttons.withTrimmedLeft (4));

    auto upper = r.removeFromTop (440);
    const int colW = upper.getWidth() / 4;
    for (auto* panel : layerPanels)
        panel->setBounds (upper.removeFromLeft (colW));
    synthPanel.setBounds (upper);

    scatterPanel.setBounds (r.removeFromLeft (200));
    fxPanel.setBounds (r.removeFromLeft (560));
    pumpPanel.setBounds (r);
}

void DrumStaplerEditor::changeListenerCallback (juce::ChangeBroadcaster*) { refreshAll(); }

void DrumStaplerEditor::refreshAll()
{
    for (auto* panel : layerPanels)
        panel->refresh();
    pumpPanel.refresh();
    const auto lib = processor.getLibraryFolder();
    libraryLabel.setText (lib.isDirectory() ? lib.getFullPathName() : "No library folder set", juce::dontSendNotification);
    libraryLabel.setTooltip (lib.getFullPathName());
}

void DrumStaplerEditor::chooseLibraryFolder()
{
    chooser = std::make_unique<juce::FileChooser> ("Choose the sample library folder", processor.getLibraryFolder());
    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
                          [this] (const juce::FileChooser& fc)
                          {
                              if (fc.getResult().isDirectory())
                                  processor.setLibraryFolder (fc.getResult());
                          });
}

juce::File DrumStaplerEditor::presetFolder() const
{
    auto folder = juce::File::getSpecialLocation (juce::File::userDocumentsDirectory)
                      .getChildFile ("DrumStapler").getChildFile ("Presets");
    folder.createDirectory();
    return folder;
}

void DrumStaplerEditor::savePreset()
{
    chooser = std::make_unique<juce::FileChooser> ("Save preset", presetFolder().getChildFile ("New Preset.dspreset"), "*.dspreset");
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
                          });
}

void DrumStaplerEditor::loadPreset()
{
    chooser = std::make_unique<juce::FileChooser> ("Load preset", presetFolder(), "*.dspreset");
    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                          [this] (const juce::FileChooser& fc)
                          {
                              if (fc.getResult().existsAsFile() && ! processor.loadPresetFile (fc.getResult()))
                                  juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon,
                                                                          "DrumStapler", "Cannot read the preset.");
                          });
}

void DrumStaplerEditor::exportWav()
{
    const auto start = juce::File::getSpecialLocation (juce::File::userDocumentsDirectory)
                           .getChildFile ("DrumStapler").getChildFile ("Hit.wav");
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
