// Adapter "data" of ui/FontData.h: the files of resources/fonts/*.ttf, embedded by
// juce_add_binary_data(NoWaveFontData ...) in cmake/NoWavePlugin.cmake (standalone, VST3, AU,
// plugin and standalone tests). The generated header is plain C++ (no JUCE).

#include "ui/FontData.h"

#include <NoWaveFontData.h>

#include <algorithm>
#include <cstddef>
#include <string_view>
#include <vector>

namespace nowave
{
namespace
{
/** The embedded files with a non-empty payload, sorted by file name (built once). */
const std::vector<EmbeddedFont>& fontList()
{
    static const std::vector<EmbeddedFont> fonts = []
    {
        std::vector<EmbeddedFont> list;
        // juceaide lists every file twice: as a C identifier (namedResourceList,
        // "SpaceGrotesk_Medium_ttf") and with its original file name (originalFilenames, same order).
        for (int i = 0; i < NoWaveFontData::namedResourceListSize; ++i)
        {
            const char* original = NoWaveFontData::originalFilenames[i];
            if (original == nullptr)
                continue;
            int size = 0;
            const char* data = NoWaveFontData::getNamedResource(NoWaveFontData::namedResourceList[i], size);
            if (data == nullptr || size <= 0)
                continue;
            list.push_back({ std::string_view(original), data, static_cast<std::size_t>(size) });
        }
        std::sort(list.begin(), list.end(),
                  [](const EmbeddedFont& a, const EmbeddedFont& b) { return a.file < b.file; });
        return list;
    }();
    return fonts;
}
} // namespace

std::span<const EmbeddedFont> embeddedFonts() noexcept
{
    const auto& list = fontList();
    return { list.data(), list.size() };
}

std::optional<EmbeddedFont> findEmbeddedFont(std::string_view file) noexcept
{
    for (const auto& font : fontList())
        if (font.file == file)
            return font;
    return std::nullopt;
}
} // namespace nowave
