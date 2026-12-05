#include "viewport/RoomDrawData.h"

#include <glm/geometric.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <tuple>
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

struct EdgeRef
{
    GridPoint a, b; // a <= b
    std::uint32_t triangle;
    std::uint8_t corner; // the edge runs from vertex `corner` to vertex (corner + 1) % 3
};

std::int32_t gridCoordinate(float value)
{
    constexpr double kStepsPerMetre = 10'000.0; // 0.1 mm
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

    const auto emit = [&](std::size_t t, std::size_t corner)
    {
        lines.push_back({ triangles[3 * t + corner].position, normals[t] });
        lines.push_back({ triangles[3 * t + (corner + 1) % 3].position, normals[t] });
    };

    if (count > kMaxWireframeFilterTriangles)
    {
        for (std::size_t t = 0; t < count; ++t)
            if (valid[t])
                for (std::size_t corner = 0; corner < 3; ++corner)
                    emit(t, corner);
        return lines;
    }

    std::vector<EdgeRef> edges;
    edges.reserve(count * 3);
    for (std::size_t t = 0; t < count; ++t)
    {
        if (!valid[t])
            continue;
        for (std::uint8_t corner = 0; corner < 3; ++corner)
        {
            GridPoint a = gridPoint(triangles[3 * t + corner].position);
            GridPoint b = gridPoint(triangles[3 * t + (corner + 1) % 3].position);
            if (a == b)
                continue; // shorter than the grid: nothing to draw
            if (b < a)
                std::swap(a, b);
            edges.push_back({ a, b, static_cast<std::uint32_t>(t), corner });
        }
    }
    std::sort(edges.begin(), edges.end(),
              [](const EdgeRef& l, const EdgeRef& r)
              { return std::tie(l.a, l.b, l.triangle, l.corner) < std::tie(r.a, r.b, r.triangle, r.corner); });

    for (std::size_t first = 0; first < edges.size();)
    {
        std::size_t last = first + 1;
        while (last < edges.size() && edges[last].a == edges[first].a && edges[last].b == edges[first].b)
            ++last;
        if (last - first == 2 && edges[first].triangle != edges[last - 1].triangle)
        {
            const std::size_t t0 = edges[first].triangle;
            const std::size_t t1 = edges[last - 1].triangle;
            if (glm::dot(normals[t0], normals[t1]) >= kCoplanarCos)
            {
                // Coplanar neighbours: an inner edge of a polygon, unless the look changes here.
                if (!sameLook(triangles[3 * t0], triangles[3 * t1]))
                    emit(t0, edges[first].corner);
                first = last;
                continue;
            }
        }
        for (std::size_t e = first; e < last; ++e)
            emit(edges[e].triangle, edges[e].corner);
        first = last;
    }
    return lines;
}

} // namespace nowave::viewport
