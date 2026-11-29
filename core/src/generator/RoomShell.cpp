// Room shell (phase-2 plan 3.6; P2-05): floor plan -> surface grids -> distribution -> triangles.
//
// - Input checks against GeneratorLimits.h with JSON pointers into the scene document
//   ("/room/width", ...); the triangle limit is checked before any distribution (cheap bounds
//   first, then the exact count of the grids), code "too_many_triangles" at "/room/patchSize".
// - Streams subSeed(seed, "walls" | "floor" | "ceiling").
// - Walls: one vertex grid per wall ((columns + 1) x (rows + 1)), the corner columns use the exact
//   floor-plan vertices, so neighbouring walls meet without gaps. Floor and ceiling: one fan per
//   clipped cell. Normals point into the room and agree with the winding (RoomMesh::
//   recomputeNormals() keeps them). T-junctions remain where wall columns meet floor cells
//   (plan 3.6, R4); the leak test covers them.
// - Warnings of the three surfaces are concatenated (walls, floor, ceiling) in
//   ShellResult::warnings; Result::diagnostics carries errors only.
#include "generator/RoomShell.h"

#include "generator/Distribution.h"
#include "generator/FloorPlan.h"
#include "generator/PlacementRules.h"
#include "generator/Random.h"
#include "generator/SurfaceGrid.h"

#include <nowave/generator/GeneratorLimits.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>

