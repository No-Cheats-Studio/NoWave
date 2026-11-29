// Imported materials (OBJ, FBX): the values of the built-in library material that matches the
// imported name. Private to nowave_scene.
#pragma once

#include <nowave/material/AcousticMaterial.h>
#include <nowave/material/MaterialLibrary.h>

#include <string_view>

namespace nowave
{
/**
 * If the built-in library has a material for the imported name ("Oak_Floor.001", see
 * MaterialLibrary::match()), copies its absorption, mid-frequency scattering and viewport style
 * into `material` and returns true. Name and id of `material` stay as they are; without a match
 * `material` is untouched.
 */
inline bool applyBuiltInMatch(std::string_view importedName, AcousticMaterial& material)
{
    const MaterialDefinition* match = MaterialLibrary::builtIn().match(importedName);
    if (match == nullptr)
        return false;
    material.absorption = match->absorption;
    material.scattering = midFrequencyScattering(match->scattering);
    material.texture = match->viewportStyle;
    return true;
}
} // namespace nowave
