// Tests of src/viewport/ModelCatalog.h (phase-4 plan 3.2, P4-06a): every catalogue item and every
// emitter type has a model, all vertices lie in the hull of the stand-in (P4-Q3), normals are unit,
// the triangle budgets hold, and furniturePlacements() fits the hull to the real stand-in geometry.

#include "viewport/ModelCatalog.h"

#include <nowave/generator/FurnitureCatalog.h>
#include <nowave/generator/RoomPresets.h>
#include <nowave/generator/SceneBuilder.h>

#include <catch2/catch_test_macros.hpp>

#include <glm/geometric.hpp>
#include <glm/mat4x4.hpp>
#include <glm/trigonometric.hpp>

#include <cmath>
#include <set>
#include <string>
#include <vector>

namespace
{
using namespace nowave;
using namespace nowave::viewport;

constexpr float kHullTolM = 0.001f;
constexpr std::size_t kFurnitureBudget = 600;
constexpr std::size_t kEmitterBudget = 1500;

FurnitureInstance instance(const std::string& item, glm::vec3 position, float yaw, glm::vec2 half, float height)
{
    FurnitureInstance f;
    f.id = item + "-1";
    f.item = item;
    f.transform.position = position;
    f.transform.yawDegrees = yaw;
    f.footprintHalfSize = half;
    f.height = height;
    return f;
}

void checkMesh(const ModelMesh& mesh, std::size_t budget)
{
    CHECK_FALSE(mesh.vertices.empty());
    CHECK(mesh.vertices.size() % 3 == 0);
    CHECK(mesh.vertices.size() / 3 <= budget);
    for (const DrawVertex& v : mesh.vertices)
        CHECK(std::abs(glm::length(v.normal) - 1.0f) < 1e-5f);
}

/** Vertex of the model in the frame of the hull (x, z -0.5..0.5, y 0..1) through `placement`. */
glm::vec3 inHullFrame(const glm::mat4& placement, glm::vec3 world)
{
    return glm::vec3(glm::inverse(placement) * glm::vec4(world, 1.0f));
}
} // namespace

TEST_CASE("Every catalogue item has a furniture model within the triangle budget", "[viewport][models]")
{
    const auto keys = furnitureItemKeys();
    REQUIRE(keys.size() == 23);
    std::set<std::string> seen;
    for (const std::string_view key : keys)
    {
        DYNAMIC_SECTION(std::string(key))
        {
            const ModelMesh* mesh = furnitureModel(key);
            REQUIRE(mesh != nullptr);
            checkMesh(*mesh, kFurnitureBudget);
            CHECK(modelForKey(key) == mesh);
            seen.insert(std::string(key));
        }
    }
    CHECK(furnitureModel("no-such-item") == nullptr);
    CHECK(furnitureModel("") == nullptr);
    CHECK(modelForKey("no-such-item") == nullptr);
}

TEST_CASE("Every emitter type has a model with its own key, a valid anchor and footprint", "[viewport][models]")
{
    std::set<std::string> keys;
    for (const EmitterModel m : { EmitterModel::Person, EmitterModel::SpeakerBox, EmitterModel::PaTopOnStand,
                                  EmitterModel::MicOnStand, EmitterModel::DummyHead, EmitterModel::MicPair })
    {
        const ModelMesh& mesh = emitterModel(m);
        checkMesh(mesh, kEmitterBudget);
        CHECK(mesh.anchor.y > 0.0f);
        CHECK(mesh.anchor.y <= 1.0f);
        CHECK(std::abs(mesh.anchor.x) <= 0.5f);
        CHECK(std::abs(mesh.anchor.z) <= 0.5f);
        CHECK(mesh.footprintM.x > 0.0f);
        CHECK(mesh.footprintM.y > 0.0f);
        const std::string key(emitterModelKey(m));
        CHECK(modelForKey(key) == &mesh);
        CHECK(furnitureModel(key) == nullptr); // never an item key
        keys.insert(key);
        for (const DrawVertex& v : mesh.vertices) // normalised hull
        {
            CHECK(std::abs(v.position.x) <= 0.5f + 1e-5f);
            CHECK(std::abs(v.position.z) <= 0.5f + 1e-5f);
            CHECK(v.position.y >= -1e-5f);
            CHECK(v.position.y <= 1.0f + 1e-5f);
        }
    }
    CHECK(keys.size() == 6);
}

