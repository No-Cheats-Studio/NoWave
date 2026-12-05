#include "ui/TextureLibrary.h"

#include "ui/TextureData.h"

#include <algorithm>
#include <chrono>
#include <cstddef>

namespace nowave
{
namespace
{
double millisecondsSince(std::chrono::steady_clock::time_point start)
{
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
}

/** Clears pending GL errors (bounded: a lost context can report errors forever). */
void clearGlErrors() noexcept
{
    for (int i = 0; i < 32 && juce::gl::glGetError() != juce::gl::GL_NO_ERROR; ++i)
    {
    }
}
} // namespace

TextureLibrary::TextureLibrary() = default;

TextureLibrary::~TextureLibrary() = default;

bool TextureLibrary::isEmbedded(std::string_view file) noexcept
{
    return findEmbeddedTexture(file).has_value();
}

std::optional<TextureLibrary::Pixels> TextureLibrary::decode(std::string_view file)
{
    const std::optional<EmbeddedTexture> embedded = findEmbeddedTexture(file);
    if (!embedded || embedded->data == nullptr || embedded->size == 0)
        return std::nullopt;

    const juce::Image image = juce::ImageFileFormat::loadFrom(embedded->data, embedded->size);
    if (!image.isValid() || image.getWidth() != kLayerSize || image.getHeight() != kLayerSize)
        return std::nullopt;

    Pixels pixels;
    pixels.width = kLayerSize;
    pixels.height = kLayerSize;
    pixels.rgba.resize(static_cast<std::size_t>(kLayerSize) * kLayerSize * 4u);
    const juce::Image::BitmapData bitmap(image, juce::Image::BitmapData::readOnly);
    const auto format = bitmap.pixelFormat;
    const int stride = bitmap.pixelStride;
    std::uint8_t* out = pixels.rgba.data();
    for (int row = 0; row < kLayerSize; ++row)
    {
        // GL rows run bottom-up: the last image row becomes the first, the map stays upright.
        const juce::uint8* in = bitmap.getLinePointer(kLayerSize - 1 - row);
        for (int x = 0; x < kLayerSize; ++x, in += stride, out += 4)
        {
            if (format == juce::Image::RGB)
            {
                const auto* p = reinterpret_cast<const juce::PixelRGB*>(in);
                out[0] = p->getRed();
                out[1] = p->getGreen();
                out[2] = p->getBlue();
            }
            else if (format == juce::Image::ARGB)
            {
                // JPEGs are opaque (alpha 255): premultiplied equals straight colour.
                const auto* p = reinterpret_cast<const juce::PixelARGB*>(in);
                out[0] = p->getRed();
                out[1] = p->getGreen();
                out[2] = p->getBlue();
            }
            else
            {
                out[0] = out[1] = out[2] = in[0]; // single channel: grey
            }
            out[3] = 255;
        }
    }
    return pixels;
}

TextureLibrary::UploadReport TextureLibrary::upload(const std::vector<std::string>& wanted)
{
    using namespace juce::gl;

    UploadReport report;
    if (wanted == files && (texture != 0 || wanted.empty()))
        return report;

    release();
    report.changed = true;
    if (wanted.empty())
        return report;

    const std::size_t count = std::min(wanted.size(), kMaxLayers);
    for (std::size_t i = count; i < wanted.size(); ++i)
        report.failed.push_back(wanted[i]);

    clearGlErrors();
    const auto uploadStart = std::chrono::steady_clock::now();
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D_ARRAY, texture);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
    glTexImage3D(GL_TEXTURE_2D_ARRAY, 0, GL_RGBA8, kLayerSize, kLayerSize, static_cast<GLsizei>(count), 0, GL_RGBA,
                 GL_UNSIGNED_BYTE, nullptr);

    // One map at a time: at most one decoded image (4 MiB) in memory.
    for (std::size_t i = 0; i < count; ++i)
    {
        const auto decodeStart = std::chrono::steady_clock::now();
        const std::optional<Pixels> pixels = decode(wanted[i]);
        report.decodeMilliseconds += millisecondsSince(decodeStart);
        if (!pixels)
        {
            report.failed.push_back(wanted[i]);
            continue;
        }
        glTexSubImage3D(GL_TEXTURE_2D_ARRAY, 0, 0, 0, static_cast<GLint>(i), kLayerSize, kLayerSize, 1, GL_RGBA,
                        GL_UNSIGNED_BYTE, pixels->rgba.data());
    }
    glGenerateMipmap(GL_TEXTURE_2D_ARRAY);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_S, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_T, GL_REPEAT);
    glBindTexture(GL_TEXTURE_2D_ARRAY, 0);
    const bool glFailed = glGetError() != GL_NO_ERROR;
    report.uploadMilliseconds = millisecondsSince(uploadStart) - report.decodeMilliseconds;

    if (glFailed)
    {
        release();
        report.failed.assign(wanted.begin(), wanted.end());
        return report;
    }
    files.assign(wanted.begin(), wanted.begin() + static_cast<std::ptrdiff_t>(count));
    return report;
}

void TextureLibrary::release() noexcept
{
    if (texture != 0)
        juce::gl::glDeleteTextures(1, &texture);
    texture = 0;
    files.clear();
}
} // namespace nowave