namespace nowave::generator
{
namespace
{
bool inRange(double value, double lo, double hi) noexcept
{
    return std::isfinite(value) && value >= lo && value <= hi;
}

std::string text(double value)
{
    char buffer[32];
    std::snprintf(buffer, sizeof(buffer), "%.4g", value);
    return buffer;
}

void validate(const ShellInput& input, std::vector<Diagnostic>& errors)
{
    const auto check = [&](bool ok, const char* path, std::string message) {
        if (!ok)
            errors.push_back(Diagnostic::error("out_of_range", path, std::move(message)));
    };
    const std::string widthRange = text(kMinRoomWidthM) + " to " + text(kMaxRoomWidthM) + " m";
    check(inRange(input.widthM, kMinRoomWidthM, kMaxRoomWidthM), "/room/width", "width must be " + widthRange);
    check(inRange(input.lengthM, kMinRoomWidthM, kMaxRoomWidthM), "/room/length", "length must be " + widthRange);
    check(inRange(input.heightM, kMinRoomHeightM, kMaxRoomHeightM), "/room/height",
          "height must be " + text(kMinRoomHeightM) + " to " + text(kMaxRoomHeightM) + " m");
    check(input.floorPlan.walls >= kMinFloorPlanWalls && input.floorPlan.walls <= kMaxFloorPlanWalls,
          "/room/floorPlan/walls",
          "the floor plan needs " + std::to_string(kMinFloorPlanWalls) + " to " + std::to_string(kMaxFloorPlanWalls)
              + " walls");
    check(inRange(input.floorPlan.rotationDegrees, -kMaxFloorPlanRotationDegrees, kMaxFloorPlanRotationDegrees),
          "/room/floorPlan/rotationDegrees", "rotation must be -360 to 360 degrees");
    check(inRange(input.patchSizeM, kMinPatchSizeM, kMaxPatchSizeM), "/room/patchSize",
          "patch size must be " + text(kMinPatchSizeM) + " to " + text(kMaxPatchSizeM) + " m");
}

Diagnostic tooManyTriangles(double triangles)
{
    return Diagnostic::error("too_many_triangles", "/room/patchSize",
                             "the room shell needs at least " + text(triangles) + " triangles (at most "
                                 + std::to_string(kMaxSceneTriangles) + "); use a larger patch size");
}

void appendErrors(const std::vector<Diagnostic>& from, std::vector<Diagnostic>& to)
{
    for (const Diagnostic& d : from)
        if (d.severity == Diagnostic::Severity::Error)
            to.push_back(d);
}

glm::vec3 toFloat(const glm::dvec2& xz, double y) noexcept
{
    return { static_cast<float>(xz.x), static_cast<float>(y), static_cast<float>(xz.y) };
}
} // namespace

Result<ShellResult> buildRoomShell(const ShellInput& input)
{
    std::vector<Diagnostic> errors;
    validate(input, errors);
    if (!errors.empty())
    {
        Result<ShellResult> failed;
        failed.diagnostics = std::move(errors);
        return failed;
    }

    ShellResult shell;
    shell.floorPlan = makeFloorPlan(input.widthM, input.lengthM, input.floorPlan);
    shell.walls = makeWalls(shell.floorPlan, input.heightM, input.patchSizeM);
    if (shell.floorPlan.vertices.size() < 3 || shell.walls.size() != shell.floorPlan.vertices.size())
        return Result<ShellResult>::failure(Diagnostic::error("internal", "/room", "the floor plan could not be built"));

    // Cheap lower bounds first, before any grid is built: 2 triangles per wall cell, and at least
    // one triangle per floor/ceiling cell, of which there are at least polygon area / patch^2; a
    // regular N-gon scaled into its bounding box covers at least 0.46 of it (N = 3 at 15 degrees).
    double wallCells = 0.0;
    for (const WallInfo& wall : shell.walls)
        wallCells += static_cast<double>(wall.columns) * static_cast<double>(wall.rows);
    const double floorCells = 0.46 * input.widthM * input.lengthM / (input.patchSizeM * input.patchSizeM);
    const double limit = static_cast<double>(kMaxSceneTriangles);
    if (2.0 * wallCells + 2.0 * floorCells > limit)
        return Result<ShellResult>::failure(tooManyTriangles(2.0 * wallCells + 2.0 * floorCells));

    const SurfaceGrid wallGrid = makeWallGrid(shell.walls, input.heightM);
    const SurfaceGrid floorGrid = makeHorizontalGrid(shell.floorPlan, input.patchSizeM, Floor);
    SurfaceGrid ceilingGrid = floorGrid;
    ceilingGrid.surface = Ceiling;

    std::size_t horizontalTriangles = 0;
    for (const GridCell& cell : floorGrid.cells)
        horizontalTriangles += cell.outline.size() - 2;
    const std::size_t triangleCount = 2 * wallGrid.cells.size() + 2 * horizontalTriangles;
    if (triangleCount > kMaxSceneTriangles)
        return Result<ShellResult>::failure(tooManyTriangles(static_cast<double>(triangleCount)));

    const Result<DistributionResult> wallMix =
        distribute(wallGrid, input.walls, shell.walls, input.heightM, subSeed(input.seed, "walls"));
    const Result<DistributionResult> floorMix =
        distribute(floorGrid, input.floor, shell.walls, input.heightM, subSeed(input.seed, "floor"));
    const Result<DistributionResult> ceilingMix =
        distribute(ceilingGrid, input.ceiling, shell.walls, input.heightM, subSeed(input.seed, "ceiling"));
    appendErrors(wallMix.diagnostics, errors);
    appendErrors(floorMix.diagnostics, errors);
    appendErrors(ceilingMix.diagnostics, errors);
    if (!errors.empty() || !wallMix.value || !floorMix.value || !ceilingMix.value)
    {
        Result<ShellResult> failed;
        failed.diagnostics = std::move(errors);
        if (failed.diagnostics.empty())
            failed.diagnostics.push_back(Diagnostic::error("internal", "/room", "the distribution failed"));
        return failed;
    }

    // Walls: shared vertices within each wall, cells row-major like the wall grid.
    std::size_t vertexCount = 0;
    for (const WallInfo& wall : shell.walls)
        vertexCount += static_cast<std::size_t>(wall.columns + 1) * static_cast<std::size_t>(wall.rows + 1);
    for (const GridCell& cell : floorGrid.cells)
        vertexCount += 2 * cell.outline.size();
    shell.vertices.reserve(vertexCount);
    shell.triangles.reserve(triangleCount);

    std::size_t cellIndex = 0;
    for (const WallInfo& wall : shell.walls)
    {
        const glm::vec3 normal(static_cast<float>(wall.inwardNormal.x), 0.0f, static_cast<float>(wall.inwardNormal.y));
        const uint32_t base = static_cast<uint32_t>(shell.vertices.size());
        const uint32_t stride = static_cast<uint32_t>(wall.columns + 1);
        for (int32_t row = 0; row <= wall.rows; ++row)
        {
            const double y = gridLine(input.heightM, row, wall.rows);
            for (int32_t column = 0; column <= wall.columns; ++column)
            {
                glm::dvec2 xz = wall.start;
                if (column == wall.columns)
                    xz = wall.end;
                else if (column > 0)
                    xz = wall.start + (wall.end - wall.start) * gridLine(1.0, column, wall.columns);
                shell.vertices.push_back(Vertex { toFloat(xz, y), normal });
            }
        }
        for (int32_t row = 0; row < wall.rows; ++row)
            for (int32_t column = 0; column < wall.columns; ++column)
            {
                const uint32_t a = base + static_cast<uint32_t>(row) * stride + static_cast<uint32_t>(column);
                const uint32_t b = a + 1;          // next column, same row
                const uint32_t d = a + stride;     // same column, next row
                const uint32_t c = d + 1;
                const uint32_t material = wallMix.value->cellMaterial[cellIndex++];
                // (A, D, C) and (A, C, B): cross product along the inward normal.
                shell.triangles.push_back(Triangle { a, d, c, material });
                shell.triangles.push_back(Triangle { a, c, b, material });
            }
    }

    // Floor (normal +y, outline order) and ceiling (normal -y, reversed fans).
    const glm::vec3 up(0.0f, 1.0f, 0.0f);
    for (int pass = 0; pass < 2; ++pass)
    {
        const bool isFloor = pass == 0;
        const DistributionResult& distribution = isFloor ? *floorMix.value : *ceilingMix.value;
        const double y = isFloor ? 0.0 : input.heightM;
        for (std::size_t i = 0; i < floorGrid.cells.size(); ++i)
        {
            const GridCell& cell = floorGrid.cells[i];
            const uint32_t base = static_cast<uint32_t>(shell.vertices.size());
            for (const glm::dvec2& p : cell.outline)
                shell.vertices.push_back(Vertex { toFloat(p, y), isFloor ? up : -up });
            const uint32_t material = distribution.cellMaterial[i];
            for (uint32_t k = 1; k + 1 < static_cast<uint32_t>(cell.outline.size()); ++k)
                shell.triangles.push_back(isFloor ? Triangle { base, base + k, base + k + 1, material }
                                                  : Triangle { base, base + k + 1, base + k, material });
        }
    }

    shell.openings = wallMix.value->openings;
    for (const Result<DistributionResult>* d : { &wallMix, &floorMix, &ceilingMix })
    {
        shell.shares.insert(shell.shares.end(), d->value->shares.begin(), d->value->shares.end());
        shell.warnings.insert(shell.warnings.end(), d->value->warnings.begin(), d->value->warnings.end());
    }

    Result<ShellResult> done;
    done.value = std::move(shell);
    return done;
}
} // namespace nowave::generator
