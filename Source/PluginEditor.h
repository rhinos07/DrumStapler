#pragma once

#include "ChannelPages.h"
#include "EnvelopeEditor.h"
#include "MacroPage.h"
#include "PluginProcessor.h"
#include "UnitInput.h"
#include <juce_gui_extra/juce_gui_extra.h>

namespace ds::ui
{
using SliderAttachment = juce::AudioProcessorValueTreeState::SliderAttachment;
using ButtonAttachment = juce::AudioProcessorValueTreeState::ButtonAttachment;
using ComboAttachment  = juce::AudioProcessorValueTreeState::ComboBoxAttachment;

// Colours of the channels: layer 1-3 and synth.
juce::Colour channelColour (int channel);

// Draws knobs, faders, filter sliders, value pills and power buttons.
class DrumLookAndFeel : public juce::LookAndFeel_V4
{
public:
    DrumLookAndFeel();

    void drawRotarySlider (juce::Graphics&, int x, int y, int w, int h, float pos,
                           float startAngle, float endAngle, juce::Slider&) override;
    void drawLinearSlider (juce::Graphics&, int x, int y, int w, int h, float pos, float minPos, float maxPos,
                           juce::Slider::SliderStyle, juce::Slider&) override;
    void drawToggleButton (juce::Graphics&, juce::ToggleButton&, bool highlighted, bool down) override;
    void drawButtonBackground (juce::Graphics&, juce::Button&, const juce::Colour& background,
                               bool highlighted, bool down) override;
    juce::Font getTextButtonFont (juce::TextButton&, int buttonHeight) override;
    juce::Label* createSliderTextBox (juce::Slider&) override;
};

// Rotary knob with a name label below. Bound to one parameter.
class Knob : public juce::Component
{
public:
    Knob (juce::AudioProcessorValueTreeState& state, const juce::String& paramId, const juce::String& name,
          juce::Colour colour, bool showValue, juce::Colour labelColour);
    void resized() override;

    // A knob without effect is disabled and dimmed, and its tooltip tells why. Its value stays the same.
    void setAvailable (bool available, const juce::String& reason);

    // Direct input at this knob switches the unit on.
    void setUnit (UnitSwitchPtr unit) { slider.setUnit (std::move (unit)); }

private:
    juce::String tooltip;
    UnitSlider slider;
    juce::Label label;
    bool showValue;
    std::unique_ptr<SliderAttachment> attachment;   // declared last: destroyed first
};

// Small toggle button bound to a bool parameter (M, S, power).
class ParamButton : public UnitToggle
{
public:
    ParamButton (juce::AudioProcessorValueTreeState& state, const juce::String& paramId,
                 const juce::String& buttonText, juce::Colour onColour);
private:
    std::unique_ptr<ButtonAttachment> attachment;
};

class PowerButton : public juce::ToggleButton
{
public:
    PowerButton (juce::AudioProcessorValueTreeState& state, const juce::String& paramId, juce::Colour colour);
private:
    std::unique_ptr<ButtonAttachment> attachment;
};

class Choice : public UnitComboBox
{
public:
    Choice (juce::AudioProcessorValueTreeState& state, const juce::String& paramId, const juce::StringArray& items);
private:
    std::unique_ptr<ComboAttachment> attachment;
};

//==============================================================================
// Short names of the channels: S1, S2, S3, SY and MASTER.
juce::String channelShortName (int channel);

// Name of a channel. A left click selects the channel, a right click (or Ctrl-click on macOS) opens the
// channel menu. Other mouse buttons do nothing.
class ChannelNameButton : public juce::Button
{
public:
    ChannelNameButton (int channel, juce::Colour colour);
    void setSampleName (const juce::String& newName);      // file name of the sample, or empty
    void setSelected (bool shouldBeSelected);
    bool isSelected() const noexcept { return selected; }

    std::function<void()> onMenu;

