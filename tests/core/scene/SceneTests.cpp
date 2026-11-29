// Scene module: the six room presets, keyword matching of imported materials, the invariants of
// the BVH built from a room, and the CPU mirrors of the GPU struct layouts (raytracer.comp).

#include "sim/BVHBuilder.h"
#include "sim/GpuLayout.h"
#include "sim/RaytraceParameters.h"

#include <nowave/scene/MaterialLibrary.h>
#include <nowave/scene/RoomMesh.h>
#include <nowave/scene/RoomPresets.h>
#include <nowave/sim/RaySegment.h>

#include "support/Shoebox.h"

#include <catch2/catch_test_macros.hpp>

#include <bit>
#include <cstddef>
#include <optional>
#include <string>
#include <vector>

using namespace nowave;

namespace
{
RoomMesh makeShoebox()
{
    const test::Shoebox box { 6.0f, 4.0f, 5.0f };
    RoomMesh mesh;
    mesh.name = "Shoebox";
    mesh.materials.push_back(AcousticMaterial {});
    for (const auto& corner : box.vertices())
    {
        Vertex v;
        v.position = { corner[0], corner[1], corner[2] };
        mesh.vertices.push_back(v);
    }
    for (const auto& t : test::Shoebox::triangles())
        mesh.triangles.push_back({ t[0], t[1], t[2], 0 });
    mesh.recomputeBounds();
    mesh.recomputeNormals();
    return mesh;
}

bool contains(const GPUBVHNode& outer, float x, float y, float z) noexcept
{
    return x >= outer.aabbMinX && x <= outer.aabbMaxX &&
           y >= outer.aabbMinY && y <= outer.aabbMaxY &&
           z >= outer.aabbMinZ && z <= outer.aabbMaxZ;
}

bool contains(const GPUBVHNode& outer, const GPUBVHNode& inner) noexcept
{
    return contains(outer, inner.aabbMinX, inner.aabbMinY, inner.aabbMinZ) &&
           contains(outer, inner.aabbMaxX, inner.aabbMaxY, inner.aabbMaxZ);
}

struct BvhCheck
{
    std::size_t triangles = 0;
    std::size_t nodes = 0;
    int unreachedOrSharedNodes = 0;  // nodes not visited exactly once from the root
    int trianglesNotInOneLeaf = 0;   // triangles referenced by zero or several leaves
    int badChildren = 0;             // child index out of range, or leaf with children
    int childOutsideParent = 0;      // child AABB not inside the parent AABB
    int triangleOutsideLeaf = 0;     // triangle vertex outside its leaf AABB
};

BvhCheck checkBvh(const RoomMesh& mesh)
{
    const BVHBuildResult build = BVHBuilder::build(mesh);
    REQUIRE(build.success);

    BvhCheck result;
    result.triangles = build.triangles.size();
    result.nodes = build.nodes.size();
    std::vector<int> visits(build.nodes.size(), 0);
    std::vector<int> leafRefs(build.triangles.size(), 0);

    std::vector<int> stack { 0 };
    while (!stack.empty())
    {
        const int index = stack.back();
        stack.pop_back();
        ++visits[static_cast<std::size_t>(index)];
        const GPUBVHNode& node = build.nodes[static_cast<std::size_t>(index)];
        const int left = std::bit_cast<int32_t>(node.leftChildBits);
        const int right = std::bit_cast<int32_t>(node.rightChildBits);

        if (node.triIndex >= 0)
        {
            if (left != -1 || right != -1 ||
                node.triIndex >= static_cast<int>(build.triangles.size()))
            {
                ++result.badChildren;
                continue;
            }
            ++leafRefs[static_cast<std::size_t>(node.triIndex)];
            const GPUTriangle& t = build.triangles[static_cast<std::size_t>(node.triIndex)];
            if (!contains(node, t.v0x, t.v0y, t.v0z) || !contains(node, t.v1x, t.v1y, t.v1z) ||
                !contains(node, t.v2x, t.v2y, t.v2z))
                ++result.triangleOutsideLeaf;
            continue;
        }

        for (const int child : { left, right })
        {
            if (child <= index || child >= static_cast<int>(build.nodes.size()))
            {
                ++result.badChildren;
                continue;
            }
            if (!contains(node, build.nodes[static_cast<std::size_t>(child)]))
                ++result.childOutsideParent;
            stack.push_back(child);
        }
    }

    for (const int v : visits)
        if (v != 1)
            ++result.unreachedOrSharedNodes;
    for (const int r : leafRefs)
        if (r != 1)
            ++result.trianglesNotInOneLeaf;
    return result;
}

void requireValidBvh(const RoomMesh& mesh)
{
    const BvhCheck check = checkBvh(mesh);
    INFO("room " << mesh.name << ": " << check.triangles << " triangles, " << check.nodes
                 << " nodes");
    REQUIRE(check.triangles > 0);
    CHECK(check.nodes == 2 * check.triangles - 1); // binary tree, one triangle per leaf
    CHECK(check.unreachedOrSharedNodes == 0);
    CHECK(check.trianglesNotInOneLeaf == 0);
    CHECK(check.badChildren == 0);
    CHECK(check.childOutsideParent == 0);
    CHECK(check.triangleOutsideLeaf == 0);
}
} // namespace

