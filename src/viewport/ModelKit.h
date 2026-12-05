// Internal building kit of nowave_viewport for the procedural low-poly models (phase-4 plan 3.1,
// P4-Q2: cuboid, cylinder, cone, sphere, prism; P4-06a implements, P4-06b designs the shapes).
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
} // namespace nowave::viewport::modelkit
