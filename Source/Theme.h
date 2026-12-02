#pragma once

#include <juce_graphics/juce_graphics.h>
#include <cmath>

// Colours, fonts and sizes of the user interface. This is the only place for them.
// Flat and dark; the tones follow ui-konzept/mockup.html. The contrast of text is measured (see the
// tests): text and dimText reach 4.5:1 on background, panel, section and control; the channel
// colours reach 4.5:1 as text only on background, panel and section.
namespace ds::theme
{
// Surfaces, from dark to light
inline const juce::Colour background { 0xff14171c };   // window, wells, value fields
inline const juce::Colour panel      { 0xff1b1f26 };   // channel strips, master, lower right panel
inline const juce::Colour section    { 0xff232831 };   // sections with controls
inline const juce::Colour control    { 0xff2d343f };   // buttons, knob bodies, fader caps
inline const juce::Colour line       { 0xff3a4350 };   // outlines, tracks, grid (never under text)
inline const juce::Colour separator  { 0xff0b0d10 };   // lines between the areas

// Text and signs
inline const juce::Colour text       { 0xffe8ecf1 };
inline const juce::Colour dimText    { 0xffa3adba };
inline const juce::Colour darkText   { 0xff14171c };   // on light fills: selected buttons, channel colours, accent
inline const juce::Colour accent     { 0xffd7e36a };   // macros, FX ACTIVE, import status, PLAY; the staple of the logo
inline const juce::Colour warning    { 0xffe8635a };   // missing file (only as a sign, not as text)
inline const juce::Colour meter      { 0xff8fc0f5 };

// Channels S1, S2, S3, SY. A colour is never the only sign: the short names stay.
inline juce::Colour channel (int index)
{
    static const juce::Colour colours[] = { juce::Colour (0xfff0647a), juce::Colour (0xfff2a541),
                                            juce::Colour (0xff4fc99a), juce::Colour (0xff58a6f5) };
    return colours[(index % 4 + 4) % 4];
}

// Sizes at 100 %
constexpr float minTextSize = 11.0f;
constexpr int minClickSize = 24;            // width and height of everything that can be clicked
constexpr int sectionGap = 6;
constexpr int titleHeight = 28;

// All text of the interface uses this font. It is never smaller than minTextSize.
inline juce::Font font (float size, bool bold = false)
{
    return juce::Font (juce::FontOptions (std::fmax (size, minTextSize), bold ? juce::Font::bold : juce::Font::plain));
}

// Contrast ratio after WCAG 2.x (1 to 21)
inline float contrast (juce::Colour a, juce::Colour b)
{
    auto luminance = [] (juce::Colour c)
    {
        auto channelValue = [] (juce::uint8 v)
        {
            const float x = (float) v / 255.0f;
            return x <= 0.03928f ? x / 12.92f : std::pow ((x + 0.055f) / 1.055f, 2.4f);
        };
        return 0.2126f * channelValue (c.getRed()) + 0.7152f * channelValue (c.getGreen()) + 0.0722f * channelValue (c.getBlue());
    };
    const float la = luminance (a), lb = luminance (b);
    return (std::fmax (la, lb) + 0.05f) / (std::fmin (la, lb) + 0.05f);
}
} // namespace ds::theme
