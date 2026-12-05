// Material -> look of a room surface in the viewport (phase-4 plan 3.2/3.4; P4-04 implements).
// Stub since P4-01: every material gets the flat fallback colour, no texture layer.
//
// Threads: one instance per user (not shared); no global state. Errors: none, an unknown material
// gets the fallback look. Limits (P4-04): at most 24 layers per instance.
#pragma once

#include "viewport/ViewportTypes.h"

#include <nowave/material/AcousticMaterial.h>
#include <nowave/material/MaterialLibrary.h>

#include <glm/vec4.hpp>

#include <string>
#include <vector>

namespace nowave::viewport
{
/** How a surface is drawn: texture layer (< 0: flat colour), tile size in metres, tint with alpha. */
struct SurfaceLook
{
    float layer = -1.0f;
    float tileSizeM = 1.0f;
    glm::vec4 tint { 0.42f, 0.46f, 0.52f, 1.0f }; // fallback colour of the former procedural shader
};

class TextureAssignment
{
public:
    explicit TextureAssignment(const MaterialLibrary& library = MaterialLibrary::builtIn());

    /** Look of a material; assigns a new layer on first use of an asset (P4-04). */
    SurfaceLook look(const AcousticMaterial& material);

    /** Assets of the layers handed out so far, index = layer. */
    const std::vector<std::string>& layers() const noexcept;

private:
    const MaterialLibrary* library;
    std::vector<std::string> layerAssets;
};
} // namespace nowave::viewport
