// [generator][distribution] (phase-2 P2-05, plan 3.6): material distribution over the surface
// grids and the room shell.
// - Property test over 200 seeds x 4 rooms (studio, hall, N = 3, N = 7): every share within the
//   tolerance of plan 3.6 (openings and panels: at least half an element, decision P2-05-9 B) or
//   warned, sums of 100 %, the rules (band height, openings without
//   overlap with corner margin and doors on the floor, rectangular panels, central and perimeter
//   ordering, wall filter); the tolerance and the expected areas are computed in the test.
// - Determinism, rule order, error and warning paths, triangle limit.
// - Room shell: area sum, inward normals (equal to RoomMesh::recomputeNormals()), materials.
// - Leak test (plan P2-07 / R4, run here on the shell): CPU raytracer, 4096 rays, 2 bounces,
//   recorded paths in N = 3, 5, 8, studio and atrium; no ray escapes through the T-junctions.
#include "generator/Distribution.h"
#include "generator/FloorPlan.h"
#include "generator/Random.h"
#include "generator/RoomShell.h"
#include "generator/SurfaceGrid.h"
#include "sim/CpuRaytracer.h"
#include "sim/RaytraceParameters.h"

#include <nowave/EnergyResponse.h>
#include <nowave/generator/GeneratorLimits.h>
#include <nowave/scene/RoomMesh.h>
#include <nowave/sim/RaySegment.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include <glm/geometric.hpp>

using namespace nowave;
using namespace nowave::generator;
using Catch::Approx;