TEST_CASE("All six room presets build valid meshes", "[scene]")
{
    const auto& presets = RoomPresets::getAll();
    REQUIRE(presets.size() == 6);

    for (const auto& info : presets)
    {
        INFO("preset " << info.key);
        REQUIRE(RoomPresets::fromKey(info.key) == info.id);
        REQUIRE(std::string(RoomPresets::toKey(info.id)) == info.key);

        const auto mesh = RoomPresets::createMesh(info.id);
        REQUIRE(mesh != nullptr);
        REQUIRE(mesh->isValid());
        REQUIRE_FALSE(mesh->materials.empty());

        int badIndices = 0;
        for (const auto& t : mesh->triangles)
            if (t.i0 >= mesh->vertices.size() || t.i1 >= mesh->vertices.size() ||
                t.i2 >= mesh->vertices.size() || t.materialId >= mesh->materials.size())
                ++badIndices;
        CHECK(badIndices == 0);

        int outsideBounds = 0;
        for (const auto& v : mesh->vertices)
            if (v.position.x < mesh->bounds.min.x || v.position.x > mesh->bounds.max.x ||
                v.position.y < mesh->bounds.min.y || v.position.y > mesh->bounds.max.y ||
                v.position.z < mesh->bounds.min.z || v.position.z > mesh->bounds.max.z)
                ++outsideBounds;
        CHECK(outsideBounds == 0);
        CHECK(mesh->bounds.size().x > 0.0f);
        CHECK(mesh->bounds.size().y > 0.0f);
        CHECK(mesh->bounds.size().z > 0.0f);
    }

    // Keys of older plugin states still resolve.
    CHECK(RoomPresets::fromKey("small_room") == RoomPresetId::Studio);
    CHECK(RoomPresets::fromKey("cathedral") == RoomPresetId::GlassAtrium);
    CHECK_FALSE(RoomPresets::fromKey("no_such_room").has_value());
}

TEST_CASE("matchByName maps imported material names to built-in materials", "[scene]")
{
    const auto library = MaterialLibrary::builtIn();
    REQUIRE(library.size() == 10);

    const auto matched = [](const char* name) -> std::optional<AcousticMaterial>
    {
        AcousticMaterial material;
        if (!MaterialLibrary::matchByName(name, material))
            return std::nullopt;
        return material;
    };

    const auto oak = matched("Oak_Floor.001");
    REQUIRE(oak.has_value());
    CHECK(oak->texture == SurfaceTexture::Wood);
    CHECK(oak->absorptionMid == library[3].absorptionMid);
    CHECK(oak->scattering == library[3].scattering);

    // Case-insensitive; the first matching keyword group wins ("wool" before "wall",
    // "ceilingtile" before "tile").
    CHECK(matched("CONCRETE_wall")->texture == SurfaceTexture::Concrete);
    CHECK(matched("Mineral Wool Wall")->texture == SurfaceTexture::MineralWool);
    CHECK(matched("CeilingTile_A")->texture == SurfaceTexture::CeilingTile);
    CHECK(matched("Bathroom_Tile")->texture == SurfaceTexture::Stone);
    CHECK(matched("Window.002")->texture == SurfaceTexture::Glass);

    // No match: false, material untouched.
    AcousticMaterial untouched;
    untouched.absorptionLow = 0.42f;
    untouched.name = "Custom";
    CHECK_FALSE(MaterialLibrary::matchByName("Mysterious_Surface", untouched));
    CHECK(untouched.absorptionLow == 0.42f);
    CHECK(untouched.name == "Custom");
    CHECK(untouched.texture == SurfaceTexture::Neutral);
}

TEST_CASE("BVH: every triangle in exactly one leaf, every AABB encloses its children",
          "[scene][bvh]")
{
    requireValidBvh(makeShoebox());
    for (const auto& info : RoomPresets::getAll())
        requireValidBvh(*RoomPresets::createMesh(info.id));
}

