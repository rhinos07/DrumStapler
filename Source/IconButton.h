#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

namespace ds::ui
{
// Small button with a symbol: menu, previous, next, random (dice) or help. The text is its tooltip and its
// name for screen readers. The same symbols are used in all places.
class IconButton : public juce::Button
{
public:
    enum class Icon { menu, previous, next, random, help };
    IconButton (Icon icon, const juce::String& text);
    void paintButton (juce::Graphics&, bool highlighted, bool down) override;

    // Tooltips of the sample bar (channel strip and EDIT)
    static constexpr const char* channelMenuTip = "Channel menu: Load Sample..., Remove Sample";
    static constexpr const char* previousSampleTip = "Previous sample in the folder";
    static constexpr const char* nextSampleTip = "Next sample in the folder";
    static constexpr const char* randomSampleTip = "Random sample from the folder";

private:
    Icon icon;
};
} // namespace ds::ui