namespace
{
struct RoomCase
{
    const char* name;
    double width, length, height;
    int32_t walls;
    float rotationDegrees;
    double patch;
};

const RoomCase kStudio { "studio", 6.0, 5.5, 3.0, 4, 0.0f, 0.5 };
const RoomCase kHall { "hall", 22.0, 36.0, 12.0, 4, 0.0f, 1.0 };
const RoomCase kTriangle { "N=3", 8.0, 7.0, 3.0, 3, 0.0f, 0.5 };
const RoomCase kHeptagon { "N=7", 10.0, 9.0, 3.5, 7, 17.0f, 0.5 };

// Material indices: one per share, so the cell materials identify the shares.
enum : uint32_t
{
    kWindow = 10,
    kDoor = 11,
    kBand = 12,
    kPanel = 13,
    kWallScatter = 14,
    kWallGrid = 15,
    kWallFill = 16,
    kFloorCentral = 20,
    kFloorPerimeter = 21,
    kFloorScatter = 22,
    kFloorFill = 23,
    kCeilingGrid = 30,
    kCeilingCentral = 31,
    kCeilingFill = 32
};

ResolvedShare share(uint32_t material, double percent, PlacementRule rule)
{
    ResolvedShare s;
    s.materialIndex = material;
    s.percent = percent;
    s.placement.rule = rule;
    return s;
}

ResolvedShare fillShare(uint32_t material)
{
    ResolvedShare s = share(material, 0.0, PlacementRule::Fill);
    s.fill = true;
    return s;
}

ResolvedShare window(double percent)
{
    ResolvedShare s = share(kWindow, percent, PlacementRule::Openings);
    s.placement.opening = OpeningKind::Window;
    s.placement.panelWidthM = 1.0f;
    s.placement.panelHeightM = 1.2f;
    s.placement.sillM = 0.9f;
    s.placement.cornerMarginM = 0.3f;
    s.placement.spacingM = 0.5f;
    return s;
}

ResolvedShare door(double percent)
{
    ResolvedShare s = share(kDoor, percent, PlacementRule::Openings);
    s.placement.opening = OpeningKind::Door;
    s.placement.panelWidthM = 1.0f;
    s.placement.panelHeightM = 2.0f;
    s.placement.cornerMarginM = 0.3f;
    return s;
}

ResolvedShare band(double percent, float from, float to)
{
    ResolvedShare s = share(kBand, percent, PlacementRule::Band);
    s.placement.heightFromM = from;
    s.placement.heightToM = to;
    return s;
}

ResolvedShare panels(double percent)
{
    ResolvedShare s = share(kPanel, percent, PlacementRule::Panels);
    s.placement.panelWidthM = 1.0f;
    s.placement.panelHeightM = 1.2f;
    s.placement.heightFromM = 0.8f;
    s.placement.spacingM = 0.6f;
    s.placement.walls = { 0, 2 };
    return s;
}

ResolvedShare scatter(uint32_t material, double percent)
{
    ResolvedShare s = share(material, percent, PlacementRule::Scatter);
    s.placement.clusterCells = 4;
    return s;
}

ResolvedShare grid(uint32_t material, double percent)
{
    ResolvedShare s = share(material, percent, PlacementRule::Grid);
    s.placement.gridPeriod = 2;
    return s;
}

// The share mix of the property test (a preset-like room: windows on wall 1 only, a door, a
// skirting band, panels on walls 0 and 2, scatter, grid, fill).
std::vector<ResolvedShare> wallShares()
{
    ResolvedShare w = window(4.0);
    w.placement.walls = { 1 };
    return { w, door(3.0), band(5.0, 0.0f, 0.5f), panels(10.0), scatter(kWallScatter, 5.0),
             grid(kWallGrid, 4.0), fillShare(kWallFill) };
}

std::vector<ResolvedShare> floorShares()
{
    return { share(kFloorCentral, 20.0, PlacementRule::Central), share(kFloorPerimeter, 15.0, PlacementRule::Perimeter),
             scatter(kFloorScatter, 5.0), fillShare(kFloorFill) };
}

std::vector<ResolvedShare> ceilingShares()
{
    return { grid(kCeilingGrid, 40.0), share(kCeilingCentral, 10.0, PlacementRule::Central), fillShare(kCeilingFill) };
}

ShellInput shellInput(const RoomCase& room, uint64_t seed)
{
    ShellInput input;
    input.widthM = room.width;
    input.lengthM = room.length;
    input.heightM = room.height;
    input.floorPlan = FloorPlanSpec { room.walls, room.rotationDegrees };
    input.patchSizeM = room.patch;
    input.seed = seed;
    input.walls = wallShares();
    input.floor = floorShares();
    input.ceiling = ceilingShares();
    return input;
}

struct Surfaces
{
    Polygon2 plan;
    std::vector<WallInfo> walls;
    SurfaceGrid wallGrid, floorGrid, ceilingGrid;
};

Surfaces surfacesOf(const RoomCase& room)
{
    Surfaces s;
    s.plan = makeFloorPlan(room.width, room.length, FloorPlanSpec { room.walls, room.rotationDegrees });
    s.walls = makeWalls(s.plan, room.height, room.patch);
    s.wallGrid = makeWallGrid(s.walls, room.height);
    s.floorGrid = makeHorizontalGrid(s.plan, room.patch, Floor);
    s.ceilingGrid = makeHorizontalGrid(s.plan, room.patch, Ceiling);
    return s;
}

bool hasDiagnostic(const std::vector<Diagnostic>& diagnostics, Diagnostic::Severity severity, std::string_view code,
                   std::string_view path)
{
    return std::any_of(diagnostics.begin(), diagnostics.end(), [&](const Diagnostic& d) {
        return d.severity == severity && d.code == code && d.path == path;
    });
}

bool warnedAbout(const std::vector<Diagnostic>& warnings, std::string_view sharePath)
{
    return std::any_of(warnings.begin(), warnings.end(), [&](const Diagnostic& d) {
        return d.severity == Diagnostic::Severity::Warning && d.path.compare(0, sharePath.size(), sharePath) == 0
               && (d.path.size() == sharePath.size() || d.path[sharePath.size()] == '/');
    });
}

double totalArea(const SurfaceGrid& g)
{
    double sum = 0.0;
    for (const GridCell& cell : g.cells)
        sum += cell.areaM2;
    return sum;
}

double maxCellArea(const SurfaceGrid& g)
{
    double largest = 0.0;
    for (const GridCell& cell : g.cells)
        largest = std::max(largest, cell.areaM2);
    return largest;
}

double areaOf(const SurfaceGrid& g, const DistributionResult& d, uint32_t material)
{
    double sum = 0.0;
    for (std::size_t i = 0; i < g.cells.size(); ++i)
        if (d.cellMaterial[i] == material)
            sum += g.cells[i].areaM2;
    return sum;
}

// Plan 3.6: |achieved - target| <= largest cell area / total area + 0.5 percentage points.
double tolerancePoints(const SurfaceGrid& g)
{
    return maxCellArea(g) / totalArea(g) * 100.0 + 0.5;
}

// Decision P2-05-9 B: openings and panels are allocated as whole elements (panels also in whole
// rows), so their share may deviate by up to half of the largest element:
// max(cell tolerance, half the largest element area / total area * 100). The element size follows
// the documented rule (PlacementRules.h): round(width / column width) x round(height / row height)
// cells, over the walls the share's filter allows.
double shareTolerancePoints(const SurfaceGrid& g, const ResolvedShare& share, std::span<const WallInfo> walls,
                            double heightM)
{
    const double cellTolerance = tolerancePoints(g);
    const PlacementRule rule = share.placement.rule;
    if (g.surface != Wall || walls.empty() || (rule != PlacementRule::Openings && rule != PlacementRule::Panels))
        return cellTolerance;
    const std::vector<int32_t>& filter = share.placement.walls;
    double largest = 0.0;
    for (std::size_t w = 0; w < walls.size(); ++w)
    {
        if (!filter.empty() && std::find(filter.begin(), filter.end(), static_cast<int32_t>(w)) == filter.end())
            continue;
        const WallInfo& wall = walls[w];
        const double columnWidth = wall.lengthM / wall.columns;
        const double rowHeight = heightM / wall.rows;
        const double columns = std::clamp(std::round(share.placement.panelWidthM / columnWidth), 1.0,
                                          static_cast<double>(wall.columns));
        const double rows = std::clamp(std::round(share.placement.panelHeightM / rowHeight), 1.0,
                                       static_cast<double>(wall.rows));
        largest = std::max(largest, columns * columnWidth * rows * rowHeight);
    }
    return std::max(cellTolerance, 0.5 * largest / totalArea(g) * 100.0);
}

/** Checks the share results of one surface; returns the number of shares outside the tolerance.
 *  `walls` and `heightM` describe the wall grid (empty for floor and ceiling). */
int checkShares(const SurfaceGrid& g, std::span<const ResolvedShare> shares, const DistributionResult& d,
                std::string_view surfacePath, std::span<const WallInfo> walls = {}, double heightM = 0.0)
{
    REQUIRE(d.cellMaterial.size() == g.cells.size());
    REQUIRE(d.shares.size() == shares.size());
    const double total = totalArea(g);
    double sum = 0.0;
    int outside = 0;
    for (std::size_t i = 0; i < shares.size(); ++i)
    {
        const ShareResult& r = d.shares[i];
        CHECK(r.materialIndex == shares[i].materialIndex);
        const double achieved = areaOf(g, d, shares[i].materialIndex) / total * 100.0;
        CHECK(r.achievedPercent == Approx(achieved).margin(1e-9));
        sum += r.achievedPercent;
        if (shares[i].fill)
            continue;
        CHECK(r.targetPercent == Approx(shares[i].percent).margin(1e-12));
        const double tolerance = shareTolerancePoints(g, shares[i], walls, heightM);
        if (std::abs(r.achievedPercent - r.targetPercent) > tolerance)
        {
            ++outside;
            const std::string path = std::string(surfacePath) + "/" + std::to_string(i);
            INFO("share " << path << ": target " << r.targetPercent << " %, achieved " << r.achievedPercent
                          << " %, tolerance " << tolerance);
            CHECK(warnedAbout(d.warnings, path));
        }
    }
    CHECK(sum == Approx(100.0).margin(1e-9));
    return outside;
}

/** Index of a wall cell (wall, column, row) in the grid, -1 if missing. */
struct WallCells
{
    std::map<std::array<int32_t, 3>, std::size_t> index;
    explicit WallCells(const SurfaceGrid& g)
    {
        for (std::size_t i = 0; i < g.cells.size(); ++i)
            index[{ g.cells[i].wall, g.cells[i].column, g.cells[i].row }] = i;
    }
    long at(int32_t wall, int32_t column, int32_t row) const
    {
        const auto it = index.find({ wall, column, row });
        return it == index.end() ? -1 : static_cast<long>(it->second);
    }
};

void checkWallRules(const Surfaces& s, std::span<const ResolvedShare> shares, const DistributionResult& d,
                    double heightM)
{
    const SurfaceGrid& g = s.wallGrid;
    const WallCells cells(g);
    const bool bandExhausted = warnedAbout(d.warnings, "/room/walls/2/placement");
    const bool panelsExhausted = warnedAbout(d.warnings, "/room/walls/3/placement");

    for (std::size_t i = 0; i < g.cells.size(); ++i)
    {
        const GridCell& cell = g.cells[i];
        const uint32_t m = d.cellMaterial[i];
        if (m == kBand && !bandExhausted) // band cells lie in the height range (cell centre)
        {
            CHECK(cell.center.y >= 0.0 - 1e-9);
            CHECK(cell.center.y <= 0.5 + 1e-9);
        }
        if (m == kWindow) // wall filter of the windows
            CHECK(cell.wall == 1);
        if (m == kPanel) // wall filter of the panels
            CHECK((cell.wall == 0 || cell.wall == 2));
    }

    // Openings: inside their wall with the corner margin, doors on the floor, no overlaps, and
    // the cells under each opening carry its material.
    const double rowHeight = heightM / s.walls.front().rows;
    for (std::size_t a = 0; a < d.openings.size(); ++a)
    {
        const Opening& o = d.openings[a];
        REQUIRE(o.wall >= 0);
        REQUIRE(o.wall < static_cast<int32_t>(s.walls.size()));
        const WallInfo& wall = s.walls[static_cast<std::size_t>(o.wall)];
        const ResolvedShare& owner = o.kind == OpeningKind::Door ? shares[1] : shares[0];
        CHECK(o.materialIndex == owner.materialIndex);
        CHECK(o.centerAlongM - o.widthM / 2.0 >= owner.placement.cornerMarginM - 1e-9);
        CHECK(o.centerAlongM + o.widthM / 2.0 <= wall.lengthM - owner.placement.cornerMarginM + 1e-9);
        CHECK(o.widthM > 0.0);
        CHECK(o.heightM > 0.0);
        CHECK(o.bottomM + o.heightM <= heightM + 1e-9);
        if (o.kind == OpeningKind::Door)
            CHECK(o.bottomM == 0.0);
        else
            CHECK(o.bottomM > 0.0);
        const double columnWidth = wall.lengthM / wall.columns;
        const int32_t c0 = static_cast<int32_t>(std::lround((o.centerAlongM - o.widthM / 2.0) / columnWidth));
        const int32_t c1 = static_cast<int32_t>(std::lround((o.centerAlongM + o.widthM / 2.0) / columnWidth));
        const int32_t r0 = static_cast<int32_t>(std::lround(o.bottomM / rowHeight));
        const int32_t r1 = static_cast<int32_t>(std::lround((o.bottomM + o.heightM) / rowHeight));
        for (int32_t c = c0; c < c1; ++c)
            for (int32_t r = r0; r < r1; ++r)
            {
                const long cell = cells.at(o.wall, c, r);
                REQUIRE(cell >= 0);
                CHECK(d.cellMaterial[static_cast<std::size_t>(cell)] == o.materialIndex);
            }
        for (std::size_t b = a + 1; b < d.openings.size(); ++b)
        {
            const Opening& p = d.openings[b];
            if (p.wall != o.wall)
                continue;
            const bool separateU = o.centerAlongM + o.widthM / 2.0 <= p.centerAlongM - p.widthM / 2.0 + 1e-9
                                   || p.centerAlongM + p.widthM / 2.0 <= o.centerAlongM - o.widthM / 2.0 + 1e-9;
            const bool separateV = o.bottomM + o.heightM <= p.bottomM + 1e-9 || p.bottomM + p.heightM <= o.bottomM + 1e-9;
            CHECK((separateU || separateV));
        }
    }

    // Panels: every 4-connected component on a wall is a filled rectangle.
    if (!panelsExhausted)
    {
        std::set<std::size_t> seen;
        for (std::size_t i = 0; i < g.cells.size(); ++i)
        {
            if (d.cellMaterial[i] != kPanel || seen.count(i) != 0)
                continue;
            std::vector<std::size_t> stack { i };
            std::vector<std::size_t> component;
            seen.insert(i);
            while (!stack.empty())
            {
                const std::size_t c = stack.back();
                stack.pop_back();
                component.push_back(c);
                const GridCell& cell = g.cells[c];
                const std::array<std::array<int32_t, 2>, 4> steps { { { 1, 0 }, { -1, 0 }, { 0, 1 }, { 0, -1 } } };
                for (const auto& step : steps)
                {
                    const long n = cells.at(cell.wall, cell.column + step[0], cell.row + step[1]);
                    if (n >= 0 && d.cellMaterial[static_cast<std::size_t>(n)] == kPanel
                        && seen.insert(static_cast<std::size_t>(n)).second)
                        stack.push_back(static_cast<std::size_t>(n));
                }
            }
            int32_t minC = 1 << 30, maxC = -1, minR = 1 << 30, maxR = -1;
            for (const std::size_t c : component)
            {
                minC = std::min(minC, g.cells[c].column);
                maxC = std::max(maxC, g.cells[c].column);
                minR = std::min(minR, g.cells[c].row);
                maxR = std::max(maxR, g.cells[c].row);
            }
            INFO("panel component on wall " << g.cells[i].wall << " columns " << minC << ".." << maxC << " rows " << minR
                                            << ".." << maxR);
            CHECK(component.size() == static_cast<std::size_t>((maxC - minC + 1) * (maxR - minR + 1)));
        }
    }
}

double distanceToBoundary(const std::vector<WallInfo>& walls, const glm::dvec2& p)
{
    double best = std::numeric_limits<double>::max();
    for (const WallInfo& wall : walls)
        best = std::min(best, glm::dot(p - wall.start, wall.inwardNormal));
    return best;
}

void checkFloorRules(const Surfaces& s, const DistributionResult& d)
{
    const SurfaceGrid& g = s.floorGrid;
    glm::dvec2 c { 0.0, 0.0 };
    double total = 0.0;
    for (const GridCell& cell : g.cells)
    {
        c += cell.areaM2 * cell.center;
        total += cell.areaM2;
    }
    c /= total;
    // central: every central cell is at least as close to the centroid as any other cell
    // (all cells were free when central ran; ranking on 1e-6 m, hence the margin).
    double maxCentral = 0.0, minOther = std::numeric_limits<double>::max();
    // perimeter: closer to the boundary than every cell that was free when it ran (not central).
    double maxPerimeter = 0.0, minRest = std::numeric_limits<double>::max();
    for (std::size_t i = 0; i < g.cells.size(); ++i)
    {
        const double centre = glm::length(g.cells[i].center - c);
        const double edge = distanceToBoundary(s.walls, g.cells[i].center);
        const uint32_t m = d.cellMaterial[i];
        if (m == kFloorCentral)
            maxCentral = std::max(maxCentral, centre);
        else
            minOther = std::min(minOther, centre);
        if (m == kFloorPerimeter)
            maxPerimeter = std::max(maxPerimeter, edge);
        else if (m != kFloorCentral)
            minRest = std::min(minRest, edge);
    }
    CHECK(maxCentral <= minOther + 2e-6);
    CHECK(maxPerimeter <= minRest + 2e-6);
}

uint64_t hashOf(const DistributionResult& d)
{
    uint64_t h = kFnv1a64OffsetBasis;
    h = fnv1a64(std::string_view(reinterpret_cast<const char*>(d.cellMaterial.data()),
                                 d.cellMaterial.size() * sizeof(uint32_t)),
                h);
    for (const Opening& o : d.openings)
    {
        const std::array<double, 4> values { o.centerAlongM, o.widthM, o.bottomM, o.heightM };
        h = fnv1a64(std::string_view(reinterpret_cast<const char*>(values.data()), sizeof(values)), h);
        h = fnv1a64(std::string_view(reinterpret_cast<const char*>(&o.wall), sizeof(o.wall)), h);
    }
    return h;
}

uint64_t hashOf(const ShellResult& shell)
{
    uint64_t h = kFnv1a64OffsetBasis;
    h = fnv1a64(std::string_view(reinterpret_cast<const char*>(shell.vertices.data()),
                                 shell.vertices.size() * sizeof(Vertex)),
                h);
    h = fnv1a64(std::string_view(reinterpret_cast<const char*>(shell.triangles.data()),
                                 shell.triangles.size() * sizeof(Triangle)),
                h);
    return h;
}

struct Distributed
{
    Result<DistributionResult> walls, floor, ceiling;
};

Distributed distributeAll(const Surfaces& s, const RoomCase& room, const ShellInput& input)
{
    return { distribute(s.wallGrid, input.walls, s.walls, room.height, subSeed(input.seed, "walls")),
             distribute(s.floorGrid, input.floor, s.walls, room.height, subSeed(input.seed, "floor")),
             distribute(s.ceilingGrid, input.ceiling, s.walls, room.height, subSeed(input.seed, "ceiling")) };
}

RoomMesh meshOf(const ShellResult& shell)
{
    RoomMesh mesh;
    mesh.name = "shell";
    mesh.vertices = shell.vertices;
    mesh.triangles = shell.triangles;
    uint32_t maxMaterial = 0;
    for (const Triangle& t : mesh.triangles)
        maxMaterial = std::max(maxMaterial, t.materialId);
    AcousticMaterial material;
    material.name = "Test";
    material.absorption.fill(0.05f);
    material.scattering = 0.5f;
    mesh.materials.assign(maxMaterial + 1, material);
    mesh.recomputeBounds();
    return mesh;
}

double triangleArea(const RoomMesh& mesh, const Triangle& t)
{
    const glm::dvec3 a(mesh.vertices[t.i0].position);
    const glm::dvec3 b(mesh.vertices[t.i1].position);
    const glm::dvec3 c(mesh.vertices[t.i2].position);
    return 0.5 * glm::length(glm::cross(b - a, c - a));
}

// Upper bound for the 800 runs of the property test (P2-05 target 10 s, measured 0.7 to 1.2 s in
// Release). A Debug build takes 9 to 18 s for the same runs, depending on the load of the machine, so
// it gets ten times the budget, like the other timed tests (SceneDocumentTests, JsonGuardTests).
#ifdef NDEBUG
constexpr double kPropertyTestSecondsLimit = 10.0;
#else
constexpr double kPropertyTestSecondsLimit = 100.0;
#endif
} // namespace

