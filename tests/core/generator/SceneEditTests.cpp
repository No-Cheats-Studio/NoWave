// [generator][edit] (phase-4 P4-05a): manual furniture changes of a scene document: move, remove,
// add, reset, the limits and the ranges. The C API delegates here (tests/capi keeps the C
// boundary: texts and result codes).
#include <nowave/generator/GeneratorLimits.h>
#include <nowave/generator/RoomPresets.h>
#include <nowave/generator/SceneBuilder.h>
#include <nowave/generator/SceneEdit.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <optional>
#include <string>

using namespace nowave;

namespace
{
SceneDocument livingRoom()
{
    const Result<SceneDocument> scene = RoomPresets::sceneDocument(RoomPresetId::LivingRoom);
    REQUIRE(scene.ok());
    return *scene.value;
}

BuiltScene build(const SceneDocument& document)
{
    const Result<BuiltScene> built = buildScene(document);
    REQUIRE(built.ok());
    return *built.value;
}

const FurnitureInstance* find(const BuiltScene& built, const std::string& id)
{
    for (const FurnitureInstance& piece : built.furniture)
        if (piece.id == id)
            return &piece;
    return nullptr;
}

FurnitureTransform at(float x, float y, float z, float yaw = 0.0f)
{
    FurnitureTransform transform;
    transform.position = { x, y, z };
    transform.yawDegrees = yaw;
    return transform;
}

std::string firstCode(const Result<std::monostate>& result)
{
    REQUIRE_FALSE(result.diagnostics.empty());
    return result.diagnostics.front().code;
}
} // namespace

TEST_CASE("edit: moving a generated piece makes one override and replaces it on the next move", "[generator][edit]")
{
    SceneDocument document = livingRoom();
    const BuiltScene before = build(document);
    REQUIRE(before.furniture.size() >= 2);
    const std::string id = before.furniture[0].id;

    REQUIRE(moveFurniture(document, id, at(0.7f, 0.0f, -0.3f, 33.0f)).ok());
    REQUIRE(document.overrides.size() == 1);
    REQUIRE(document.overrides[0].transform.has_value());
    CHECK_FALSE(document.overrides[0].removed);

    REQUIRE(moveFurniture(document, id, at(-0.4f, 0.0f, 0.2f, 10.0f)).ok());
    REQUIRE(document.overrides.size() == 1);
    const BuiltScene after = build(document);
    const FurnitureInstance* moved = find(after, id);
    REQUIRE(moved != nullptr);
    CHECK(std::abs(moved->transform.position.x + 0.4f) < 1e-3f);
    CHECK(std::abs(moved->transform.position.z - 0.2f) < 1e-3f);
    CHECK(std::abs(moved->transform.yawDegrees - 10.0f) < 1e-3f);
    CHECK(after.furniture.size() == before.furniture.size());
}

TEST_CASE("edit: moving a removed piece brings it back (removed = false)", "[generator][edit]")
{
    SceneDocument document = livingRoom();
    const BuiltScene before = build(document);
    const std::string id = before.furniture[1].id;

    REQUIRE(removeFurniture(document, id).ok());
    REQUIRE(document.overrides.size() == 1);
    CHECK(document.overrides[0].removed);
    CHECK_FALSE(document.overrides[0].transform.has_value());
    CHECK(find(build(document), id) == nullptr);

    REQUIRE(moveFurniture(document, id, at(0.5f, 0.0f, 0.5f)).ok());
    REQUIRE(document.overrides.size() == 1);
    CHECK_FALSE(document.overrides[0].removed);
    const BuiltScene back = build(document);
    CHECK(back.furniture.size() == before.furniture.size());
    CHECK(find(back, id) != nullptr);
}

