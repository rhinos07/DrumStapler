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

    enum class Page { edit = 0, fx, mod };
    enum class Tab { scatter = 0, global, amp, pitch, noise, modEnv };   // NOISE: only for SY; MOD ENV: mod envelopes and pumps
    enum class RightPanel { assignments = 0, presets };

    int selected = 0;                       // sound channel or master
    int lastSound = 0;                      // AMP, PITCH and NOISE belong to this channel
    Page page = Page::edit;                 // page of the last sound channel; it stays the same for MASTER
    Page masterPage = Page::edit;           // MASTER: EDIT (master effects) or FX (return channels)
    Tab tab = Tab::amp;
    int modEnvelope = 0;                    // MOD ENV shows mod envelope 1..4 (0..3) or the pump of the delay (4) or room (5)
    RightPanel right = RightPanel::presets;
    float scale = 1.0f;                     // size of the window: 0.75 to 2 times 1200 x 800

    bool isGlobal() const noexcept { return tab == Tab::global; }
    bool isMaster() const noexcept { return ! isGlobal() && selected == master; }

    // True if the middle area shows this channel. In GLOBAL, no channel is selected.
    bool isSelected (int channel) const noexcept { return ! isGlobal() && selected == channel; }

    // MASTER has EDIT and FX (the returns), no MOD. GLOBAL has no page.
    bool isPageActive (Page p) const noexcept { return ! isGlobal() && p == (isMaster() ? masterPage : page); }
    bool isPageEnabled (Page p) const noexcept { return ! isGlobal() && (! isMaster() || p != Page::mod); }
    bool isTabEnabled (Tab t) const noexcept
    {
        if (t == Tab::noise)
            return ! isMaster() && lastSound == numSoundChannels - 1;
        return ! isMaster() || (t != Tab::amp && t != Tab::pitch);
    }
    bool isEnvelopeTab() const noexcept { return tab == Tab::amp || tab == Tab::pitch || tab == Tab::noise || tab == Tab::modEnv; }

    void clickChannel (int channel) noexcept
    {
        if (channel == master)
        {
            if (tab != Tab::scatter && tab != Tab::modEnv)
                tab = Tab::scatter;         // AMP, PITCH, NOISE and GLOBAL do not belong to MASTER
            selected = master;
            return;
        }
        if (channel < 0 || channel >= numSoundChannels)
            return;

        if (isSelected (channel))
        {
            page = page == Page::edit ? Page::fx : Page::edit;    // from FX or MOD back to EDIT
            return;
        }
        if (isGlobal() || (tab == Tab::noise && channel != numSoundChannels - 1))
            tab = Tab::amp;                 // NOISE belongs to SY only
        selected = lastSound = channel;
        page = Page::edit;
    }

    // Shows a channel; unlike a click, it does not change between EDIT and FX.
    void openChannel (int channel) noexcept
    {
        if (! isSelected (channel))
            clickChannel (channel);
    }

    void clickPage (Page p) noexcept
    {
        if (! isPageEnabled (p))
            return;
        if (isMaster())
            masterPage = p;
        else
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
};
} // namespace ds
