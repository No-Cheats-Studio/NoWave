// Surface grid of the room generator (phase-2 plan 3.6): wall cells per wall (columns x rows) and
// a global x/z grid for floor and ceiling, clipped against the convex floor plan.
// Private to nowave_generator; frozen after P2-01 (implementation: P2-05).
#pragma once

#include "generator/GeneratorTypes.h"

#include <span>
#include <vector>

namespace nowave::generator
{
/** One grid cell. Percentages refer to areas, so every cell carries its area. */
struct GridCell
{
    int32_t wall = -1;  // wall index for wall cells, -1 for floor and ceiling cells
    int32_t column = 0; // wall: column along the wall; floor/ceiling: x index from the bbox minimum
    int32_t row = 0;    // wall: row from the floor;     floor/ceiling: z index from the bbox minimum
    /** Cell outline. Wall cells: (u, v) = (distance along the wall from its start, height above
     *  the floor), positive signed area in (u, v). Floor/ceiling cells: (x, z), clipped against the
     *  floor plan, counter-clockwise seen from above like the floor plan (GeneratorTypes.h). */
    std::vector<glm::dvec2> outline;
    glm::dvec2 center { 0.0, 0.0 }; // area centroid in the coordinates of `outline`
    double areaM2 = 0.0;
};

struct SurfaceGrid
{
    SurfaceMask surface { Wall }; // Wall, Floor or Ceiling
    std::vector<GridCell> cells;  // walls: wall by wall, row-major; floor/ceiling: row-major (z, x)
    double totalAreaM2 = 0.0;     // sum of the cell areas
};

/** Wall cells of all walls: wall i has walls[i].columns x walls[i].rows equal rectangles. */
SurfaceGrid makeWallGrid(std::span<const WallInfo> walls, double heightM);

/**
 * Floor or ceiling cells: square cells of patchSizeM aligned to the bounding-box minimum of the
 * floor plan, clipped against it (Sutherland-Hodgman); cells without area are dropped.
 * `surface` is Floor or Ceiling.
 */
SurfaceGrid makeHorizontalGrid(const Polygon2& floorPlan, double patchSizeM, SurfaceMask surface);

/** Sutherland-Hodgman in x/z: `subject` clipped against the convex polygon `clip`, both
 *  counter-clockwise seen from above (GeneratorTypes.h); the result keeps that orientation. */
std::vector<glm::dvec2> clipConvex(std::span<const glm::dvec2> subject, std::span<const glm::dvec2> clip);

/** Area of a simple polygon (absolute value of the signed area). */
double polygonArea(std::span<const glm::dvec2> polygon) noexcept;
} // namespace nowave::generator
