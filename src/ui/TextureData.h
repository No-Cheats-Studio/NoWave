// Seam for the embedded texture data (phase-4 plan 3.1/3.5, P4-Q1): the colour maps go into the
// standalone app, the VST3 and the AU, not into nowave-cli. The plugin code (TextureLibrary) only
// calls findEmbeddedTexture(); which definition it gets is decided per linked program, never in
// the shared code target NoWave:
//   - TextureData.cpp      (adapter "data"): looks the file up in the binary data NoWaveTextureData
//                          (juce_add_binary_data over resources/textures/*.jpg);
//   - TextureDataStub.cpp  (adapter "stub"): finds nothing.
// cmake/NoWavePlugin.cmake builds both as object libraries (nowave_texture_data,
// nowave_texture_stub); every target that links NoWave links exactly one of them: the plugin
// formats and the plugin and standalone tests the data, nowave-cli and its tests the stub. While
// resources/textures holds no JPG, the data adapter is built from the stub source as well.
//
// Threads: any thread (immutable data). Errors: none; an unknown file gives std::nullopt.
// JUCE-free.
#pragma once

#include <cstddef>
#include <optional>
#include <string_view>

namespace nowave
{
/** Bytes of one embedded file (static storage, valid for the whole process). */
struct EmbeddedTexture
{
    const void* data = nullptr;
    std::size_t size = 0;
};

/** The embedded file with exactly this name (file name only, case-sensitive, e.g. "Concrete034_color.jpg"). */
std::optional<EmbeddedTexture> findEmbeddedTexture(std::string_view file) noexcept;
} // namespace nowave