    void mouseDown (const juce::MouseEvent&) override;
    void paintButton (juce::Graphics&, bool highlighted, bool down) override;

private:
    int channel;
    juce::Colour colour;
    juce::String name;
    bool selected = false;
};

//==============================================================================
// Upper part of a channel: fader with meter, mute/solo, pan/tune, sample navigation.
class ChannelStrip : public juce::Component,
                     public juce::FileDragAndDropTarget
{
public:
    ChannelStrip (DrumStaplerProcessor& p, int channel);
    void paint (juce::Graphics&) override;
    void paintOverChildren (juce::Graphics&) override;
    void resized() override;
    void refresh();
    void setMeterLevel (float level);
    void setSelected (bool shouldBeSelected);

    std::function<void()> onSelect;                  // left click on the name

    // Menu of a sample channel. The test program replaces 'showMenu'.
    juce::PopupMenu createChannelMenu();
    std::function<void (juce::PopupMenu)> showMenu;

    // Sample bar; the EDIT page uses it too.
    void step (int direction);
    void randomSample();
    void chooseFile();

    bool isInterestedInFileDrag (const juce::StringArray& files) override;
    void fileDragEnter (const juce::StringArray&, int, int) override { dragOver = true; repaint(); }
    void fileDragExit (const juce::StringArray&) override { dragOver = false; repaint(); }
    void filesDropped (const juce::StringArray& files, int, int) override;

private:
    bool isSynth() const { return channel == synthChannel; }

    DrumStaplerProcessor& processor;
    int channel;
    juce::Colour colour;
    bool dragOver = false;
    float meterLevel = 0.0f;

    juce::Slider fader;
    std::unique_ptr<SliderAttachment> faderAttachment;
    ParamButton muteButton, soloButton;
    Knob panKnob, tuneKnob;
    juce::TextButton menuButton { "MENU" }, browseButton { "..." }, prevButton { "<" }, nextButton { ">" }, randomButton { "RND" };
    ChannelNameButton nameButton;
    bool selected = false;
    std::unique_ptr<juce::FileChooser> chooser;
};

// Filter section of a channel: power, low cut and high cut sliders, two resonance knobs.
class FilterStrip : public juce::Component
{
public:
    FilterStrip (DrumStaplerProcessor& p, int channel);
    void paint (juce::Graphics&) override;
    void resized() override;

private:
    juce::Colour colour;
    UnitSwitchPtr unit;
    UnitTitle title;            // with the short name of the channel: colour must not be the only sign
    PowerButton power;
    UnitSlider lowSlider, highSlider;
    std::unique_ptr<SliderAttachment> lowAttachment, highAttachment;
    Knob lowRes, highRes;
};

//==============================================================================
// Tab page with a row of knobs and optional extra controls at the left.
class KnobPage : public juce::Component
{
public:
    KnobPage (DrumStaplerProcessor& p, std::vector<std::pair<juce::String, juce::String>> knobs, int columns);
    void paint (juce::Graphics&) override;
    void resized() override;

protected:
    juce::Rectangle<int> extraArea;   // area for controls of derived pages
    int leftWidth = 0;

private:
    juce::OwnedArray<Knob> knobs;
    int columns;
};

class PumpPage : public KnobPage
{
public:
    explicit PumpPage (DrumStaplerProcessor& p);
    void resized() override;
    void refresh();
private:
    DrumStaplerProcessor& processor;
    Choice syncChoice;
    juce::Label syncLabel, impulseLabel;
    juce::TextButton impulseButton { "Load IR" }, impulseClear { "X" };
    std::unique_ptr<juce::FileChooser> chooser;
};

class GlobalPage : public juce::Component
{
public:
    explicit GlobalPage (DrumStaplerProcessor& p);
    void paint (juce::Graphics&) override;
    void resized() override;
    void refresh();
private:
    DrumStaplerProcessor& processor;
    void updateKeyTrackButtons();
    ParamButton chokeButton, keyTrackButton;
    juce::OwnedArray<ParamButton> channelKeyTrackButtons;
    juce::Slider rootSlider;
    juce::Label rootLabel, keyTrackLabel, libraryLabel, stackerLabel;
    juce::TextButton libraryButton { "Sample Library..." }, stackerButton { "Stacker Folder..." };
    std::unique_ptr<SliderAttachment> rootAttachment;
    std::unique_ptr<juce::FileChooser> chooser;
};

//==============================================================================
// Envelope of the last hit.
class ScopeView : public juce::Component
{
public:
    explicit ScopeView (DrumStaplerProcessor& p) : processor (p) {}
    void paint (juce::Graphics&) override;
private:
    DrumStaplerProcessor& processor;
};

// Drag this box into the DAW to get the current hit as a WAV file.
class DragHitBox : public juce::Component
{
public:
    explicit DragHitBox (DrumStaplerProcessor& p) : processor (p) {}
    void paint (juce::Graphics&) override;
    void mouseDrag (const juce::MouseEvent&) override;
private:
    DrumStaplerProcessor& processor;
    bool dragging = false;
};
} // namespace ds::ui