TEST_CASE("Distribution: 200 seeds x 4 rooms keep every share in tolerance or warn, and follow the rules",
          "[generator][distribution]")
{
    const auto start = std::chrono::steady_clock::now();
    int runs = 0, outside = 0, warnings = 0;
    for (const RoomCase* room : { &kStudio, &kHall, &kTriangle, &kHeptagon })
    {
        const Surfaces s = surfacesOf(*room);
        REQUIRE_FALSE(s.wallGrid.cells.empty());
        REQUIRE_FALSE(s.floorGrid.cells.empty());
        for (uint64_t seed = 1; seed <= 200; ++seed)
        {
            INFO(room->name << ", seed " << seed);
            const ShellInput input = shellInput(*room, seed);
            const Distributed d = distributeAll(s, *room, input);
            REQUIRE(d.walls.ok());
            REQUIRE(d.floor.ok());
            REQUIRE(d.ceiling.ok());
            outside += checkShares(s.wallGrid, input.walls, *d.walls.value, "/room/walls", s.walls, room->height);
            outside += checkShares(s.floorGrid, input.floor, *d.floor.value, "/room/floor");
            outside += checkShares(s.ceilingGrid, input.ceiling, *d.ceiling.value, "/room/ceiling");
            checkWallRules(s, input.walls, *d.walls.value, room->height);
            checkFloorRules(s, *d.floor.value);
            CHECK(d.floor.value->openings.empty());
            warnings += static_cast<int>(d.walls.value->warnings.size() + d.floor.value->warnings.size()
                                         + d.ceiling.value->warnings.size());
            ++runs;
        }
    }
    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    std::printf("distribution property test: %d runs, %d shares outside the tolerance (warned), %d warnings, %.2f s\n",
                runs, outside, warnings, seconds);
    CHECK(runs == 800);
    CHECK(seconds <= kPropertyTestSecondsLimit);
    // With the element tolerance (decision P2-05-9 B) every share of this mix fits its tolerance;
    // before, the door of N = 7 (whole doors of about 2 m^2 for 2.95 m^2) was warned in every seed.
    CHECK(outside == 0);
}

