// [material][json]: placeholder from P2-01. P2-02 replaces it with the tests of material format
// JSON v1 (plan 3.3); until then it pins the stub contract.
#include <nowave/material/MaterialJson.h>

#include <catch2/catch_test_macros.hpp>

using namespace nowave;

TEST_CASE("Material format: placeholder until P2-02 (stub reports not_implemented)", "[material][json]")
{
    const Result<MaterialDefinition> result = parseMaterialJson(R"({"format":"nowave-material","version":1})");
    CHECK_FALSE(result.ok());
    REQUIRE(result.diagnostics.size() == 1);
    CHECK(result.diagnostics.front().code == "not_implemented");
    CHECK(writeMaterialJson(MaterialDefinition {}).empty());
}
