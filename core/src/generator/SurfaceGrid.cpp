// Stub from P2-01; P2-05 implements the surface grid.
#include "generator/SurfaceGrid.h"

namespace nowave::generator
{
SurfaceGrid makeWallGrid(std::span<const WallInfo>, double)
{
    return {};
}

SurfaceGrid makeHorizontalGrid(const Polygon2&, double, SurfaceMask surface)
{
    SurfaceGrid grid;
    grid.surface = surface;
    return grid;
}

std::vector<glm::dvec2> clipConvex(std::span<const glm::dvec2>, std::span<const glm::dvec2>)
{
    return {};
}

double polygonArea(std::span<const glm::dvec2>) noexcept
{
    return 0.0;
}
} // namespace nowave::generator
