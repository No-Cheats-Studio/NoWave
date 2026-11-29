// 2D collision tests of the furnishing (phase-2 plan 3.7): oriented footprints, floor plan and
// keep-clear zones. Private to nowave_generator. Stub from P2-01; P2-06 implements it and may
// change these declarations (not frozen).
#pragma once

#include "generator/GeneratorTypes.h"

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

/** True if the rectangles overlap or are closer than minDistanceM (separating axis test). */
bool rectsOverlap(const OrientedRect& a, const OrientedRect& b, double minDistanceM) noexcept;

/** True if the rectangle lies inside the convex polygon shrunk by insetM. */
bool rectInsidePolygon(const OrientedRect& rect, const Polygon2& polygon, double insetM) noexcept;

/** True if the rectangle intersects the keep-clear zone. */
bool rectIntersectsZone(const OrientedRect& rect, const KeepClearZone& zone) noexcept;
} // namespace nowave::generator