TEST_CASE("Distribution: the preset-like studio mix stays within the tolerance without warnings for 200 seeds",
          "[generator][distribution]")
{
    const Surfaces s = surfacesOf(kStudio);
    // Hand-checked worked example: walls 69 m^2, cells 0.25 m^2 -> tolerance 0.36 + 0.5 points;
    // 3 windows of 1 m^2 on wall 1 for 4 % (2.76 m^2), one door of 2 m^2 for 3 %, 7 panels of
    // 1 m^2 for 10 %, the band row of 11 m^2 (46 cells minus the door) for 5 %.
    CHECK(tolerancePoints(s.wallGrid) == Approx(0.25 / 69.0 * 100.0 + 0.5));
    // Element tolerance (decision P2-05-9 B): a door of 2 x 4 cells = 2 m^2, half of it 1.449
    // points; a window or panel of 2 x 2 cells = 1 m^2, half of it 0.725 points, below the cell
    // tolerance of 0.862 points, which stays.
    const std::vector<ResolvedShare> mix = wallShares();
    CHECK(shareTolerancePoints(s.wallGrid, mix[1], s.walls, kStudio.height) == Approx(1.0 / 69.0 * 100.0));
    CHECK(shareTolerancePoints(s.wallGrid, mix[0], s.walls, kStudio.height) == tolerancePoints(s.wallGrid));
    CHECK(shareTolerancePoints(s.wallGrid, mix[3], s.walls, kStudio.height) == tolerancePoints(s.wallGrid));
    for (uint64_t seed = 1; seed <= 200; ++seed)
    {
        INFO("seed " << seed);
        const ShellInput input = shellInput(kStudio, seed);
        const Distributed d = distributeAll(s, kStudio, input);
        REQUIRE(d.walls.ok());
        REQUIRE(d.floor.ok());
        REQUIRE(d.ceiling.ok());
        for (const Diagnostic& w : d.walls.value->warnings)
            UNSCOPED_INFO(w.code << " " << w.path << ": " << w.message);
        CHECK(d.walls.value->warnings.empty());
        CHECK(d.floor.value->warnings.empty());
        CHECK(d.ceiling.value->warnings.empty());
        CHECK(checkShares(s.wallGrid, input.walls, *d.walls.value, "/room/walls", s.walls, kStudio.height) == 0);
        std::size_t windows = 0, doors = 0;
        for (const Opening& o : d.walls.value->openings)
            (o.kind == OpeningKind::Door ? doors : windows) += 1;
        CHECK(windows == 3);
        CHECK(doors == 1);
        CHECK(areaOf(s.wallGrid, *d.walls.value, kPanel) == Approx(7.0));
    }
}

