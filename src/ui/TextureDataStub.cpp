// Adapter "stub" of ui/TextureData.h: no embedded textures (nowave-cli and its tests, P4-Q1; also
// the data adapter as long as resources/textures holds no JPG). The viewport then draws flat
// colours (phase-4 invariant 7).

#include "ui/TextureData.h"

namespace nowave
{
std::optional<EmbeddedTexture> findEmbeddedTexture(std::string_view file) noexcept
{
    static_cast<void>(file);
    return std::nullopt;
}
} // namespace nowave
