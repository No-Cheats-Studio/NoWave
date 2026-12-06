// Picking and dragging of furniture in the viewport (phase-4 plan 3.2/3.3, P4-06a implements):
// a ray from Camera::rayThrough() against the oriented boxes of the pieces, and dragging on the
// floor plane, clamped into the room box minus the footprint (plan, assumption 10: y stays).
// The floor plane of a piece is the horizontal plane at its position.y; grabOffset (x, z) is the
// vector from the piece centre to the grab point at the click.
//
// Sources and receivers (P5-12): the models are small in the overview of a large room, so the
// viewport enlarges each one about its acoustic point to at least kMinEmitterScreenPx on the screen
// (furniture never). EmitterHull is the box the draw and pickEmitter() share: pickEmitter() tests
// the same enlarged box that emitterEnlargement() draws. The viewport has no emitter picking in 1.0
// (only furniture is picked); the function is the seam for it.
//
// Threads: pure functions. Errors: none; a ray parallel to the floor keeps the transform.
#pragma once

#include "viewport/ViewportTypes.h"

#include <nowave/generator/SceneBuilder.h>
#include <nowave/generator/SceneDocument.h>
#include <nowave/scene/RoomMesh.h>

#include <glm/mat4x4.hpp>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>

#include <cstddef>
#include <optional>
#include <span>
#include <vector>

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

/** Smallest height on the screen of a source or receiver model, in pixels (P5-12; logical, not device). */
inline constexpr float kMinEmitterScreenPx = 18.0f;
/** Largest enlargement (a degenerate view must not blow a model up without limit). */
inline constexpr float kMaxEmitterScale = 20.0f;

/** One source or receiver model of the emitter batch: its vertices, acoustic point and world box. */
struct EmitterHull
{
    std::size_t first = 0; // index of its first vertex in the batch of emitterDrawData()
    std::size_t count = 0; // number of its vertices
    glm::vec3 anchor { 0.0f }; // acoustic point (the pose of the emitter)
    glm::vec3 min { 0.0f };    // world box of the model at its normal size
    glm::vec3 max { 0.0f };
};

/**
 * The hulls of an emitter batch: `placements` is emitterPlacements(setup, floorY) (same order as the
 * models in `models` = emitterDrawData(setup, floorY, ...).vertices, every model contributes as many
 * vertices as its catalogue shape). Empty if a placement has no model or the counts do not add up to
 * models.size().
 */
std::vector<EmitterHull> emitterHulls(std::span<const DrawVertex> models, std::span<const Placement> placements);

/**
 * Enlargement (>= 1, at most kMaxEmitterScale) that makes the largest edge of the hull at least
 * `minPx` high on a screen `viewportHeightPx` tall with the vertical field of view `fovDeg`, seen
 * from `eye` (the distance to the centre of the box). 1 when it is large enough, for a
 * non-finite or empty input and when the eye is inside the box.
 */
float emitterScale(const EmitterHull& hull, glm::vec3 eye, float fovDeg, float viewportHeightPx,
                   float minPx = kMinEmitterScreenPx) noexcept;

/** Model matrix of the enlargement: scale about the acoustic point. */
glm::mat4 emitterEnlargement(const EmitterHull& hull, float scale) noexcept;

/**
 * Index of the nearest hull the ray hits, each enlarged by emitterScale() for this view (the box
 * that emitterEnlargement() draws).
 */
std::optional<std::size_t> pickEmitter(const Ray& ray, std::span<const EmitterHull> hulls, const CameraPose& view,
                                       float viewportHeightPx, float minPx = kMinEmitterScreenPx);
} // namespace nowave::viewport