TEST_CASE("Distribution: whole doors may miss the share by half a door without a warning (decision P2-05-9 B)",
          "[generator][distribution]")
{
    // N = 7: walls of about 4 m (columns of about 0.5 m), 3.5 m high in rows of 0.5 m, 98.3 m^2.
    // The door share of 3 % (2.95 m^2) can only be met by whole doors of 2 x 4 cells (about
    // 2 m^2), i.e. about 2 % or 4 %: outside the cell tolerance of 0.754 points, within half a
    // door (about 1 point).
    const Surfaces s = surfacesOf(kHeptagon);
    const std::vector<ResolvedShare> mix = wallShares();
    const double cellTolerance = tolerancePoints(s.wallGrid);
    const double doorTolerance = shareTolerancePoints(s.wallGrid, mix[1], s.walls, kHeptagon.height);
    CHECK(cellTolerance == Approx(0.754).margin(0.001));
    CHECK(doorTolerance > 0.95);
    CHECK(doorTolerance < 1.1);
    int beyondCells = 0;
    for (uint64_t seed = 1; seed <= 200; ++seed)
    {
        INFO("seed " << seed);
        const Distributed d = distributeAll(s, kHeptagon, shellInput(kHeptagon, seed));
        REQUIRE(d.walls.ok());
        const ShareResult& doorShare = d.walls.value->shares[1];
        const double deviation = std::abs(doorShare.achievedPercent - doorShare.targetPercent);
        INFO("door share " << doorShare.achievedPercent << " %");
        CHECK(deviation <= doorTolerance);
        beyondCells += deviation > cellTolerance ? 1 : 0;
        CHECK_FALSE(warnedAbout(d.walls.value->warnings, "/room/walls/1"));
    }
    std::printf("door share in N=7: %d of 200 seeds beyond the cell tolerance, all within half a door (%.3f points)\n",
                beyondCells, doorTolerance);
    CHECK(beyondCells > 0); // the case really needs the element tolerance
}

TEST_CASE("Distribution: same seed gives the same assignment, another seed another one", "[generator][distribution]")
{
    for (const RoomCase* room : { &kStudio, &kHeptagon })
    {
        INFO(room->name);
        const Surfaces s = surfacesOf(*room);
        const Distributed a = distributeAll(s, *room, shellInput(*room, 7));
        const Distributed b = distributeAll(s, *room, shellInput(*room, 7));
        const Distributed c = distributeAll(s, *room, shellInput(*room, 8));
        REQUIRE(a.walls.ok());
        REQUIRE(b.walls.ok());
        REQUIRE(c.walls.ok());
        CHECK(hashOf(*a.walls.value) == hashOf(*b.walls.value));
        CHECK(hashOf(*a.floor.value) == hashOf(*b.floor.value));
        CHECK(hashOf(*a.ceiling.value) == hashOf(*b.ceiling.value));
        CHECK(hashOf(*a.walls.value) != hashOf(*c.walls.value)); // scatter differs
        CHECK(hashOf(*a.floor.value) != hashOf(*c.floor.value));

        const Result<ShellResult> s1 = buildRoomShell(shellInput(*room, 7));
        const Result<ShellResult> s2 = buildRoomShell(shellInput(*room, 7));
        const Result<ShellResult> s3 = buildRoomShell(shellInput(*room, 8));
        REQUIRE(s1.ok());
        REQUIRE(s2.ok());
        REQUIRE(s3.ok());
        CHECK(hashOf(*s1.value) == hashOf(*s2.value));
        CHECK(hashOf(*s1.value) != hashOf(*s3.value));
        // The shell uses the documented streams subSeed(seed, "walls" | "floor" | "ceiling").
        REQUIRE(s1.value->openings.size() == a.walls.value->openings.size());
        for (std::size_t i = 0; i < s1.value->openings.size(); ++i)
            CHECK(s1.value->openings[i].centerAlongM == a.walls.value->openings[i].centerAlongM);
    }
}

TEST_CASE("Distribution: openings come first, then band (fixed rule order, not list order)", "[generator][distribution]")
{
    const Surfaces s = surfacesOf(kStudio);
    const std::vector<ResolvedShare> shares { band(10.0, 0.0f, 0.5f), door(2.0), fillShare(kWallFill) };
    const Result<DistributionResult> d = distribute(s.wallGrid, shares, s.walls, 3.0, 99);
    REQUIRE(d.ok());
    REQUIRE(d.value->openings.size() == 1);
    const Opening& o = d.value->openings.front();
    CHECK(o.kind == OpeningKind::Door);
    CHECK(o.bottomM == 0.0);
    // The door's bottom cells are door, not band, although the band is listed first.
    const WallCells cells(s.wallGrid);
    const int32_t c0 = static_cast<int32_t>(std::lround((o.centerAlongM - o.widthM / 2.0) / 0.5));
    CHECK(d.value->cellMaterial[static_cast<std::size_t>(cells.at(o.wall, c0, 0))] == kDoor);
}

