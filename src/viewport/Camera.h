// The viewport camera as a module (phase-4 plan 3.2, P4-01): pose -> matrices, pick rays and the
// fixed screenshot cameras. The plugin viewport (src/ui/Viewport3DComponent) draws with
// viewProjection(); picking (P4-06a/P4-07) shoots rayThrough() with the same pose, so the matrix
// and the ray can never disagree. Frozen after P4-01.
//
// Threads: pure functions, no state; safe from any thread. Errors: none. Out-of-range input is
// clamped (documented per function); the result of non-finite input is unspecified.
#pragma once

#include "viewport/ViewportTypes.h"

#include <nowave/scene/RoomMesh.h>

#include <glm/mat4x4.hpp>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>

namespace nowave::viewport
{
inline constexpr float kNearPlaneM = 0.05f;
inline constexpr float kFarPlaneM = 200.0f;
inline constexpr float kDefaultFovDeg = 65.0f;
/** |pitch| is clamped to this before use: at 90 degrees the view direction equals "up". */
inline constexpr float kMaxPitchDeg = 89.9f;

/** Unit view direction of a pose (pitch clamped to kMaxPitchDeg). */
glm::vec3 forwardOf(const CameraPose& pose) noexcept;

/**
 * Projection * view of the pose for a viewport of the given aspect (width / height): perspective
 * with pose.fovDeg (clamped to 1..170) vertically, kNearPlaneM..kFarPlaneM, OpenGL clip space
 * (z -1..1). An aspect that is not > 0 counts as 1. Equal to the former inline calculation of the
 * viewport for fovDeg 65 and |pitch| <= kMaxPitchDeg.
 */
glm::mat4 viewProjection(const CameraPose& pose, float aspect) noexcept;

/**
 * The ray from the camera position through the point `ndc` of the image (normalised device
 * coordinates: x right, y up, -1..1 at the image edges; values outside give rays outside the
 * image). Consistent with viewProjection(): every point on the ray projects back to `ndc`.
 */
Ray rayThrough(const CameraPose& pose, float aspect, glm::vec2 ndc) noexcept;

/** A pose at `eye` that looks at `target` (looks along -z if both coincide). */
CameraPose lookAtPose(glm::vec3 eye, glm::vec3 target, float fovDeg = kDefaultFovDeg) noexcept;

/**
 * Fixed overview camera (screenshots, phase-4 plan 3.6): looks at the centre of the bounds from
 * the direction of the corner (max.x, min.y + 1.2 * height, max.z), far enough away that the
 * bounding sphere of the room fits into the vertical field of view (so the whole room is in the
 * image for every aspect >= 1), at least at that corner point and at least 1 m from the centre.
 */
CameraPose overviewCamera(const BoundingBox& bounds) noexcept;

/**
 * Fixed listener camera: 0.6 m behind and 0.25 m above the receiver (behind = away from the room
 * centre, horizontally), clamped 0.1 m inside the bounds, looking at the centre of the bounds.
 * A receiver within 0.1 m (horizontally) of the centre looks along -z.
 */
CameraPose listenerCamera(const BoundingBox& bounds, glm::vec3 receiverPosition) noexcept;
} // namespace nowave::viewport
