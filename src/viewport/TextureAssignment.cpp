#include "viewport/TextureAssignment.h"

#include <nowave/material/MaterialDefinition.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <utility>

namespace nowave::viewport
{
namespace
{
/** Tint of glass (P4-03b: light blue, alpha = the plan value kGlassAlpha). */
constexpr glm::vec4 kGlassTint { 0.62f, 0.78f, 0.86f, TextureAssignment::kGlassAlpha };

/**
 * Look of the built-in materials without a texture reference (A12: the material JSON stays null
 * without a confirmed CC0 source; P4-08 reads the references, so no similar but wrong asset goes
 * there). Table of P4-03b, docs/release-1-0/phase-4-texturen.md "Rueckfalltabelle". `standIn`
 * empty: flat `tint`; otherwise the layer of the stand-in's colour map with `tileSizeM`.
 */
struct Fallback
{
    std::string_view id;
    std::string_view standIn;
    float tileSizeM;
    glm::vec4 tint;
};
constexpr std::array<Fallback, 4> kFallbacks { {
    { "glass_window", {}, 1.0f, kGlassTint },
    { "glass_double", {}, 1.0f, kGlassTint },
    { "linoleum", {}, 1.0f, { 0.42f, 0.39f, 0.38f, 1.0f } }, // mean tone of Plastic004
    { "audience", "upholstery", 0.5f, { 1.0f, 1.0f, 1.0f, 1.0f } }, // seated audience: seat fabric
} };

/** Display gain per asset (P5-12, P4-09-E1 option A): the map stays as it is, the tint multiplies it. */
struct DisplayGain
{
    std::string_view asset;
    float gain;
};
constexpr std::array<DisplayGain, 1> kDisplayGains { {
    { "Marble006", 4.5f }, // mean map 0.10: floor of the Glass Atrium at >= 3:1 against the background
} };

const Fallback* fallbackOf(std::string_view id) noexcept
{
    for (const Fallback& fallback : kFallbacks)
        if (fallback.id == id)
            return &fallback;
    return nullptr;
}

/**
 * Flat colours per viewport style (index = SurfaceTexture value), the mean tones of the former
 * procedural shader (phase 1-3), so rooms without colour maps look as before minus the pattern.
 */
constexpr std::array<glm::vec4, 11> kStyleColours { {
    { 0.42f, 0.46f, 0.52f, 1.0f },                          // Neutral
    { 0.50f, 0.50f, 0.50f, 1.0f },                          // Stone
    kGlassTint,                                             // Glass (as glass_window)
    { 0.55f, 0.26f, 0.15f, 1.0f },                          // Brick
    { 0.46f, 0.27f, 0.14f, 1.0f },                          // Wood
    { 0.32f, 0.07f, 0.12f, 1.0f },                          // Curtain
    { 0.66f, 0.57f, 0.36f, 1.0f },                          // MineralWool
    { 0.48f, 0.48f, 0.48f, 1.0f },                          // Concrete
    { 0.24f, 0.27f, 0.35f, 1.0f },                          // Carpet
    { 0.82f, 0.80f, 0.75f, 1.0f },                          // Plaster
    { 0.84f, 0.84f, 0.81f, 1.0f },                          // CeilingTile
} };

} // namespace

TextureAssignment::TextureAssignment(const MaterialLibrary& library, Availability available)
    : library(&library), available(std::move(available))
{
}

SurfaceLook TextureAssignment::look(const AcousticMaterial& material)
{
    SurfaceLook flat;
    flat.tint = styleColour(material.texture);

    // Own reference of a library material; else the fallback table (built-in materials only).
    const TextureReference* reference = nullptr;
    float tileSizeM = 1.0f;
    if (!material.id.empty())
    {
        if (const MaterialDefinition* definition = library->find(material.id); definition != nullptr && definition->texture)
        {
            reference = &*definition->texture;
            tileSizeM = reference->tileSizeM;
        }
        else if (const Fallback* fallback = fallbackOf(material.id); fallback != nullptr)
        {
            if (fallback->standIn.empty())
            {
                flat.tint = fallback->tint;
                return flat;
            }
            if (const MaterialDefinition* standIn = library->find(fallback->standIn); standIn != nullptr && standIn->texture)
            {
                reference = &*standIn->texture;
                tileSizeM = fallback->tileSizeM;
            }
        }
    }
    // Glass is never textured (plan 3.4), whatever its reference says.
    if (material.texture == SurfaceTexture::Glass || reference == nullptr || reference->asset.empty())
        return flat;

    std::string file = colourMapFile(reference->asset);
    std::size_t layer = 0;
    if (const auto known = std::find(layerFiles.begin(), layerFiles.end(), file); known != layerFiles.end())
        layer = static_cast<std::size_t>(known - layerFiles.begin());
    else
    {
        if (layerFiles.size() >= kMaxLayers
            || std::find(unavailableFiles.begin(), unavailableFiles.end(), file) != unavailableFiles.end())
            return flat;
        if (available && !available(file))
        {
            unavailableFiles.push_back(std::move(file));
            return flat;
        }
        layer = layerFiles.size();
        layerFiles.push_back(std::move(file));
    }

    SurfaceLook textured;
    textured.layer = static_cast<float>(layer);
    textured.tileSizeM = tileSizeM;
    const float gain = displayGain(reference->asset);
    textured.tint = glm::vec4(gain, gain, gain, 1.0f);
    return textured;
}

const std::vector<std::string>& TextureAssignment::layers() const noexcept
{
    return layerFiles;
}

std::string TextureAssignment::colourMapFile(std::string_view asset)
{
    std::string file(asset);
    file += "_color.jpg";
    return file;
}

float TextureAssignment::displayGain(std::string_view asset) noexcept
{
    for (const DisplayGain& entry : kDisplayGains)
        if (entry.asset == asset)
            return entry.gain;
    return 1.0f;
}

glm::vec4 TextureAssignment::styleColour(SurfaceTexture style) noexcept
{
    const auto index = static_cast<std::size_t>(static_cast<std::uint32_t>(style));
    return index < kStyleColours.size() ? kStyleColours[index] : kStyleColours[0];
}
} // namespace nowave::viewport
