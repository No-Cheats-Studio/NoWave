#pragma once

#include <string_view>

namespace nowave
{
/**
 * The colour maps of the current room as one GL_TEXTURE_2D_ARRAY (phase-4 plan 3.4; P4-04
 * implements): decodes the embedded JPGs (ui/TextureData.h) with JUCE on first use and uploads only
 * the layers the room needs (at most 24). A missing or broken texture makes its layer a flat colour;
 * nothing here throws or stops drawing (invariant 7).
 *
 * Threads: constructor and destructor on the message thread (no GL there); release() and the
 * upload functions of P4-04 only on the GL render thread with the context active.
 *
 * Stub since P4-01: holds no GL objects. The viewport owns one, so every program that links the
 * plugin code needs exactly one adapter of the TextureData seam (checked at link time).
 */
class TextureLibrary
{
public:
    TextureLibrary();
    ~TextureLibrary();
    TextureLibrary(const TextureLibrary&) = delete;
    TextureLibrary& operator=(const TextureLibrary&) = delete;

    /** Any thread: true if the colour map `file` is embedded in this program (never in nowave-cli). */
    static bool isEmbedded(std::string_view file) noexcept;

    /** Render thread, context active: frees the GL objects (Viewport3DComponent::openGLContextClosing). */
    void release() noexcept;
};
} // namespace nowave