TEST_CASE("edit: adding gives <item>-added-<n> with the smallest free n; moving and removing an added piece", "[generator][edit]")
{
    SceneDocument document = livingRoom();
    const BuiltScene before = build(document);

    const Result<std::string> first = addFurniture(document, "armchair", at(0.5f, 0.0f, 0.5f, 90.0f));
    REQUIRE(first.ok());
    CHECK(*first.value == "armchair-added-1");
    const Result<std::string> second = addFurniture(document, "armchair", at(1.0f, 0.0f, 0.5f));
    REQUIRE(second.ok());
    CHECK(*second.value == "armchair-added-2");
    REQUIRE(document.added.size() == 2);
    CHECK(document.overrides.empty());

    // the smallest free n: removing -1 frees it
    REQUIRE(removeFurniture(document, *first.value).ok());
    CHECK(document.added.size() == 1);
    CHECK(document.overrides.empty()); // an added piece leaves no override behind
    const Result<std::string> third = addFurniture(document, "armchair", at(0.0f, 0.0f, 0.0f));
    REQUIRE(third.ok());
    CHECK(*third.value == "armchair-added-1");

    // moving an added piece changes its transform, no override
    REQUIRE(moveFurniture(document, *second.value, at(-0.5f, 0.0f, 0.25f, 5.0f)).ok());
    CHECK(document.overrides.empty());
    const BuiltScene after = build(document);
    CHECK(after.furniture.size() == before.furniture.size() + 2);
    const FurnitureInstance* piece = find(after, *second.value);
    REQUIRE(piece != nullptr);
    CHECK(piece->manual);
    CHECK(std::abs(piece->transform.position.x + 0.5f) < 1e-3f);
}

TEST_CASE("edit: the maximum number of overrides and of added pieces", "[generator][edit]")
{
    SceneDocument document;
    const std::size_t maxOverrides = kMaxGeneratedFurniture + kMaxManualFurniture;
    for (std::size_t i = 0; i < maxOverrides; ++i)
        REQUIRE(moveFurniture(document, "x-" + std::to_string(i), at(0, 0, 0)).ok());
    REQUIRE(document.overrides.size() == maxOverrides);

    const Result<std::monostate> move = moveFurniture(document, "x-new", at(0, 0, 0));
    CHECK_FALSE(move.ok());
    CHECK(firstCode(move) == "limit_reached");
    const Result<std::monostate> remove = removeFurniture(document, "x-new");
    CHECK_FALSE(remove.ok());
    CHECK(firstCode(remove) == "limit_reached");
    CHECK(document.overrides.size() == maxOverrides);
    // an existing override can still be changed at the limit
    CHECK(moveFurniture(document, "x-0", at(1, 0, 1)).ok());
    CHECK(removeFurniture(document, "x-1").ok());

    SceneDocument fresh;
    for (std::size_t i = 0; i < kMaxManualFurniture; ++i)
        REQUIRE(addFurniture(fresh, "armchair", at(0, 0, 0)).ok());
    const Result<std::string> over = addFurniture(fresh, "armchair", at(0, 0, 0));
    CHECK_FALSE(over.ok());
    REQUIRE_FALSE(over.diagnostics.empty());
    CHECK(over.diagnostics.front().code == "limit_reached");
    CHECK(fresh.added.size() == kMaxManualFurniture);
}

