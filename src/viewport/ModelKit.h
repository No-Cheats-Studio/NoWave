// Internal building kit of nowave_viewport for the procedural low-poly models (phase-4 plan 3.1,
// P4-Q2: cuboid, cylinder, cone, sphere, prism; P4-06a implements, P4-06b designs the shapes).
// Only ModelCatalog uses it; it is not part of the interface of the module.
// Stub since P4-01: appends nothing.
//
// Threads: pure functions that append to the caller's vector. Errors: none.
#pragma once

#include "viewport/ViewportTypes.h"

#include <glm/mat4x4.hpp>
#include <glm/vec4.hpp>

#include <vector>

namespace nowave::viewport::modelkit
{
/** Appends the unit cube (-0.5..0.5 on every axis) transformed by `transform`, flat `tint`. */
void appendBox(std::vector<DrawVertex>& out, const glm::mat4& transform, glm::vec4 tint);
} // namespace nowave::viewport::modelkit
