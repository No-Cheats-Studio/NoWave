// [generator][floorplan] (phase-2 P2-05, plan 3.6, decision E3): the regular N-gon floor plan
// scaled to exactly width x length, its orientation (counter-clockwise seen from above:
// x = a cos(theta), z = -b sin(theta), P2-01-4), the walls with their grid, the wall cells, the
// floor/ceiling grid clipped against the polygon (Sutherland-Hodgman) and the input checks of the
// room shell. Expected values are worked examples from the plan's formulas or computed in the test
// with its own shoelace sum, never with the production helpers they check.
#include "generator/FloorPlan.h"
#include "generator/RoomShell.h"
#include "generator/SurfaceGrid.h"

#include <nowave/generator/GeneratorLimits.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <limits>
#include <string>
#include <vector>

#include <glm/geometric.hpp>

using namespace nowave;
using namespace nowave::generator;
using Catch::Approx;

namespace
{
struct Box
{
    double minX, maxX, minZ, maxZ;
};

Box boundsOf(const std::vector<glm::dvec2>& points)
{
    Box box { 1e300, -1e300, 1e300, -1e300 };
    for (const glm::dvec2& p : points)
    {
        box.minX = std::min(box.minX, p.x);
        box.maxX = std::max(box.maxX, p.x);
        box.minZ = std::min(box.minZ, p.y);
        box.maxZ = std::max(box.maxZ, p.y);
    }
    return box;
}

// Test's own shoelace sum in the convention of GeneratorTypes.h: positive = counter-clockwise
// seen from above (0.5 * sum(z_i x_{i+1} - x_i z_{i+1})).
double shoelaceFromAbove(const std::vector<glm::dvec2>& points)
{
    double sum = 0.0;
    for (std::size_t i = 0; i < points.size(); ++i)
    {
        const glm::dvec2& a = points[i];
        const glm::dvec2& b = points[(i + 1) % points.size()];
        sum += a.y * b.x - a.x * b.y;
    }
    return 0.5 * sum;
}

// z component of (b - a) x (c - b) in the "from above" sense: positive = left turn seen from above.
double turnFromAbove(const glm::dvec2& a, const glm::dvec2& b, const glm::dvec2& c)
{
    const glm::dvec2 e1 = b - a;
    const glm::dvec2 e2 = c - b;
    return e1.y * e2.x - e1.x * e2.y;
}

bool hasError(const std::vector<Diagnostic>& diagnostics, const std::string& code, const std::string& path)
{
    return std::any_of(diagnostics.begin(), diagnostics.end(), [&](const Diagnostic& d) {
        return d.severity == Diagnostic::Severity::Error && d.code == code && d.path == path;
    });
}

ShellInput simpleShell(double width, double length, double height, int32_t walls)
{
    ShellInput input;
    input.widthM = width;
    input.lengthM = length;
    input.heightM = height;
    input.floorPlan.walls = walls;
    input.patchSizeM = 0.5;
    ResolvedShare fill;
    fill.fill = true;
    input.walls = { fill };
    input.floor = { fill };
    input.ceiling = { fill };
    return input;
}
} // namespace

TEST_CASE("Floor plan: every N-gon fills width x length exactly, convex, counter-clockwise from above and centred",
          "[generator][floorplan]")
{
    const std::array<float, 5> rotations { 0.0f, 17.0f, 45.0f, 90.0f, -30.0f };
    const std::array<std::array<double, 2>, 3> sizes { { { 6.0, 5.5 }, { 40.0, 25.0 }, { 1.0, 100.0 } } };
    int checked = 0;
    for (int32_t n = kMinFloorPlanWalls; n <= kMaxFloorPlanWalls; ++n)
        for (const float rotation : rotations)
            for (const auto& size : sizes)
            {
                INFO("N = " << n << ", rotation " << rotation << ", " << size[0] << " x " << size[1]);
                const Polygon2 plan = makeFloorPlan(size[0], size[1], FloorPlanSpec { n, rotation });
                REQUIRE(plan.vertices.size() == static_cast<std::size_t>(n));

                const Box box = boundsOf(plan.vertices);
                CHECK(std::abs(box.minX + size[0] / 2.0) <= 1e-5);
                CHECK(std::abs(box.maxX - size[0] / 2.0) <= 1e-5);
                CHECK(std::abs(box.minZ + size[1] / 2.0) <= 1e-5);
                CHECK(std::abs(box.maxZ - size[1] / 2.0) <= 1e-5);
                CHECK(std::abs(box.minX + box.maxX) <= 1e-9 * size[0]); // centred
                CHECK(std::abs(box.minZ + box.maxZ) <= 1e-9 * size[1]);

                CHECK(shoelaceFromAbove(plan.vertices) > 0.0); // counter-clockwise from above
                bool convex = true;
                for (std::size_t i = 0; i < plan.vertices.size(); ++i)
                {
                    const glm::dvec2& a = plan.vertices[i];
                    const glm::dvec2& b = plan.vertices[(i + 1) % plan.vertices.size()];
                    const glm::dvec2& c = plan.vertices[(i + 2) % plan.vertices.size()];
                    convex = convex && turnFromAbove(a, b, c) > 0.0;
                }
                CHECK(convex);
                ++checked;
            }
    CHECK(checked == 30 * 5 * 3);
}

