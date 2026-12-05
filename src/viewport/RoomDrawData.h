// Room mesh -> triangles for the viewport (phase-4 plan 3.2, P4-04): the room without the triangle
// ranges of the furniture in `hidden` (their models are drawn instead, P4-07), three vertices per
// triangle (no index buffer) with the mesh's vertex positions and normals and the layer, tile size
// and tint of the triangle's material from the TextureAssignment. DrawBatch::layers is
// textures.layers() afterwards (the layers of this room in first-use order).
//
// Threads: pure function of its arguments (the assignment is modified); call it on one thread at
// a time per assignment. Errors: none. Triangles with a vertex index outside the mesh are skipped;
// a material index outside the mesh draws the default material (AcousticMaterial{}); ranges of
// `hidden` outside the mesh are clipped. An invalid mesh gives an empty batch.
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
