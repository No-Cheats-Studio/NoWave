// [generator][acoustic]: placeholder from P2-01. P2-07 replaces it with the Eyring RT60 bands of
// the built presets (plan 3.9); until then buildScene is a stub.
#include <nowave/generator/SceneBuilder.h>

#include <catch2/catch_test_macros.hpp>

using namespace nowave;

TEST_CASE("Acoustic plausibility: placeholder until P2-07 (buildScene reports not_implemented)",
          "[generator][acoustic]")
{
    const Result<BuiltScene> built = buildScene(SceneDocument {});
    CHECK_FALSE(built.ok());
    REQUIRE(built.diagnostics.size() == 1);
    CHECK(built.diagnostics.front().code == "not_implemented");
}
