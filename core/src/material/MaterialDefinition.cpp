// Stub from P2-01; P2-02 implements the material definition helpers.
#include <nowave/material/MaterialDefinition.h>

namespace nowave
{
AcousticMaterial MaterialDefinition::toAcoustic() const
{
    return {};
}

bool isValidMaterialId(std::string_view) noexcept
{
    return false;
}

std::string_view toKey(SurfaceTexture) noexcept
{
    return {};
}

std::optional<SurfaceTexture> surfaceTextureFromKey(std::string_view) noexcept
{
    return std::nullopt;
}

std::string_view toKey(PlacementRule) noexcept
{
    return {};
}

std::optional<PlacementRule> placementRuleFromKey(std::string_view) noexcept
{
    return std::nullopt;
}

std::string_view toKey(OpeningKind) noexcept
{
    return {};
}

std::optional<OpeningKind> openingKindFromKey(std::string_view) noexcept
{
    return std::nullopt;
}

std::string_view toKey(SurfaceMask) noexcept
{
    return {};
}

std::optional<SurfaceMask> surfaceFromKey(std::string_view) noexcept
{
    return std::nullopt;
}

std::string_view toKey(Provenance) noexcept
{
    return {};
}

std::optional<Provenance> provenanceFromKey(std::string_view) noexcept
{
    return std::nullopt;
}
} // namespace nowave
