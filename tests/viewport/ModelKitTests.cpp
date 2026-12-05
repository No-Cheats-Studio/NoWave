// Tests of src/viewport/ModelKit.h (phase-4 plan 3.2, P4-06a): triangle counts, unit normals,
// outward winding for every shape (also mirrored), the unit frame, transformed normals.

#include "viewport/ModelKit.h"

#include <catch2/catch_test_macros.hpp>

#include <glm/geometric.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>

#include <cmath>
#include <functional>
#include <utility>
#include <vector>

namespace
{
using nowave::viewport::DrawVertex;
namespace kit = nowave::viewport::modelkit;

constexpr glm::vec4 kTint { 0.2f, 0.4f, 0.6f, 1.0f };

/** Checks every triangle of a convex shape: unit normals, normal agrees with the winding, faces away from `inside`. */
void checkConvexShape(const std::vector<DrawVertex>& v, glm::vec3 inside, std::size_t expectedTriangles)
{
    REQUIRE(v.size() == 3 * expectedTriangles);
    for (std::size_t i = 0; i < v.size(); i += 3)
    {
        const glm::vec3 geometric = glm::cross(v[i + 1].position - v[i].position, v[i + 2].position - v[i].position);
        CHECK(glm::length(geometric) > 1e-6f);                       // no degenerate triangle
        const glm::vec3 centroid = (v[i].position + v[i + 1].position + v[i + 2].position) / 3.0f;
        CHECK(glm::dot(geometric, centroid - inside) > 0.0f);       // winding is outward
        for (std::size_t k = 0; k < 3; ++k)
        {
            CHECK(std::abs(glm::length(v[i + k].normal) - 1.0f) < 1e-5f);
            CHECK(glm::dot(v[i + k].normal, geometric) > 0.0f);    // normal and winding agree
            CHECK(v[i + k].layer < 0.0f);
            CHECK(v[i + k].tint == kTint);
        }
    }
}

void checkUnitFrame(const std::vector<DrawVertex>& v)
{
    for (const DrawVertex& vertex : v)
    {
        CHECK(std::abs(vertex.position.x) <= 0.5f + 1e-5f);
        CHECK(std::abs(vertex.position.y) <= 0.5f + 1e-5f);
        CHECK(std::abs(vertex.position.z) <= 0.5f + 1e-5f);
    }
}

struct Shape
{
    const char* name;
    std::function<void(std::vector<DrawVertex>&, const glm::mat4&)> append;
    std::size_t triangles;
    glm::vec3 inside;
};

std::vector<Shape> shapes()
{
    return {
        { "box", [](auto& o, const auto& t) { kit::appendBox(o, t, kTint); }, kit::kBoxTriangles, { 0, 0, 0 } },
        { "cylinder", [](auto& o, const auto& t) { kit::appendCylinder(o, t, 12, kTint); }, kit::cylinderTriangles(12),
          { 0, 0, 0 } },
        { "cone", [](auto& o, const auto& t) { kit::appendCone(o, t, 10, kTint); }, kit::coneTriangles(10), { 0, -0.25f, 0 } },
        { "sphere", [](auto& o, const auto& t) { kit::appendSphere(o, t, 12, 6, kTint); }, kit::sphereTriangles(12, 6),
          { 0, 0, 0 } },
        { "prism", [](auto& o, const auto& t) { kit::appendPrism(o, t, kTint); }, kit::kPrismTriangles,
          { -0.5f + 1.0f / 3.0f, 0, 0.5f - 1.0f / 3.0f } },
    };
}
} // namespace

TEST_CASE("Model kit shapes have the documented triangle counts, unit normals and outward winding",
          "[viewport][models]")
{
    CHECK(kit::kBoxTriangles == 12);
    CHECK(kit::cylinderTriangles(12) == 48);
    CHECK(kit::coneTriangles(10) == 20);
    CHECK(kit::sphereTriangles(12, 6) == 120);
    for (const Shape& shape : shapes())
    {
        DYNAMIC_SECTION(shape.name)
        {
            std::vector<DrawVertex> v;
            shape.append(v, glm::mat4(1.0f));
            checkConvexShape(v, shape.inside, shape.triangles);
            checkUnitFrame(v);
        }
    }
}

TEST_CASE("Model kit shapes stay outward under a mirroring transform and keep unit normals", "[viewport][models]")
{
    const glm::mat4 mirrored = glm::scale(glm::mat4(1.0f), { -2.0f, 1.0f, 1.0f });
    for (const Shape& shape : shapes())
    {
        DYNAMIC_SECTION(shape.name)
        {
            std::vector<DrawVertex> v;
            shape.append(v, mirrored);
            checkConvexShape(v, mirrored * glm::vec4(shape.inside, 1.0f), shape.triangles);
        }
    }
}