TEST_CASE("Furniture models lie in the hull of the stand-in for every item, yaw and height",
          "[viewport][models]")
{
    std::vector<FurnitureInstance> pieces;
    float yaw = -170.0f;
    for (const std::string_view key : furnitureItemKeys())
    {
        pieces.push_back(instance(std::string(key), { 2.0f, 0.2f, -1.5f }, yaw, { 0.9f, 0.4f }, 1.3f));
        yaw += 37.0f;
    }
    const std::vector<Placement> placements = furniturePlacements(pieces);
    REQUIRE(placements.size() == pieces.size());
    for (std::size_t i = 0; i < pieces.size(); ++i)
    {
        const FurnitureInstance& piece = pieces[i];
        const ModelMesh* mesh = furnitureModel(piece.item);
        REQUIRE(mesh != nullptr);
        CHECK(placements[i].model == piece.item);
        CHECK(placements[i].colourGroup == -1);
        // Hull of the stand-in in the piece frame: footprint box rotated by yaw, y from position.y.
        const float c = std::cos(glm::radians(piece.transform.yawDegrees));
        const float s = std::sin(glm::radians(piece.transform.yawDegrees));
        float maxX = 0, maxY = 0, maxZ = 0, minY = 1e9f;
        for (const DrawVertex& v : mesh->vertices)
        {
            const glm::vec3 w = glm::vec3(placements[i].transform * glm::vec4(v.position, 1.0f));
            const glm::vec3 d = w - piece.transform.position;
            const float lx = d.x * c - d.z * s, lz = d.x * s + d.z * c; // back into the unrotated frame
            maxX = std::max(maxX, std::abs(lx));
            maxZ = std::max(maxZ, std::abs(lz));
            maxY = std::max(maxY, d.y);
            minY = std::min(minY, d.y);
        }
        CHECK(maxX <= piece.footprintHalfSize.x + kHullTolM);
        CHECK(maxZ <= piece.footprintHalfSize.y + kHullTolM);
        CHECK(maxY <= piece.height + kHullTolM);
        CHECK(minY >= -kHullTolM);
        // The placeholder fills the hull (a model may be smaller, but not the box placeholder).
        CHECK(maxX >= piece.footprintHalfSize.x - kHullTolM);
        CHECK(maxY >= piece.height - kHullTolM);
    }
}

TEST_CASE("The hull of a placement contains the real stand-in geometry of every preset piece",
          "[viewport][models]")
{
    std::size_t checkedPieces = 0;
    std::set<std::string> items;
    for (const auto& info : RoomPresets::getAll())
    {
        const Result<SceneDocument> doc = RoomPresets::sceneDocument(info.id);
        REQUIRE(doc.ok());
        const Result<BuiltScene> built = buildScene(*doc.value);
        REQUIRE(built.ok());
        const BuiltScene& scene = *built.value;
        const std::vector<Placement> placements = furniturePlacements(scene.furniture);
        REQUIRE(placements.size() == scene.furniture.size());
        for (std::size_t i = 0; i < scene.furniture.size(); ++i)
        {
            const FurnitureInstance& piece = scene.furniture[i];
            REQUIRE(piece.triangleCount > 0);
            float maxX = 0, maxZ = 0, maxY = 0;
            for (uint32_t t = piece.firstTriangle; t < piece.firstTriangle + piece.triangleCount; ++t)
            {
                const Triangle& tri = scene.mesh->triangles[t];
                for (const uint32_t index : { tri.i0, tri.i1, tri.i2 })
                {
                    const glm::vec3 local = inHullFrame(placements[i].transform, scene.mesh->vertices[index].position);
                    maxX = std::max(maxX, std::abs(local.x));
                    maxZ = std::max(maxZ, std::abs(local.z));
                    maxY = std::max(maxY, local.y);
                    CHECK(std::abs(local.x) <= 0.5f + 1e-3f);
                    CHECK(std::abs(local.z) <= 0.5f + 1e-3f);
                    CHECK(local.y >= -1e-3f);
                    CHECK(local.y <= 1.0f + 1e-3f);
                }
            }
            // The stand-in touches the hull on every side (the hull is its bounding box), so the
            // placement does not just shrink the model into a corner.
            CHECK(maxX >= 0.5f - 1e-3f);
            CHECK(maxZ >= 0.5f - 1e-3f);
            CHECK(maxY >= 1.0f - 1e-3f);
            ++checkedPieces;
            items.insert(piece.item);
        }
    }
    CHECK(checkedPieces > 20);
    CHECK(items.size() >= 8);
}

TEST_CASE("furniturePlacements skips pieces without a model or without a hull and keeps the order",
          "[viewport][models]")
{
    const std::vector<FurnitureInstance> pieces {
        instance("sofa", { 0, 0, 0 }, 0, { 1, 0.5f }, 0.8f),
        instance("no-such-item", { 0, 0, 0 }, 0, { 1, 1 }, 1),
        instance("desk", { 0, 0, 0 }, 0, { 1, 1 }, 0.0f),   // no height
        instance("chair", { 0, 0, 0 }, 0, { 0, 1 }, 1.0f),  // no footprint
        instance("bed", { 1, 0, 1 }, 90, { 1, 1 }, 0.5f),
    };
    const std::vector<Placement> p = furniturePlacements(pieces);
    REQUIRE(p.size() == 2);
    CHECK(p[0].model == "sofa");
    CHECK(p[1].model == "bed");
    CHECK(furniturePlacements({}).empty());
}
