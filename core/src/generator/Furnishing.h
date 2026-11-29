// Furnishing (phase-2 plan 3.7): furniture catalogue and styles, deterministic placement.
// Private to nowave_generator; frozen after P2-01 (implementation: P2-06).
#pragma once

#include "generator/GeneratorTypes.h"

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <glm/vec2.hpp>
#include <glm/vec3.hpp>

namespace nowave::generator
{
enum class FurniturePartShape : int32_t
{
    Box = 0, // cuboid
    Prism    // triangular prism (e.g. corner bass trap)
};

/** One part of a piece of furniture (catalogue "parts"). */
struct FurniturePart
{
    FurniturePartShape shape { FurniturePartShape::Box };
    glm::dvec3 size { 0.0, 0.0, 0.0 };   // [w, h, d] in metres along local x, y, z (before yaw)
    glm::dvec3 offset { 0.0, 0.0, 0.0 }; // bottom centre of the part relative to the footprint centre
    std::string materialId;              // material id (plan 3.4)
};

enum class FurniturePlacementMode : int32_t
{
    Wall = 0, // back against a wall
    Corner,   // in a corner
    Free,     // anywhere inside
    Rows,     // rows of the style's row layout (concert, classroom)
    Center    // near the centroid
};

/** A catalogue item. Local frame before yaw: width along x, depth along z, front = -z. */
struct FurnitureItem
{
    std::string key;  // "sofa", "armchair", ...
    std::string name; // display name
    std::vector<FurniturePart> parts;
    FurniturePlacementMode mode { FurniturePlacementMode::Free };
    double frontClearanceM = 0.0; // free space in front of the item
    double minDistanceM = 0.0;    // minimum distance to other furniture
};

/** One entry of a style: item, weight and count range per 100 m^2 of floor area. */
struct FurnitureStyleEntry
{
    std::string item;
    double weight = 1.0;
    double minPer100M2 = 0.0;
    double maxPer100M2 = 0.0;
};

/** Row layout of the styles "concert" and "classroom". */
struct FurnitureRowLayout
{
    int32_t frontWall = 0;    // wall the rows face
    double aisleWidthM = 1.0; // aisle width
    double rowSpacingM = 1.0; // distance between row fronts
};

struct FurnitureStyle
{
    std::string key; // "living", "studio", ..., "none"
    std::vector<FurnitureStyleEntry> entries;
    std::optional<FurnitureRowLayout> rows;
};

/** Catalogue and styles, each sorted by key. */
struct FurnitureCatalogData
{
    std::vector<FurnitureItem> items;
    std::vector<FurnitureStyle> styles;
};

/**
 * Parses catalog.json ("nowave-furniture-catalog") and styles.json ("nowave-furniture-styles")
 * through JsonGuard. Every style entry must name a catalogue item. Never throws for input errors.
 */
Result<FurnitureCatalogData> parseFurnitureCatalog(std::string_view catalogJson, std::string_view stylesJson);

/**
 * The embedded catalogue and styles, parsed on first use (thread-safe static initialisation).
 * Empty if the embedded data is invalid (a data test guarantees that it is valid).
 */
const FurnitureCatalogData& builtInFurnitureCatalog();

const FurnitureItem* findFurnitureItem(const FurnitureCatalogData& catalog, std::string_view key) noexcept;
const FurnitureStyle* findFurnitureStyle(const FurnitureCatalogData& catalog, std::string_view key) noexcept;

/** Footprint half extents (x, z) before yaw and the height of an item, from its parts. */
glm::dvec2 footprintHalfSize(const FurnitureItem& item) noexcept;
double itemHeight(const FurnitureItem& item) noexcept;

/**
 * Places the furniture of input.style (plan 3.7): candidates for density 1 from
 * subSeed(input.seed, "furnishing"), up to 64 attempts per piece; the first
 * round(density * target) successful placements are kept, so a lower density gives a subset
 * (same seed). Footprints lie inside the floor plan (2 cm inset), do not overlap (separating axis
 * test, minimum distance), avoid keep-clear zones, keep 1 m free in front of doors, do not stand
 * in front of windows if taller than the sill, and are at most height - 0.1 m tall. Pieces
 * without a place give warnings. Deterministic; thread-safe for distinct outputs.
 */
FurnishingResult furnish(const FurnishingInput& input, const FurnitureCatalogData& catalog);
} // namespace nowave::generator
