// Stub from P2-01; P2-06 implements the collision tests.
#include "generator/Collision2D.h"

namespace nowave::generator
{
bool rectsOverlap(const OrientedRect&, const OrientedRect&, double) noexcept
{
    return false;
}

bool rectInsidePolygon(const OrientedRect&, const Polygon2&, double) noexcept
{
    return false;
}

bool rectIntersectsZone(const OrientedRect&, const KeepClearZone&) noexcept
{
    return false;
}
} // namespace nowave::generator
