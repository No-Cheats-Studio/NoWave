// [material][pbr]: placeholder from P2-01. P2-04 replaces it with the tests of the PBR estimate
// (plan 3.5); until then it pins the stub contract.
#include <nowave/material/PbrEstimator.h>

#include <catch2/catch_test_macros.hpp>

using namespace nowave;

TEST_CASE("PBR estimate: placeholder until P2-04 (stub reports not_implemented)", "[material][pbr]")
{
    const Result<PbrEstimate> result = estimateFromPbr(PbrInput {}, MaterialClassDefaults {}, "estimate", "Estimate");
    CHECK_FALSE(result.ok());
    REQUIRE(result.diagnostics.size() == 1);
    CHECK(result.diagnostics.front().code == "not_implemented");
}