TEST_CASE("Distribution: over-determined openings fall back to scatter with a warning", "[generator][distribution]")
{
    const Surfaces s = surfacesOf(kStudio);
    const std::vector<ResolvedShare> shares { window(90.0), fillShare(kWallFill) };
    const Result<DistributionResult> d = distribute(s.wallGrid, shares, s.walls, 3.0, 5);
    REQUIRE(d.ok());
    CHECK(hasDiagnostic(d.value->warnings, Diagnostic::Severity::Warning, "rule_exhausted", "/room/walls/0/placement"));
    CHECK_FALSE(d.value->openings.empty());
    CHECK(std::abs(d.value->shares[0].achievedPercent - 90.0) <= tolerancePoints(s.wallGrid));

    // A real shortfall still warns with the element tolerance (decision P2-05-9 B): limited to
    // wall 1 (5.5 m x 3 m = 16.5 of 69 m^2), 90 % cannot be met; the share gets all of wall 1.
    ResolvedShare onWall1 = window(90.0);
    onWall1.placement.walls = { 1 };
    const std::vector<ResolvedShare> filtered { onWall1, fillShare(kWallFill) };
    const Result<DistributionResult> f = distribute(s.wallGrid, filtered, s.walls, 3.0, 5);
    REQUIRE(f.ok());
    CHECK(f.value->shares[0].achievedPercent == Approx(16.5 / 69.0 * 100.0));
    CHECK(hasDiagnostic(f.value->warnings, Diagnostic::Severity::Warning, "share_tolerance", "/room/walls/0"));
}

TEST_CASE("Distribution: without fill the rest goes to the first share, with a warning", "[generator][distribution]")
{
    const Surfaces s = surfacesOf(kStudio);
    const std::vector<ResolvedShare> shares { share(kFloorCentral, 30.0, PlacementRule::Central),
                                              share(kFloorPerimeter, 20.0, PlacementRule::Perimeter) };
    const Result<DistributionResult> d = distribute(s.floorGrid, shares, s.walls, 3.0, 3);
    REQUIRE(d.ok());
    CHECK(hasDiagnostic(d.value->warnings, Diagnostic::Severity::Warning, "no_fill", "/room/floor"));
    CHECK(d.value->shares[0].achievedPercent == Approx(80.0).margin(tolerancePoints(s.floorGrid)));
    CHECK(d.value->shares[0].achievedPercent + d.value->shares[1].achievedPercent == Approx(100.0));
}

TEST_CASE("Distribution: wall rules on the floor fall back to scatter with a warning", "[generator][distribution]")
{
    const Surfaces s = surfacesOf(kStudio);
    const std::vector<ResolvedShare> shares { band(25.0, 0.0f, 1.0f), fillShare(kFloorFill) };
    const Result<DistributionResult> d = distribute(s.floorGrid, shares, s.walls, 3.0, 3);
    REQUIRE(d.ok());
    CHECK(hasDiagnostic(d.value->warnings, Diagnostic::Severity::Warning, "rule_not_applicable",
                        "/room/floor/0/placement/rule"));
    CHECK(std::abs(d.value->shares[0].achievedPercent - 25.0) <= tolerancePoints(s.floorGrid));
}

TEST_CASE("Distribution: invalid shares are errors with a JSON pointer", "[generator][distribution]")
{
    const Surfaces s = surfacesOf(kStudio);
    const auto errorOf = [&](std::vector<ResolvedShare> shares, const SurfaceGrid& g) {
        return distribute(g, shares, s.walls, 3.0, 1);
    };
    using S = Diagnostic::Severity;

    const auto sum = errorOf({ share(kWallScatter, 60.0, PlacementRule::Scatter), share(kWallGrid, 50.0, PlacementRule::Grid),
                               fillShare(kWallFill) },
                             s.wallGrid);
    CHECK_FALSE(sum.ok());
    CHECK(hasDiagnostic(sum.diagnostics, S::Error, "percent_sum", "/room/walls"));

    CHECK(hasDiagnostic(errorOf({}, s.floorGrid).diagnostics, S::Error, "no_shares", "/room/floor"));
    CHECK(hasDiagnostic(errorOf({ share(kFloorCentral, -1.0, PlacementRule::Central) }, s.floorGrid).diagnostics, S::Error,
                        "out_of_range", "/room/floor/0/percent"));
    CHECK(hasDiagnostic(errorOf({ share(kFloorCentral, std::numeric_limits<double>::quiet_NaN(), PlacementRule::Central) },
                                s.floorGrid)
                            .diagnostics,
                        S::Error, "out_of_range", "/room/floor/0/percent"));
    CHECK(hasDiagnostic(errorOf({ fillShare(kFloorFill), fillShare(kFloorCentral) }, s.floorGrid).diagnostics, S::Error,
                        "multiple_fill", "/room/floor/1/fill"));
    CHECK(hasDiagnostic(errorOf({ band(10.0, 1.0f, 0.5f), fillShare(kWallFill) }, s.wallGrid).diagnostics, S::Error,
                        "out_of_range", "/room/walls/0/placement/heightToM"));
    ResolvedShare badWall = panels(5.0);
    badWall.placement.walls = { 0, 4 };
    CHECK(hasDiagnostic(errorOf({ badWall, fillShare(kWallFill) }, s.wallGrid).diagnostics, S::Error, "out_of_range",
                        "/room/walls/0/placement/walls/1"));
    ResolvedShare badPeriod = grid(kCeilingGrid, 10.0);
    badPeriod.placement.gridPeriod = 0;
    CHECK(hasDiagnostic(errorOf({ badPeriod, fillShare(kCeilingFill) }, s.ceilingGrid).diagnostics, S::Error,
                        "out_of_range", "/room/ceiling/0/placement/gridPeriod"));
    std::vector<ResolvedShare> many(kMaxSharesPerSurface + 1, share(kFloorScatter, 1.0, PlacementRule::Scatter));
    CHECK(hasDiagnostic(errorOf(many, s.floorGrid).diagnostics, S::Error, "too_many_shares", "/room/floor"));
    CHECK(hasDiagnostic(distribute(SurfaceGrid {}, std::vector<ResolvedShare> { fillShare(1) }, s.walls, 3.0, 1).diagnostics,
                        S::Error, "empty_surface", "/room/walls"));

    // The room shell passes the share errors on.
    ShellInput input = shellInput(kStudio, 1);
    input.floor.push_back(share(kFloorScatter, 70.0, PlacementRule::Scatter));
    const Result<ShellResult> shell = buildRoomShell(input);
    CHECK_FALSE(shell.ok());
    CHECK(hasDiagnostic(shell.diagnostics, S::Error, "percent_sum", "/room/floor"));
}