TEST_CASE("Floor plan: N = 4 without rotation is exactly the rectangle, vertex 0 at (+W/2, -L/2)",
          "[generator][floorplan]")
{
    // theta_i = pi/4 + i pi/2, x = a cos(theta), z = -b sin(theta) (GeneratorTypes.h).
    for (const auto& [w, l] : std::array<std::array<double, 2>, 3> { { { 6.0, 5.5 }, { 40.0, 25.0 }, { 1.0, 100.0 } } })
    {
        const Polygon2 plan = makeFloorPlan(w, l, FloorPlanSpec { 4, 0.0f });
        REQUIRE(plan.vertices.size() == 4);
        CHECK(plan.vertices[0] == glm::dvec2(w / 2.0, -l / 2.0));
        CHECK(plan.vertices[1] == glm::dvec2(-w / 2.0, -l / 2.0));
        CHECK(plan.vertices[2] == glm::dvec2(-w / 2.0, l / 2.0));
        CHECK(plan.vertices[3] == glm::dvec2(w / 2.0, l / 2.0));
    }
}

TEST_CASE("Floor plan: triangle worked example, signed area and centroid", "[generator][floorplan]")
{
    // N = 3: theta = 60, 180, 300 degrees -> unit points (0.5, -0.866), (-1, 0), (0.5, 0.866);
    // bounding box x in [-1, 0.5], z in [-0.866, 0.866], scaled to 6 x 5.5 and centred.
    const Polygon2 plan = makeFloorPlan(6.0, 5.5, FloorPlanSpec { 3, 0.0f });
    REQUIRE(plan.vertices.size() == 3);
    CHECK(plan.vertices[0].x == Approx(3.0).margin(1e-12));
    CHECK(plan.vertices[0].y == Approx(-2.75).margin(1e-12));
    CHECK(plan.vertices[1].x == Approx(-3.0).margin(1e-12));
    CHECK(plan.vertices[1].y == Approx(0.0).margin(1e-12));
    CHECK(plan.vertices[2].x == Approx(3.0).margin(1e-12));
    CHECK(plan.vertices[2].y == Approx(2.75).margin(1e-12));

    CHECK(signedArea(plan) == Approx(16.5).epsilon(1e-12)); // 0.5 * 6 * 5.5
    const glm::dvec2 c = centroid(plan);                    // mean of the vertices of a triangle
    CHECK(c.x == Approx(1.0).margin(1e-12));
    CHECK(c.y == Approx(0.0).margin(1e-12));

    Polygon2 clockwise = plan;
    std::reverse(clockwise.vertices.begin(), clockwise.vertices.end());
    CHECK(signedArea(clockwise) == Approx(-16.5).epsilon(1e-12));
    CHECK(centroid(Polygon2 {}) == glm::dvec2(0.0, 0.0));
}

TEST_CASE("Floor plan: invalid input gives an empty polygon", "[generator][floorplan]")
{
    const double nan = std::numeric_limits<double>::quiet_NaN();
    const double inf = std::numeric_limits<double>::infinity();
    CHECK(makeFloorPlan(6.0, 5.0, FloorPlanSpec { 2, 0.0f }).vertices.empty());
    CHECK(makeFloorPlan(6.0, 5.0, FloorPlanSpec { 33, 0.0f }).vertices.empty());
    CHECK(makeFloorPlan(0.0, 5.0, FloorPlanSpec {}).vertices.empty());
    CHECK(makeFloorPlan(-6.0, 5.0, FloorPlanSpec {}).vertices.empty());
    CHECK(makeFloorPlan(6.0, nan, FloorPlanSpec {}).vertices.empty());
    CHECK(makeFloorPlan(inf, 5.0, FloorPlanSpec {}).vertices.empty());
    CHECK(makeFloorPlan(6.0, 5.0, FloorPlanSpec { 4, std::numeric_limits<float>::quiet_NaN() }).vertices.empty());
    CHECK(makeFloorPlan(6.0, 5.0, FloorPlanSpec { 4, 361.0f }).vertices.empty());
    CHECK(makeFloorPlan(100.5, 5.0, FloorPlanSpec {}).vertices.empty());
    CHECK(makeFloorPlan(6.0, 5.0, FloorPlanSpec { 4, -360.0f }).vertices.size() == 4);
}

