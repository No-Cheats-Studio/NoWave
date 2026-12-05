#include "viewport/ModelKit.h"

#include <glm/common.hpp>
#include <glm/geometric.hpp>
#include <glm/gtc/matrix_inverse.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/mat3x3.hpp>
#include <glm/trigonometric.hpp>
#include <glm/gtc/constants.hpp>

#include <algorithm>
#include <array>
#include <cmath>

namespace nowave::viewport::modelkit
{
namespace
{
int clampSegments(int segments) noexcept
{
    return std::clamp(segments, kMinSegments, kMaxSegments);
}

int clampRings(int rings) noexcept
{
    return std::clamp(rings, kMinRings, kMaxRings);
}

/** Writes triangles of a unit-frame shape into `out`, transformed and wound outwards. */
class Writer
{
public:
    Writer(std::vector<DrawVertex>& out, const glm::mat4& transform, glm::vec4 tint)
        : out_(out), transform_(transform), normalMatrix_(glm::inverseTranspose(glm::mat3(transform))), tint_(tint),
          mirrored_(glm::determinant(glm::mat3(transform)) < 0.0f)
    {
    }

    /** Local triangle a, b, c with the local outward normals na, nb, nc (unit). Winding is fixed here. */
    void triangle(glm::vec3 a, glm::vec3 b, glm::vec3 c, glm::vec3 na, glm::vec3 nb, glm::vec3 nc)
    {
        const bool flip = glm::dot(glm::cross(b - a, c - a), na + nb + nc) < 0.0f;
        std::array<glm::vec3, 3> p { a, flip ? c : b, flip ? b : c };
        std::array<glm::vec3, 3> n { na, flip ? nc : nb, flip ? nb : nc };
        if (mirrored_)
        {
            std::swap(p[1], p[2]);
            std::swap(n[1], n[2]);
        }
        for (int i = 0; i < 3; ++i)
            push(p[static_cast<std::size_t>(i)], n[static_cast<std::size_t>(i)]);
    }

    void triangle(glm::vec3 a, glm::vec3 b, glm::vec3 c, glm::vec3 normal)
    {
        triangle(a, b, c, normal, normal, normal);
    }

    void quad(glm::vec3 a, glm::vec3 b, glm::vec3 c, glm::vec3 d, glm::vec3 normal)
    {
        triangle(a, b, c, normal);
        triangle(a, c, d, normal);
    }

private:
    void push(glm::vec3 position, glm::vec3 normal)
    {
        DrawVertex v;
        v.position = glm::vec3(transform_ * glm::vec4(position, 1.0f));
        const glm::vec3 n = normalMatrix_ * normal;
        const float length = glm::length(n);
        v.normal = length > 0.0f ? n / length : glm::vec3(0.0f, 1.0f, 0.0f);
        v.layer = -1.0f;
        v.tileSizeM = 1.0f;
        v.tint = tint_;
        out_.push_back(v);
    }

