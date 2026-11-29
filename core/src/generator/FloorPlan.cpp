// Stub from P2-01; P2-05 implements the floor plan.
#include "generator/FloorPlan.h"

namespace nowave::generator
{
Polygon2 makeFloorPlan(double, double, const FloorPlanSpec&)
{
    return {};
}

double signedArea(const Polygon2&) noexcept
{
    return 0.0;
}

glm::dvec2 centroid(const Polygon2&) noexcept
{
    return { 0.0, 0.0 };
}

std::vector<WallInfo> makeWalls(const Polygon2&, double, double)
{
    return {};
}
} // namespace nowave::generator