TEST_CASE("Room shell: invalid room parameters are errors with a JSON pointer", "[generator][floorplan]")
{
    const double nan = std::numeric_limits<double>::quiet_NaN();
    struct Case
    {
        ShellInput input;
        std::string path;
    };
    std::vector<Case> cases;
    cases.push_back({ simpleShell(6.0, 5.0, 3.0, 2), "/room/floorPlan/walls" });
    cases.push_back({ simpleShell(6.0, 5.0, 3.0, 33), "/room/floorPlan/walls" });
    cases.push_back({ simpleShell(0.0, 5.0, 3.0, 4), "/room/width" });
    cases.push_back({ simpleShell(-1.0, 5.0, 3.0, 4), "/room/width" });
    cases.push_back({ simpleShell(nan, 5.0, 3.0, 4), "/room/width" });
    cases.push_back({ simpleShell(6.0, nan, 3.0, 4), "/room/length" });
    cases.push_back({ simpleShell(6.0, 5.0, 1.79, 4), "/room/height" });
    cases.push_back({ simpleShell(6.0, 5.0, nan, 4), "/room/height" });
    ShellInput badPatch = simpleShell(6.0, 5.0, 3.0, 4);
    badPatch.patchSizeM = 0.2;
    cases.push_back({ badPatch, "/room/patchSize" });
    ShellInput badRotation = simpleShell(6.0, 5.0, 3.0, 4);
    badRotation.floorPlan.rotationDegrees = std::numeric_limits<float>::infinity();
    cases.push_back({ badRotation, "/room/floorPlan/rotationDegrees" });

    for (const Case& c : cases)
    {
        INFO("expected error at " << c.path);
        const Result<ShellResult> shell = buildRoomShell(c.input);
        CHECK_FALSE(shell.ok());
        CHECK_FALSE(shell.value.has_value());
        CHECK(hasError(shell.diagnostics, "out_of_range", c.path));
    }

    // The limits themselves are valid (1.8 m height, 1 x 100 m, patch 4 m).
    ShellInput edge = simpleShell(1.0, 100.0, 1.8, 3);
    edge.patchSizeM = 4.0;
    const Result<ShellResult> ok = buildRoomShell(edge);
    INFO((ok.diagnostics.empty() ? std::string() : ok.diagnostics.front().message));
    CHECK(ok.ok());
}

TEST_CASE("Walls: start/end, inward normals and grid sizes from round(length / patch)", "[generator][floorplan]")
{
    const Polygon2 plan = makeFloorPlan(6.0, 5.3, FloorPlanSpec { 4, 0.0f });
    const std::vector<WallInfo> walls = makeWalls(plan, 3.0, 0.5);
    REQUIRE(walls.size() == 4);
    // Wall 0 runs from (3, -2.65) to (-3, -2.65): 6 m -> 12 columns, normal +z (into the room).
    CHECK(walls[0].start == glm::dvec2(3.0, -2.65));
    CHECK(walls[0].end == glm::dvec2(-3.0, -2.65));
    CHECK(walls[0].lengthM == Approx(6.0).epsilon(1e-12));
    CHECK(walls[0].inwardNormal.x == Approx(0.0).margin(1e-12));
    CHECK(walls[0].inwardNormal.y == Approx(1.0).epsilon(1e-12));
    CHECK(walls[0].columns == 12);
    // Wall 1: 5.3 m -> round(10.6) = 11 columns, normal +x.
    CHECK(walls[1].lengthM == Approx(5.3).epsilon(1e-12));
    CHECK(walls[1].columns == 11);
    CHECK(walls[1].inwardNormal.x == Approx(1.0).epsilon(1e-12));
    for (const WallInfo& wall : walls)
        CHECK(wall.rows == 6);
    for (std::size_t i = 0; i < walls.size(); ++i)
        CHECK(walls[i].end == walls[(i + 1) % walls.size()].start);

    // A short wall keeps one column; the row count rounds (2.6 / 0.5 = 5.2 -> 5).
    const std::vector<WallInfo> tiny = makeWalls(makeFloorPlan(1.0, 1.0, FloorPlanSpec { 32, 0.0f }), 2.6, 0.5);
    REQUIRE(tiny.size() == 32);
    for (const WallInfo& wall : tiny)
    {
        CHECK(wall.columns == 1);
        CHECK(wall.rows == 5);
    }

    // Every inward normal of every N-gon points to the centroid.
    for (int32_t n = 3; n <= 32; ++n)
    {
        const Polygon2 p = makeFloorPlan(10.0, 7.0, FloorPlanSpec { n, 17.0f });
        const glm::dvec2 c = centroid(p);
        for (const WallInfo& wall : makeWalls(p, 3.0, 0.5))
        {
            const glm::dvec2 mid = 0.5 * (wall.start + wall.end);
            CHECK(glm::dot(c - mid, wall.inwardNormal) > 0.0);
            CHECK(std::abs(glm::length(wall.inwardNormal) - 1.0) < 1e-12);
            CHECK(std::abs(glm::dot(wall.end - wall.start, wall.inwardNormal)) < 1e-9);
        }
    }
    CHECK(makeWalls(Polygon2 {}, 3.0, 0.5).empty());
    CHECK(makeWalls(plan, 3.0, 0.0).empty());
}

