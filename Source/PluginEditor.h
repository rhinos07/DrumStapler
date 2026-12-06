#pragma once

#include "ChannelPages.h"
#include "IconButton.h"
#include "Theme.h"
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

// Audio files that DrumStapler can load
inline constexpr const char* audioWildcard = "*.wav;*.aif;*.aiff;*.flac;*.ogg";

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
    std::unique_ptr<juce::FocusOutline> createFocusOutlineForComponent (juce::Component&) override;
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

    // Text of the tooltip; the current value is added to it.
    void setTooltip (const juce::String& text);

private:
    juce::String knobName, tooltip, reasonUnavailable;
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

    // Menu of a sample channel: Load Sample... and Remove Sample. The test program replaces 'showMenu'
    // and 'askForSample'. 'askForSample' calls the function with the chosen file (empty file: cancelled).
    juce::PopupMenu createChannelMenu();
    std::function<void (juce::PopupMenu)> showMenu;
    std::function<void (std::function<void (const juce::File&)>)> askForSample;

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

    UnitSlider fader;
    std::unique_ptr<SliderAttachment> faderAttachment;
    ParamButton muteButton, soloButton;
    Knob panKnob, tuneKnob;
    IconButton menuButton, prevButton, nextButton, randomButton;
    ChannelNameButton nameButton;
    bool selected = false;
    std::unique_ptr<juce::FileChooser> chooser;
};

// Filter section of a channel: power, slope, low cut and high cut sliders, two resonance knobs.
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
    Choice slope;
    std::unique_ptr<juce::ParameterAttachment> slopeWatcher;   // greys out the resonance with 24 and 48 dB
};

//==============================================================================
// Lower area of GLOBAL: velocity of the four channels, key tracking, choke and root note.
// The folders are in the gear menu.
class GlobalPage : public juce::Component
{
public:
    explicit GlobalPage (DrumStaplerProcessor& p);
    void paint (juce::Graphics&) override;
    void resized() override;
private:
    void updateKeyTrackButtons();
    ParamButton chokeButton, gateButton, keyTrackButton;
    juce::OwnedArray<ParamButton> channelKeyTrackButtons;
    juce::OwnedArray<Knob> velocityKnobs;
    juce::Slider rootSlider;
    juce::Label rootLabel, keyTrackLabel, velocityLabel;
    std::unique_ptr<SliderAttachment> rootAttachment;
};

// Holds the whole interface at its base size of 1200 x 800. The editor scales it as one piece.
class ScaledRoot : public juce::Component
{
public:
    std::function<void (juce::Graphics&)> onPaint, onPaintOver;
    std::function<void()> onResize;
    void paint (juce::Graphics& g) override             { if (onPaint != nullptr) onPaint (g); }
    void paintOverChildren (juce::Graphics& g) override { if (onPaintOver != nullptr) onPaintOver (g); }
    void resized() override                             { if (onResize != nullptr) onResize(); }
};

// Small button with a gear: opens the menu with the folders.
class GearButton : public juce::Button
{
public:
    GearButton() : juce::Button ("Settings") {}
    void paintButton (juce::Graphics&, bool highlighted, bool down) override;
};

//==============================================================================
// Envelope of the last hit. A click plays the sound, like PLAY.
class ScopeView : public juce::Component,
                  public juce::SettableTooltipClient
{
public:
    explicit ScopeView (DrumStaplerProcessor& p);
    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    std::function<void()> onClick, onRelease;
private:
    DrumStaplerProcessor& processor;
    bool pressed = false;
};

// Drag this box into the DAW to get the current hit as a WAV file.
class DragHitBox : public juce::Component
{
public:
    explicit DragHitBox (DrumStaplerProcessor& p) : processor (p) {}
    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override { attemptedThisGesture = false; }
    void mouseDrag (const juce::MouseEvent&) override;
private:
    DrumStaplerProcessor& processor;
    bool dragging = false;
    bool attemptedThisGesture = false;
};
// Page "Coming from Stacker" over the whole window
class HelpPage : public juce::Component
{
public:
    HelpPage();
    void paint (juce::Graphics&) override;
    void resized() override;
    bool keyPressed (const juce::KeyPress&) override;
    static juce::String helpText();
private:
    juce::Label title;
    juce::TextEditor text;
    juce::TextButton closeButton { "Close" };
};

// Import status below the preset name. A click opens the list of the notes.
class StatusButton : public juce::Button
{
public:
    StatusButton() : juce::Button ("Import status") {}
    void paintButton (juce::Graphics&, bool highlighted, bool down) override;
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
    void resized() override;

    static constexpr int baseWidth = 1200, baseHeight = 800;
    static constexpr float minScale = 0.75f, maxScale = 2.0f;
    void setScale (float scale);            // 0.75 to 2; the size stays only in memory

    // The logo, loaded once from the embedded SVG (empty if it cannot be read)
    const juce::Drawable* getLogo() const noexcept { return logo.get(); }

    // Asks for a folder and calls the function with the result. The result is an empty file if the user
    // cancels. The test program replaces 'askForFolder', 'showGearMenu' and 'showMessage'.
    using FolderCallback = std::function<void (const juce::File&)>;
    std::function<void (const juce::String& title, const juce::File& start, FolderCallback)> askForFolder;

