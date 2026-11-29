// Triangles of a piece of furniture (phase-2 plan 3.7): boxes and triangular prisms, flat normals,
// no bottom face for parts standing on the floor.
#include "generator/FurnitureGeometry.h"

#include <array>
#include <cmath>
#include <numbers>

#include <glm/geometric.hpp>

namespace nowave::generator
{
namespace
{
constexpr double kOnFloorTolerance = 1e-9;

class MeshWriter
{
public:
    MeshWriter(const glm::dvec3& position, double yawDegrees, uint32_t materialSlot, std::vector<Vertex>& vertices,
               std::vector<Triangle>& triangles)
        : position_(position), materialSlot_(materialSlot), vertices_(vertices), triangles_(triangles)
    {
        const double yaw = yawDegrees * std::numbers::pi / 180.0;
        cos_ = std::cos(yaw);
        sin_ = std::sin(yaw);
    }

    /** Local frame (x, y, z) -> world, the right-handed rotation about +y (see Collision2D.h). */
    glm::dvec3 toWorld(const glm::dvec3& local) const noexcept
    {
        return position_ + glm::dvec3 { local.x * cos_ + local.z * sin_, local.y, -local.x * sin_ + local.z * cos_ };
    }

    glm::dvec3 rotate(const glm::dvec3& direction) const noexcept { return toWorld(direction) - position_; }

    /** One triangle with its own three vertices; winding follows `outwardLocal` (a local direction). */
    void triangle(const glm::dvec3& a, const glm::dvec3& b, const glm::dvec3& c, const glm::dvec3& outwardLocal)
    {
        const glm::dvec3 geometric = glm::cross(b - a, c - a);
        const bool flip = glm::dot(geometric, outwardLocal) < 0.0;
        const std::array<glm::dvec3, 3> points { a, flip ? c : b, flip ? b : c };
        const glm::vec3 normal = glm::vec3(glm::normalize(rotate(outwardLocal)));
        const uint32_t first = static_cast<uint32_t>(vertices_.size());
        for (const glm::dvec3& point : points)
            vertices_.push_back({ glm::vec3(toWorld(point)), normal });
        triangles_.push_back({ first, first + 1, first + 2, materialSlot_ });
        ++count_;
    }

    void quad(const glm::dvec3& a, const glm::dvec3& b, const glm::dvec3& c, const glm::dvec3& d,
              const glm::dvec3& outwardLocal)
    {
        triangle(a, b, c, outwardLocal);
        triangle(a, c, d, outwardLocal);
    }

    uint32_t count() const noexcept { return count_; }

private:
    glm::dvec3 position_;
    double cos_ = 1.0, sin_ = 0.0;
    uint32_t materialSlot_;
    std::vector<Vertex>& vertices_;
    std::vector<Triangle>& triangles_;
    uint32_t count_ = 0;
};

void addBox(MeshWriter& out, const glm::dvec3& lo, const glm::dvec3& hi, bool bottom)
{
    const glm::dvec3 p000 { lo.x, lo.y, lo.z }, p100 { hi.x, lo.y, lo.z }, p110 { hi.x, hi.y, lo.z },
        p010 { lo.x, hi.y, lo.z }, p001 { lo.x, lo.y, hi.z }, p101 { hi.x, lo.y, hi.z }, p111 { hi.x, hi.y, hi.z },
        p011 { lo.x, hi.y, hi.z };
    out.quad(p100, p110, p111, p101, { 1, 0, 0 });  // +x
    out.quad(p000, p001, p011, p010, { -1, 0, 0 }); // -x
    out.quad(p010, p011, p111, p110, { 0, 1, 0 });  // +y
    if (bottom)
        out.quad(p000, p100, p101, p001, { 0, -1, 0 }); // -y
    out.quad(p001, p101, p111, p011, { 0, 0, 1 });  // +z (back)
    out.quad(p000, p010, p110, p100, { 0, 0, -1 }); // -z (front)
}

/** Right-angled triangular prism; the right angle is at (-w/2, +d/2) (back, start side). */
void addPrism(MeshWriter& out, const glm::dvec3& lo, const glm::dvec3& hi, bool bottom)
{
    const glm::dvec3 a0 { lo.x, lo.y, hi.z }, b0 { hi.x, lo.y, hi.z }, c0 { lo.x, lo.y, lo.z };
    const glm::dvec3 a1 { lo.x, hi.y, hi.z }, b1 { hi.x, hi.y, hi.z }, c1 { lo.x, hi.y, lo.z };
    const double w = hi.x - lo.x, d = hi.z - lo.z;
    const double length = std::sqrt(w * w + d * d);
    out.triangle(a1, b1, c1, { 0, 1, 0 });
    if (bottom)
        out.triangle(a0, b0, c0, { 0, -1, 0 });
    out.quad(a0, b0, b1, a1, { 0, 0, 1 });  // back (z = +d/2)
    out.quad(a0, c0, c1, a1, { -1, 0, 0 }); // side (x = -w/2)
    out.quad(b0, c0, c1, b1, { d / length, 0, -w / length }); // hypotenuse, facing the room
}
} // namespace

uint32_t appendFurnitureGeometry(const FurnitureItem& item, const glm::dvec3& position, double yawDegrees,
                                 std::span<const uint32_t> partMaterialSlots, std::vector<Vertex>& vertices,
                                 std::vector<Triangle>& triangles)
{
    if (partMaterialSlots.size() != item.parts.size())
        return 0;
    uint32_t total = 0;
    for (std::size_t i = 0; i < item.parts.size(); ++i)
    {
        const FurniturePart& part = item.parts[i];
        MeshWriter out(position, yawDegrees, partMaterialSlots[i], vertices, triangles);
        const glm::dvec3 lo { part.offset.x - 0.5 * part.size.x, part.offset.y, part.offset.z - 0.5 * part.size.z };
        const glm::dvec3 hi { part.offset.x + 0.5 * part.size.x, part.offset.y + part.size.y,
                              part.offset.z + 0.5 * part.size.z };
        const bool bottom = !(part.offset.y <= kOnFloorTolerance && position.y <= kOnFloorTolerance);
        if (part.shape == FurniturePartShape::Prism)
            addPrism(out, lo, hi, bottom);
        else
            addBox(out, lo, hi, bottom);
        total += out.count();
    }
    return total;
}
} // namespace nowave::generator
