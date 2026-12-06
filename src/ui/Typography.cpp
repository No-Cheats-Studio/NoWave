// Typography of the No Cheats design system (phase-5 plan 3.1, P5-05); the contract is in
// ui/Typography.h.

#include "ui/Typography.h"

#include "ui/FontData.h"

#include <array>
#include <memory>
#include <span>

namespace nowave::typography
{
namespace detail
{
// Not declared in the header (its interface is frozen); PluginLookAndFeelTest declares it itself to
// check the fallback without bundled data. Slots: [0..2] display regular/medium/bold,
// [3..5] mono regular/medium/bold. Space Grotesk has no regular and JetBrains Mono no bold file, so
// those slots share the neighbouring weight (Typography.h). A slot stays null if no embedded file
// matches (the stub gives an empty list, every slot is null).
std::array<juce::Typeface::Ptr, 6> loadEmbedded(std::span<const EmbeddedFont> fonts);

std::array<juce::Typeface::Ptr, 6> loadEmbedded(std::span<const EmbeddedFont> fonts)
{
    struct Slots
    {
        juce::Typeface::Ptr regular, medium, bold;
    };
    Slots display, mono;

    for (const auto& font : fonts)
    {
        if (font.data == nullptr || font.size == 0)
            continue;
        const auto face = juce::Typeface::createSystemTypefaceFor(font.data, font.size);
        if (face == nullptr)
            continue;

        // Family and style come from the typeface, so this code spells no file name (the check of
        // plan 8.4 greps the CLI binary for them). The platform splits "family" and "style"
        // differently, therefore both are searched.
        const auto tag = (face->getName() + " " + face->getStyle()).toLowerCase();
        const bool isMono = tag.contains("jetbrains");
        if (!isMono && !tag.contains("grotesk"))
            continue;
        auto& slots = isMono ? mono : display;
        if (tag.contains("bold"))
            slots.bold = face;
        else if (tag.contains("medium"))
            slots.medium = face;
        else
            slots.regular = face;
    }

    // display(): regular maps to medium. mono(): bold maps to medium.
    if (display.regular == nullptr)
        display.regular = display.medium;
    if (mono.bold == nullptr)
        mono.bold = mono.medium;
    return { display.regular, display.medium, display.bold, mono.regular, mono.medium, mono.bold };
}
} // namespace detail

namespace
{
// The embedded typefaces, shared: the LookAndFeel holds a reference while the editor is open, so
// the cache lives as long as anything paints. Without a holder it is rebuilt per call (correct,
// only slower).
struct FaceCache
{
    std::array<juce::Typeface::Ptr, 6> faces { detail::loadEmbedded(embeddedFonts()) };
};

int weightIndex(Weight weight) noexcept
{
    return weight == Weight::regular ? 0 : weight == Weight::medium ? 1 : 2;
}

// Family of the body text: Windows "Segoe UI Variable Text", else "Segoe UI"; elsewhere the JUCE
// default sans-serif font (P5-Q1). Looked up once.
const juce::String& textFamily()
{
    static const juce::String family = []
    {
#if JUCE_WINDOWS
        const auto names = juce::Font::findAllTypefaceNames();
        if (names.contains("Segoe UI Variable Text"))
            return juce::String("Segoe UI Variable Text");
        if (names.contains("Segoe UI"))
            return juce::String("Segoe UI");
#endif
        return juce::Font::getDefaultSansSerifFontName();
    }();
    return family;
}

const juce::StringArray& textStyles()
{
    static const juce::StringArray styles = juce::Font::findAllTypefaceStyles(textFamily());
    return styles;
}

// Style names of the system family for a weight; empty if the family offers none of them (then the
// plain/bold flags decide).
juce::String textStyle(Weight weight)
{
    const auto& styles = textStyles();
    const auto has = [&styles](const char* style) { return styles.contains(style, true); };
    switch (weight)
    {
        case Weight::regular: return has("Regular") ? "Regular" : juce::String();
        case Weight::medium: return has("Semibold") ? "Semibold" : has("Medium") ? "Medium" : juce::String();
        case Weight::bold: return has("Bold") ? "Bold" : juce::String();
    }
    return {};
}

// Tracking of tokens.css (--tracking-*, em) by type step: large type tight, small type open.
float tracking(float size) noexcept
{
    if (size >= 40.0f) return -0.022f;
    if (size >= 28.0f) return -0.018f;
    if (size >= 22.0f) return -0.012f;
    if (size >= 18.0f) return -0.006f;
    if (size >= 15.0f) return -0.002f;
    if (size >= 14.0f) return 0.0f;
    if (size >= 13.0f) return 0.004f;
    if (size >= 12.0f) return 0.008f;
    return 0.016f;
}
} // namespace

namespace detail
{
// Keeps the typeface cache alive for as long as the returned handle lives (NoCheatsLookAndFeel).
std::shared_ptr<void> keepFacesAlive();

std::shared_ptr<void> keepFacesAlive()
{
    return std::make_shared<juce::SharedResourcePointer<FaceCache>>();
}
} // namespace detail

juce::Font text(float size, Weight weight)
{
    const auto style = textStyle(weight);
    const auto flags = weight == Weight::bold ? juce::Font::bold : juce::Font::plain;
    const auto options = style.isNotEmpty()
                             ? juce::FontOptions(textFamily(), style, size)
                             : juce::FontOptions(textFamily(), size, flags);
    return juce::Font(options.withKerningFactor(tracking(size)));
}

juce::Font display(float size, Weight weight)
{
    const juce::SharedResourcePointer<FaceCache> cache;
    if (const auto& face = cache->faces[static_cast<std::size_t>(weightIndex(weight))]; face != nullptr)
        return juce::Font(juce::FontOptions(face).withHeight(size).withKerningFactor(tracking(size)));
    return text(size, weight);
}

juce::Font mono(float size, Weight weight)
{
    const juce::SharedResourcePointer<FaceCache> cache;
    if (const auto& face = cache->faces[static_cast<std::size_t>(3 + weightIndex(weight))]; face != nullptr)
        return juce::Font(juce::FontOptions(face).withHeight(size)); // monospaced: figures are tabular, no tracking
    return text(size, weight == Weight::regular ? Weight::regular : Weight::medium);
}
} // namespace nowave::typography
