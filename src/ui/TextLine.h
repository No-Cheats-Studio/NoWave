// One line of text in a chosen font (phase-5 P5-08a). juce::Label cannot do this under the
// NoCheatsLookAndFeel: the look and feel decides the font of every label (getLabelFont), so a font set
// with Label::setFont is ignored. TextLine paints its text itself with the font from
// ui/Typography.h, a colour from the Label colour ids and an ellipsis for text that is too long, and
// otherwise stays a Label (text, tooltip, accessibility, colours).
//
// Threads: message thread only.
#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

namespace nowave
{
class TextLine : public juce::Label
{
public:
    TextLine() { setJustificationType(juce::Justification::centredLeft); }

    /** The font the line is painted in (from ui/Typography.h). */
    void setTextFont(const juce::Font& newFont)
    {
        lineFont = newFont;
        repaint();
    }
    /** The font the line is painted in. */
    const juce::Font& getTextFont() const noexcept { return lineFont; }

    /** Space left and right of the text, in pixels. */
    void setHorizontalPadding(int pixels)
    {
        padding = pixels;
        repaint();
    }
    int getHorizontalPadding() const noexcept { return padding; }

    void paint(juce::Graphics& g) override
    {
        const auto background = findColour(backgroundColourId);
        if (!background.isTransparent())
            g.fillAll(background);
        const float alpha = isEnabled() ? 1.0f : 0.5f;
        g.setColour(findColour(textColourId).withMultipliedAlpha(alpha));
        g.setFont(lineFont);
        g.drawText(getText(), getLocalBounds().reduced(padding, 0), getJustificationType(), true);
    }

private:
    juce::Font lineFont { juce::FontOptions(13.0f) };
    int padding = 0;
};
} // namespace nowave
