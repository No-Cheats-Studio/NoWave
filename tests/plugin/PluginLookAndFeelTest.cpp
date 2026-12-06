// LookAndFeel, typography and font data of the No Cheats design system (phase-5 plan 3.1, label
// lookandfeel). P5-01 registers the file with the contract of the stubs and of the font data seam;
// P5-05 adds the token pin table, the contrast checks and the widget gallery [.ui-gallery].

#include "ui/FontData.h"
#include "ui/NoCheatsLookAndFeel.h"
#include "ui/Typography.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <cstring>
#include <string>

TEST_CASE("Font data seam: the plugin tests get the bundled TTF files through the data adapter",
          "[plugin][lookandfeel]")
{
    // tests/plugin links nowave_font_data like the plugin formats; resources/fonts holds TTFs
    // since P5-03 (the CLI and its tests link the stub instead and get none).
    const auto fonts = nowave::embeddedFonts();
    REQUIRE_FALSE(fonts.empty());
    for (std::size_t i = 0; i < fonts.size(); ++i)
    {
        const auto& font = fonts[i];
        INFO(std::string(font.file));
        CHECK(font.file.ends_with(".ttf"));
        REQUIRE(font.data != nullptr);
        REQUIRE(font.size > 12u);
        // sfnt version of a TrueType outline font: 0x00010000 or "true".
        std::uint8_t head[4] {};
        std::memcpy(head, font.data, sizeof(head));
        const bool trueType = (head[0] == 0 && head[1] == 1 && head[2] == 0 && head[3] == 0)
                              || std::memcmp(head, "true", 4) == 0;
        CHECK(trueType);
        if (i > 0)
            CHECK(fonts[i - 1].file < font.file); // sorted, no duplicates

        const auto found = nowave::findEmbeddedFont(font.file);
        REQUIRE(found.has_value());
        CHECK(found->data == font.data);
        CHECK(found->size == font.size);
    }
    CHECK_FALSE(nowave::findEmbeddedFont("missing.ttf").has_value());
    CHECK_FALSE(nowave::findEmbeddedFont("").has_value());
}

TEST_CASE("Typography gives every role a font of the requested size", "[plugin][lookandfeel]")
{
    using nowave::typography::Weight;
    for (const float size : { 11.0f, 13.0f, 20.0f, 40.0f })
    {
        CHECK(nowave::typography::text(size).getHeight() == Catch::Approx(size));
        CHECK(nowave::typography::display(size, Weight::bold).getHeight() == Catch::Approx(size));
        CHECK(nowave::typography::mono(size, Weight::medium).getHeight() == Catch::Approx(size));
    }
}

TEST_CASE("The No Cheats LookAndFeel can be set on a component, paint it and be removed again",
          "[plugin][lookandfeel]")
{
    nowave::NoCheatsLookAndFeel lookAndFeel;
    juce::TextButton button("Generate");
    button.setSize(120, 32);
    button.setLookAndFeel(&lookAndFeel);
    CHECK(&button.getLookAndFeel() == &lookAndFeel);
    const auto image = button.createComponentSnapshot(button.getLocalBounds(), true, 1.0f);
    CHECK(image.getWidth() == 120);
    CHECK(image.getHeight() == 32);
    button.setLookAndFeel(nullptr);
    CHECK(&button.getLookAndFeel() != &lookAndFeel);
}
