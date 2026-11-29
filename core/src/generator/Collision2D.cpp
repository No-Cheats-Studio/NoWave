// 2D collision tests of the furnishing (phase-2 plan 3.7).
#include "generator/Collision2D.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace nowave::generator
{
namespace
{
constexpr double kEpsilon = 1e-9;

double dot(const glm::dvec2& a, const glm::dvec2& b) noexcept
{
    return a.x * b.x + a.y * b.y;
}

std::array<glm::dvec2, 4> corners(const OrientedRect& rect) noexcept
{
    const glm::dvec2 ax = rectAxisX(rect) * rect.halfSize.x;
    const glm::dvec2 az = rectAxisZ(rect) * rect.halfSize.y;
    return { rect.center - ax - az, rect.center + ax - az, rect.center + ax + az, rect.center - ax + az };
}

/** Half extent of the rectangle projected on the unit axis. */
double projectionRadius(const OrientedRect& rect, const glm::dvec2& axis) noexcept
{
    return rect.halfSize.x * std::abs(dot(rectAxisX(rect), axis)) + rect.halfSize.y * std::abs(dot(rectAxisZ(rect), axis));
}

/** Signed polygon area (positive counter-clockwise, see GeneratorTypes.h). */
double signedArea(const Polygon2& polygon) noexcept
{
    double sum = 0.0;
    const std::size_t n = polygon.vertices.size();
    for (std::size_t i = 0; i < n; ++i)
    {
        const glm::dvec2& p = polygon.vertices[i];
        const glm::dvec2& q = polygon.vertices[(i + 1) % n];
        sum += p.y * q.x - p.x * q.y;
    }
    return 0.5 * sum;
}
} // namespace

glm::dvec2 rectAxisX(const OrientedRect& rect) noexcept
{
    return { std::cos(rect.yawRadians), -std::sin(rect.yawRadians) };
}

glm::dvec2 rectAxisZ(const OrientedRect& rect) noexcept
{
    return { std::sin(rect.yawRadians), std::cos(rect.yawRadians) };
}

OrientedRect rectFromAxis(const glm::dvec2& center, const glm::dvec2& halfSize, const glm::dvec2& axisX) noexcept
{
    return { center, halfSize, std::atan2(-axisX.y, axisX.x) };
}

bool rectsOverlap(const OrientedRect& a, const OrientedRect& b, double minDistanceM) noexcept
{
    const std::array<glm::dvec2, 4> axes { rectAxisX(a), rectAxisZ(a), rectAxisX(b), rectAxisZ(b) };
    const glm::dvec2 delta = b.center - a.center;
    for (const glm::dvec2& axis : axes)
    {
        const double gap = std::abs(dot(delta, axis)) - projectionRadius(a, axis) - projectionRadius(b, axis);
        if (gap >= minDistanceM - kEpsilon)
            return false;
    }
    return true;
}

bool rectInsidePolygon(const OrientedRect& rect, const Polygon2& polygon, double insetM) noexcept
{
    const std::size_t n = polygon.vertices.size();
    if (n < 3)
        return false;
    const std::array<glm::dvec2, 4> points = corners(rect);
    for (std::size_t edge = 0; edge < n; ++edge)
    {
        const glm::dvec2 normal = polygonEdgeInwardNormal(polygon, edge);
        if (normal.x == 0.0 && normal.y == 0.0)
            return false;
        for (const glm::dvec2& point : points)
            if (dot(point - polygon.vertices[edge], normal) < insetM - kEpsilon)
                return false;
    }
    return true;
}

bool rectIntersectsZone(const OrientedRect& rect, const KeepClearZone& zone) noexcept
{
    const glm::dvec2 zoneCenter { zone.center.x, zone.center.y };
    if (zone.shape == KeepClearZone::Shape::Circle)
    {
        const glm::dvec2 offset = zoneCenter - rect.center;
        const glm::dvec2 local { dot(offset, rectAxisX(rect)), dot(offset, rectAxisZ(rect)) };
        const glm::dvec2 nearest { std::clamp(local.x, -rect.halfSize.x, rect.halfSize.x),
                                   std::clamp(local.y, -rect.halfSize.y, rect.halfSize.y) };
        const glm::dvec2 diff = local - nearest;
        return std::sqrt(dot(diff, diff)) < static_cast<double>(zone.radius) - kEpsilon;
    }
    const OrientedRect box { zoneCenter, { zone.halfSize.x, zone.halfSize.y }, 0.0 };
    return rectsOverlap(rect, box, 0.0);
}

glm::dvec2 polygonEdgeInwardNormal(const Polygon2& polygon, std::size_t edge) noexcept
{
    const std::size_t n = polygon.vertices.size();
    if (n < 3 || edge >= n)
        return { 0.0, 0.0 };
    const glm::dvec2 d = polygon.vertices[(edge + 1) % n] - polygon.vertices[edge];
    const double length = std::sqrt(dot(d, d));
    if (length <= 0.0)
        return { 0.0, 0.0 };
    const double orientation = signedArea(polygon) >= 0.0 ? 1.0 : -1.0; // robust against clockwise input
    return glm::dvec2 { d.y, -d.x } * (orientation / length);
}

double polygonArea(const Polygon2& polygon) noexcept
{
    return std::abs(signedArea(polygon));
}
} // namespace nowave::generator
