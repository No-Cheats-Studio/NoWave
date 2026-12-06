// Adapter "stub" of ui/FontData.h: no embedded fonts (nowave-cli and its tests; also the data
// adapter as long as resources/fonts holds no TTF). The UI then uses the system font (P5-Q1).

#include "ui/FontData.h"

namespace nowave
{
std::span<const EmbeddedFont> embeddedFonts() noexcept
{
    return {};
}

std::optional<EmbeddedFont> findEmbeddedFont(std::string_view file) noexcept
{
    static_cast<void>(file);
    return std::nullopt;
}
} // namespace nowave
