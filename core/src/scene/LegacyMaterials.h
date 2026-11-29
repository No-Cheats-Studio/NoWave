// The former built-in materials (ten three-band materials, expanded to six bands by rule A2) and
// the keyword matching of imported material names. Private to the core since phase 2: it keeps the
// room presets and the OBJ/FBX loaders bit-identical until P2-07 switches them to the material
// library (MaterialLibrary::builtIn()/match()) and deletes this file.
#pragma once

#include <nowave/material/AcousticMaterial.h>

#include <string_view>
#include <vector>

namespace nowave::legacy
{
// Built-in materials; the order matches the material slots used by the room presets.
std::vector<AcousticMaterial> builtIn();

// Maps an imported material name (e.g. "Oak_Floor.001") to a built-in material by
// keyword. Returns false and leaves `material` untouched if nothing matches.
bool matchByName(std::string_view name, AcousticMaterial& material);
} // namespace nowave::legacy
