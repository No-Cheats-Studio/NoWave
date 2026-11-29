// Triangles of a piece of furniture (phase-2 plan 3.7).
// Private to nowave_generator; frozen after P2-01 (implementation: P2-06).
#pragma once

#include "generator/Furnishing.h"

#include <cstdint>
#include <span>
#include <vector>

namespace nowave::generator
{
/**
 * Appends the triangles of `item` with its footprint centre at `position` (y = 0 on the floor)
 * rotated by yawDegrees about +y. partMaterialSlots[i] is the RoomMesh material slot of
 * item.parts[i] (Triangle::materialId); with a different count nothing is appended. Parts standing
 * on the floor get no bottom face; the triangles are meant for the two-sided ray tracer. Returns
 * the number of appended triangles.
 */
uint32_t appendFurnitureGeometry(const FurnitureItem& item, const glm::dvec3& position, double yawDegrees,
                                 std::span<const uint32_t> partMaterialSlots, std::vector<Vertex>& vertices,
                                 std::vector<Triangle>& triangles);
} // namespace nowave::generator
