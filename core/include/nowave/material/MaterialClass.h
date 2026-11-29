// Material classes: the acoustic family of a material. A class supplies the defaults of a material
// file (absorption, scattering limits, displacement depth, tile size, viewport style, placement);
// see MaterialClassDefaults in <nowave/material/MaterialDefinition.h>.
// Frozen interface (phase-2 plan 3.2): changes only after agreement.
#pragma once

#include <cstdint>
#include <optional>
#include <string_view>

namespace nowave
{
/** The 18 classes. The order and the integer values are fixed (C API, data files). */
enum class MaterialClass : int32_t
{
    Concrete = 0,
    Masonry,
    Plaster,
    Stone,
    Ceramic,
    Glass,
    Metal,
    WoodSolid,
    WoodPanel,
    GypsumBoard,
    ResilientFloor,
    Carpet,
    TextileCurtain,
    Upholstery,
    PorousAbsorber,
    CeilingAbsorber,
    Audience,
    Generic
};

inline constexpr int kMaterialClassCount = 18;

/** Key of a class in JSON and the C API: "concrete", "wood_solid", ... ("" for invalid values). */
std::string_view toKey(MaterialClass materialClass) noexcept;

/** Class for a key (exact, lower case), or nullopt. */
std::optional<MaterialClass> materialClassFromKey(std::string_view key) noexcept;
} // namespace nowave
