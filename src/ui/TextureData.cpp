// Adapter "data" of ui/TextureData.h: the files of resources/textures/*.jpg, embedded by
// juce_add_binary_data(NoWaveTextureData ...) in cmake/NoWavePlugin.cmake (standalone, VST3, AU,
// plugin and standalone tests). The generated header is plain C++ (no JUCE).

#include "ui/TextureData.h"

#include <NoWaveTextureData.h>

#include <cstddef>
#include <string_view>

namespace nowave
{
std::optional<EmbeddedTexture> findEmbeddedTexture(std::string_view file) noexcept
{
    // juceaide lists every file twice: as a C identifier (namedResourceList, "Concrete034_color_jpg")
    // and with its original file name (originalFilenames, same order).
    for (int i = 0; i < NoWaveTextureData::namedResourceListSize; ++i)
    {
        const char* original = NoWaveTextureData::originalFilenames[i];
        if (original == nullptr || std::string_view(original) != file)
            continue;
        int size = 0;
        const char* data = NoWaveTextureData::getNamedResource(NoWaveTextureData::namedResourceList[i], size);
        if (data == nullptr || size <= 0)
            return std::nullopt;
        return EmbeddedTexture { data, static_cast<std::size_t>(size) };
    }
    return std::nullopt;
}
} // namespace nowave
