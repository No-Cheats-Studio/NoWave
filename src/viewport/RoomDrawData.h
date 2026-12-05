// Room mesh -> triangles for the viewport (phase-4 plan 3.2; P4-04 implements): the room without
// the triangle ranges of the furniture in `hidden` (their models are drawn instead), with layer,
// tile size and tint per vertex from the TextureAssignment.
// Stub since P4-01: returns an empty batch.
//
// Threads: pure function of its arguments (the assignment is modified); call it on one thread at
// a time per assignment. Errors: none; triangles with invalid indices are skipped (P4-04).
#pragma once

#include "viewport/TextureAssignment.h"
#include "viewport/ViewportTypes.h"

#include <nowave/generator/SceneBuilder.h>
#include <nowave/scene/RoomMesh.h>

#include <span>

namespace nowave::viewport
{
DrawBatch buildRoomDrawData(const RoomMesh& mesh, std::span<const FurnitureInstance> hidden,
                            TextureAssignment& textures);
} // namespace nowave::viewport
