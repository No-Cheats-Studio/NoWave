// [generator][presets]: placeholder from P2-01. P2-07 replaces it with the tests of the presets
// as scenes (plan 3.9, keep-clear points); until then the presets come from the legacy builder.
#include <nowave/generator/RoomPresets.h>

#include <catch2/catch_test_macros.hpp>

using namespace nowave;

TEST_CASE("Preset scenes: placeholder until P2-07 (legacy meshes, no scene documents)", "[generator][presets]")
{
    REQUIRE(RoomPresets::getAll().size() == 6u);
    for (const RoomPresetInfo& info : RoomPresets::getAll())
    {
        INFO(info.key);
        const auto mesh = RoomPresets::createMesh(info.id);
        REQUIRE(mesh != nullptr);
        CHECK(mesh->isValid());

        const Result<SceneDocument> scene = RoomPresets::sceneDocument(info.id);
        CHECK_FALSE(scene.ok());
        REQUIRE(scene.diagnostics.size() == 1);
        CHECK(scene.diagnostics.front().code == "not_implemented");
    }
}
