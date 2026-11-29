// PBR estimate (phase-2 plan 3.5): scattering per band from the roughness of a CC0 height or
// normal map (Kirchhoff/Rayleigh with a Gaussian surface), absorption from the material class.
// The result is an ordinary, editable material. Images are passed as pixel buffers; the core does
// not decode image files (decision E5).
// Frozen interface (phase-2 plan 3.2): changes only after agreement.
#pragma once

#include <nowave/material/Diagnostics.h>
#include <nowave/material/MaterialDefinition.h>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>

namespace nowave
{
// Limits of the pixel buffers (also checked by the C API).
inline constexpr uint32_t kPbrMinImageDimension = 4;
inline constexpr uint32_t kPbrMaxImageDimension = 8192;
inline constexpr uint64_t kPbrMaxImageBytes = uint64_t { 1 } << 30; // rowStrideBytes * height
inline constexpr uint32_t kPbrWorkingSize = 256;    // maps are resampled to 256 x 256 (periodic)
inline constexpr float kPbrMaxDisplacementDepthM = 0.5f;
inline constexpr double kPbrSpeedOfSound = 343.0;   // m/s

/**
 * Read-only view of a pixel buffer: rows from top to bottom, channels interleaved, 8 or 16 bits
 * per channel (16 bit in native byte order). Only channel 0 of a height map and channels 0..2 of
 * a normal map are read. The caller owns the memory; it must stay valid during the call.
 */
struct ImageView
{
    const void* data { nullptr };
    uint32_t width { 0 };
    uint32_t height { 0 };
    uint32_t channels { 0 };       // 1..4
    uint32_t bitsPerChannel { 8 }; // 8 or 16
    std::size_t rowStrideBytes { 0 }; // >= width * channels * bytes per channel
};

/** Green channel convention of a normal map (DirectX: green points down, it is negated). */
enum class NormalConvention : int32_t
{
    OpenGL = 0,
    DirectX
};

struct PbrInput
{
    std::optional<ImageView> height; // preferred if present
    std::optional<ImageView> normal; // used without a height map
    NormalConvention convention { NormalConvention::OpenGL };
    float tileSizeM { 1.0f };          // edge length of the map in metres, 0.05..20
    float displacementDepthM { 0.0f }; // height range of the height map, 0..0.5; 0 = class value
    MaterialClass materialClass { MaterialClass::Generic };
    std::optional<TextureReference> texture; // copied into the material
};

struct PbrEstimate
{
    MaterialDefinition material;  // provenance Estimated, estimatedFields absorption + scattering
    double sigmaHeightM { 0.0 };  // RMS height of the surface
    enum class Source : int32_t
    {
        Height = 0,
        Normal,
        None // no map: scattering = class floor
    } source { Source::None };
    double integrabilityResidual { 0.0 }; // normal maps: |grad h - (p, q)| / |(p, q)|, else 0
};

/**
 * Estimates a material from a height or normal map. Validates the buffers first (dimensions,
 * channels, bit depth, stride, total size in 64-bit arithmetic, tile size, depth; plan 3.5) and
 * fails without reading memory if they are invalid. Deterministic; thread-safe.
 */
Result<PbrEstimate> estimateFromPbr(const PbrInput& input, const MaterialClassDefaults& classDefaults,
                                    std::string id, std::string name);

/**
 * Scattering per band for an RMS height: a = (2 k sigma)^2, s = 1 - (1 - e^-a) / a (series a/2
 * for small a), k = 2 pi f / kPbrSpeedOfSound, clamped to the class floor and ceiling.
 */
BandValues scatteringFromRoughness(double sigmaHeightM, const MaterialClassDefaults& classDefaults) noexcept;
} // namespace nowave
