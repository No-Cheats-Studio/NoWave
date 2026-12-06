#include "viewport/RoomDrawData.h"

#include <glm/geometric.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>

namespace nowave::viewport
{
DrawBatch buildRoomDrawData(const RoomMesh& mesh, std::span<const FurnitureInstance> hidden,
                            TextureAssignment& textures)
{
    DrawBatch batch;
    if (!mesh.isValid())
    {
        batch.layers = textures.layers();
        return batch;
    }

    const std::size_t triangleCount = mesh.triangles.size();
    std::vector<bool> skip(triangleCount, false);
    for (const FurnitureInstance& piece : hidden)
    {
        // 64-bit sum: firstTriangle + triangleCount cannot overflow.
        const std::uint64_t first = std::min<std::uint64_t>(piece.firstTriangle, triangleCount);
        const std::uint64_t end = std::min<std::uint64_t>(first + piece.triangleCount, triangleCount);
        std::fill(skip.begin() + static_cast<std::ptrdiff_t>(first), skip.begin() + static_cast<std::ptrdiff_t>(end), true);
    }

    // One look per material slot (layers are handed out in the order of first use).
    std::vector<std::optional<SurfaceLook>> looks(mesh.materials.size());
    std::optional<SurfaceLook> defaultLook;
    const auto lookOf = [&](std::uint32_t materialId) -> const SurfaceLook&
    {
        if (materialId < looks.size())
        {
            auto& slot = looks[materialId];
            if (!slot)
                slot = textures.look(mesh.materials[materialId]);
            return *slot;
        }
        if (!defaultLook)
            defaultLook = textures.look(AcousticMaterial {});
        return *defaultLook;
    };

    const std::size_t vertexCount = mesh.vertices.size();
    batch.vertices.reserve(static_cast<std::size_t>(std::count(skip.begin(), skip.end(), false)) * 3);
    for (std::size_t t = 0; t < triangleCount; ++t)
    {
        if (skip[t])
            continue;
        const Triangle& triangle = mesh.triangles[t];
        if (triangle.i0 >= vertexCount || triangle.i1 >= vertexCount || triangle.i2 >= vertexCount)
            continue;
        const SurfaceLook& look = lookOf(triangle.materialId);
        for (const std::uint32_t index : { triangle.i0, triangle.i1, triangle.i2 })
        {
            const Vertex& source = mesh.vertices[index];
            DrawVertex vertex;
            vertex.position = source.position;
            vertex.normal = source.normal;
            vertex.layer = look.layer;
            vertex.tileSizeM = look.tileSizeM;
            vertex.tint = look.tint;
            batch.vertices.push_back(vertex);
        }
    }
    batch.layers = textures.layers();
    return batch;
}

RoomFacing roomFacing(const RoomMesh& mesh)
{
    if (!mesh.isValid())
        return RoomFacing::Unknown;
    const glm::dvec3 centre(mesh.bounds.center());
    const std::size_t vertexCount = mesh.vertices.size();
    double vote = 0.0;
    double weight = 0.0;
    for (const Triangle& triangle : mesh.triangles)
    {
        if (triangle.i0 >= vertexCount || triangle.i1 >= vertexCount || triangle.i2 >= vertexCount)
            continue;
        const glm::dvec3 a(mesh.vertices[triangle.i0].position);
        const glm::dvec3 b(mesh.vertices[triangle.i1].position);
        const glm::dvec3 c(mesh.vertices[triangle.i2].position);
        const double term = glm::dot(glm::cross(b - a, c - a), centre - (a + b + c) / 3.0);
        vote += term;
        weight += std::abs(term);
    }
    if (!(weight > 0.0))
        return RoomFacing::Unknown;
    const double share = vote / weight;
    if (share >= 0.25)
        return RoomFacing::Inward;
    if (share <= -0.25)
        return RoomFacing::Outward;
    return RoomFacing::Unknown;
}

namespace
{
struct GridPoint
{
    std::int32_t x, y, z;
    friend bool operator==(const GridPoint&, const GridPoint&) = default;
    friend auto operator<=>(const GridPoint&, const GridPoint&) = default;
};

/** One edge of a triangle, or a piece of it after splitting at a T-junction. */
struct EdgeRef
{
    GridPoint a, b;       // the end points on the 0.1 mm grid, a <= b
    glm::vec3 from, to;   // the end points in the order of the triangle's winding
    std::uint32_t triangle;
};

constexpr double kStepsPerMetre = 10'000.0; // 0.1 mm

std::int32_t gridCoordinate(float value)
{
    const double scaled = std::round(static_cast<double>(value) * kStepsPerMetre);
    return static_cast<std::int32_t>(std::clamp(scaled, -2.0e9, 2.0e9));
}

GridPoint gridPoint(const glm::vec3& p)
{
    return { gridCoordinate(p.x), gridCoordinate(p.y), gridCoordinate(p.z) };
}

bool sameLook(const DrawVertex& a, const DrawVertex& b)
{
    return a.layer == b.layer && a.tileSizeM == b.tileSizeM && a.tint == b.tint;
}

void sortEdges(std::vector<EdgeRef>& edges)
{
    std::sort(edges.begin(), edges.end(),
              [](const EdgeRef& l, const EdgeRef& r) { return std::tie(l.a, l.b, l.triangle) < std::tie(r.a, r.b, r.triangle); });
}

struct CellKey
{
    std::int32_t x, y, z;
    friend bool operator==(const CellKey&, const CellKey&) = default;
};

struct CellHash
{
    std::size_t operator()(const CellKey& k) const noexcept
    {
        std::uint64_t h = static_cast<std::uint32_t>(k.x) * 73856093ULL;
        h ^= static_cast<std::uint32_t>(k.y) * 19349663ULL;
        h ^= static_cast<std::uint32_t>(k.z) * 83492791ULL;
        return static_cast<std::size_t>(h);
    }
};

/**
 * T-junctions (P5-12): where a wall is cut into panels differently from the floor next to it, the
 * edges along the corner overlap without sharing end points and every one of them would be drawn,
 * twice on top of each other. Edges that nobody shares ("lonely") name the points where such a
 * cut happens: every edge is split at the lonely end points that lie inside it (within 0.2 mm),
 * then the pieces match by their end points like any other edge. Edges with more than
 * kMaxSplitCells grid cells in their box are left alone.
 */
void splitAtTJunctions(std::vector<EdgeRef>& edges)
{
    constexpr std::int32_t kCell = 5'000; // 0.5 m
    constexpr std::int64_t kMaxSplitCells = 512;
    constexpr double kTolerance = 2.0;    // grid steps (0.2 mm)

    sortEdges(edges);
    std::vector<std::pair<GridPoint, glm::vec3>> points; // end points of the lonely edges
    for (std::size_t first = 0; first < edges.size();)
    {
        std::size_t last = first + 1;
        while (last < edges.size() && edges[last].a == edges[first].a && edges[last].b == edges[first].b)
            ++last;
        if (last - first == 1)
        {
            const EdgeRef& e = edges[first];
            const bool forward = gridPoint(e.from) == e.a;
            points.emplace_back(e.a, forward ? e.from : e.to);
            points.emplace_back(e.b, forward ? e.to : e.from);
        }
        first = last;
    }
    if (points.empty())
        return;
    std::sort(points.begin(), points.end(), [](const auto& l, const auto& r) { return l.first < r.first; });
    points.erase(std::unique(points.begin(), points.end(), [](const auto& l, const auto& r) { return l.first == r.first; }),
                 points.end());

    const auto cellOf = [](std::int32_t v) { return static_cast<std::int32_t>(std::floor(static_cast<double>(v) / kCell)); };
    std::unordered_map<CellKey, std::vector<std::uint32_t>, CellHash> grid;
    for (std::size_t i = 0; i < points.size(); ++i)
        grid[{ cellOf(points[i].first.x), cellOf(points[i].first.y), cellOf(points[i].first.z) }].push_back(
            static_cast<std::uint32_t>(i));

    std::vector<EdgeRef> result;
    result.reserve(edges.size());
    std::vector<std::pair<double, std::uint32_t>> cuts; // parameter along a -> b, index into points
    for (const EdgeRef& e : edges)
    {
        const GridPoint lo { std::min(e.a.x, e.b.x), std::min(e.a.y, e.b.y), std::min(e.a.z, e.b.z) };
        const GridPoint hi { std::max(e.a.x, e.b.x), std::max(e.a.y, e.b.y), std::max(e.a.z, e.b.z) };
        const std::int32_t pad = static_cast<std::int32_t>(kTolerance);
        const std::int32_t x0 = cellOf(lo.x - pad), x1 = cellOf(hi.x + pad);
        const std::int32_t y0 = cellOf(lo.y - pad), y1 = cellOf(hi.y + pad);
        const std::int32_t z0 = cellOf(lo.z - pad), z1 = cellOf(hi.z + pad);
        const std::int64_t cells = static_cast<std::int64_t>(x1 - x0 + 1) * (y1 - y0 + 1) * (z1 - z0 + 1);
        cuts.clear();
        if (cells <= kMaxSplitCells)
        {
            const glm::dvec3 a(e.a.x, e.a.y, e.a.z), ab = glm::dvec3(e.b.x, e.b.y, e.b.z) - a;
            const double lengthSquared = glm::dot(ab, ab);
            const double length = std::sqrt(lengthSquared);
            for (std::int32_t cx = x0; cx <= x1; ++cx)
                for (std::int32_t cy = y0; cy <= y1; ++cy)
                    for (std::int32_t cz = z0; cz <= z1; ++cz)
                    {
                        const auto cell = grid.find({ cx, cy, cz });
                        if (cell == grid.end())
                            continue;
                        for (const std::uint32_t index : cell->second)
                        {
                            const GridPoint& g = points[index].first;
                            if (g == e.a || g == e.b)
                                continue;
                            const glm::dvec3 ap = glm::dvec3(g.x, g.y, g.z) - a;
                            const double t = glm::dot(ap, ab) / lengthSquared;
                            if (t * length <= kTolerance || (1.0 - t) * length <= kTolerance)
                                continue; // at an end, or outside
                            if (glm::length(ap - ab * t) <= kTolerance)
                                cuts.emplace_back(t, index);
                        }
                    }
        }
        if (cuts.empty())
        {
            result.push_back(e);
            continue;
        }
        // The pieces in the order of the winding of the triangle: from -> ... -> to.
        const bool forward = gridPoint(e.from) == e.a;
        std::sort(cuts.begin(), cuts.end());
        if (!forward)
            std::reverse(cuts.begin(), cuts.end());
        glm::vec3 start = e.from;
        const auto push = [&](const glm::vec3& p, const glm::vec3& q)
        {
            GridPoint ga = gridPoint(p), gb = gridPoint(q);
            if (ga == gb)
                return;
            if (gb < ga)
                std::swap(ga, gb);
            result.push_back({ ga, gb, p, q, e.triangle });
        };
        for (const auto& cut : cuts)
        {
            const glm::vec3 position = points[cut.second].second;
            push(start, position);
            start = position;
        }
        push(start, e.to);
    }
    edges = std::move(result);
}
} // namespace

std::vector<WireVertex> buildRoomWireframe(std::span<const DrawVertex> triangles)
{
    constexpr float kCoplanarCos = 0.99996f; // cos(0.5 degrees)
    const std::size_t count = triangles.size() / 3;
    std::vector<WireVertex> lines;
    if (count == 0)
        return lines;

    std::vector<glm::vec3> normals(count, glm::vec3(0.0f));
    std::vector<bool> valid(count, false);
    for (std::size_t t = 0; t < count; ++t)
    {
        const glm::dvec3 a(triangles[3 * t].position);
        const glm::dvec3 b(triangles[3 * t + 1].position);
        const glm::dvec3 c(triangles[3 * t + 2].position);
        const glm::dvec3 n = glm::cross(b - a, c - a);
        const double length = glm::length(n);
        if (length > 1.0e-12)
        {
            normals[t] = glm::vec3(n / length);
            valid[t] = true;
        }
    }

    const auto emit = [&lines](const glm::vec3& from, const glm::vec3& to, const glm::vec3& normal, const glm::vec3& normal2)
    {
        lines.push_back({ from, normal, normal2 });
        lines.push_back({ to, normal, normal2 });
    };

    if (count > kMaxWireframeFilterTriangles)
    {
        for (std::size_t t = 0; t < count; ++t)
            if (valid[t])
                for (std::size_t corner = 0; corner < 3; ++corner)
                    emit(triangles[3 * t + corner].position, triangles[3 * t + (corner + 1) % 3].position, normals[t],
                         normals[t]);
        return lines;
    }

    std::vector<EdgeRef> edges;
    edges.reserve(count * 3);
    for (std::size_t t = 0; t < count; ++t)
    {
        if (!valid[t])
            continue;
        for (std::size_t corner = 0; corner < 3; ++corner)
        {
            const glm::vec3 from = triangles[3 * t + corner].position;
            const glm::vec3 to = triangles[3 * t + (corner + 1) % 3].position;
            GridPoint a = gridPoint(from);
            GridPoint b = gridPoint(to);
            if (a == b)
                continue; // shorter than the grid: nothing to draw
            if (b < a)
                std::swap(a, b);
            edges.push_back({ a, b, from, to, static_cast<std::uint32_t>(t) });
        }
    }
    splitAtTJunctions(edges);
    sortEdges(edges);

    std::vector<glm::vec3> planes; // the distinct plane sides of one edge
    for (std::size_t first = 0; first < edges.size();)
    {
        std::size_t last = first + 1;
        while (last < edges.size() && edges[last].a == edges[first].a && edges[last].b == edges[first].b)
            ++last;
        const EdgeRef& lead = edges[first];
        if (last - first == 2 && lead.triangle != edges[last - 1].triangle)
        {
            const std::size_t t0 = lead.triangle;
            const std::size_t t1 = edges[last - 1].triangle;
            if (glm::dot(normals[t0], normals[t1]) >= kCoplanarCos)
            {
                // Coplanar neighbours: an inner edge of a polygon, unless the look changes here.
                if (!sameLook(triangles[3 * t0], triangles[3 * t1]))
                    emit(lead.from, lead.to, normals[t0], normals[t1]);
            }
            else
                emit(lead.from, lead.to, normals[t0], normals[t1]); // a corner between two planes: once, both faces
            first = last;
            continue;
        }
        // Outline, or more than two triangles on one edge: once per two distinct plane sides.
        planes.clear();
        for (std::size_t e = first; e < last; ++e)
        {
            const glm::vec3& n = normals[edges[e].triangle];
            if (std::none_of(planes.begin(), planes.end(), [&](const glm::vec3& p) { return glm::dot(p, n) >= kCoplanarCos; }))
                planes.push_back(n);
        }
        for (std::size_t i = 0; i < planes.size(); i += 2)
            emit(lead.from, lead.to, planes[i], i + 1 < planes.size() ? planes[i + 1] : planes[i]);
        first = last;
    }
    return lines;
}

} // namespace nowave::viewport
