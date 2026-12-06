// Tests of src/viewport/ModelCatalog.h (phase-4 plan 3.2, P4-06a/b): every catalogue item and every
// emitter type has a model, all vertices lie in the hull of the stand-in (P4-Q3), normals are unit,
// the triangle budgets hold, furniturePlacements() fits the hull to the real stand-in geometry, and
// since P4-06b every model is a real shape (parts and colours, outward winding, touching its hull,
// designed for the size of the catalogue item).

#include "viewport/ModelCatalog.h"

#include <nowave/generator/FurnitureCatalog.h>
#include <nowave/generator/RoomPresets.h>
#include <nowave/generator/SceneBuilder.h>
#include <nowave/generator/SceneEdit.h>

#include <catch2/catch_test_macros.hpp>

#include <glm/geometric.hpp>
#include <glm/mat4x4.hpp>
#include <glm/trigonometric.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <tuple>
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

struct Bounds
{
    glm::vec3 min { std::numeric_limits<float>::max() };
    glm::vec3 max { std::numeric_limits<float>::lowest() };
};

Bounds boundsOf(const ModelMesh& mesh)
{
    Bounds b;
    for (const DrawVertex& v : mesh.vertices)
    {
        b.min = glm::min(b.min, v.position);
        b.max = glm::max(b.max, v.position);
    }
    return b;
}

/** Every triangle has an area and its normals agree with its winding (the face is outward). */
void checkSolidTriangles(const ModelMesh& mesh)
{
    REQUIRE(mesh.vertices.size() % 3 == 0);
    std::size_t degenerate = 0, inward = 0;
    for (std::size_t i = 0; i < mesh.vertices.size(); i += 3)
    {
        const glm::vec3 geometric = glm::cross(mesh.vertices[i + 1].position - mesh.vertices[i].position,
                                               mesh.vertices[i + 2].position - mesh.vertices[i].position);
        if (glm::length(geometric) < 1e-9f)
        {
            ++degenerate;
            continue;
        }
        for (std::size_t k = 0; k < 3; ++k)
            if (glm::dot(mesh.vertices[i + k].normal, geometric) <= 0.0f)
                ++inward;
    }
    CHECK(degenerate == 0);
    CHECK(inward == 0);
}

std::size_t distinctTints(const ModelMesh& mesh)
{
    std::set<std::tuple<float, float, float, float>> tints;
    for (const DrawVertex& v : mesh.vertices)
        tints.insert({ v.tint.r, v.tint.g, v.tint.b, v.tint.a });
    return tints.size();
}