    // Gear menu: the sample library and the Stacker folder with their paths
    juce::PopupMenu createGearMenu();
    std::function<void (juce::PopupMenu)> showGearMenu;
    std::function<void (const juce::String&)> showMessage;

    // Preset menu (Save Preset..., Export WAV..., Show Preset List) and the list of the import notes.
    // The test program replaces the 'show' functions and the actions.
    juce::PopupMenu createPresetMenu();
    juce::PopupMenu createImportMenu();
    std::function<void (juce::PopupMenu)> showPresetMenu, showImportMenu;
    std::function<void()> saveAction, exportAction;
    std::function<juce::File()> userPresetFolder = DrumStaplerProcessor::getPresetFolder;

private:
    void changeListenerCallback (juce::ChangeBroadcaster*) override;
    void timerCallback() override;

    // FileBrowserListener (preset tree)
    void selectionChanged() override {}
    void fileClicked (const juce::File&, const juce::MouseEvent&) override {}
    void fileDoubleClicked (const juce::File& file) override;
    void browserRootChanged (const juce::File&) override {}

    void paintContent (juce::Graphics&);
    void paintContentOver (juce::Graphics&);
    void layoutContent();
    void showFocusOutlines (juce::Component&);

    void refreshAll();
    void createNavigation();
    void changeView (const std::function<void (ds::EditorViewState&)>& change);
    void applyView();               // shows what the view state says; does not change any parameter
    void updateHeading();
    void createPresetPanel();
    void updatePresetPanel();       // folder of the tree, or the button that asks for the Stacker folder
    bool showsStackerPresets() const;
    juce::File currentPresetRoot() const;      // empty file: no Stacker folder with presets
    void chooseStackerFolder (bool fromMenu);
    void useStackerFolder (const juce::File& folder, bool fromMenu);
    void updateFxActive();
    void updateImportStatus();
    void savePreset();
    void stepPreset (int direction);
    void exportWav();
    // Writes the file at once, or asks first when it exists and the save dialog asked about another name.
    void confirmOverwrite (const juce::File& checkedByDialog, const juce::File& file, std::function<void (const juce::File&)> write);

    DrumStaplerProcessor& processor;
    ds::ui::DrumLookAndFeel lookAndFeel;
    ds::ui::ScaledRoot root;                    // parent of all parts; declared first, so it is deleted last
    std::unique_ptr<juce::Drawable> logo;
    juce::Rectangle<int> logoArea;

    juce::OwnedArray<ds::ui::ChannelStrip> strips;
    juce::OwnedArray<ds::ui::FilterStrip> filters;

    // Middle area: EDIT and FX of the selected channel, or the master effects
    juce::Label heading;
    juce::OwnedArray<juce::Component> editPages, fxPages, modPages;    // one for each sound channel
    juce::Array<ds::ui::SampleEditPage*> sampleEditPages;
    ds::ui::SynthEditPage* synthEditPage = nullptr;
    std::unique_ptr<ds::ui::MasterPage> masterPage;
    std::unique_ptr<ds::ui::ReturnsPage> returnsPage;     // FX of MASTER
    juce::Rectangle<int> middleArea;

    // Lower area: tabs, EDIT / FX and the content of the tab
    juce::OwnedArray<juce::TextButton> tabButtons;      // in the order of EditorViewState::Tab
    juce::OwnedArray<juce::TextButton> pageButtons;     // in the order of EditorViewState::Page
    juce::OwnedArray<juce::TextButton> rightButtons;    // in the order of EditorViewState::RightPanel
    std::unique_ptr<ds::ui::ScatterPage> scatterPage;
    std::unique_ptr<ds::ui::GlobalPage> globalPage;
    std::unique_ptr<ds::ui::EnvelopePage> envelopePage;
    std::unique_ptr<ds::ui::MacroPanel> macroPanel;             // visible in each view
    std::unique_ptr<ds::ui::AssignmentList> assignmentList;

    // Master and presets
    ds::ui::ChannelNameButton masterButton;
    ds::ui::UnitSlider masterFader;
    std::unique_ptr<ds::ui::SliderAttachment> masterAttachment;
    float masterLevel[2] { 0.0f, 0.0f };
    std::array<float, ds::numChannels> channelLevels {};
    ds::ui::ScopeView scopeView;
    ds::ui::IconButton presetMenuButton, prevPreset, nextPreset;
    juce::TextButton savePresetButton { "Save" }, playButton { "PLAY" };
    bool playButtonDown = false;
    juce::Label presetLabel;
    ds::ui::StatusButton importStatus;
    ds::ui::IconButton helpButton;
    ds::ui::HelpPage helpPage;
    juce::TextButton fxActiveButton { "FX ACTIVE" };     // Drive, EQ or Compressor of the master change the sound
    ds::ui::GearButton gearButton;
    juce::ComboBox presetSource;
    juce::TextButton factoryPresetButton { "Factory presets" };
    juce::Rectangle<int> presetContentBounds;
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
