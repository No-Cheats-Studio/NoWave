#include "ui/TextureLibrary.h"

#include "ui/TextureData.h"

namespace nowave
{
TextureLibrary::TextureLibrary() = default;

TextureLibrary::~TextureLibrary() = default;

bool TextureLibrary::isEmbedded(std::string_view file) noexcept
{
    return findEmbeddedTexture(file).has_value();
}

void TextureLibrary::release() noexcept
{
    // Stub (P4-01): no GL objects yet (P4-04).
}
} // namespace nowave
