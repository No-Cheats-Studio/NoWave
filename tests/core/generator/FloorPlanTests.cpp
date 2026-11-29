// [generator][floorplan]: placeholder from P2-01. P2-05 replaces it with the tests of the floor
// plan and the surface grid (plan 3.6); until then the stubs return empty values.
#include "generator/FloorPlan.h"
#include "generator/SurfaceGrid.h"

#include <catch2/catch_test_macros.hpp>

using namespace nowave;
using namespace nowave::generator;

TEST_CASE("Floor plan: placeholder until P2-05 (stubs return empty values)", "[generator][floorplan]")
{
    const Polygon2 plan = makeFloorPlan(6.0, 5.0, FloorPlanSpec {});
    CHECK(plan.vertices.empty());
    CHECK(makeWalls(plan, 3.0, 0.5).empty());
    CHECK(makeHorizontalGrid(plan, 0.5, Floor).cells.empty());
}