TEST_CASE("BVH build rejects invalid meshes", "[scene][bvh]")
{
    CHECK_FALSE(BVHBuilder::build(RoomMesh {}).success);

    RoomMesh outOfRange = makeShoebox();
    outOfRange.triangles.push_back({ 0, 1, 99, 0 });
    CHECK_FALSE(BVHBuilder::build(outOfRange).success);
}

TEST_CASE("GPU struct layouts match the std430 structs of raytracer.comp", "[scene][layout]")
{
    STATIC_REQUIRE(sizeof(GPUBVHNode) == 48);
    STATIC_REQUIRE(alignof(GPUBVHNode) == 16);
    STATIC_REQUIRE(offsetof(GPUBVHNode, aabbMinX) == 0);
    STATIC_REQUIRE(offsetof(GPUBVHNode, leftChildBits) == 12);
    STATIC_REQUIRE(offsetof(GPUBVHNode, aabbMaxX) == 16);
    STATIC_REQUIRE(offsetof(GPUBVHNode, rightChildBits) == 28);
    STATIC_REQUIRE(offsetof(GPUBVHNode, triIndex) == 32);
    STATIC_REQUIRE(offsetof(GPUBVHNode, pad) == 36);

    STATIC_REQUIRE(sizeof(GPUTriangle) == 80);
    STATIC_REQUIRE(alignof(GPUTriangle) == 16);
    STATIC_REQUIRE(offsetof(GPUTriangle, v0x) == 0);
    STATIC_REQUIRE(offsetof(GPUTriangle, v1x) == 16);
    STATIC_REQUIRE(offsetof(GPUTriangle, v2x) == 32);
    STATIC_REQUIRE(offsetof(GPUTriangle, nx) == 48);
    STATIC_REQUIRE(offsetof(GPUTriangle, materialIndex) == 64);
    STATIC_REQUIRE(offsetof(GPUTriangle, padding) == 68);

    STATIC_REQUIRE(sizeof(GPUMaterial) == 16);
    STATIC_REQUIRE(offsetof(GPUMaterial, absorptionLow) == 0);
    STATIC_REQUIRE(offsetof(GPUMaterial, absorptionMid) == 4);
    STATIC_REQUIRE(offsetof(GPUMaterial, absorptionHigh) == 8);
    STATIC_REQUIRE(offsetof(GPUMaterial, scattering) == 12);

    STATIC_REQUIRE(sizeof(RayTap) == 32);
    STATIC_REQUIRE(offsetof(RayTap, sampleIndex) == 0);
    STATIC_REQUIRE(offsetof(RayTap, sourceIndex) == 4);
    STATIC_REQUIRE(offsetof(RayTap, receiverIndex) == 8);
    STATIC_REQUIRE(offsetof(RayTap, gainLow) == 16);
    STATIC_REQUIRE(offsetof(RayTap, gainMid) == 20);
    STATIC_REQUIRE(offsetof(RayTap, gainHigh) == 24);

    STATIC_REQUIRE(sizeof(RaySegment) == 48);
    STATIC_REQUIRE(alignof(RaySegment) == 16);
    STATIC_REQUIRE(offsetof(RaySegment, start) == 0);
    STATIC_REQUIRE(offsetof(RaySegment, end) == 16);
    STATIC_REQUIRE(offsetof(RaySegment, energyLow) == 32);
    STATIC_REQUIRE(offsetof(RaySegment, energyHigh) == 40);
    STATIC_REQUIRE(offsetof(RaySegment, reflectionIndex) == 44);

    STATIC_REQUIRE(sizeof(RaytraceParameters) == 192);
    STATIC_REQUIRE(alignof(RaytraceParameters) == 16);
    STATIC_REQUIRE(offsetof(RaytraceParameters, sourcePositions) == 0);
    STATIC_REQUIRE(offsetof(RaytraceParameters, sourceDirections) == 32);
    STATIC_REQUIRE(offsetof(RaytraceParameters, receiverPositions) == 64);
    STATIC_REQUIRE(offsetof(RaytraceParameters, receiverDirections) == 96);
    STATIC_REQUIRE(offsetof(RaytraceParameters, configuration) == 128);
    STATIC_REQUIRE(offsetof(RaytraceParameters, patterns) == 144);
    STATIC_REQUIRE(offsetof(RaytraceParameters, physics) == 160);
    STATIC_REQUIRE(offsetof(RaytraceParameters, limits) == 176);
}