TEST_CASE("Distribution: the percent sum and bands are checked at the scene writer's resolution",
          "[generator][distribution]")
{
    // R3-H2 (P2-11): the same rules as the scene parser, so a scene that reads also builds.
    const Surfaces s = surfacesOf(kStudio);
    using S = Diagnostic::Severity;

    // 7 x 14.2858 = 100.0006 as written: within the 0.001 tolerance (the fill share gets 0 %).
    std::vector<ResolvedShare> seven(7, share(kWallScatter, static_cast<double>(14.2858f), PlacementRule::Scatter));
    seven.push_back(fillShare(kWallFill));
    const Result<DistributionResult> sevenResult = distribute(s.wallGrid, seven, s.walls, 3.0, 1);
    CHECK(sevenResult.ok());
    if (sevenResult.ok())
        CHECK(sevenResult.value->shares.back().targetPercent == 0.0);

    // 16 x 6.2501 = 100.0016: above the tolerance.
    const std::vector<ResolvedShare> sixteen(16, share(kWallScatter, static_cast<double>(6.2501f), PlacementRule::Scatter));
    CHECK(hasDiagnostic(distribute(s.wallGrid, sixteen, s.walls, 3.0, 1).diagnostics, S::Error, "percent_sum",
                        "/room/walls"));

    // A band of 0.00003 m would be written as 0 .. 0; one step of 0.0001 m is a band.
    const std::vector<ResolvedShare> thin { band(10.0, 0.0f, 0.00003f), fillShare(kWallFill) };
    CHECK(hasDiagnostic(distribute(s.wallGrid, thin, s.walls, 3.0, 1).diagnostics, S::Error, "out_of_range",
                        "/room/walls/0/placement/heightToM"));
    const std::vector<ResolvedShare> step { band(10.0, 1.0f, 1.0001f), fillShare(kWallFill) };
    CHECK(distribute(s.wallGrid, step, s.walls, 3.0, 1).ok());
}

TEST_CASE("Room shell: too many triangles are an error", "[generator][distribution]")
{
    ShellInput input = shellInput(kStudio, 1);
    input.widthM = 100.0;
    input.lengthM = 100.0;
    input.heightM = 40.0;
    input.patchSizeM = 0.25; // walls alone: 1600 x 160 cells
    const Result<ShellResult> shell = buildRoomShell(input);
    CHECK_FALSE(shell.ok());
    CHECK(hasDiagnostic(shell.diagnostics, Diagnostic::Severity::Error, "too_many_triangles", "/room/patchSize"));

    input.heightM = 3.0;
    input.patchSizeM = 0.25; // floor alone: 400 x 400 cells, 2 x 2 x 160000 triangles
    const Result<ShellResult> floors = buildRoomShell(input);
    CHECK_FALSE(floors.ok());
    CHECK(hasDiagnostic(floors.diagnostics, Diagnostic::Severity::Error, "too_many_triangles", "/room/patchSize"));

    input.patchSizeM = 1.0; // 2 x 2 x 10000 + 2 x 400 x 3 = 42400 triangles
    const Result<ShellResult> ok = buildRoomShell(input);
    REQUIRE(ok.ok());
    CHECK(ok.value->triangles.size() == 42400);
    CHECK(ok.value->triangles.size() <= kMaxSceneTriangles);
}

TEST_CASE("Room shell: area sum, inward normals, materials and the share report", "[generator][distribution]")
{
    for (const RoomCase* room : { &kStudio, &kHall, &kTriangle, &kHeptagon })
    {
        INFO(room->name);
        const ShellInput input = shellInput(*room, 11);
        const Result<ShellResult> result = buildRoomShell(input);
        REQUIRE(result.ok());
        const ShellResult& shell = *result.value;
        REQUIRE(shell.floorPlan.vertices.size() == static_cast<std::size_t>(room->walls));
        REQUIRE(shell.walls.size() == static_cast<std::size_t>(room->walls));
        CHECK(shell.shares.size() == input.walls.size() + input.floor.size() + input.ceiling.size());
        CHECK(shell.shares.front().surface == Wall);
        CHECK(shell.shares.back().surface == Ceiling);

        // Area of the triangles = perimeter x height + 2 x floor area (own sums from the vertices).
        double perimeter = 0.0, floorArea = 0.0;
        const auto& v = shell.floorPlan.vertices;
        for (std::size_t i = 0; i < v.size(); ++i)
        {
            const glm::dvec2& a = v[i];
            const glm::dvec2& b = v[(i + 1) % v.size()];
            perimeter += glm::length(b - a);
            floorArea += 0.5 * (a.y * b.x - a.x * b.y);
        }
        const RoomMesh mesh = meshOf(shell);
        double area = 0.0;
        std::set<uint32_t> materials;
        for (const Triangle& t : shell.triangles)
        {
            REQUIRE(t.i0 < shell.vertices.size());
            REQUIRE(t.i1 < shell.vertices.size());
            REQUIRE(t.i2 < shell.vertices.size());
            area += triangleArea(mesh, t);
            materials.insert(t.materialId);
        }
        CHECK(area == Approx(perimeter * room->height + 2.0 * floorArea).epsilon(1e-4));
        for (const uint32_t m : materials)
            CHECK(((m >= 10 && m <= 16) || (m >= 20 && m <= 23) || (m >= 30 && m <= 32)));
        CHECK(materials.count(kWallFill) == 1);
        CHECK(materials.count(kFloorCentral) == 1);
        CHECK(materials.count(kCeilingGrid) == 1);

        // Normals point into the room and agree with the winding of every non-degenerate triangle
        // (so RoomMesh::recomputeNormals() keeps them).
        const glm::dvec2 c = centroid(shell.floorPlan);
        const glm::vec3 inside(static_cast<float>(c.x), static_cast<float>(room->height / 2.0), static_cast<float>(c.y));
        bool inward = true, agree = true;
        for (const Vertex& vertex : shell.vertices)
            inward = inward && glm::dot(vertex.normal, inside - vertex.position) > 0.0f;
        for (const Triangle& t : shell.triangles)
        {
            const glm::vec3& p0 = shell.vertices[t.i0].position;
            const glm::vec3 n = glm::cross(shell.vertices[t.i1].position - p0, shell.vertices[t.i2].position - p0);
            if (glm::length(n) <= 1e-8f)
                continue;
            const glm::vec3 unit = glm::normalize(n);
            for (const uint32_t i : { t.i0, t.i1, t.i2 })
                agree = agree && glm::dot(unit, shell.vertices[i].normal) > 0.9999f;
        }
        CHECK(inward);
        CHECK(agree);
        CHECK(mesh.bounds.min.y == 0.0f);
        CHECK(mesh.bounds.max.y == static_cast<float>(room->height));
        std::printf("shell %s: %zu triangles, %zu vertices, %zu openings\n", room->name, shell.triangles.size(),
                    shell.vertices.size(), shell.openings.size());
    }
}

