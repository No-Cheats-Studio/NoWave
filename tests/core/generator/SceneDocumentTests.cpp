// [generator][scene]: placeholder from P2-01. P2-07 replaces it with the tests of scene format
// JSON v1 and buildScene (plan 3.8); until then it pins the stub contract and the frozen defaults.
#include <nowave/generator/SceneBuilder.h>
#include <nowave/generator/SceneJson.h>

#include <catch2/catch_test_macros.hpp>

using namespace nowave;

TEST_CASE("Scene document: placeholder until P2-07 (stubs report not_implemented)", "[generator][scene]")
{
    const SceneDocument scene;
    CHECK(scene.room.floorPlan.walls == 4);
    CHECK(scene.room.patchSizeM == 0.5f);
    CHECK(scene.furnishing.style == "none");

    const Result<SceneDocument> parsed = parseSceneJson(R"({"format":"nowave-scene","version":1})");
    CHECK_FALSE(parsed.ok());
    REQUIRE(parsed.diagnostics.size() == 1);
    CHECK(parsed.diagnostics.front().code == "not_implemented");
    CHECK(writeSceneJson(scene).empty());
}
