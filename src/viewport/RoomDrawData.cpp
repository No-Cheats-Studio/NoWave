#include "viewport/RoomDrawData.h"

#include <glm/geometric.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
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
} // namespace nowave::viewport
