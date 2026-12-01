#pragma once

#include "PluginProcessor.h"
#include <juce_gui_extra/juce_gui_extra.h>

namespace ds::ui
{
// Tab page: four macro knobs with editable names and the list of their assignments.
class MacroPage : public juce::Component
{
public:
    explicit MacroPage (DrumStaplerProcessor& p);
    void paint (juce::Graphics&) override;
    void resized() override;
    void refresh();

    // Text of the assignment list (also used by the tests).
    juce::String describeSlots() const;

private:
    DrumStaplerProcessor& processor;
    std::array<juce::Slider, numMacros> knobs;
    std::array<juce::Label, numMacros> names;
    std::array<std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment>, numMacros> attachments;
    juce::Label listTitle;
    juce::TextEditor list;
};
} // namespace ds::ui
