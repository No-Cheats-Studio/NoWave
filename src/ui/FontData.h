// Seam for the embedded font data (phase-5 plan 3.1, P5-01): the bundled TTF files of
// resources/fonts (Space Grotesk and JetBrains Mono, P5-03) go into the standalone app, the VST3
// and the AU, not into nowave-cli. Mirror of the texture seam (ui/TextureData.h). The plugin code
// (Typography, P5-05) only calls the functions below; which definition it gets is decided per
// linked program, never in the shared code target NoWave:
//   - FontData.cpp      (adapter "data"): the files in the binary data NoWaveFontData
//                       (juce_add_binary_data over resources/fonts/*.ttf);
//   - FontDataStub.cpp  (adapter "stub"): no fonts; the UI then uses the system font.
// cmake/NoWavePlugin.cmake builds both as object libraries (nowave_font_data, nowave_font_stub);
// every target that links NoWave links exactly one of them: the plugin formats and the plugin and
// standalone tests the data, nowave-cli and its tests the stub. While resources/fonts holds no
// TTF, the data adapter is built from the stub source as well.
//
// Shared code should not spell the font file names: the CLI check of the plan (8.4) greps the
// CLI binary for "SpaceGrotesk" and "JetBrainsMono". Pick typefaces by enumerating
// embeddedFonts() and reading the family and style of the created typeface instead.
//
// Threads: any thread (immutable data, the list is built once on first use). Errors: none; an
// unknown file gives std::nullopt, the stub an empty list. JUCE-free.
#pragma once

#include <cstddef>
#include <optional>
#include <span>
#include <string_view>

namespace nowave
{
/** Bytes of one embedded font file (static storage, valid for the whole process). */
struct EmbeddedFont
{
    std::string_view file;   // original file name, e.g. as listed in resources/fonts/manifest.json
    const void* data = nullptr;
    std::size_t size = 0;
};

/** Every embedded font file, sorted by file name; empty with the stub. */
std::span<const EmbeddedFont> embeddedFonts() noexcept;

/** The embedded file with exactly this name (file name only, case-sensitive). */
std::optional<EmbeddedFont> findEmbeddedFont(std::string_view file) noexcept;
} // namespace nowave
