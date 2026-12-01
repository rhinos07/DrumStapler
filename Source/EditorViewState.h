#pragma once

// What the editor shows: selected channel, EDIT or FX, the tab at the bottom and the right panel.
// This is not a sound setting. The processor keeps it only in memory, so that it stays the same when
// the plugin window closes and opens again. It is not part of the state, so it is not in presets
// or projects. Use it only on the message thread.
// This header has no JUCE dependency.
namespace ds
{
struct EditorViewState
{
    // Channels: 0..2 = S1-S3, 3 = SY
    static constexpr int numSoundChannels = 4;
    static constexpr int master = 4;

    enum class Page { edit = 0, fx };
    enum class Tab { scatter = 0, global, amp, pitch };
    enum class RightPanel { assignments = 0, presets };

    int selected = 0;                       // sound channel or master
    int lastSound = 0;                      // AMP and PITCH belong to this channel
    Page page = Page::edit;                 // page of the last sound channel; it stays the same for MASTER
    Tab tab = Tab::amp;
    RightPanel right = RightPanel::presets;

    bool isGlobal() const noexcept { return tab == Tab::global; }
    bool isMaster() const noexcept { return ! isGlobal() && selected == master; }

    // True if the middle area shows this channel. In GLOBAL, no channel is selected.
    bool isSelected (int channel) const noexcept { return ! isGlobal() && selected == channel; }

    // MASTER has only one page. It counts as EDIT. GLOBAL has no page.
    bool isPageActive (Page p) const noexcept { return ! isGlobal() && p == (isMaster() ? Page::edit : page); }
    bool isPageEnabled (Page p) const noexcept { return ! isGlobal() && (! isMaster() || p == Page::edit); }
    bool isTabEnabled (Tab t) const noexcept { return ! isMaster() || (t != Tab::amp && t != Tab::pitch); }

    void clickChannel (int channel) noexcept
    {
        if (channel == master)
        {
            if (tab != Tab::scatter)
                tab = Tab::scatter;         // AMP, PITCH and GLOBAL do not belong to MASTER
            selected = master;
            return;
        }
        if (channel < 0 || channel >= numSoundChannels)
            return;

        if (isSelected (channel))
        {
            page = page == Page::edit ? Page::fx : Page::edit;
            return;
        }
        if (isGlobal())
            tab = Tab::amp;
        selected = lastSound = channel;
        page = Page::edit;
    }

    void clickPage (Page p) noexcept
    {
        if (isPageEnabled (p) && ! isMaster())
            page = p;
    }

    void clickTab (Tab t) noexcept
    {
        if (! isTabEnabled (t))
            return;
        if (isGlobal() && t != Tab::global)
            selected = lastSound;           // back to the last sound channel and its page
        tab = t;
    }

    // Opens the amp or pitch envelope of a sound channel (selection inside the envelope page).
    void openEnvelope (int channel, bool pitch) noexcept
    {
        if (channel < 0 || channel >= numSoundChannels)
            return;
        if (! isSelected (channel))
            clickChannel (channel);
        tab = pitch ? Tab::pitch : Tab::amp;
    }
};
} // namespace ds
