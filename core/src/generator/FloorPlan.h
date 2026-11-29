// Floor plan of the room generator (phase-2 plan 3.6, decision E3): a regular convex N-gon,
// rotated and scaled anisotropically to exactly width x length.
// Private to nowave_generator; frozen after P2-01 (implementation: P2-05).
#pragma once

#include "generator/GeneratorTypes.h"

#include <vector>

namespace nowave::generator
{
/**
 * Regular N-gon (N = spec.walls) with vertex angles theta_i = pi/N + rotation + 2 pi i/N
 * (x = a cos(theta), z = -b sin(theta), counter-clockwise seen from above, GeneratorTypes.h),
 * scaled to exactly widthM (x) x lengthM (z) and centred at the origin; computed in double, the
 * extreme vertices snapped onto the bounding box. N = 4 without rotation gives exactly the
 * rectangle (+-width/2, +-length/2). Expects validated input (GeneratorLimits.h); returns an empty
 * polygon otherwise. Thread-safe.
 */
Polygon2 makeFloorPlan(double widthM, double lengthM, const FloorPlanSpec& spec);

/** Signed area 0.5 * sum(z_i x_{i+1} - x_i z_{i+1}); positive for counter-clockwise polygons. */
double signedArea(const Polygon2& polygon) noexcept;

/** Area centroid (x, z); the vertex mean for degenerate polygons, (0, 0) for empty ones. */
glm::dvec2 centroid(const Polygon2& polygon) noexcept;

/**
 * Walls of a counter-clockwise floor plan with their grid: wall i from vertex i to vertex i + 1,
 * max(1, round(L_i / patch)) columns and max(1, round(height / patch)) rows.
 */
std::vector<WallInfo> makeWalls(const Polygon2& floorPlan, double heightM, double patchSizeM);
} // namespace nowave::generator
