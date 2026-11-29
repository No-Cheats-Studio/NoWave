// Scene document: the parameters of a generated room (scene format JSON v1, phase-2 plan 3.8).
// A scene stores generator parameters, furnishing, manual furniture changes and embedded foreign
// materials, never generated geometry and never file paths.
// Frozen interface (phase-2 plan 3.2): changes only after agreement.
//
// Coordinates (plan 3.6): width = x, length = z, height = y, metres; the room is centred in x/z and
// the floor lies at y = 0. Yaw angles in degrees about +y.
#pragma once

#include <nowave/material/MaterialDefinition.h>

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include <glm/vec2.hpp>
#include <glm/vec3.hpp>

namespace nowave
{
/** Floor plan (decision E3): regular convex polygon, rotated, scaled to exactly width x length. */
struct FloorPlanSpec
{
    int32_t walls = 4;            // kMinFloorPlanWalls..kMaxFloorPlanWalls; 4 unrotated = rectangle
    float rotationDegrees = 0.0f; // -360..360
};

/** Share of one material on one surface (walls count as one surface, decision Q9). */
struct MaterialShare
{
    std::string materialId;
    float percent = 0.0f; // area share 0..100 (ignored with fill)
    bool fill = false;    // takes all remaining cells
    std::optional<PlacementSpec> placement; // overrides the material's own placement rule
};

struct RoomSpec
{
    float width = 6.0f;
    float length = 5.0f;
    float height = 3.0f;
    FloorPlanSpec floorPlan;
    float patchSizeM = 0.5f; // grid cell size, kMinPatchSizeM..kMaxPatchSizeM
    uint32_t seed = 1;       // room seed (material distribution)
    std::vector<MaterialShare> walls, floor, ceiling;
};

/** Area kept free of furniture (x/z plane), e.g. around sources and listeners. */
struct KeepClearZone
{
    enum class Shape : int32_t
    {
        Rect = 0,
        Circle
    } shape = Shape::Rect;
    glm::vec2 center { 0.0f, 0.0f };   // (x, z)
    glm::vec2 halfSize { 0.0f, 0.0f }; // Rect: half extents along x and z
    float radius = 0.0f;               // Circle
};

struct FurnishingSpec
{
    bool enabled = true;         // false: no furniture at all (the room shell only)
    std::string style = "none";  // furnitureStyleKeys()
    float density = 0.5f;        // 0..1; furniture at a lower density is a subset (same seed)
    uint32_t seed = 1;           // furnishing seed, independent of the room seed
    std::vector<KeepClearZone> keepClear;
};

struct FurnitureTransform
{
    glm::vec3 position { 0.0f, 0.0f, 0.0f }; // centre of the footprint on the floor, y >= 0
    float yawDegrees = 0.0f;
};

/** Manual change of a generated piece, applied after generation (no collision checks). */
struct FurnitureOverride
{
    std::string id;                              // generated id, e.g. "bookshelf-1"
    std::optional<FurnitureTransform> transform; // move
    bool removed = false;                        // remove
};

/** Manually added piece. */
struct AddedFurniture
{
    std::string id;   // explicit, unique in the scene
    std::string item; // furnitureItemKeys()
    FurnitureTransform transform;
};

struct SceneDocument
{
    std::string name;
    std::string description;
    RoomSpec room;
    FurnishingSpec furnishing;
    std::vector<FurnitureOverride> overrides;
    std::vector<AddedFurniture> added;
    std::vector<MaterialDefinition> materials; // embedded non-built-in materials (portability)
};
} // namespace nowave
