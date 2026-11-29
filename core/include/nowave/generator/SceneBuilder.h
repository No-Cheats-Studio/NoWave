// Builds the room mesh of a scene document: floor plan, surface grid, material distribution, room
// shell, furnishing and manual changes (phase-2 plan 3.6, 3.7, 3.12).
// Frozen interface (phase-2 plan 3.2): changes only after agreement.
#pragma once

#include <nowave/generator/SceneDocument.h>
#include <nowave/material/Diagnostics.h>
#include <nowave/material/MaterialLibrary.h>
#include <nowave/scene/RoomMesh.h>

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include <glm/vec2.hpp>

namespace nowave
{
/** A piece of furniture in the built mesh. */
struct FurnitureInstance
{
    std::string id;   // "<item>-<n>" in placement order, or the id of an added piece
    std::string item; // catalogue key
    FurnitureTransform transform;
    glm::vec2 footprintHalfSize { 0.0f, 0.0f }; // half extents of the footprint before yaw (x, z)
    float height = 0.0f;
    uint32_t firstTriangle = 0; // range of its triangles in BuiltScene::mesh->triangles
    uint32_t triangleCount = 0;
    bool manual = false;        // 1 = added by an override (moved generated pieces keep 0)
};

/** Target and achieved area share of one material on one surface. */
struct SurfaceShareReport
{
    SurfaceMask surface { Wall };
    std::string materialId;
    float targetPercent = 0.0f;
    float achievedPercent = 0.0f;
};

struct BuiltScene
{
    /** Room mesh; materials deduplicated in order of first use, scattering per decision E1. */
    std::shared_ptr<RoomMesh> mesh;
    std::vector<FurnitureInstance> furniture;
    std::vector<SurfaceShareReport> shares;
    std::vector<Diagnostic> warnings;
};

/**
 * Builds a scene. Material ids resolve to scene.materials first, then to `library` (built-in ids
 * cannot be redefined, E6). Deterministic: the same document and library give a bit-identical mesh
 * on the same platform. Fails (no mesh) for invalid parameters, unknown material ids, share sums
 * above 100 % or more than kMaxSceneTriangles triangles. Thread-safe for distinct outputs.
 */
Result<BuiltScene> buildScene(const SceneDocument& scene,
                              const MaterialLibrary& library = MaterialLibrary::builtIn());
} // namespace nowave