TEST_CASE("Model kit transforms positions and normals (inverse transpose for a non-uniform scale)",
          "[viewport][models]")
{
    const glm::mat4 t = glm::translate(glm::mat4(1.0f), { 1.0f, 2.0f, 3.0f })
                        * glm::rotate(glm::mat4(1.0f), 0.7f, glm::normalize(glm::vec3(1.0f, 2.0f, 0.5f)))
                        * glm::scale(glm::mat4(1.0f), { 3.0f, 0.5f, 1.5f });
    std::vector<DrawVertex> v;
    kit::appendBox(v, t, kTint);
    REQUIRE(v.size() == 36);
    for (std::size_t i = 0; i < v.size(); i += 3)
    {
        // A box face is flat: the normal of every vertex is perpendicular to both edges.
        const glm::vec3 e1 = v[i + 1].position - v[i].position, e2 = v[i + 2].position - v[i].position;
        for (std::size_t k = 0; k < 3; ++k)
        {
            CHECK(std::abs(glm::dot(v[i + k].normal, e1)) < 1e-4f);
            CHECK(std::abs(glm::dot(v[i + k].normal, e2)) < 1e-4f);
            CHECK(std::abs(glm::length(v[i + k].normal) - 1.0f) < 1e-5f);
        }
    }
    // Every vertex is a corner of the transformed cube.
    for (const DrawVertex& vertex : v)
    {
        const glm::vec3 local = glm::vec3(glm::inverse(t) * glm::vec4(vertex.position, 1.0f));
        CHECK(std::abs(std::abs(local.x) - 0.5f) < 1e-4f);
        CHECK(std::abs(std::abs(local.y) - 0.5f) < 1e-4f);
        CHECK(std::abs(std::abs(local.z) - 0.5f) < 1e-4f);
    }
}

TEST_CASE("Model kit appends and clamps the segment and ring counts", "[viewport][models]")
{
    std::vector<DrawVertex> v;
    kit::appendBox(v, glm::mat4(1.0f), kTint);
    kit::appendCylinder(v, glm::mat4(1.0f), 1, kTint); // counts as 3 segments
    CHECK(v.size() == 3 * (kit::kBoxTriangles + kit::cylinderTriangles(3)));
    CHECK(kit::cylinderTriangles(1) == kit::cylinderTriangles(kit::kMinSegments));
    CHECK(kit::cylinderTriangles(1000) == kit::cylinderTriangles(kit::kMaxSegments));
    CHECK(kit::sphereTriangles(1, 1) == kit::sphereTriangles(kit::kMinSegments, kit::kMinRings));
    std::vector<DrawVertex> s;
    kit::appendSphere(s, glm::mat4(1.0f), 1000, 1000, kTint);
    CHECK(s.size() == 3 * kit::sphereTriangles(kit::kMaxSegments, kit::kMaxRings));
}

TEST_CASE("HullBuilder writes metres into the hull frame (x, z -0.5..0.5, y 0..1)", "[viewport][models]")
{
    const glm::vec3 size { 2.0f, 3.0f, 4.0f };
    std::vector<DrawVertex> v;
    kit::HullBuilder b(v, size);
    CHECK(b.toHull({ 1.0f, 3.0f, -2.0f }) == glm::vec3(0.5f, 1.0f, -0.5f));
    // A box from the left front floor corner to the middle at 1.5 m.
    b.box({ -1.0f, 0.0f, -2.0f }, { 0.0f, 1.5f, 0.0f }, kTint);
    REQUIRE(v.size() == 3 * kit::kBoxTriangles);
    glm::vec3 lo(1e9f), hi(-1e9f);
    for (const DrawVertex& vertex : v)
    {
        lo = glm::min(lo, vertex.position);
        hi = glm::max(hi, vertex.position);
        CHECK(vertex.tint == kTint);
        CHECK(std::abs(glm::length(vertex.normal) - 1.0f) < 1e-5f);
    }
    CHECK(glm::distance(lo, glm::vec3(-0.5f, 0.0f, -0.5f)) < 1e-6f);
    CHECK(glm::distance(hi, glm::vec3(0.0f, 0.5f, 0.0f)) < 1e-6f);
    // Corners in the wrong order give the same box.
    std::vector<DrawVertex> swapped;
    kit::HullBuilder(swapped, size).box({ 0.0f, 1.5f, 0.0f }, { -1.0f, 0.0f, -2.0f }, kTint);
    REQUIRE(swapped.size() == v.size());
    for (std::size_t i = 0; i < v.size(); ++i)
        CHECK(glm::distance(swapped[i].position, v[i].position) < 1e-6f);
    // A degenerate hull size cannot divide by zero.
    std::vector<DrawVertex> flat;
    kit::HullBuilder(flat, { 0.0f, 0.0f, 0.0f }).box({ -1, 0, -1 }, { 1, 1, 1 }, kTint);
    for (const DrawVertex& vertex : flat)
        CHECK(std::isfinite(vertex.position.x + vertex.position.y + vertex.position.z));
}