TEST_CASE("Wall grid: equal rectangles per wall, (u, v) outlines, total area = perimeter x height",
          "[generator][floorplan]")
{
    const Polygon2 plan = makeFloorPlan(6.0, 5.5, FloorPlanSpec { 4, 0.0f });
    const std::vector<WallInfo> walls = makeWalls(plan, 3.0, 0.5);
    const SurfaceGrid grid = makeWallGrid(walls, 3.0);
    CHECK(grid.surface == Wall);
    REQUIRE(grid.cells.size() == static_cast<std::size_t>(2 * (12 + 11) * 6)); // 276
    CHECK(grid.totalAreaM2 == Approx(69.0).epsilon(1e-12));                   // 23 m x 3 m

    // First cell of wall 0: column 0, row 0, (0, 0)-(0.5, 0.5); wall by wall, row-major.
    const GridCell& first = grid.cells.front();
    CHECK(first.wall == 0);
    CHECK(first.column == 0);
    CHECK(first.row == 0);
    CHECK(first.areaM2 == Approx(0.25).epsilon(1e-12));
    CHECK(first.center.x == Approx(0.25).epsilon(1e-12));
    CHECK(first.center.y == Approx(0.25).epsilon(1e-12));
    CHECK(grid.cells[1].column == 1);
    CHECK(grid.cells[12].row == 1);
    CHECK(grid.cells[72].wall == 1);
    const GridCell& last = grid.cells.back();
    CHECK(last.wall == 3);
    CHECK(last.column == 10);
    CHECK(last.row == 5);
    REQUIRE(last.outline.size() == 4);
    CHECK(boundsOf(last.outline).maxX == 5.5); // the last column ends exactly at the wall end
    CHECK(boundsOf(last.outline).maxZ == 3.0); // the top row ends exactly at the height
    for (const GridCell& cell : grid.cells)
        CHECK(shoelaceFromAbove(cell.outline) < 0.0); // positive in (u, v), i.e. negative "from above"
}

