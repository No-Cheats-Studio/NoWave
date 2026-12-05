// Internal building kit of nowave_viewport for the procedural low-poly models (phase-4 plan 3.1,
// P4-Q2: cuboid, cylinder, cone, sphere, prism; P4-06a implements, P4-06b designs the shapes with
// the HullBuilder at the end).
// Only ModelCatalog uses it; it is not part of the interface of the module.
//
// All shapes are built in a unit frame and then transformed by `transform` (a negative scale
// mirrors the shape; the winding is corrected, so triangles always face outwards):
//   box, cylinder, cone, sphere, prism: they fit into -0.5..0.5 on every axis.
// Every triangle has its own three vertices (no index buffer, like DrawBatch) with unit normals
// (transformed with the inverse transpose, so non-uniform scales stay correct), the flat colour
// `tint` (layer -1) and tileSizeM 1. A "part" of a model is one append call with its own tint:
// that is the part material (a part with another tint is another material).
//
// Threads: pure functions that append to the caller's vector. Errors: none; the segment and ring
// counts are clamped into their documented range.
#pragma once

#include "viewport/ViewportTypes.h"

#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

#include <cstddef>
#include <vector>

namespace nowave::viewport::modelkit
{
inline constexpr int kMinSegments = 3;
inline constexpr int kMaxSegments = 64;
inline constexpr int kMinRings = 2;
inline constexpr int kMaxRings = 32;

/** Triangle counts of the shapes (for the triangle budget of a model), with the same clamping. */
inline constexpr std::size_t kBoxTriangles = 12;
inline constexpr std::size_t kPrismTriangles = 8;
std::size_t cylinderTriangles(int segments) noexcept; // 2 per segment side, 1 + 1 per segment caps
std::size_t coneTriangles(int segments) noexcept;     // 1 per segment side, 1 per segment base
std::size_t sphereTriangles(int segments, int rings) noexcept;

/** The unit cube (-0.5..0.5 on every axis), flat normals. 12 triangles. */
void appendBox(std::vector<DrawVertex>& out, const glm::mat4& transform, glm::vec4 tint);

/** Cylinder around y: radius 0.5, y -0.5..0.5, smooth side normals, flat caps. */
void appendCylinder(std::vector<DrawVertex>& out, const glm::mat4& transform, int segments, glm::vec4 tint);

/** Cone around y: base radius 0.5 at y = -0.5, apex at y = 0.5, smooth side normals, flat base. */
void appendCone(std::vector<DrawVertex>& out, const glm::mat4& transform, int segments, glm::vec4 tint);

/** Sphere of radius 0.5 with `rings` latitude bands (poles on y), smooth normals. */
void appendSphere(std::vector<DrawVertex>& out, const glm::mat4& transform, int segments, int rings,
                  glm::vec4 tint);

/**
 * Right-angled triangular prism like the furniture generator's: x and z -0.5..0.5, y -0.5..0.5,
 * the right angle at (x = -0.5, z = +0.5), the hypotenuse faces +x / -z. Flat normals.
 */
void appendPrism(std::vector<DrawVertex>& out, const glm::mat4& transform, glm::vec4 tint);

/**
 * Builds one model in metres and writes it into the normalised hull of ModelCatalog.h (x and z
 * -0.5..0.5, y 0..1). `sizeM` is the size of the hull in metres (width x, height y, depth z). The
 * coordinates of every call are metres in the frame of the hull: origin on the floor in the middle,
 * x -w/2..w/2, y 0..h, z -d/2..d/2, front = -z. So a shape is designed in real sizes and still
 * stretches with its hull. Every call appends one part with its own `tint`. The segment and ring
 * counts are clamped like the shapes above.
 */
class HullBuilder
{
public:
    HullBuilder(std::vector<DrawVertex>& out, glm::vec3 sizeM);

    /** Axis-aligned box between two corners. */
    void box(glm::vec3 min, glm::vec3 max, glm::vec4 tint);
    /** Upright cylinder: `base` is the middle of the lower disc, radii along x and z. */
    void cylinder(glm::vec3 base, float height, glm::vec2 radii, int segments, glm::vec4 tint);
    /** Upright cone: `base` is the middle of the base disc, the apex is `height` above it. */
    void cone(glm::vec3 base, float height, glm::vec2 radii, int segments, glm::vec4 tint);
    /** Ellipsoid around `centre` with the radii along x, y and z. */
    void sphere(glm::vec3 centre, glm::vec3 radii, int segments, int rings, glm::vec4 tint);
    /** Cylinder from one point to another (any direction), flat caps. */
    void strut(glm::vec3 from, glm::vec3 to, float radius, int segments, glm::vec4 tint);
    /** Right-angled prism in the box between `min` and `max` (the prism of appendPrism(), optionally mirrored). */
    void prism(glm::vec3 min, glm::vec3 max, bool mirrorX, bool mirrorZ, glm::vec4 tint);

    /** A point in metres -> the hull frame. */
    glm::vec3 toHull(glm::vec3 metres) const noexcept;

private:
    std::vector<DrawVertex>& out_;
    glm::vec3 sizeM_;
    glm::mat4 toHullMatrix_;
};
} // namespace nowave::viewport::modelkit
