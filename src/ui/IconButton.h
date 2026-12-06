// Icon button of the dock rail, the sources toggle and the panel close button (phase-5 P5-08a), and
// the icons themselves. A button without text: it draws a stroked icon (24 x 24 design grid, 1.75 px
// line, round caps) in the centre. Rest: --text-secondary; hover: --fill-1 and --text-primary;
// pressed: --fill-3; toggled on: --fill-2 and --accent. Disabled: 45 % like the other widgets.
// Keyboard focus draws the focus ring of the design system. Give it a name (the screen reader's
// label) and a tooltip; a button that toggles also gets setClickingTogglesState(true) so that the
// accessibility role reports its state.
//
// Threads: message thread only.
#pragma once

#include "ui/NoCheatsLookAndFeel.h"
#include "ui/Palette.h"

#include <juce_gui_basics/juce_gui_basics.h>

namespace nowave
{
class IconButton final : public juce::Button
{
public:
    IconButton(const juce::String& name, juce::Path iconPath, float iconSizePixels = 20.0f)
        : juce::Button(name), icon(std::move(iconPath)), iconSize(iconSizePixels)
    {
    }

    void setIcon(juce::Path newIcon)
    {
        icon = std::move(newIcon);
        repaint();
    }

    void paintButton(juce::Graphics& g, bool shouldDrawButtonAsHighlighted, bool shouldDrawButtonAsDown) override
    {
        const auto bounds = getLocalBounds().toFloat();
        const bool on = getToggleState();
        const float alpha = isEnabled() ? 1.0f : 0.45f;
        const auto colour = [](uint32_t argb) { return juce::Colour(argb); };

        if (on || shouldDrawButtonAsHighlighted || shouldDrawButtonAsDown)
        {
            g.setColour(colour(shouldDrawButtonAsDown ? token::fill3 : on ? token::fill2 : token::fill1).withMultipliedAlpha(alpha));
            g.fillRoundedRectangle(bounds, token::radiusS);
        }

        const auto target = juce::Rectangle<float>(iconSize, iconSize).withCentre(bounds.getCentre());
        const auto transform = juce::AffineTransform::scale(iconSize / 24.0f).translated(target.getX(), target.getY());
        g.setColour(colour(on ? token::accent : shouldDrawButtonAsHighlighted || shouldDrawButtonAsDown ? token::textPrimary
                                                                                                          : token::textSecondary)
                        .withMultipliedAlpha(alpha));
        g.strokePath(icon, juce::PathStrokeType(1.75f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded), transform);

        if (hasKeyboardFocus(false) && isEnabled())
            NoCheatsLookAndFeel::paintFocusRing(g, bounds, token::radiusS);
    }

private:
    juce::Path icon;
    float iconSize;
};

/** Icons on the 24 x 24 grid of IconButton (outline paths, stroked). */
namespace icons
{
/** A cube: the generator. */
inline juce::Path generator()
{
    juce::Path p;
    p.startNewSubPath(12.0f, 3.0f);
    p.lineTo(20.0f, 7.5f);
    p.lineTo(20.0f, 16.5f);
    p.lineTo(12.0f, 21.0f);
    p.lineTo(4.0f, 16.5f);
    p.lineTo(4.0f, 7.5f);
    p.closeSubPath();
    p.startNewSubPath(4.0f, 7.5f);
    p.lineTo(12.0f, 12.0f);
    p.lineTo(20.0f, 7.5f);
    p.startNewSubPath(12.0f, 12.0f);
    p.lineTo(12.0f, 21.0f);
    return p;
}

/** Four tiles: the materials. */
inline juce::Path materials()
{
    juce::Path p;
    for (const float x : { 4.0f, 13.5f })
        for (const float y : { 4.0f, 13.5f })
            p.addRoundedRectangle(x, y, 6.5f, 6.5f, 1.5f);
    return p;
}

/** Three sliders: the sources. */
inline juce::Path sources()
{
    juce::Path p;
    const float knobs[3][2] { { 6.0f, 15.0f }, { 12.0f, 9.0f }, { 18.0f, 13.0f } };
    for (const auto& knob : knobs)
    {
        p.startNewSubPath(knob[0], 4.0f);
        p.lineTo(knob[0], knob[1] - 2.5f);
        p.startNewSubPath(knob[0], knob[1] + 2.5f);
        p.lineTo(knob[0], 20.0f);
        p.addEllipse(knob[0] - 2.5f, knob[1] - 2.5f, 5.0f, 5.0f);
    }
    return p;
}

/** A cross: close. */
inline juce::Path close()
{
    juce::Path p;
    p.startNewSubPath(6.0f, 6.0f);
    p.lineTo(18.0f, 18.0f);
    p.startNewSubPath(18.0f, 6.0f);
    p.lineTo(6.0f, 18.0f);
    return p;
}
} // namespace icons
} // namespace nowave
