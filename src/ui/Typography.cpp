// Stub of ui/Typography.h (P5-01): the JUCE default font for every role; P5-05 adds the bundled
// typefaces and the system text font.

#include "ui/Typography.h"

namespace nowave::typography
{
namespace
{
juce::Font defaultFont(float size, Weight weight)
{
    return juce::Font(juce::FontOptions(size, weight == Weight::regular ? juce::Font::plain : juce::Font::bold));
}
} // namespace

juce::Font text(float size, Weight weight)
{
    return defaultFont(size, weight);
}

juce::Font display(float size, Weight weight)
{
    return defaultFont(size, weight);
}

juce::Font mono(float size, Weight weight)
{
    return defaultFont(size, weight);
}
} // namespace nowave::typography