TEST_CASE("Floor grid: aligned to the bounding-box minimum, partial last cells, clipped against the polygon",
          "[generator][floorplan]")
{
    // Rectangle 5.3 x 4.2, patch 0.5: ceil(10.6) = 11 columns, ceil(8.4) = 9 rows, all cells kept.
    const Polygon2 rectangle = makeFloorPlan(5.3, 4.2, FloorPlanSpec { 4, 0.0f });
    const SurfaceGrid floor = makeHorizontalGrid(rectangle, 0.5, Floor);
    CHECK(floor.surface == Floor);
    REQUIRE(floor.cells.size() == 99);
    CHECK(floor.totalAreaM2 == Approx(5.3 * 4.2).epsilon(1e-12));
    const Box firstBox = boundsOf(floor.cells.front().outline);
    CHECK(firstBox.minX == Approx(-2.65).epsilon(1e-12));
    CHECK(firstBox.minZ == Approx(-2.1).epsilon(1e-12));
    CHECK(floor.cells.front().column == 0);
    CHECK(floor.cells.front().row == 0);
    CHECK(floor.cells[1].column == 1); // row-major (z, x)
    CHECK(floor.cells[11].row == 1);
    CHECK(floor.cells.back().areaM2 == Approx(0.3 * 0.2).epsilon(1e-9)); // last column and row are partial
    CHECK(makeHorizontalGrid(rectangle, 0.5, Ceiling).surface == Ceiling);

    // Clipped N-gons: total area = polygon area (own shoelace), every cell inside polygon and square.
    for (int32_t n : { 3, 5, 7, 8, 32 })
    {
        INFO("N = " << n);
        const Polygon2 plan = makeFloorPlan(10.0, 7.0, FloorPlanSpec { n, 17.0f });
        const SurfaceGrid grid = makeHorizontalGrid(plan, 0.5, Floor);
        REQUIRE_FALSE(grid.cells.empty());
        const double area = shoelaceFromAbove(plan.vertices);
        CHECK(grid.totalAreaM2 == Approx(area).epsilon(1e-9));
        double sum = 0.0;
        const Box box = boundsOf(plan.vertices);
        for (const GridCell& cell : grid.cells)
        {
            sum += cell.areaM2;
            CHECK(cell.areaM2 > 0.0);
            CHECK(cell.wall == -1);
            CHECK(shoelaceFromAbove(cell.outline) == Approx(cell.areaM2).epsilon(1e-9));
            const double x0 = box.minX + 0.5 * cell.column;
            const double z0 = box.minZ + 0.5 * cell.row;
            for (const glm::dvec2& p : cell.outline)
            {
                CHECK(p.x >= x0 - 1e-9);
                CHECK(p.x <= x0 + 0.5 + 1e-9);
                CHECK(p.y >= z0 - 1e-9);
                CHECK(p.y <= z0 + 0.5 + 1e-9);
                for (std::size_t i = 0; i < plan.vertices.size(); ++i) // left of (inside) every edge
                    CHECK(turnFromAbove(plan.vertices[i], plan.vertices[(i + 1) % plan.vertices.size()], p) >= -1e-9);
            }
        }
        CHECK(sum == Approx(area).epsilon(1e-9));
    }
}

TEST_CASE("Clipping and polygon area: worked examples", "[generator][floorplan]")
{
    // Counter-clockwise from above: (x1, z0), (x0, z0), (x0, z1), (x1, z1) (like the N = 4 plan).
    const std::vector<glm::dvec2> square { { 2.0, 0.0 }, { 0.0, 0.0 }, { 0.0, 2.0 }, { 2.0, 2.0 } };
    CHECK(polygonArea(square) == Approx(4.0).epsilon(1e-15));
    const std::vector<glm::dvec2> self = clipConvex(square, square);
    CHECK(polygonArea(self) == Approx(4.0).epsilon(1e-12));

    // Square (1..3) x (1..3) clipped by the square (0..2)^2 leaves the unit square (1..2)^2.
    const std::vector<glm::dvec2> shifted { { 3.0, 1.0 }, { 1.0, 1.0 }, { 1.0, 3.0 }, { 3.0, 3.0 } };
    const std::vector<glm::dvec2> overlap = clipConvex(shifted, square);
    CHECK(polygonArea(overlap) == Approx(1.0).epsilon(1e-12));
    CHECK(shoelaceFromAbove(overlap) > 0.0); // keeps the orientation
    const Box box = boundsOf(overlap);
    CHECK(box.minX == Approx(1.0));
    CHECK(box.maxX == Approx(2.0));

    // Triangle (0,0), (2,0), (0,2) as the clip polygon (orientation from above: (2,0),(0,0),(0,2)):
    // the unit square (0..1)^2 lies inside, the square (1..2)^2 only touches the hypotenuse.
    const std::vector<glm::dvec2> triangle { { 2.0, 0.0 }, { 0.0, 0.0 }, { 0.0, 2.0 } };
    const std::vector<glm::dvec2> unit { { 1.0, 0.0 }, { 0.0, 0.0 }, { 0.0, 1.0 }, { 1.0, 1.0 } };
    CHECK(polygonArea(clipConvex(unit, triangle)) == Approx(1.0).epsilon(1e-12));
    const std::vector<glm::dvec2> far { { 2.0, 1.0 }, { 1.0, 1.0 }, { 1.0, 2.0 }, { 2.0, 2.0 } };
    CHECK(polygonArea(clipConvex(far, triangle)) == Approx(0.0).margin(1e-12));
    const std::vector<glm::dvec2> half { { 1.5, 0.0 }, { 0.5, 0.0 }, { 0.5, 1.0 }, { 1.5, 1.0 } };
    CHECK(polygonArea(clipConvex(half, triangle)) == Approx(0.875).epsilon(1e-12)); // 1 - 0.5 * 0.5^2
    CHECK(clipConvex({}, triangle).empty());
}
