// Material definition helpers (P2-02): runtime material, id rule and the key tables of the enums
// used by material format JSON v1 and the C API.
#include <nowave/material/MaterialDefinition.h>

#include <array>
#include <cstddef>
#include <utility>

namespace nowave
{
namespace
{
template <class Enum, std::size_t N>
std::string_view keyOf(const std::array<std::string_view, N>& keys, Enum value) noexcept
{
    const auto index = static_cast<long long>(value);
    if (index < 0 || index >= static_cast<long long>(N))
        return {};
    return keys[static_cast<std::size_t>(index)];
}

template <class Enum, std::size_t N>
std::optional<Enum> valueOf(const std::array<std::string_view, N>& keys, std::string_view key) noexcept
{
    for (std::size_t i = 0; i < N; ++i)
        if (keys[i] == key)
            return static_cast<Enum>(i);
    return std::nullopt;
}

// Index = enum value.
constexpr std::array<std::string_view, 11> kSurfaceTextureKeys { "neutral", "stone", "glass", "brick",
    "wood", "curtain", "mineral_wool", "concrete", "carpet", "plaster", "ceiling_tile" };
constexpr std::array<std::string_view, 8> kPlacementRuleKeys { "fill", "scatter", "band", "panels",
    "openings", "grid", "central", "perimeter" };
constexpr std::array<std::string_view, 2> kOpeningKindKeys { "window", "door" };
constexpr std::array<std::string_view, 3> kProvenanceKeys { "literature", "estimated", "user" };

// Windows device names, reserved as file names with any extension ("con.json"). The id pattern
// already excludes upper case, dots and '$' (CONIN$, CLOCK$).
constexpr std::array<std::string_view, 24> kDeviceNames { "con", "prn", "aux", "nul",
    "com0", "com1", "com2", "com3", "com4", "com5", "com6", "com7", "com8", "com9",
    "lpt0", "lpt1", "lpt2", "lpt3", "lpt4", "lpt5", "lpt6", "lpt7", "lpt8", "lpt9" };
} // namespace

AcousticMaterial MaterialDefinition::toAcoustic() const
{
    AcousticMaterial material;
    material.name = name;
    material.absorption = absorption;
    material.scattering = midFrequencyScattering(scattering);
    material.texture = viewportStyle;
    material.id = id;
    return material;
}

bool isValidMaterialId(std::string_view id) noexcept
{
    if (id.empty() || id.size() > kMaterialIdMaxBytes)
        return false;
    const auto isLowerOrDigit = [](char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'); };
    if (!isLowerOrDigit(id.front()))
        return false;
    for (const char c : id)
        if (!isLowerOrDigit(c) && c != '_' && c != '-')
            return false;
    for (const std::string_view device : kDeviceNames)
        if (id == device)
            return false;
    return true;
}

std::string_view toKey(SurfaceTexture texture) noexcept
{
    return keyOf(kSurfaceTextureKeys, texture);
}

std::optional<SurfaceTexture> surfaceTextureFromKey(std::string_view key) noexcept
{
    return valueOf<SurfaceTexture>(kSurfaceTextureKeys, key);
}

std::string_view toKey(PlacementRule rule) noexcept
{
    return keyOf(kPlacementRuleKeys, rule);
}

std::optional<PlacementRule> placementRuleFromKey(std::string_view key) noexcept
{
    return valueOf<PlacementRule>(kPlacementRuleKeys, key);
}

std::string_view toKey(OpeningKind kind) noexcept
{
    return keyOf(kOpeningKindKeys, kind);
}

std::optional<OpeningKind> openingKindFromKey(std::string_view key) noexcept
{
    return valueOf<OpeningKind>(kOpeningKindKeys, key);
}

std::string_view toKey(SurfaceMask surface) noexcept
{
    switch (surface)
    {
        case SurfaceMask::Wall: return "wall";
        case SurfaceMask::Floor: return "floor";
        case SurfaceMask::Ceiling: return "ceiling";
        case SurfaceMask::Furniture: return "furniture";
    }
    return {};
}

std::optional<SurfaceMask> surfaceFromKey(std::string_view key) noexcept
{
    for (const SurfaceMask surface : { SurfaceMask::Wall, SurfaceMask::Floor, SurfaceMask::Ceiling,
                                       SurfaceMask::Furniture })
        if (toKey(surface) == key)
            return surface;
    return std::nullopt;
}

std::string_view toKey(Provenance provenance) noexcept
{
    return keyOf(kProvenanceKeys, provenance);
}

std::optional<Provenance> provenanceFromKey(std::string_view key) noexcept
{
    return valueOf<Provenance>(kProvenanceKeys, key);
}
} // namespace nowave