TEST_CASE("HullBuilder shapes keep metre sizes and stay outward in a non-uniform hull", "[viewport][models]")
{
    const glm::vec3 size { 2.0f, 3.0f, 4.0f };
    {
        std::vector<DrawVertex> v;
        kit::HullBuilder(v, size).cylinder({ 0.5f, 0.2f, -1.0f }, 1.0f, { 0.3f, 0.2f }, 12, kTint);
        checkConvexShape(v, glm::vec3(0.5f, 0.7f, -1.0f) / size, kit::cylinderTriangles(12));
        glm::vec3 lo(1e9f), hi(-1e9f);
        for (const DrawVertex& vertex : v)
        {
            lo = glm::min(lo, vertex.position * size);
            hi = glm::max(hi, vertex.position * size);
        }
        CHECK(glm::distance(lo, glm::vec3(0.2f, 0.2f, -1.2f)) < 1e-5f); // radii along x and z
        CHECK(glm::distance(hi, glm::vec3(0.8f, 1.2f, -0.8f)) < 1e-5f);
    }
    {
        std::vector<DrawVertex> v;
        kit::HullBuilder(v, size).sphere({ 0.0f, 1.0f, 0.0f }, { 0.5f, 0.25f, 0.4f }, 12, 6, kTint);
        checkConvexShape(v, glm::vec3(0.0f, 1.0f, 0.0f) / size, kit::sphereTriangles(12, 6));
    }
    {
        std::vector<DrawVertex> v;
        kit::HullBuilder(v, size).cone({ 0.0f, 0.0f, 0.0f }, 2.0f, { 0.4f, 0.4f }, 10, kTint);
        checkConvexShape(v, glm::vec3(0.0f, 0.5f, 0.0f) / size, kit::coneTriangles(10));
    }
    for (const bool mx : { false, true })
        for (const bool mz : { false, true })
        {
            std::vector<DrawVertex> v;
            kit::HullBuilder(v, size).prism({ -1.0f, 0.0f, -2.0f }, { 1.0f, 3.0f, 2.0f }, mx, mz, kTint);
            const glm::vec3 inside { (mx ? 1.0f - 2.0f / 3.0f : -1.0f + 2.0f / 3.0f) / size.x, 0.5f,
                                     (mz ? -2.0f + 4.0f / 3.0f : 2.0f - 4.0f / 3.0f) / size.z };
            // Centroid of the triangle: right angle corner and the two ends of the legs.
            checkConvexShape(v, glm::vec3(inside.x, 0.5f, inside.z), kit::kPrismTriangles);
        }
}

TEST_CASE("HullBuilder strut runs between two points in any direction with the given radius", "[viewport][models]")
{
    const glm::vec3 size { 1.0f, 1.0f, 1.0f }; // unit hull: hull coordinates are metres
    const std::pair<glm::vec3, glm::vec3> axes[] = {
        { { 0.0f, 0.1f, 0.0f }, { 0.0f, 0.9f, 0.0f } },    // +y (no turn)
        { { 0.0f, 0.9f, 0.0f }, { 0.0f, 0.1f, 0.0f } },    // -y (a flip)
        { { -0.3f, 0.5f, 0.0f }, { 0.3f, 0.5f, 0.0f } },   // x
        { { 0.0f, 0.5f, -0.3f }, { 0.0f, 0.5f, 0.3f } },   // z
        { { -0.2f, 0.1f, 0.2f }, { 0.25f, 0.8f, -0.15f } } // oblique
    };
    for (const auto& [from, to] : axes)
    {
        std::vector<DrawVertex> v;
        kit::HullBuilder(v, size).strut(from, to, 0.05f, 8, kTint);
        checkConvexShape(v, 0.5f * (from + to), kit::cylinderTriangles(8));
        const glm::vec3 dir = glm::normalize(to - from);
        const float length = glm::distance(from, to);
        for (const DrawVertex& vertex : v)
        {
            const glm::vec3 rel = vertex.position - from;
            const float along = glm::dot(rel, dir);
            CHECK(along > -1e-5f);
            CHECK(along < length + 1e-5f);
            const float radial = glm::length(rel - along * dir);
            CHECK(((radial < 1e-5f) || std::abs(radial - 0.05f) < 1e-5f)); // cap centre or rim
        }
    }
    std::vector<DrawVertex> none;
    kit::HullBuilder(none, size).strut({ 0, 0, 0 }, { 0, 0, 0 }, 0.1f, 8, kTint); // no length: nothing
    CHECK(none.empty());
}
