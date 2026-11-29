// Placement rules of the material distribution (phase-2 plan 3.6) and the grid helpers shared by
// the surface grid, the distribution and the room shell. Private to nowave_generator; not frozen
// (P2-05 owns it).
//
// Rules rank candidates by a rule value; ties are broken by a random key from the share's stream,
// then by the candidate index (stable and deterministic). Rule values are rounded to 1e-6 m before
// they are compared, so that symmetric cells tie exactly instead of by rounding noise (plan R5).
//
//   band       wall cells whose centre height lies in [heightFromM, heightToM], ranked by the
//              distance to the band's middle line
//   panels     panels of round(panelWidthM / column width) x round(panelHeightM / row height) cells
//              from row round(heightFromM / row height), round(spacingM / column width) cells apart
//              (at least 1 if spacingM > 0), centred on each wall; all panels tie
//   openings   windows (from row round(sillM / row height)) or doors (from the floor) of
//              round(panelWidthM / ...) x round(panelHeightM / ...) cells, at least
//              ceil(cornerMarginM / column width) cells from both wall ends and at least one cell
//              (round(spacingM / column width)) apart, centred on each wall; all openings tie
//   grid       phase (column + row) mod gridPeriod: phase 0 first (period 2 = checkerboard), then
//              the further phases
//   central    distance of the cell centre to the surface centroid (walls: to the wall's centre)
//   perimeter  distance of the cell centre to the boundary (walls: to the wall's edges)
// Panels may be taken partially in whole rows from the bottom (a partial panel stays a rectangle);
// openings only as a whole. scatter and fill do not rank (Distribution.cpp).
#pragma once

#include "generator/GeneratorTypes.h"
#include "generator/Random.h"
#include "generator/SurfaceGrid.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace nowave::generator
{
/** Line `index` of `count` equal parts of [0, extent]: exactly 0 and `extent` at the ends. */
double gridLine(double extent, int32_t index, int32_t count) noexcept;

struct GridSize
{
    int32_t columns = 0;
    int32_t rows = 0;
};

/**
 * Columns and rows of the floor/ceiling grid over the bounding box: ceil(extent / patch) (with a
 * 1e-9 allowance against rounding), clamped to [1, 2^30]; {0, 0} for invalid input.
 */
GridSize horizontalGridSize(double minX, double maxX, double minZ, double maxZ, double patchSizeM) noexcept;

/** Position of a rule in the order openings, band, panels, grid, central, perimeter, scatter, fill. */
int ruleOrder(PlacementRule rule) noexcept;

/** Band, panels and openings only apply to walls. */
bool isWallRule(PlacementRule rule) noexcept;

/** Lookups of one grid for the rules, built once per distribute() call. */
class GridTopology
{
public:
    /** `walls` and `heightM` describe the wall grid (ignored for floor and ceiling grids). */
    GridTopology(const SurfaceGrid& grid, std::span<const WallInfo> walls, double heightM);

    const SurfaceGrid& grid() const noexcept { return grid_; }
    bool isWallGrid() const noexcept { return grid_.surface == Wall; }
    std::span<const WallInfo> walls() const noexcept { return walls_; }
    double heightM() const noexcept { return heightM_; }

    /** Cell index of (wall, column, row); wall = -1 for floor and ceiling. -1 if there is none. */
    std::ptrdiff_t cellAt(int32_t wall, int32_t column, int32_t row) const noexcept;

    /** 4-neighbours of a cell; on walls also across the corner to the next wall (same row). */
    std::span<const std::size_t> neighbours(std::size_t cell) const noexcept;

    /** Area centroid of the whole surface (floor and ceiling grids). */
    glm::dvec2 centroid() const noexcept { return centroid_; }

private:
    struct Key
    {
        int32_t wall, column, row;
        std::size_t cell;
    };

    const SurfaceGrid& grid_;
    std::span<const WallInfo> walls_;
    double heightM_;
    std::vector<Key> sorted_;                // sorted by (wall, column, row)
    std::vector<std::size_t> neighbourStart_; // CSR offsets, size cells + 1
    std::vector<std::size_t> neighbourList_;
    glm::dvec2 centroid_ { 0.0, 0.0 };
};

/** One unit of allocation: a cell, or a panel or opening (cells row-major from the bottom row). */
struct Candidate
{
    std::vector<std::size_t> cells;
    int32_t rowLength = 0;          // > 0: may be taken partially in whole rows of this many cells
    std::optional<Opening> opening; // windows and doors
};

/**
 * Candidates of `share` (rule band, panels, openings, grid, central or perimeter) on the grid,
 * best first. Only cells with available[cell] != 0 (free and allowed by the wall filter) are used;
 * panels and openings with an unavailable cell are left out. Draws one random key per candidate
 * from `random`. Returns nothing for scatter and fill.
 */
std::vector<Candidate> rankCandidates(const GridTopology& topology, const ResolvedShare& share,
                                      std::span<const uint8_t> available, SplitMix64& random);
} // namespace nowave::generator
