// [generator][distribution]: placeholder from P2-01. P2-05 replaces it with the tests of the
// material distribution and the room shell (plan 3.6); until then it pins the stub contract.
#include "generator/Distribution.h"
#include "generator/RoomShell.h"

#include <catch2/catch_test_macros.hpp>

using namespace nowave;
using namespace nowave::generator;

TEST_CASE("Distribution: placeholder until P2-05 (stubs report not_implemented)", "[generator][distribution]")
{
    const Result<DistributionResult> distribution = distribute(SurfaceGrid {}, {}, {}, 3.0, 1);
    CHECK_FALSE(distribution.ok());
    REQUIRE(distribution.diagnostics.size() == 1);
    CHECK(distribution.diagnostics.front().code == "not_implemented");

    const Result<ShellResult> shell = buildRoomShell(ShellInput {});
    CHECK_FALSE(shell.ok());
    REQUIRE(shell.diagnostics.size() == 1);
    CHECK(shell.diagnostics.front().code == "not_implemented");
}