    std::vector<DrawVertex>& out_;
    glm::mat4 transform_;
    glm::mat3 normalMatrix_;
    glm::vec4 tint_;
    bool mirrored_;
};

glm::vec3 ringPoint(float radius, float angle, float y) noexcept
{
    return { radius * std::cos(angle), y, radius * std::sin(angle) };
}
} // namespace

std::size_t cylinderTriangles(int segments) noexcept
{
    return 4u * static_cast<std::size_t>(clampSegments(segments));
}

std::size_t coneTriangles(int segments) noexcept
{
    return 2u * static_cast<std::size_t>(clampSegments(segments));
}

std::size_t sphereTriangles(int segments, int rings) noexcept
{
    return 2u * static_cast<std::size_t>(clampSegments(segments)) * static_cast<std::size_t>(clampRings(rings) - 1);
}

void appendBox(std::vector<DrawVertex>& out, const glm::mat4& transform, glm::vec4 tint)
{
    Writer w(out, transform, tint);
    const glm::vec3 p000 { -0.5f, -0.5f, -0.5f }, p100 { 0.5f, -0.5f, -0.5f }, p110 { 0.5f, 0.5f, -0.5f },
        p010 { -0.5f, 0.5f, -0.5f }, p001 { -0.5f, -0.5f, 0.5f }, p101 { 0.5f, -0.5f, 0.5f },
        p111 { 0.5f, 0.5f, 0.5f }, p011 { -0.5f, 0.5f, 0.5f };
    w.quad(p100, p110, p111, p101, { 1, 0, 0 });
    w.quad(p000, p001, p011, p010, { -1, 0, 0 });
    w.quad(p010, p011, p111, p110, { 0, 1, 0 });
    w.quad(p000, p100, p101, p001, { 0, -1, 0 });
    w.quad(p001, p101, p111, p011, { 0, 0, 1 });
    w.quad(p000, p010, p110, p100, { 0, 0, -1 });
}

void appendCylinder(std::vector<DrawVertex>& out, const glm::mat4& transform, int segments, glm::vec4 tint)
{
    const int n = clampSegments(segments);
    Writer w(out, transform, tint);
    const float step = glm::two_pi<float>() / static_cast<float>(n);
    for (int i = 0; i < n; ++i)
    {
        const float a0 = step * static_cast<float>(i), a1 = step * static_cast<float>(i + 1);
        const glm::vec3 n0 = ringPoint(1.0f, a0, 0.0f), n1 = ringPoint(1.0f, a1, 0.0f);
        const glm::vec3 b0 = ringPoint(0.5f, a0, -0.5f), b1 = ringPoint(0.5f, a1, -0.5f);
        const glm::vec3 t0 = ringPoint(0.5f, a0, 0.5f), t1 = ringPoint(0.5f, a1, 0.5f);
        w.triangle(b0, b1, t1, n0, n1, n1);
        w.triangle(b0, t1, t0, n0, n1, n0);
        w.triangle({ 0.0f, 0.5f, 0.0f }, t0, t1, { 0, 1, 0 });
        w.triangle({ 0.0f, -0.5f, 0.0f }, b0, b1, { 0, -1, 0 });
    }
}

void appendCone(std::vector<DrawVertex>& out, const glm::mat4& transform, int segments, glm::vec4 tint)
{
    const int n = clampSegments(segments);
    Writer w(out, transform, tint);
    const float step = glm::two_pi<float>() / static_cast<float>(n);
    // Side normal of a cone with radius 0.5 and height 1: (cos, 0.5, sin), normalised.
    const auto sideNormal = [](float angle) {
        return glm::normalize(glm::vec3(std::cos(angle), 0.5f, std::sin(angle)));
    };
    for (int i = 0; i < n; ++i)
    {
        const float a0 = step * static_cast<float>(i), a1 = step * static_cast<float>(i + 1);
        const glm::vec3 b0 = ringPoint(0.5f, a0, -0.5f), b1 = ringPoint(0.5f, a1, -0.5f);
        w.triangle(b0, b1, { 0.0f, 0.5f, 0.0f }, sideNormal(a0), sideNormal(a1), sideNormal(0.5f * (a0 + a1)));
        w.triangle({ 0.0f, -0.5f, 0.0f }, b0, b1, { 0, -1, 0 });
    }
}

void appendSphere(std::vector<DrawVertex>& out, const glm::mat4& transform, int segments, int rings, glm::vec4 tint)
{
    const int n = clampSegments(segments), r = clampRings(rings);
    Writer w(out, transform, tint);
    const float step = glm::two_pi<float>() / static_cast<float>(n);
    const auto point = [&](int ring, int seg) {
        const float polar = glm::pi<float>() * static_cast<float>(ring) / static_cast<float>(r); // 0 = top
        const float azimuth = step * static_cast<float>(seg);
        return glm::vec3(std::sin(polar) * std::cos(azimuth), std::cos(polar), std::sin(polar) * std::sin(azimuth));
    };
    for (int ring = 0; ring < r; ++ring)
    {
        for (int seg = 0; seg < n; ++seg)
        {
            const glm::vec3 a = point(ring, seg), b = point(ring, seg + 1), c = point(ring + 1, seg),
                            d = point(ring + 1, seg + 1);
            if (ring > 0)
                w.triangle(0.5f * a, 0.5f * c, 0.5f * b, a, c, b);
            if (ring < r - 1)
                w.triangle(0.5f * b, 0.5f * c, 0.5f * d, b, c, d);
        }
    }
}

void appendPrism(std::vector<DrawVertex>& out, const glm::mat4& transform, glm::vec4 tint)
{
    Writer w(out, transform, tint);
    // Same layout as the generator's addPrism: the right angle is at (-0.5, +0.5).
    const glm::vec3 a0 { -0.5f, -0.5f, 0.5f }, b0 { 0.5f, -0.5f, 0.5f }, c0 { -0.5f, -0.5f, -0.5f };
    const glm::vec3 a1 { -0.5f, 0.5f, 0.5f }, b1 { 0.5f, 0.5f, 0.5f }, c1 { -0.5f, 0.5f, -0.5f };
    const float inv = 1.0f / std::sqrt(2.0f);
    w.triangle(a1, b1, c1, { 0, 1, 0 });
    w.triangle(a0, b0, c0, { 0, -1, 0 });
    w.quad(a0, b0, b1, a1, { 0, 0, 1 });
    w.quad(a0, c0, c1, a1, { -1, 0, 0 });
    w.quad(b0, c0, c1, b1, { inv, 0, -inv });
}

HullBuilder::HullBuilder(std::vector<DrawVertex>& out, glm::vec3 sizeM)
    : out_(out), sizeM_(glm::max(sizeM, glm::vec3(1e-4f))),
      toHullMatrix_(glm::scale(glm::mat4(1.0f), 1.0f / sizeM_))
{
}

glm::vec3 HullBuilder::toHull(glm::vec3 metres) const noexcept
{
    return metres / sizeM_;
}

void HullBuilder::box(glm::vec3 min, glm::vec3 max, glm::vec4 tint)
{
    const glm::vec3 lo = glm::min(min, max), hi = glm::max(min, max);
    appendBox(out_, toHullMatrix_ * glm::translate(glm::mat4(1.0f), 0.5f * (lo + hi)) * glm::scale(glm::mat4(1.0f), hi - lo),
              tint);
}

void HullBuilder::cylinder(glm::vec3 base, float height, glm::vec2 radii, int segments, glm::vec4 tint)
{
    appendCylinder(out_,
                   toHullMatrix_ * glm::translate(glm::mat4(1.0f), base + glm::vec3(0.0f, 0.5f * height, 0.0f))
                       * glm::scale(glm::mat4(1.0f), { 2.0f * radii.x, height, 2.0f * radii.y }),
                   segments, tint);
}

void HullBuilder::cone(glm::vec3 base, float height, glm::vec2 radii, int segments, glm::vec4 tint)
{
    appendCone(out_,
               toHullMatrix_ * glm::translate(glm::mat4(1.0f), base + glm::vec3(0.0f, 0.5f * height, 0.0f))
                   * glm::scale(glm::mat4(1.0f), { 2.0f * radii.x, height, 2.0f * radii.y }),
               segments, tint);
}

void HullBuilder::sphere(glm::vec3 centre, glm::vec3 radii, int segments, int rings, glm::vec4 tint)
{
    appendSphere(out_, toHullMatrix_ * glm::translate(glm::mat4(1.0f), centre) * glm::scale(glm::mat4(1.0f), 2.0f * radii),
                 segments, rings, tint);
}

void HullBuilder::strut(glm::vec3 from, glm::vec3 to, float radius, int segments, glm::vec4 tint)
{
    const glm::vec3 axis = to - from;
    const float length = glm::length(axis);
    if (!(length > 1e-6f))
        return;
    const glm::vec3 dir = axis / length;
    // Turn the cylinder axis (+y) onto dir; a flip needs an arbitrary perpendicular axis.
    const glm::vec3 up { 0.0f, 1.0f, 0.0f };
    glm::mat4 turn(1.0f);
    const glm::vec3 about = glm::cross(up, dir);
    if (glm::length(about) > 1e-6f)
        turn = glm::rotate(glm::mat4(1.0f), std::acos(std::clamp(glm::dot(up, dir), -1.0f, 1.0f)), glm::normalize(about));
    else if (dir.y < 0.0f)
        turn = glm::rotate(glm::mat4(1.0f), glm::pi<float>(), { 1.0f, 0.0f, 0.0f });
    appendCylinder(out_,
                   toHullMatrix_ * glm::translate(glm::mat4(1.0f), 0.5f * (from + to)) * turn
                       * glm::scale(glm::mat4(1.0f), { 2.0f * radius, length, 2.0f * radius }),
                   segments, tint);
}

void HullBuilder::prism(glm::vec3 min, glm::vec3 max, bool mirrorX, bool mirrorZ, glm::vec4 tint)
{
    const glm::vec3 lo = glm::min(min, max), hi = glm::max(min, max);
    const glm::vec3 size = hi - lo;
    appendPrism(out_,
                toHullMatrix_ * glm::translate(glm::mat4(1.0f), 0.5f * (lo + hi))
                    * glm::scale(glm::mat4(1.0f), { mirrorX ? -size.x : size.x, size.y, mirrorZ ? -size.z : size.z }),
                tint);
}
} // namespace nowave::viewport::modelkit
