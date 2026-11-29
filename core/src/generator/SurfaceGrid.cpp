// Surface grid of the room generator (phase-2 plan 3.6; P2-05): wall cells per wall and a global
// x/z grid for floor and ceiling, clipped against the convex floor plan (Sutherland-Hodgman).
//
// Exactness where it matters for a closed shell:
// - grid lines come from gridLine() (exactly 0 and the extent at the ends), so the last column ends
//   exactly at the wall end and neighbouring cells share bit-identical coordinates;
// - an intersection with a clip edge is computed from the segment's end points in lexicographic
//   order, so the two cells on either side of a grid line get the same point;
// - clipped points within 1e-9 m of a floor-plan vertex are snapped onto it.
#include "generator/SurfaceGrid.h"

#include "generator/PlacementRules.h"

#include <nowave/generator/GeneratorLimits.h>

#include <algorithm>
#include <array>
#include <cmath>

#include <glm/geometric.hpp>

namespace nowave::generator
{
namespace
{
constexpr double kInsideTolerance = 1e-12; // metres: points this close outside an edge count as inside
constexpr double kDuplicateDistance = 1e-12;
constexpr double kVertexSnapDistance = 1e-9;

/** Area centroid of a simple polygon; the vertex mean if the area vanishes. */
glm::dvec2 outlineCentroid(const std::vector<glm::dvec2>& v) noexcept
{
    glm::dvec2 mean { 0.0, 0.0 };
    for (const glm::dvec2& p : v)
        mean += p;
    mean /= static_cast<double>(v.size());
    double area2 = 0.0;
    glm::dvec2 weighted { 0.0, 0.0 };
    for (std::size_t i = 0; i < v.size(); ++i)
    {
        const glm::dvec2 a = v[i] - mean;
        const glm::dvec2 b = v[(i + 1) % v.size()] - mean;
        const double cross = a.x * b.y - b.x * a.y;
        area2 += cross;
        weighted += (a + b) * cross;
    }
    if (area2 == 0.0)
        return mean;
    return mean + weighted / (3.0 * area2);
}

bool lexicographicLess(const glm::dvec2& a, const glm::dvec2& b) noexcept
{
    return a.x < b.x || (a.x == b.x && a.y < b.y);
}
} // namespace

SurfaceGrid makeWallGrid(std::span<const WallInfo> walls, double heightM)
{
    SurfaceGrid grid;
    grid.surface = Wall;
    if (!(std::isfinite(heightM) && heightM > 0.0))
        return grid;

    std::size_t count = 0;
    for (const WallInfo& wall : walls)
        if (wall.columns >= 1 && wall.rows >= 1)
            count += static_cast<std::size_t>(wall.columns) * static_cast<std::size_t>(wall.rows);
    grid.cells.reserve(count);

    for (std::size_t w = 0; w < walls.size(); ++w)
    {
        const WallInfo& wall = walls[w];
        if (wall.columns < 1 || wall.rows < 1)
            continue;
        for (int32_t row = 0; row < wall.rows; ++row)
        {
            const double v0 = gridLine(heightM, row, wall.rows);
            const double v1 = gridLine(heightM, row + 1, wall.rows);
            for (int32_t column = 0; column < wall.columns; ++column)
            {
                const double u0 = gridLine(wall.lengthM, column, wall.columns);
                const double u1 = gridLine(wall.lengthM, column + 1, wall.columns);
                GridCell cell;
                cell.wall = static_cast<int32_t>(w);
                cell.column = column;
                cell.row = row;
                cell.outline = { { u0, v0 }, { u1, v0 }, { u1, v1 }, { u0, v1 } };
                cell.center = { 0.5 * (u0 + u1), 0.5 * (v0 + v1) };
                cell.areaM2 = (u1 - u0) * (v1 - v0);
                grid.totalAreaM2 += cell.areaM2;
                grid.cells.push_back(std::move(cell));
            }
        }
    }
    return grid;
}

SurfaceGrid makeHorizontalGrid(const Polygon2& floorPlan, double patchSizeM, SurfaceMask surface)
{
    SurfaceGrid grid;
    grid.surface = surface;
    const std::vector<glm::dvec2>& polygon = floorPlan.vertices;
    if (polygon.size() < 3 || !(std::isfinite(patchSizeM) && patchSizeM > 0.0))
        return grid;

    double minX = polygon[0].x, maxX = polygon[0].x, minZ = polygon[0].y, maxZ = polygon[0].y;
    for (const glm::dvec2& p : polygon)
    {
        if (!std::isfinite(p.x) || !std::isfinite(p.y))
            return grid;
        minX = std::min(minX, p.x);
        maxX = std::max(maxX, p.x);
        minZ = std::min(minZ, p.y);
        maxZ = std::max(maxZ, p.y);
    }
    const GridSize size = horizontalGridSize(minX, maxX, minZ, maxZ, patchSizeM);
    // Bounded like the room shell's triangle limit (more cells could never be built).
    if (size.columns < 1 || size.rows < 1
        || static_cast<double>(size.columns) * static_cast<double>(size.rows) > static_cast<double>(kMaxSceneTriangles))
        return grid;

    const double minArea = 1e-12 * patchSizeM * patchSizeM;
    for (int32_t row = 0; row < size.rows; ++row)
    {
        const double z0 = minZ + patchSizeM * row;
        const double z1 = minZ + patchSizeM * (row + 1);
        for (int32_t column = 0; column < size.columns; ++column)
        {
            const double x0 = minX + patchSizeM * column;
            const double x1 = minX + patchSizeM * (column + 1);
            // Counter-clockwise seen from above (GeneratorTypes.h), like the floor plan.
            const std::array<glm::dvec2, 4> square { { { x1, z0 }, { x0, z0 }, { x0, z1 }, { x1, z1 } } };
            std::vector<glm::dvec2> outline = clipConvex(square, polygon);
            if (outline.size() < 3)
                continue;
            const double area = polygonArea(outline);
            if (!(area > minArea))
                continue;
            GridCell cell;
            cell.wall = -1;
            cell.column = column;
            cell.row = row;
            cell.center = outlineCentroid(outline);
            cell.outline = std::move(outline);
            cell.areaM2 = area;
            grid.totalAreaM2 += area;
            grid.cells.push_back(std::move(cell));
        }
    }
    return grid;
}

std::vector<glm::dvec2> clipConvex(std::span<const glm::dvec2> subject, std::span<const glm::dvec2> clip)
{
    if (subject.size() < 3 || clip.size() < 3)
        return {};

    std::vector<glm::dvec2> output(subject.begin(), subject.end());
    std::vector<glm::dvec2> input;
    for (std::size_t e = 0; e < clip.size() && !output.empty(); ++e)
    {
        const glm::dvec2 a = clip[e];
        const glm::dvec2 b = clip[(e + 1) % clip.size()];
        const glm::dvec2 edge = b - a;
        const double edgeLength = glm::length(edge);
        if (!(edgeLength > 0.0))
            continue;
        // Turn seen from above (GeneratorTypes.h): positive = left of a -> b = inside.
        const auto side = [&](const glm::dvec2& p) { return edge.y * (p.x - a.x) - edge.x * (p.y - a.y); };
        const double tolerance = kInsideTolerance * edgeLength;
        const auto intersection = [&](const glm::dvec2& p, const glm::dvec2& q) {
            const bool ordered = lexicographicLess(p, q);
            const glm::dvec2& lo = ordered ? p : q;
            const glm::dvec2& hi = ordered ? q : p;
            const double sLo = side(lo);
            const double sHi = side(hi);
            const double t = sLo / (sLo - sHi);
            return lo + (hi - lo) * t;
        };

        input.swap(output);
        output.clear();
        for (std::size_t k = 0; k < input.size(); ++k)
        {
            const glm::dvec2& current = input[k];
            const glm::dvec2& previous = input[(k + input.size() - 1) % input.size()];
            const bool currentInside = side(current) >= -tolerance;
            const bool previousInside = side(previous) >= -tolerance;
            if (currentInside)
            {
                if (!previousInside)
                    output.push_back(intersection(previous, current));
                output.push_back(current);
            }
            else if (previousInside)
                output.push_back(intersection(previous, current));
        }
    }

    // Snap onto clip vertices, then drop consecutive duplicates (including the wrap-around).
    for (glm::dvec2& p : output)
        for (const glm::dvec2& vertex : clip)
            if (glm::length(p - vertex) <= kVertexSnapDistance)
            {
                p = vertex;
                break;
            }
    std::vector<glm::dvec2> result;
    result.reserve(output.size());
    for (const glm::dvec2& p : output)
        if (result.empty() || glm::length(p - result.back()) > kDuplicateDistance)
            result.push_back(p);
    while (result.size() > 1 && glm::length(result.front() - result.back()) <= kDuplicateDistance)
        result.pop_back();
    if (result.size() < 3)
        return {};
    return result;
}

double polygonArea(std::span<const glm::dvec2> polygon) noexcept
{
    double sum = 0.0;
    for (std::size_t i = 0; i < polygon.size(); ++i)
    {
        const glm::dvec2& a = polygon[i];
        const glm::dvec2& b = polygon[(i + 1) % polygon.size()];
        sum += a.x * b.y - b.x * a.y;
    }
    return 0.5 * std::abs(sum);
}
} // namespace nowave::generator
