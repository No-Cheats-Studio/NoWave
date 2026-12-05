// Picking and dragging of furniture in the viewport (phase-4 plan 3.2/3.3, P4-06a implements):
// a ray from Camera::rayThrough() against the oriented boxes of the pieces, and dragging on the
// floor plane, clamped into the room box minus the footprint (plan, assumption 10: y stays).
// The floor plane of a piece is the horizontal plane at its position.y; grabOffset (x, z) is the
// vector from the piece centre to the grab point at the click.
//
// Threads: pure functions. Errors: none; a ray parallel to the floor keeps the transform.
#pragma once

#include "viewport/ViewportTypes.h"

#include <nowave/generator/SceneBuilder.h>
#include <nowave/generator/SceneDocument.h>
#include <nowave/scene/RoomMesh.h>

#include <glm/vec2.hpp>

#include <cstddef>
#include <optional>
#include <span>

namespace nowave::viewport
{
/** Index of the nearest piece the ray hits (oriented box of footprint and height), if any. */
std::optional<std::size_t> pickFurniture(const Ray& ray, std::span<const FurnitureInstance> furniture);

/** New transform of `piece` dragged to where the ray meets its floor plane, minus grabOffset. */
FurnitureTransform dragOnFloor(const Ray& ray, const FurnitureInstance& piece, glm::vec2 grabOffset,
                               const BoundingBox& room);

/**
 * `transform` for `piece` with its position (x, z) moved just far enough that the footprint, turned
 * by transform.yawDegrees, lies in the room box (centred on an axis where it does not fit); y and
 * yaw stay. dragOnFloor uses it, and the R key turns a piece through it (review R5-N5), so a turned
 * piece at a wall does not reach through it. A non-finite yaw keeps the transform.
 */
FurnitureTransform clampIntoRoom(const FurnitureInstance& piece, FurnitureTransform transform,
                                 const BoundingBox& room);
} // namespace nowave::viewport
