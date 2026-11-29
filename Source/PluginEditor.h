#pragma once

#include "PluginProcessor.h"
#include <juce_gui_extra/juce_gui_extra.h>

namespace ds::ui
{
using SliderAttachment = juce::AudioProcessorValueTreeState::SliderAttachment;
using ButtonAttachment = juce::AudioProcessorValueTreeState::ButtonAttachment;
using ComboAttachment  = juce::AudioProcessorValueTreeState::ComboBoxAttachment;

// Rotary knob with a name label below. Bound to one parameter.
class Knob : public juce::Component
{
public:
    Knob (juce::AudioProcessorValueTreeState& state, const juce::String& paramId, const juce::String& name);
    void resized() override;

private:
    juce::Slider slider;
    juce::Label label;
    std::unique_ptr<SliderAttachment> attachment;   // declared last: destroyed first
};

// Toggle button bound to a bool parameter.
class Toggle : public juce::ToggleButton
{
public:
    Toggle (juce::AudioProcessorValueTreeState& state, const juce::String& paramId, const juce::String& name);
private:
    std::unique_ptr<ButtonAttachment> attachment;
};

// Combo box bound to a choice parameter.
class Choice : public juce::ComboBox
{
public:
    Choice (juce::AudioProcessorValueTreeState& state, const juce::String& paramId, const juce::StringArray& items);
private:
    std::unique_ptr<ComboAttachment> attachment;
};

// Base class for a titled panel with a grid of knobs.
class Section : public juce::Component
{
public:
    explicit Section (juce::String title);
    void paint (juce::Graphics& g) override;

protected:
    Knob& addKnob (juce::AudioProcessorValueTreeState& state, const juce::String& paramId, const juce::String& name);
    void layoutKnobs (juce::Rectangle<int> area, int columns);
    juce::Rectangle<int> contentArea() const;

    juce::String title;
    juce::OwnedArray<Knob> knobs;
};

class WaveformView : public juce::Component
{
public:
    void setSample (SampleDataPtr data) { sample = std::move (data); repaint(); }
    void paint (juce::Graphics& g) override;
private:
    SampleDataPtr sample;
};

class SampleLayerPanel : public Section,
                         public juce::FileDragAndDropTarget
{
public:
    SampleLayerPanel (DrumStaplerProcessor& p, int layerIndex);
    void resized() override;
    void paint (juce::Graphics& g) override;
    void refresh();

    bool isInterestedInFileDrag (const juce::StringArray& files) override;
    void fileDragEnter (const juce::StringArray&, int, int) override { dragOver = true; repaint(); }
    void fileDragExit (const juce::StringArray&) override { dragOver = false; repaint(); }
    void filesDropped (const juce::StringArray& files, int, int) override;

private:
    void step (int direction);
    void chooseFile();

    DrumStaplerProcessor& processor;
    int layer;
    bool dragOver = false;

    Toggle onButton;
    juce::Label fileLabel;
    juce::TextButton loadButton { "Load" }, prevButton { "<" }, nextButton { ">" }, clearButton { "X" };
    WaveformView waveform;
    Choice filterChoice;
    Toggle reverseButton;
    std::unique_ptr<juce::FileChooser> chooser;
};

class SynthPanel : public Section
{
public:
    explicit SynthPanel (DrumStaplerProcessor& p);
    void resized() override;
private:
    Toggle onButton;
    Choice waveChoice;
};

class ScatterPanel : public Section
{
public:
    explicit ScatterPanel (DrumStaplerProcessor& p);
    void resized() override;
};

class FxPanel : public Section
{
public:
    explicit FxPanel (DrumStaplerProcessor& p);
    void resized() override;
};

class PumpPanel : public Section
{
public:
    explicit PumpPanel (DrumStaplerProcessor& p);
    void resized() override;
    void refresh();
private:
    DrumStaplerProcessor& processor;
    Choice syncChoice;
    juce::Label syncLabel, impulseLabel;
    juce::TextButton impulseButton { "Load IR" }, impulseClear { "X" };
    std::unique_ptr<juce::FileChooser> chooser;
};

// Drag this box into the DAW to get the current hit as a WAV file.
class DragHitBox : public juce::Component
{
public:
    explicit DragHitBox (DrumStaplerProcessor& p) : processor (p) {}
    void paint (juce::Graphics& g) override;
    void mouseDrag (const juce::MouseEvent& e) override;
private:
    DrumStaplerProcessor& processor;
    bool dragging = false;
};
} // namespace ds::ui

class DrumStaplerEditor : public juce::AudioProcessorEditor,
                         private juce::ChangeListener
{
public:
    explicit DrumStaplerEditor (DrumStaplerProcessor&);
    ~DrumStaplerEditor() override;

    void paint (juce::Graphics&) override;
    void resized() override;

private:
    void changeListenerCallback (juce::ChangeBroadcaster*) override;
    void refreshAll();
    void chooseLibraryFolder();
    void savePreset();
    void loadPreset();
    void exportWav();
    juce::File presetFolder() const;

    DrumStaplerProcessor& processor;
    juce::LookAndFeel_V4 lookAndFeel;

    juce::TextButton libraryButton { "Library..." }, loadPresetButton { "Load Preset" },
                     savePresetButton { "Save Preset" }, exportButton { "Export WAV" }, playButton { "PLAY" };
    juce::Label libraryLabel;
    ds::ui::DragHitBox dragHit;
    ds::ui::Knob outputKnob;
    ds::ui::Toggle chokeButton, keyTrackButton;
    juce::Slider rootSlider;
    juce::Label rootLabel;
    std::unique_ptr<ds::ui::SliderAttachment> rootAttachment;

    juce::OwnedArray<ds::ui::SampleLayerPanel> layerPanels;
    ds::ui::SynthPanel synthPanel;
    ds::ui::ScatterPanel scatterPanel;
    ds::ui::FxPanel fxPanel;
    ds::ui::PumpPanel pumpPanel;

    std::unique_ptr<juce::FileChooser> chooser;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (DrumStaplerEditor)
};
