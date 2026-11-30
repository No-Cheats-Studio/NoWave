// Manual furniture changes of a scene document (phase-4 P4-05a): move, remove, add, reset.
// The logic and the limits live here once; the C API (nw_scene_*_furniture) and the plugin
// (RoomEdit) call it. Acoustic stand-ins are not touched (decision P4-Q3): only overrides and
// added pieces of the document change, the generated furniture stays what buildScene makes of it.
//
// Errors are diagnostics of the Result with a stable code:
//   "invalid_argument"  the argument is out of range or unknown (id, item, position, yaw)
//   "limit_reached"     the document already holds the maximum number of overrides or added pieces
// A failed call leaves the document unchanged. Not thread-safe (one document, one writer).
#pragma once

#include <nowave/generator/SceneDocument.h>
#include <nowave/material/Diagnostics.h>

#include <string>
#include <string_view>
#include <variant>

namespace nowave
{
inline constexpr float kMaxFurniturePositionM = 1000.0f; // x and z within +-, y within 0 .. this
inline constexpr float kMaxFurnitureYawDegrees = 360.0f; // -360 .. 360

/**
 * Moves a piece. An added piece changes its transform; a generated piece gets (or changes) an
 * override and is no longer removed (moving a removed piece brings it back). The id is not checked
 * against the generated pieces: an unknown id stays an override that buildScene warns about.
 */
Result<std::monostate> moveFurniture(SceneDocument& document, std::string_view id, const FurnitureTransform& transform);

/** Removes an added piece from the document, or marks a generated piece as removed (override). */
Result<std::monostate> removeFurniture(SceneDocument& document, std::string_view id);

/** Adds a piece of a catalogue item; returns its id "<item>-added-<n>" (smallest free n). */
Result<std::string> addFurniture(SceneDocument& document, std::string_view item, const FurnitureTransform& transform);

/** Clears all overrides and added pieces; the generated furnishing is back as generated. */
void resetFurniture(SceneDocument& document) noexcept;
} // namespace nowave
