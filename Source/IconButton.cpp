#include "IconButton.h"
#include "Theme.h"

using namespace ds::ui;

IconButton::IconButton (Icon i, const juce::String& text) : juce::Button (text), icon (i)
{
    setTooltip (text);
    setTitle (text);
}

void IconButton::paintButton (juce::Graphics& g, bool highlighted, bool down)
{
    const auto area = getLocalBounds().toFloat().reduced (0.5f);
    g.setColour (ds::theme::control.brighter (down ? 0.25f : highlighted ? 0.15f : 0.0f));
    g.fillRoundedRectangle (area, 3.0f);
    g.setColour (ds::theme::line);
    g.drawRoundedRectangle (area, 3.0f, 1.0f);

    const auto colour = isEnabled() ? (highlighted ? juce::Colours::white : ds::theme::text) : ds::theme::dimText.withAlpha (0.5f);
    g.setColour (colour);
    const float s = juce::jmin (area.getWidth(), area.getHeight());
    const auto c = area.getCentre();
    juce::Path p;
    switch (icon)
    {
        case Icon::menu:
            p.addTriangle (c.x - s * 0.22f, c.y - s * 0.1f, c.x + s * 0.22f, c.y - s * 0.1f, c.x, c.y + s * 0.16f);
            g.fillPath (p);
            break;
        case Icon::previous:
        case Icon::next:
        {
            const float d = icon == Icon::next ? 1.0f : -1.0f;
            p.startNewSubPath (c.x - d * s * 0.1f, c.y - s * 0.22f);
            p.lineTo (c.x + d * s * 0.12f, c.y);
            p.lineTo (c.x - d * s * 0.1f, c.y + s * 0.22f);
            g.strokePath (p, juce::PathStrokeType (1.8f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
            break;
        }
        case Icon::random:
        {
            const float h = s * 0.62f;
            const auto die = juce::Rectangle<float> (h, h).withCentre (c);
            g.drawRoundedRectangle (die, h * 0.2f, 1.3f);
            const float r = h * 0.09f;
            for (const auto& pip : { juce::Point<float> (0.28f, 0.28f), { 0.72f, 0.28f }, { 0.5f, 0.5f }, { 0.28f, 0.72f }, { 0.72f, 0.72f } })
                g.fillEllipse (die.getX() + pip.x * h - r, die.getY() + pip.y * h - r, 2 * r, 2 * r);
            break;
        }
        case Icon::help:
            g.setFont (ds::theme::font (s * 0.62f, true));
            g.drawText ("?", area, juce::Justification::centred);
            break;
    }
}
