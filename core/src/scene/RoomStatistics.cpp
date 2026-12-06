#include "scene/RoomStatistics.h"

#include <glm/common.hpp>
#include <glm/geometric.hpp>
#include <glm/vec3.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <numbers>
#include <numeric>
#include <vector>

namespace nowave
{
namespace
{
// Slack of the volume against the bounding box (float vertices, rounding of the tetrahedra).
constexpr double kBoxSlack = 1.0e-3;

bool finite(const glm::vec3& p) noexcept
{
    return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z);
}

/** Union-find over the welded vertices (path halving, union by index). */
struct Parts
{
    std::vector<std::uint32_t> parent;

    std::uint32_t root(std::uint32_t v) noexcept
    {
        while (parent[v] != v)
        {
            parent[v] = parent[parent[v]];
            v = parent[v];
        }
        return v;
    }
    void join(std::uint32_t a, std::uint32_t b) noexcept
    {
        a = root(a);
        b = root(b);
        if (a != b)
            parent[std::max(a, b)] = std::min(a, b);
    }
};

/** Index of the first vertex with the same position (exact), for every finite vertex. */
std::vector<std::uint32_t> weldedVertices(const RoomMesh& mesh)
{
    const auto count = static_cast<std::uint32_t>(mesh.vertices.size());
    std::vector<std::uint32_t> welded(count);
    std::iota(welded.begin(), welded.end(), 0u);
    std::vector<std::uint32_t> order;
    order.reserve(count);
    for (std::uint32_t v = 0; v < count; ++v)
        if (finite(mesh.vertices[v].position))
            order.push_back(v);
    const auto less = [&](std::uint32_t a, std::uint32_t b) {
        const glm::vec3& p = mesh.vertices[a].position;
        const glm::vec3& q = mesh.vertices[b].position;
        if (p.x != q.x)
            return p.x < q.x;
        if (p.y != q.y)
            return p.y < q.y;
        if (p.z != q.z)
            return p.z < q.z;
        return a < b;
    };
    std::sort(order.begin(), order.end(), less);
    for (std::size_t i = 1; i < order.size(); ++i)
        if (mesh.vertices[order[i]].position == mesh.vertices[order[i - 1]].position)
            welded[order[i]] = welded[order[i - 1]];
    return welded;
}

struct Part
{
    double area = 0.0;
    glm::dvec3 vectorArea { 0.0 };
    double signedVolume = 0.0;
    glm::dvec3 min { std::numeric_limits<double>::infinity() };
    glm::dvec3 max { -std::numeric_limits<double>::infinity() };

    bool closed() const noexcept
    {
        return area > 0.0 && glm::length(vectorArea) <= kClosedVectorAreaTolerance * area && signedVolume != 0.0;
    }
};
} // namespace