class DrumStaplerEditor : public juce::AudioProcessorEditor,
                          private juce::ChangeListener,
                          private juce::FileBrowserListener,
                          private juce::Timer
{
public:
    explicit DrumStaplerEditor (DrumStaplerProcessor&);
    ~DrumStaplerEditor() override;

    void paint (juce::Graphics&) override;
    void paintOverChildren (juce::Graphics&) override;
    void resized() override;

    // Asks for the Stacker folder and calls the function with the result. The result is an empty file
    // if the user cancels. The test program replaces 'askForStackerFolder'.
    using FolderCallback = std::function<void (const juce::File&)>;
    std::function<void (FolderCallback)> askForStackerFolder;

private:
    void changeListenerCallback (juce::ChangeBroadcaster*) override;
    void timerCallback() override;

    // FileBrowserListener (preset tree)
    void selectionChanged() override {}
    void fileClicked (const juce::File&, const juce::MouseEvent&) override {}
    void fileDoubleClicked (const juce::File& file) override;
    void browserRootChanged (const juce::File&) override {}

    void refreshAll();
    void createNavigation();
    void changeView (const std::function<void (ds::EditorViewState&)>& change);
    void applyView();               // shows what the view state says; does not change any parameter
    void updateHeading();
    void createPresetPanel();
    void updatePresetPanel();       // folder of the tree, or the button that asks for the Stacker folder
    bool showsStackerPresets() const;
    juce::File currentPresetRoot() const;      // empty file: no Stacker folder with presets
    void useStackerFolder (const juce::File& folder);
    void savePreset();
    void stepPreset (int direction);
    void exportWav();

    DrumStaplerProcessor& processor;
    ds::ui::DrumLookAndFeel lookAndFeel;

    juce::OwnedArray<ds::ui::ChannelStrip> strips;
    juce::OwnedArray<ds::ui::FilterStrip> filters;

    // Middle area: EDIT and FX of the selected channel. MASTER uses 'pages' until step 6 of stage A.
    juce::Label heading;
    juce::OwnedArray<juce::Component> editPages, fxPages;      // one for each sound channel
    juce::Array<ds::ui::SampleEditPage*> sampleEditPages;
    ds::ui::SynthEditPage* synthEditPage = nullptr;
    juce::TabbedComponent pages { juce::TabbedButtonBar::TabsAtTop };
    ds::ui::PumpPage* pumpPage = nullptr;
    juce::Rectangle<int> middleArea;

    // Lower area: tabs, EDIT / FX and the content of the tab
    juce::OwnedArray<juce::TextButton> tabButtons;      // in the order of EditorViewState::Tab
    juce::OwnedArray<juce::TextButton> pageButtons;     // in the order of EditorViewState::Page
    juce::OwnedArray<juce::TextButton> rightButtons;    // in the order of EditorViewState::RightPanel
    std::unique_ptr<ds::ui::KnobPage> scatterPage;
    std::unique_ptr<ds::ui::GlobalPage> globalPage;
    std::unique_ptr<ds::ui::EnvelopePage> envelopePage;
    std::unique_ptr<ds::ui::MacroPanel> macroPanel;             // visible in each view
    std::unique_ptr<ds::ui::AssignmentList> assignmentList;

    // Master and presets
    ds::ui::ChannelNameButton masterButton;
    juce::Slider masterFader;
    std::unique_ptr<ds::ui::SliderAttachment> masterAttachment;
    float masterLevel[2] { 0.0f, 0.0f };
    std::array<float, ds::numChannels> channelLevels {};
    ds::ui::ScopeView scopeView;
    juce::TextButton prevPreset { "<" }, nextPreset { ">" }, savePresetButton { "Save" },
                     playButton { "PLAY" }, exportButton { "EXPORT" };
    juce::Label presetLabel, importInfo;
    juce::ComboBox presetSource;
    juce::TextButton stackerFolderButton { juce::String::fromUTF8 ("Choose Stacker folder\xe2\x80\xa6") };
    juce::Label stackerFolderHint;
    juce::File rejectedFolder;                  // last chosen folder if it has no presets
    ds::ui::DragHitBox dragHit;

    juce::TimeSliceThread directoryThread { "DrumStapler preset scan" };
    juce::WildcardFileFilter presetFilter { "*.dspreset;*.sk", "*", "Presets" };
    juce::DirectoryContentsList presetList { &presetFilter, directoryThread };
    juce::FileTreeComponent presetTree { presetList };

    std::unique_ptr<juce::FileChooser> chooser;

    // Without this window, no tooltip appears.
    juce::TooltipWindow tooltipWindow { this };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (DrumStaplerEditor)
};
