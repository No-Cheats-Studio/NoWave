// Floor plan of the room generator (phase-2 plan 3.6, decision E3; P2-05).
// Regular N-gon theta_i = pi/N + rotation + 2 pi i/N with x = cos(theta), z = -sin(theta)
// (counter-clockwise seen from above, GeneratorTypes.h), scaled anisotropically to the bounding box
// width x length and centred; the extreme vertices are snapped onto the box so that the box is
// exact and N = 4 without rotation is exactly the rectangle. All in double.
#include "generator/FloorPlan.h"

#include <nowave/generator/GeneratorLimits.h>

#include <algorithm>
#include <cmath>
#include <numbers>

#include <glm/geometric.hpp>

namespace nowave::generator
{
namespace
{
bool inRange(double value, double lo, double hi) noexcept
{
    return std::isfinite(value) && value >= lo && value <= hi;
}

int32_t gridCount(double extent, double patch) noexcept
{
    // round() of a positive value; extent/patch is bounded by the limits (<= 566 for a wall).
    return std::max<int32_t>(1, static_cast<int32_t>(std::floor(extent / patch + 0.5)));
}
} // namespace

Polygon2 makeFloorPlan(double widthM, double lengthM, const FloorPlanSpec& spec)
{
    const double rotation = static_cast<double>(spec.rotationDegrees);
    if (spec.walls < kMinFloorPlanWalls || spec.walls > kMaxFloorPlanWalls
        || !inRange(widthM, kMinRoomWidthM, kMaxRoomWidthM) || !inRange(lengthM, kMinRoomWidthM, kMaxRoomWidthM)
        || !inRange(rotation, -kMaxFloorPlanRotationDegrees, kMaxFloorPlanRotationDegrees))
        return {};

    const int n = spec.walls;
    const double pi = std::numbers::pi;
    std::vector<glm::dvec2> unit(static_cast<std::size_t>(n));
    for (int i = 0; i < n; ++i)
    {
        const double theta = pi / n + rotation * (pi / 180.0) + 2.0 * pi * i / n;
        unit[static_cast<std::size_t>(i)] = { std::cos(theta), -std::sin(theta) };
    }

    double minX = unit[0].x, maxX = unit[0].x, minZ = unit[0].y, maxZ = unit[0].y;
    for (const glm::dvec2& p : unit)
    {
        minX = std::min(minX, p.x);
        maxX = std::max(maxX, p.x);
        minZ = std::min(minZ, p.y);
        maxZ = std::max(maxZ, p.y);
    }
    const double halfW = 0.5 * widthM;
    const double halfL = 0.5 * lengthM;
    const double scaleX = widthM / (maxX - minX);
    const double scaleZ = lengthM / (maxZ - minZ);
    const double midX = 0.5 * (minX + maxX);
    const double midZ = 0.5 * (minZ + maxZ);
    // Vertices within this distance (unit circle) of an extreme lie on the box side. Neighbouring
    // vertices of a 32-gon differ by at least 1 - cos(2 pi / 32) = 0.019 from an extreme.
    constexpr double kSnap = 1e-9;

    Polygon2 plan;
    plan.vertices.reserve(unit.size());
    for (const glm::dvec2& p : unit)
    {
        glm::dvec2 v { (p.x - midX) * scaleX, (p.y - midZ) * scaleZ };
        if (p.x - minX <= kSnap)
            v.x = -halfW;
        else if (maxX - p.x <= kSnap)
            v.x = halfW;
        if (p.y - minZ <= kSnap)
            v.y = -halfL;
        else if (maxZ - p.y <= kSnap)
            v.y = halfL;
        plan.vertices.push_back(v);
    }
    return plan;
}

double signedArea(const Polygon2& polygon) noexcept
{
    const std::vector<glm::dvec2>& v = polygon.vertices;
    double sum = 0.0;
    for (std::size_t i = 0; i < v.size(); ++i)
    {
        const glm::dvec2& a = v[i];
        const glm::dvec2& b = v[(i + 1) % v.size()];
        sum += a.y * b.x - a.x * b.y;
    }
    return 0.5 * sum;
}

glm::dvec2 centroid(const Polygon2& polygon) noexcept
{
    const std::vector<glm::dvec2>& v = polygon.vertices;
    if (v.empty())
        return { 0.0, 0.0 };
    glm::dvec2 mean { 0.0, 0.0 };
    for (const glm::dvec2& p : v)
        mean += p;
    mean /= static_cast<double>(v.size());

    // Standard centroid formula relative to the vertex mean (better conditioned); the orientation
    // cancels between the weighted sum and the area.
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
    double extent = 0.0;
    for (const glm::dvec2& p : v)
        extent = std::max(extent, glm::length(p - mean));
    if (!(std::abs(area2) > 1e-12 * extent * extent))
        return mean;
    return mean + weighted / (3.0 * area2);
}

std::vector<WallInfo> makeWalls(const Polygon2& floorPlan, double heightM, double patchSizeM)
{
    const std::vector<glm::dvec2>& v = floorPlan.vertices;
    if (v.size() < 3 || !(std::isfinite(heightM) && heightM > 0.0) || !(std::isfinite(patchSizeM) && patchSizeM > 0.0))
        return {};

    const int32_t rows = gridCount(heightM, patchSizeM);
    std::vector<WallInfo> walls;
    walls.reserve(v.size());
    for (std::size_t i = 0; i < v.size(); ++i)
    {
        WallInfo wall;
        wall.start = v[i];
        wall.end = v[(i + 1) % v.size()];
        const glm::dvec2 d = wall.end - wall.start;
        wall.lengthM = glm::length(d);
        // Counter-clockwise from above: the interior lies to the right of the direction in the
        // (x, z) plot, i.e. at (dz, -dx).
        wall.inwardNormal = wall.lengthM > 0.0 ? glm::dvec2(d.y, -d.x) / wall.lengthM : glm::dvec2(0.0, 0.0);
        wall.columns = gridCount(wall.lengthM, patchSizeM);
        wall.rows = rows;
        walls.push_back(wall);
    }
    return walls;
}
} // namespace nowave::generator