TEST_CASE("edit: unknown item, bad ids and out-of-range values are refused and change nothing", "[generator][edit]")
{
    SceneDocument document = livingRoom();
    REQUIRE(moveFurniture(document, "sofa-1", at(0, 0, 0)).ok());
    const SceneDocument snapshot = document;
    const float nan = std::numeric_limits<float>::quiet_NaN();

    const Result<std::string> unknown = addFurniture(document, "not_an_item", at(0, 0, 0));
    CHECK_FALSE(unknown.ok());
    CHECK(unknown.diagnostics.front().code == "invalid_argument");
    CHECK_FALSE(addFurniture(document, "", at(0, 0, 0)).ok());
    CHECK_FALSE(addFurniture(document, std::string(64, 'a'), at(0, 0, 0)).ok());

    const std::string longId(kFurnitureIdMaxBytes + 1, 'a');
    CHECK(firstCode(moveFurniture(document, longId, at(0, 0, 0))) == "invalid_argument");
    CHECK(firstCode(moveFurniture(document, "", at(0, 0, 0))) == "invalid_argument");
    CHECK(firstCode(removeFurniture(document, longId)) == "invalid_argument");
    CHECK(firstCode(removeFurniture(document, "")) == "invalid_argument");
    // 63 bytes are fine
    CHECK(document.overrides.size() == snapshot.overrides.size());
    CHECK(moveFurniture(document, std::string(kFurnitureIdMaxBytes, 'a'), at(0, 0, 0)).ok());
    document = snapshot;

    CHECK(firstCode(moveFurniture(document, "a-1", at(0, -0.1f, 0))) == "invalid_argument");
    CHECK(firstCode(moveFurniture(document, "a-1", at(1000.5f, 0, 0))) == "invalid_argument");
    CHECK(firstCode(moveFurniture(document, "a-1", at(0, 1000.5f, 0))) == "invalid_argument");
    CHECK(firstCode(moveFurniture(document, "a-1", at(0, 0, -1000.5f))) == "invalid_argument");
    CHECK(firstCode(moveFurniture(document, "a-1", at(nan, 0, 0))) == "invalid_argument");
    CHECK(firstCode(moveFurniture(document, "a-1", at(0, 0, 0, 361.0f))) == "invalid_argument");
    CHECK(firstCode(moveFurniture(document, "a-1", at(0, 0, 0, nan))) == "invalid_argument");
    CHECK_FALSE(addFurniture(document, "armchair", at(0, -1.0f, 0)).ok());
    CHECK_FALSE(addFurniture(document, "armchair", at(0, 0, 0, -361.0f)).ok());
    // every refusal above left the document as it was
    CHECK(document.overrides.size() == snapshot.overrides.size());
    CHECK(document.added.size() == snapshot.added.size());
    CHECK(moveFurniture(document, "a-1", at(-1000.0f, 1000.0f, 1000.0f, -360.0f)).ok()); // the edges are valid
}

TEST_CASE("edit: reset clears overrides and added pieces; the build is the generated furnishing again", "[generator][edit]")
{
    SceneDocument document = livingRoom();
    const BuiltScene generated = build(document);
    REQUIRE(moveFurniture(document, generated.furniture[0].id, at(0.3f, 0.0f, 0.3f)).ok());
    REQUIRE(removeFurniture(document, generated.furniture[1].id).ok());
    REQUIRE(addFurniture(document, "armchair", at(0.1f, 0.0f, 0.1f)).ok());
    REQUIRE(build(document).furniture.size() == generated.furniture.size());

    resetFurniture(document);
    CHECK(document.overrides.empty());
    CHECK(document.added.empty());
    const BuiltScene again = build(document);
    REQUIRE(again.furniture.size() == generated.furniture.size());
    for (std::size_t i = 0; i < again.furniture.size(); ++i)
    {
        CHECK(again.furniture[i].id == generated.furniture[i].id);
        CHECK(again.furniture[i].transform.position == generated.furniture[i].transform.position);
    }
}

TEST_CASE("edit: with the furnishing off the overrides stay in the document (warning furnishing_disabled)", "[generator][edit]")
{
    SceneDocument document = livingRoom();
    const BuiltScene generated = build(document);
    REQUIRE(moveFurniture(document, generated.furniture[0].id, at(0.3f, 0.0f, 0.3f)).ok());
    REQUIRE(addFurniture(document, "armchair", at(0.1f, 0.0f, 0.1f)).ok());

    document.furnishing.enabled = false;
    const BuiltScene off = build(document);
    CHECK(off.furniture.empty());
    CHECK(document.overrides.size() == 1);
    CHECK(document.added.size() == 1);
    CHECK(std::any_of(off.warnings.begin(), off.warnings.end(),
                      [](const Diagnostic& d) { return d.code == "furnishing_disabled"; }));

    document.furnishing.enabled = true; // switching on again brings the edits back
    const BuiltScene on = build(document);
    CHECK(on.furniture.size() == generated.furniture.size() + 1);
}
