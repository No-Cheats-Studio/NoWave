// Material -> look of a room surface in the viewport (phase-4 plan 3.2/3.4, P4-04).
//
// A material with a texture reference in the library (MaterialDefinition::texture, looked up by
// AcousticMaterial::id) gets a layer of the room's texture array: the colour map
// "<asset>_color.jpg" (resources/textures, P4-03a), its tile size, an opaque tint that is white
// unless the asset has a display gain (displayGain(): the shader multiplies tint and map, so a dark
// map like Marble006 is shown brighter without touching the file, the material JSON or Q10).
// Layers are handed out on first use, in that order; materials with the same asset share one layer.
// Everything else gets a flat colour by the viewport style (AcousticMaterial::texture):
//  - glass is always tinted and translucent (alpha kGlassAlpha), never textured;
//  - the built-in materials without a reference use the fallback table of TextureAssignment.cpp
//    (P4-03b: glass light blue, linoleum a flat tone, audience the layer of upholstery);
//  - imported and C API materials (empty id), unknown ids and user materials whose colour map is
//    not available get the flat style colour;
//  - after kMaxLayers distinct assets, further assets get the flat style colour.
// `available` decides which colour maps exist (the viewport passes the embedded ones; nowave-cli
// embeds none, a decode failure removes one). Without it every referenced map counts as available.
//
// Threads: one instance per user (not shared); look() modifies it. No global state; the library
// must outlive the instance (MaterialLibrary::builtIn() always does). Errors: none, every material
// gets a look. Limits: at most kMaxLayers layers per instance.
#pragma once

#include "viewport/ViewportTypes.h"

#include <nowave/material/AcousticMaterial.h>
#include <nowave/material/MaterialLibrary.h>

#include <glm/vec4.hpp>

#include <cstddef>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace nowave::viewport
{
/** How a surface is drawn: texture layer (< 0: flat colour), tile size in metres, tint with alpha. */
struct SurfaceLook
{
    float layer = -1.0f;
    float tileSizeM = 1.0f;
    glm::vec4 tint { 0.42f, 0.46f, 0.52f, 1.0f }; // flat colour of the style Neutral
};

class TextureAssignment
{
public:
    /** Most layers one instance hands out (plan 3.4: <= 24 layers of 1024^2 RGBA8, <= 134 MB). */
    static constexpr std::size_t kMaxLayers = 24;
    /** Opacity of glass (plan 3.4, the procedural shader's value since phase 1). */
    static constexpr float kGlassAlpha = 0.55f;

    /** True if the colour map with this file name can be drawn; called once per new asset. */
    using Availability = std::function<bool(std::string_view file)>;

    explicit TextureAssignment(const MaterialLibrary& library = MaterialLibrary::builtIn(),
                               Availability available = {});

    /** Look of a material; assigns a new layer on first use of an available asset. */
    SurfaceLook look(const AcousticMaterial& material);

    /** Colour map files of the layers handed out so far, index = layer ("Bricks059_color.jpg"). */
    const std::vector<std::string>& layers() const noexcept;

    /** File name of the colour map of an asset id: "<asset>_color.jpg" (naming rule of P4-03a). */
    static std::string colourMapFile(std::string_view asset);

    /**
     * Display gain of the colour map of an asset (P5-12): the factor of the tint of its surfaces.
     * 1 for every asset except Marble006, whose map is nearly black (mean 0.10) and made the
     * floor of the Glass Atrium indistinguishable from the background (P4-09-8). Display only.
     */
    static float displayGain(std::string_view asset) noexcept;

    /** Flat colour (with alpha) of a viewport style; out-of-range values give the Neutral colour. */
    static glm::vec4 styleColour(SurfaceTexture style) noexcept;

private:
    const MaterialLibrary* library;
    Availability available;
    std::vector<std::string> layerFiles;
    std::vector<std::string> unavailableFiles; // asked once each
};
} // namespace nowave::viewport
