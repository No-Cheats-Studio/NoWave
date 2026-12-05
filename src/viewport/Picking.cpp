#include "viewport/Picking.h"

namespace nowave::viewport
{
std::optional<std::size_t> pickFurniture(const Ray& ray, std::span<const FurnitureInstance> furniture)
{
    // Stub (P4-01): P4-06a intersects the boxes.
    static_cast<void>(ray);
    static_cast<void>(furniture);
    return std::nullopt;
}

FurnitureTransform dragOnFloor(const Ray& ray, const FurnitureInstance& piece, glm::vec2 grabOffset,
                               const BoundingBox& room)
{
    // Stub (P4-01): the piece stays where it is.
    static_cast<void>(ray);
    static_cast<void>(grabOffset);
    static_cast<void>(room);
    return piece.transform;
}
} // namespace nowave::viewport
