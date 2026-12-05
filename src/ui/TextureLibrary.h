#pragma once

#include <juce_opengl/juce_opengl.h>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace nowave
{
/**
 * The colour maps of the current room as one GL_TEXTURE_2D_ARRAY (phase-4 plan 3.4, P4-04):
 * decodes the embedded JPGs (ui/TextureData.h) with JUCE's JPEG decoder and uploads exactly the
 * layers the room needs (at most kMaxLayers of kLayerSize^2 RGBA8, with mipmaps, repeat wrap,
 * trilinear filtering). The layer list comes from viewport::TextureAssignment; an unchanged list
 * keeps the array without decoding again (furniture edits, P4-07).
 *
 * A file that is not embedded (nowave-cli links the stub of the seam), cannot be decoded or is
 * not kLayerSize^2 is reported as failed; so is every layer if GL reports an error. The viewport
 * then draws those surfaces flat (TextureAssignment's availability); nothing here throws or stops
 * drawing (phase-4 invariant 7).
 *
 * Threads: constructor and destructor on any thread (no GL there; release() must have run on the
 * render thread before the context goes away). decode() and isEmbedded() on any thread; upload(),
 * textureId(), layers() and release() only on the GL render thread with the context active.
 *
 * The viewport owns one, so every program that links the plugin code needs exactly one adapter of
 * the TextureData seam (checked at link time).
 */
class TextureLibrary
{
public:
    /** Edge length of every colour map and layer (resources/textures, checked by check_textures). */
    static constexpr int kLayerSize = 1024;
    /** Most layers of the array (= viewport::TextureAssignment::kMaxLayers, plan 3.4). */
    static constexpr std::size_t kMaxLayers = 24;

    /** Decoded colour map: RGBA8, rows from the bottom of the image up (GL texture order). */
    struct Pixels
    {
        int width = 0;
        int height = 0;
        std::vector<std::uint8_t> rgba;
    };

    /** Result of upload(). */
    struct UploadReport
    {
        std::vector<std::string> failed; // files whose layer holds no image (draw them flat)
        double decodeMilliseconds = 0.0; // decoding only (JPEG -> RGBA8), summed over the files
        double uploadMilliseconds = 0.0; // GL upload and mipmaps
        bool changed = false;            // false: the array already held these files
    };

    TextureLibrary();
    ~TextureLibrary();
    TextureLibrary(const TextureLibrary&) = delete;
    TextureLibrary& operator=(const TextureLibrary&) = delete;

    /** Any thread: true if the colour map `file` is embedded in this program (never in nowave-cli). */
    static bool isEmbedded(std::string_view file) noexcept;

    /**
     * Any thread: the embedded colour map `file` decoded to RGBA8 (upright on a wall: the first row
     * is the bottom of the image). nullopt if it is not embedded, not decodable or not
     * kLayerSize x kLayerSize.
     */
    static std::optional<Pixels> decode(std::string_view file);

    /**
     * Render thread, context active: afterwards the array holds `files` (layer i = files[i]). An
     * unchanged list does nothing. An empty list releases the array. Files beyond kMaxLayers fail.
     */
    UploadReport upload(const std::vector<std::string>& files);

    /** Render thread: the GL_TEXTURE_2D_ARRAY name, 0 if there is none. */
    GLuint textureId() const noexcept { return texture; }

    /** Render thread: the files of the layers of the current array (empty if there is none). */
    const std::vector<std::string>& layers() const noexcept { return files; }

    /** Render thread, context active: frees the GL objects (Viewport3DComponent::openGLContextClosing). */
    void release() noexcept;

private:
    GLuint texture = 0;
    std::vector<std::string> files;
};
} // namespace nowave
