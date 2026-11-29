// 2D collision tests of the furnishing (phase-2 plan 3.7): oriented footprints, floor plan and
// keep-clear zones. Private to nowave_generator; owned by P2-06 (not frozen).
//
// Rotation convention (the same as the yaw of the furniture): a footprint's local x axis is
// (cos yaw, -sin yaw) and its local z axis is (sin yaw, cos yaw) in the world x/z plane, i.e. the
// right-handed rotation about +y. The front of a piece of furniture is local -z.
#pragma once

#include "generator/GeneratorTypes.h"

#include <cstddef>

#include <glm/vec2.hpp>

namespace nowave::generator
{
/** Footprint rectangle in the x/z plane, rotated by yawRadians about +y. */
struct OrientedRect
{
    glm::dvec2 center { 0.0, 0.0 };
    glm::dvec2 halfSize { 0.0, 0.0 };
    double yawRadians = 0.0;
};

/** Local x axis (width direction) of the rectangle in world x/z. */
glm::dvec2 rectAxisX(const OrientedRect& rect) noexcept;
/** Local z axis (depth direction, back) of the rectangle in world x/z. */
glm::dvec2 rectAxisZ(const OrientedRect& rect) noexcept;

/** Rectangle whose local x axis is the unit vector `axisX` (yaw = atan2(-axisX.y, axisX.x)). */
OrientedRect rectFromAxis(const glm::dvec2& center, const glm::dvec2& halfSize, const glm::dvec2& axisX) noexcept;

/** True if the rectangles overlap or are closer than minDistanceM (separating axis test on the
 *  four edge directions: a gap of at least minDistanceM along one axis separates them, so
 *  diagonally close rectangles count as too close; touching counts as separate at distance 0). */
bool rectsOverlap(const OrientedRect& a, const OrientedRect& b, double minDistanceM) noexcept;

/** True if the rectangle lies inside the convex polygon shrunk by insetM. */
bool rectInsidePolygon(const OrientedRect& rect, const Polygon2& polygon, double insetM) noexcept;

/** True if the rectangle intersects the keep-clear zone (touching does not count). */
bool rectIntersectsZone(const OrientedRect& rect, const KeepClearZone& zone) noexcept;

/** Unit normal of edge i (vertex i to i + 1) pointing into the polygon; (0, 0) if degenerate. */
glm::dvec2 polygonEdgeInwardNormal(const Polygon2& polygon, std::size_t edge) noexcept;

/** Absolute area of the polygon. */
double polygonArea(const Polygon2& polygon) noexcept;
} // namespace nowave::generator