namespace
{
struct LeakResult
{
    long escaped = 0;
    long outside = 0;
    std::size_t segments = 0;
};

constexpr int kLeakRays = 4096;
constexpr int kLeakBounces = 2;

LeakResult traceLeaks(const RoomMesh& mesh, const Polygon2& plan, double width, double length, double height)
{
    CpuRaytracer raytracer(3); // fixed thread count (a 3-core slot, resource rules)
    REQUIRE(raytracer.setScene(mesh));
    const glm::dvec2 c = centroid(plan);
    TraceRequest request;
    request.emitters.sources = { Emitter { glm::vec3(static_cast<float>(c.x + 0.07 * width), static_cast<float>(0.37 * height),
                                                     static_cast<float>(c.y - 0.05 * length)),
                                           glm::vec3(0.0f, 0.0f, -1.0f), MicrophonePattern::Omnidirectional } };
    request.emitters.receivers = { Emitter { glm::vec3(static_cast<float>(c.x - 0.1 * width), static_cast<float>(0.55 * height),
                                                       static_cast<float>(c.y + 0.08 * length)),
                                             glm::vec3(0.0f, 0.0f, 1.0f), MicrophonePattern::Omnidirectional } };
    request.raysPerSource = kLeakRays;
    request.maxBounces = kLeakBounces;
    request.maxSeconds = 0.5;
    request.recordRayPaths = true;
    EnergyResponse response;
    std::vector<RaySegment> paths;
    const bool traced = raytracer.trace(request, response, &paths);
    INFO(raytracer.getLastError());
    REQUIRE(traced);

    LeakResult result;
    std::array<long, kLeakBounces + 1> perBounce {};
    const glm::vec3 lo = mesh.bounds.min - glm::vec3(1e-3f);
    const glm::vec3 hi = mesh.bounds.max + glm::vec3(1e-3f);
    for (const RaySegment& segment : paths)
    {
        if (segment.reflectionIndex < 0)
            continue; // helper segment to a receiver
        ++result.segments;
        if (segment.reflectionIndex <= kLeakBounces)
            ++perBounce[static_cast<std::size_t>(segment.reflectionIndex)];
        for (const float* p : { segment.start, segment.end })
            for (int axis = 0; axis < 3; ++axis)
                if (!std::isfinite(p[axis]) || p[axis] < lo[axis] || p[axis] > hi[axis])
                    ++result.outside;
    }
    // Absorption 0.05 never ends a path early: every ray that stays inside records one segment
    // per hit (bounce 0..2); an escaping ray hits nothing and records no further segment.
    for (const long count : perBounce)
        result.escaped += kLeakRays - count;
    return result;
}
} // namespace

TEST_CASE("Room shell: no ray escapes (leak test, CPU raytracer, 4096 rays, 2 bounces)",
          "[generator][distribution][leak]")
{
    const RoomCase kPentagon { "N=5", 9.0, 8.0, 3.0, 5, 10.0f, 0.5 };
    const RoomCase kOctagon { "N=8", 12.0, 10.0, 4.0, 8, 0.0f, 0.5 };
    const RoomCase kAtrium { "atrium", 18.0, 28.0, 11.0, 8, 0.0f, 1.0 };
    for (const RoomCase* room : { &kTriangle, &kPentagon, &kOctagon, &kStudio, &kAtrium })
    {
        INFO(room->name);
        const Result<ShellResult> shell = buildRoomShell(shellInput(*room, 3));
        REQUIRE(shell.ok());
        const RoomMesh mesh = meshOf(*shell.value);
        const LeakResult leaks = traceLeaks(mesh, shell.value->floorPlan, room->width, room->length, room->height);
        std::printf("leak test %s: %zu triangles, %zu path segments, %ld escaped, %ld endpoints outside\n", room->name,
                    mesh.triangles.size(), leaks.segments, leaks.escaped, leaks.outside);
        CHECK(leaks.escaped == 0);
        CHECK(leaks.outside == 0);
        CHECK(leaks.segments == static_cast<std::size_t>(kLeakRays * (kLeakBounces + 1)));
    }

    // Sensitivity: the same check finds a hole of about 1.5 x 1.5 m in wall 0 of the studio.
    const Result<ShellResult> studio = buildRoomShell(shellInput(kStudio, 3));
    REQUIRE(studio.ok());
    RoomMesh holed = meshOf(*studio.value);
    const WallInfo& wall = studio.value->walls.front();
    const glm::dvec2 middle = 0.5 * (wall.start + wall.end);
    std::vector<Triangle> kept;
    for (const Triangle& t : holed.triangles)
    {
        const glm::dvec3 centre = (glm::dvec3(holed.vertices[t.i0].position) + glm::dvec3(holed.vertices[t.i1].position)
                                   + glm::dvec3(holed.vertices[t.i2].position))
                                  / 3.0;
        const glm::dvec2 xz(centre.x, centre.z);
        const bool onWall0 = std::abs(glm::dot(xz - wall.start, wall.inwardNormal)) < 1e-4;
        if (onWall0 && glm::length(xz - middle) < 0.75 && std::abs(centre.y - 1.5) < 0.75)
            continue;
        kept.push_back(t);
    }
    REQUIRE(kept.size() < holed.triangles.size());
    holed.triangles = kept;
    const LeakResult leaks = traceLeaks(holed, studio.value->floorPlan, kStudio.width, kStudio.length, kStudio.height);
    std::printf("leak test studio with a hole: %ld escaped\n", leaks.escaped);
    CHECK(leaks.escaped > 0);
}
