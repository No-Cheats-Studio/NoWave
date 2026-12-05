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
//
// roomFacing (P4-07): which way the front faces (counter-clockwise winding, as OpenGL counts it)
// of a room look, so the viewport can hide the walls between an outside camera and the room
// (doll's house view) with face culling, whatever the winding convention of an imported file.
#pragma once

#include "viewport/TextureAssignment.h"
#include "viewport/ViewportTypes.h"

#include <nowave/generator/SceneBuilder.h>
#include <nowave/scene/RoomMesh.h>

#include <cstddef>
#include <span>
#include <vector>

namespace nowave::viewport
{
DrawBatch buildRoomDrawData(const RoomMesh& mesh, std::span<const FurnitureInstance> hidden,
                            TextureAssignment& textures);

enum class RoomFacing
{
    Inward,  // front faces look into the room (the generator's rooms: normals and winding inward)
    Outward, // front faces look out of it (e.g. a box modelled from outside)
    Unknown  // no clear majority (a single wall, open or inconsistent geometry): do not cull
};

/**
 * Area-weighted vote of all valid triangles: does the counter-clockwise face normal point towards
 * the centre of the bounds (inward) or away from it? The vote is the sum of
 * dot(cross(b - a, c - a), centre - centroid) over the sum of its absolute values; at least
 * +0.25 is Inward, at most -0.25 Outward, between Unknown. Invalid meshes and triangles with an
 * index outside the mesh do not vote (an invalid mesh is Unknown).
 */
RoomFacing roomFacing(const RoomMesh& mesh);

/** End point of a wireframe line segment (two consecutive vertices form one segment). */
struct WireVertex
{
    glm::vec3 position { 0.0f };
    glm::vec3 faceNormal { 0.0f, 1.0f, 0.0f }; // unit counter-clockwise normal of the triangle the edge belongs to
};

/**
 * Wireframe of a room (P4-09, P4-07-E3): the polygon edges of `triangles` (3 vertices per
 * triangle, as DrawBatch::vertices) without the inner edges of coplanar neighbours, i.e. the
 * diagonals the triangulation of a wall adds. An edge is dropped when exactly two triangles share
 * it (end points equal on a 0.1 mm grid) and they lie in one plane (normals within 0.5 degrees, same
 * side) with the same look (layer, tile size, tint). Kept: boundary and non-manifold edges, edges
 * between triangles of different planes (each owner emits it, so the viewport can cull it with its
 * face) and the shared edge of coplanar triangles of different look (emitted once).
 * Degenerate triangles give no edge. Above kMaxWireframeFilterTriangles triangles the matching is
 * skipped (memory) and every edge of every triangle is returned.
 */
inline constexpr std::size_t kMaxWireframeFilterTriangles = 200'000;
std::vector<WireVertex> buildRoomWireframe(std::span<const DrawVertex> triangles);
} // namespace nowave::viewport