bool isGroupTint(const glm::vec4& t)
{
    return t == glm::vec4(1.0f);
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
        // A shape touches its hull (per model in "Every furniture model is a real shape" below).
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

TEST_CASE("Every furniture model is a real shape: parts, colours, outward faces, touching its hull",
          "[viewport][models]")
{
    constexpr float kTouch = 1e-3f; // in hull units
    for (const std::string_view key : furnitureItemKeys())
    {
        DYNAMIC_SECTION(std::string(key))
        {
            const ModelMesh* mesh = furnitureModel(key);
            REQUIRE(mesh != nullptr);
            // More than the 12 triangles of the placeholder box, and at least two part colours.
            CHECK(mesh->vertices.size() / 3 >= 36);
            CHECK(distinctTints(*mesh) >= 2);
            for (const DrawVertex& v : mesh->vertices)
            {
                CHECK_FALSE(isGroupTint(v.tint)); // white is the group colour of the emitters only
                CHECK(v.tint.a == 1.0f);
                CHECK(v.layer < 0.0f); // flat part colours; the texture seam is for the room
            }
            checkSolidTriangles(*mesh);
            // The shape fills its hull on every side, and a floor piece stands on y = 0.
            const Bounds b = boundsOf(*mesh);
            CHECK(b.min.x <= -0.5f + kTouch);
            CHECK(b.max.x >= 0.5f - kTouch);
            CHECK(b.min.z <= -0.5f + kTouch);
            CHECK(b.max.z >= 0.5f - kTouch);
            CHECK(b.min.y <= kTouch);
            CHECK(b.max.y >= 1.0f - kTouch);
            CHECK(b.min.y >= -kTouch);
            CHECK(b.max.y <= 1.0f + kTouch);
        }
    }
}

TEST_CASE("Furniture models are designed for the size of their catalogue item", "[viewport][models]")
{
    // Add every item to a room, build it and compare the hull of the stand-in with the size the
    // shape was designed for: a drift of the catalogue sizes would stretch the shape.
    const auto presets = RoomPresets::getAll();
    REQUIRE_FALSE(presets.empty());
    Result<SceneDocument> doc = RoomPresets::sceneDocument(presets.front().id);
    REQUIRE(doc.ok());
    std::map<std::string, std::string> idOfItem;
    for (const std::string_view key : furnitureItemKeys())
    {
        FurnitureTransform at;
        at.position = { 0.0f, 0.0f, 0.0f };
        const Result<std::string> id = addFurniture(*doc.value, key, at);
        REQUIRE(id.ok());
        idOfItem[std::string(key)] = *id.value;
    }
    const Result<BuiltScene> built = buildScene(*doc.value);
    REQUIRE(built.ok());
    std::size_t compared = 0;
    for (const FurnitureInstance& piece : built.value->furniture)
    {
        const auto it = idOfItem.find(piece.item);
        if (it == idOfItem.end() || it->second != piece.id)
            continue;
        const ModelMesh* mesh = furnitureModel(piece.item);
        REQUIRE(mesh != nullptr);
        INFO(piece.item);
        CHECK(std::abs(mesh->referenceSizeM.x - 2.0f * piece.footprintHalfSize.x) < 1e-4f);
        CHECK(std::abs(mesh->referenceSizeM.y - piece.height) < 1e-4f);
        CHECK(std::abs(mesh->referenceSizeM.z - 2.0f * piece.footprintHalfSize.y) < 1e-4f);
        ++compared;
    }
    CHECK(compared == furnitureItemKeys().size());
}

TEST_CASE("Every emitter model is a real shape with a group-coloured part, a foot and its point in front",
          "[viewport][models][emitters]")
{
    constexpr float kTouch = 1e-3f;
    for (const EmitterModel m : { EmitterModel::Person, EmitterModel::SpeakerBox, EmitterModel::PaTopOnStand,
                                  EmitterModel::MicOnStand, EmitterModel::DummyHead, EmitterModel::MicPair })
    {
        DYNAMIC_SECTION(std::string(emitterModelKey(m)))
        {
            const ModelMesh& mesh = emitterModel(m);
            CHECK(mesh.vertices.size() / 3 >= 36);
            CHECK(distinctTints(mesh) >= 2);
            const auto groupVertices = std::count_if(mesh.vertices.begin(), mesh.vertices.end(),
                                                     [](const DrawVertex& v) { return isGroupTint(v.tint); });
            CHECK(groupVertices > 0);
            CHECK(static_cast<std::size_t>(groupVertices) < mesh.vertices.size()); // stands and heads keep their colour
            checkSolidTriangles(mesh);
            const Bounds b = boundsOf(mesh);
            CHECK(b.min.y >= -kTouch);
            CHECK(b.min.y <= kTouch);          // the foot is the floor
            CHECK(b.max.y >= 1.0f - kTouch);   // the top fills the reference height
            CHECK(b.max.y <= 1.0f + kTouch);
            // The acoustic point lies inside the model's box and not behind its middle (the models face -z;
            // the dummy head's ear centre is its middle).
            for (int axis = 0; axis < 3; ++axis)
            {
                CHECK(mesh.anchor[axis] >= b.min[axis] - kTouch);
                CHECK(mesh.anchor[axis] <= b.max[axis] + kTouch);
            }
            CHECK(mesh.anchor.z <= kTouch);
            // Reference size and footprint agree (the hull is scaled with the footprint).
            CHECK(mesh.footprintM.x == mesh.referenceSizeM.x);
            CHECK(mesh.footprintM.y == mesh.referenceSizeM.z);
            // At the default pose the point sits 1.5 m above the foot.
            CHECK(std::abs(mesh.anchor.y * mesh.referenceSizeM.y - 1.5f) < 0.02f);
        }
    }
}

namespace
{
double srgbToLinear(double c)
{
    return c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4);
}

/** WCAG relative luminance of an sRGB colour with each channel scaled by `shade` (the room shader's light). */
double shadedLuminance(const glm::vec4& tint, double shade)
{
    return 0.2126 * srgbToLinear(std::min(1.0, tint.r * shade)) + 0.7152 * srgbToLinear(std::min(1.0, tint.g * shade))
           + 0.0722 * srgbToLinear(std::min(1.0, tint.b * shade));
}

/** A wood tone: red over green over blue, green 60-85 % and blue 40-80 % of red (the tones of the catalogue). */
bool isWoodTone(const glm::vec4& t)
{
    return t.r > t.g && t.g > t.b && t.g / t.r >= 0.60f && t.g / t.r <= 0.85f && t.b / t.r >= 0.40f && t.b / t.r <= 0.80f;
}
} // namespace

TEST_CASE("The wooden feet of chairs, tables, sofas and the mixing console stand out from the parquet (P5-12)",
          "[viewport][models]")
{
    // Parquet (WoodFloor043_color.jpg) as the room shader shows it on a floor (map times the light,
    // shade 0.918): mean relative luminance 0.0643, measured over the whole map. A vertical face of a
    // leg is lit with 0.54 (facing z) to 0.60 (facing x) of its colour; the average serves.
    constexpr double kParquetLuminance = 0.0643;
    constexpr double kLegShade = 0.57;
    constexpr double kMinContrast = 1.5; // (L_leg + 0.05) / (L_floor + 0.05), the WCAG form
    constexpr float kFoot = 1e-3f;       // hull units: a vertex on the floor

    for (const std::string_view key : { "armchair", "bed", "bench", "chair", "coffee_table", "dining_table", "sofa",
                                        "mixing_console" })
    {
        DYNAMIC_SECTION(std::string(key))
        {
            const ModelMesh* mesh = furnitureModel(key);
            REQUIRE(mesh != nullptr);
            std::size_t woodenFeet = 0;
            for (const DrawVertex& v : mesh->vertices)
            {
                if (v.position.y > kFoot || !isWoodTone(v.tint))
                    continue;
                ++woodenFeet;
                const double contrast = (shadedLuminance(v.tint, kLegShade) + 0.05) / (kParquetLuminance + 0.05);
                CHECK(contrast >= kMinContrast);
            }
            CHECK(woodenFeet > 0); // the piece does stand on wood
        }
    }
}
