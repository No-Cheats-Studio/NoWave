#include "viewport/ModelCatalog.h"

namespace nowave::viewport
{
const ModelMesh* furnitureModel(std::string_view item) noexcept
{
    // Stub (P4-01): P4-06a/P4-06b add the models.
    static_cast<void>(item);
    return nullptr;
}

const ModelMesh& emitterModel(EmitterModel model) noexcept
{
    // Stub (P4-01): one empty mesh for every type.
    static_cast<void>(model);
    static const ModelMesh empty;
    return empty;
}

std::vector<Placement> furniturePlacements(std::span<const FurnitureInstance> furniture)
{
    // Stub (P4-01).
    static_cast<void>(furniture);
    return {};
}
} // namespace nowave::viewport