RoomStatistics roomStatistics(const RoomMesh& mesh)
{
    RoomStatistics room;
    const std::size_t vertexCount = mesh.vertices.size();
    const std::size_t materialCount = mesh.materials.size();
    const auto usable = [&](const Triangle& t) {
        return t.i0 < vertexCount && t.i1 < vertexCount && t.i2 < vertexCount && t.materialId < materialCount
               && finite(mesh.vertices[t.i0].position) && finite(mesh.vertices[t.i1].position)
               && finite(mesh.vertices[t.i2].position);
    };

    const std::vector<std::uint32_t> welded = weldedVertices(mesh);
    Parts parts { welded };
    for (const Triangle& t : mesh.triangles)
        if (usable(t))
        {
            parts.join(welded[t.i0], welded[t.i1]);
            parts.join(welded[t.i0], welded[t.i2]);
        }

    // Dense part index per root vertex, then the sums of every part. The reference point of the
    // tetrahedra only matters for the rounding (a closed part's volume does not depend on it).
    constexpr std::uint32_t kNone = std::numeric_limits<std::uint32_t>::max();
    std::vector<std::uint32_t> partOfRoot(vertexCount, kNone);
    std::vector<Part> part;
    const glm::dvec3 centre(mesh.bounds.center());
    RoomBandValues absorbed {};
    for (const Triangle& t : mesh.triangles)
    {
        if (!usable(t))
            continue;
        const std::uint32_t r = parts.root(welded[t.i0]);
        if (partOfRoot[r] == kNone)
        {
            partOfRoot[r] = static_cast<std::uint32_t>(part.size());
            part.emplace_back();
        }
        Part& p = part[partOfRoot[r]];
        const glm::dvec3 a = glm::dvec3(mesh.vertices[t.i0].position) - centre;
        const glm::dvec3 b = glm::dvec3(mesh.vertices[t.i1].position) - centre;
        const glm::dvec3 c = glm::dvec3(mesh.vertices[t.i2].position) - centre;
        const glm::dvec3 doubleArea = glm::cross(b - a, c - a);
        const double area = 0.5 * glm::length(doubleArea);
        p.area += area;
        p.vectorArea += 0.5 * doubleArea;
        p.signedVolume += glm::dot(a, glm::cross(b, c)) / 6.0;
        p.min = glm::min(glm::min(p.min, a), glm::min(b, c));
        p.max = glm::max(glm::max(p.max, a), glm::max(b, c));
        room.surface += area;
        const AcousticMaterial& material = mesh.materials[t.materialId];
        for (std::size_t band = 0; band < absorbed.size(); ++band)
            absorbed[band] += area * static_cast<double>(material.absorption[band]);
    }
    if (!(room.surface > 0.0))
        return room;
    for (std::size_t band = 0; band < absorbed.size(); ++band)
        room.meanAbsorption[band] = absorbed[band] / room.surface;

    // The shell: the closed part with the largest volume; it has to span the mesh.
    const Part* shell = nullptr;
    for (const Part& p : part)
        if (p.closed() && (shell == nullptr || std::abs(p.signedVolume) > std::abs(shell->signedVolume)))
            shell = &p;
    if (shell == nullptr)
        return room;
    glm::dvec3 min = shell->min;
    glm::dvec3 max = shell->max;
    for (const Part& p : part)
    {
        min = glm::min(min, p.min);
        max = glm::max(max, p.max);
    }
    const glm::dvec3 size = max - min;
    const double slack = kShellBoundsTolerance * std::max({ size.x, size.y, size.z });
    for (int axis = 0; axis < 3; ++axis)
        if (shell->min[axis] > min[axis] + slack || shell->max[axis] < max[axis] - slack)
            return room;

    double volume = std::abs(shell->signedVolume);
    for (const Part& p : part)
        if (&p != shell && p.closed())
            volume -= std::abs(p.signedVolume);
    const double boxVolume = size.x * size.y * size.z;
    room.closed = volume > 0.0 && std::abs(shell->signedVolume) <= boxVolume * (1.0 + kBoxSlack);
    room.volume = room.closed ? volume : 0.0;
    return room;
}

RoomBandValues eyringReverbTimes(const RoomStatistics& room, double speedOfSound) noexcept
{
    RoomBandValues t60 {};
    if (!room.closed || !(room.volume > 0.0) || !(room.surface > 0.0) || !(speedOfSound > 0.0))
        return t60;
    const double numerator = 24.0 * std::numbers::ln10 * room.volume / speedOfSound;
    for (std::size_t band = 0; band < t60.size(); ++band)
    {
        const double alpha = room.meanAbsorption[band];
        if (alpha > 0.0 && alpha < 1.0)
            t60[band] = numerator / (-room.surface * std::log1p(-alpha));
    }
    return t60;
}

double meanFreePath(const RoomStatistics& room) noexcept
{
    if (!room.closed || !(room.surface > 0.0))
        return 0.0;
    return 4.0 * room.volume / room.surface;
}
} // namespace nowave
