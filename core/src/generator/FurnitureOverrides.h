// Manual changes of generated furniture (phase-2 plan 3.7): move, remove, add. Private to
// nowave_generator. Added by P2-06: Furnishing.h is frozen and has no place for the overrides of
// the scene document (decision P2-06-1 in ENTSCHEIDUNGEN.md); P2-07 (buildScene) calls this after
// furnish().
#pragma once

#include "generator/Collision2D.h"
#include "generator/Furnishing.h"

#include <nowave/generator/SceneDocument.h>

#include <span>
#include <string>
#include <vector>

#include <glm/vec3.hpp>

namespace nowave::generator
{
/** A piece of furniture in the final scene: generated (possibly moved) or added by hand. */
struct FurnitureInstance
{
    std::string id;
    std::string item;                         // catalogue key
    glm::dvec3 position { 0.0, 0.0, 0.0 };    // footprint centre; y >= 0
    double yawDegrees = 0.0;
    bool manual = false;                      // added by hand
};

struct FurnitureOverrideResult
{
    std::vector<FurnitureInstance> furniture; // generated pieces in placement order, then added ones
    std::vector<Diagnostic> warnings;
};

/**
 * Applies `overrides` (move: position and yaw taken over; removed) and `added` to the generated
 * pieces. Collisions are not checked (the user's choice). Warnings (codes "unknown_furniture_id",
 * "unknown_furniture_item", "duplicate_furniture_id", "invalid_furniture_id", "furniture_outside_room",
 * "negative_height"): unknown ids, unknown items, an added id that already exists, a footprint
 * outside the floor plan, y < 0 (clamped to 0). Offending added pieces are skipped. Never throws
 * for input errors.
 */
FurnitureOverrideResult applyFurnitureOverrides(const FurnishingResult& generated,
                                                std::span<const FurnitureOverride> overrides,
                                                std::span<const AddedFurniture> added, const Polygon2& floorPlan,
                                                const FurnitureCatalogData& catalog);
} // namespace nowave::generator
