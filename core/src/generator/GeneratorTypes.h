// Plain data shared by the stages of the room generator (phase-2 plan 3.2, 3.6, 3.7, 3.12).
// Private to nowave_generator; frozen after P2-01. The room shell (P2-05) and the furnishing
// (P2-06) only exchange these types, so both are testable without each other and without the
// material library: materials appear as indices chosen by the caller (buildScene, P2-07).
//
// Conventions:
// - Metres, double precision. Floor-plan points are (x, z) in glm::dvec2; the floor lies at y = 0
//   and the room is centred in x/z (plan 3.6).
// - "Counter-clockwise" means counter-clockwise seen from above (from +y) in the right-handed,
//   y-up frame of the engine (plan 3.6). With x to the right, +z then points down on the page, so
//   counter-clockwise <=> signedArea = 0.5 * sum(z_i * x_{i+1} - x_i * z_{i+1}) > 0 <=> vertex
//   angles theta increase from +x towards -z: x = a * cos(theta), z = -b * sin(theta)
//   (theta_i = pi/N + rotation + 2 pi i/N). Wall i runs from vertex i to vertex i + 1.
// - Seeds are 64-bit stream seeds (Random.h: subSeed(roomSeed, tag)).
#pragma once

#include <nowave/generator/SceneDocument.h>
#include <nowave/material/Diagnostics.h>
#include <nowave/material/MaterialDefinition.h>
#include <nowave/scene/RoomMesh.h>

#include <cstdint>
#include <string>
#include <vector>

#include <glm/vec2.hpp>
#include <glm/vec3.hpp>

namespace nowave::generator
{
/** Convex floor polygon in the x/z plane, counter-clockwise (see above), no repeated vertex. */
struct Polygon2
{
    std::vector<glm::dvec2> vertices; // (x, z)
};

/** One wall of the floor plan and its grid (plan 3.6). */
struct WallInfo
{
    glm::dvec2 start { 0.0, 0.0 };        // (x, z) of floor-plan vertex i
    glm::dvec2 end { 0.0, 0.0 };          // (x, z) of floor-plan vertex i + 1
    double lengthM = 0.0;                 // |end - start|
    glm::dvec2 inwardNormal { 0.0, 0.0 }; // unit vector in x/z pointing into the room
    int32_t columns = 1;                  // max(1, round(lengthM / patch))
    int32_t rows = 1;                     // max(1, round(height / patch))
};

/** A window or door placed by the "openings" rule; the furnishing keeps clear of it. */
struct Opening
{
    OpeningKind kind { OpeningKind::Window };
    int32_t wall = 0;          // wall index
    double centerAlongM = 0.0; // centre, measured from the wall start along the wall
    double widthM = 0.0;
    double bottomM = 0.0;      // lower edge above the floor (sill; 0 for doors)
    double heightM = 0.0;
    uint32_t materialIndex = 0; // material of the opening's cells (same index space as the shares)
};

/** A material share with the material resolved by the caller. */
struct ResolvedShare
{
    uint32_t materialIndex = 0; // caller-defined material index, written to Triangle::materialId
    double percent = 0.0;       // area share 0..100, ignored with fill
    bool fill = false;          // takes all remaining cells
    PlacementSpec placement;    // effective rule: the share's override, else the material's rule
};

/** Input of the room shell. The caller has checked the limits of GeneratorLimits.h. */
struct ShellInput
{
    double widthM = 6.0;  // x extent
    double lengthM = 5.0; // z extent
    double heightM = 3.0; // y extent
    FloorPlanSpec floorPlan;
    double patchSizeM = 0.5;
    uint64_t seed = 1; // room seed; the stages derive their streams with subSeed(seed, tag)
    std::vector<ResolvedShare> walls, floor, ceiling;
};

/** Target and achieved area share of one material on one surface. */
struct ShareResult
{
    SurfaceMask surface { Wall };
    uint32_t materialIndex = 0;
    double targetPercent = 0.0;   // requested percent (fill: the remainder)
    double achievedPercent = 0.0; // assigned area / surface area * 100
};

/** The room shell: triangles of walls, floor and ceiling with the materials of ShellInput. */
struct ShellResult
{
    Polygon2 floorPlan;
    std::vector<WallInfo> walls;
    std::vector<Vertex> vertices;    // normals point into the room
    std::vector<Triangle> triangles; // materialId = ResolvedShare::materialIndex
    std::vector<Opening> openings;
    std::vector<ShareResult> shares; // walls, then floor, then ceiling; list order within each
    std::vector<Diagnostic> warnings;
};

/** Input of the furnishing (plan 3.7). Independent of the room shell's triangles. */
struct FurnishingInput
{
    Polygon2 floorPlan;
    std::vector<WallInfo> walls;
    double heightM = 3.0;
    std::vector<Opening> openings;
    std::vector<KeepClearZone> keepClear;
    std::string style;    // style key of the catalogue ("none" = no furniture)
    double density = 0.5; // 0..1
    uint64_t seed = 1;    // furnishing seed; candidates from subSeed(seed, "furnishing")
};

/** One placed piece of furniture (before manual overrides). */
struct PlacedFurniture
{
    std::string id;                            // "<item>-<n>", counted in placement order
    std::string item;                          // catalogue key
    glm::dvec2 position { 0.0, 0.0 };          // footprint centre (x, z) on the floor
    double yawDegrees = 0.0;                   // rotation about +y
    glm::dvec2 footprintHalfSize { 0.0, 0.0 }; // half extents (x, z) before yaw
    double heightM = 0.0;
};

struct FurnishingResult
{
    std::vector<PlacedFurniture> placed; // placement order
    std::vector<Diagnostic> warnings;    // e.g. pieces that found no place
};
} // namespace nowave::generator
