// Material distribution over a surface grid (phase-2 plan 3.6).
// Private to nowave_generator; frozen after P2-01 (implementation: P2-05).
#pragma once

#include "generator/GeneratorTypes.h"
#include "generator/SurfaceGrid.h"

#include <span>
#include <vector>

namespace nowave::generator
{
struct DistributionResult
{
    std::vector<uint32_t> cellMaterial; // material index per grid cell (same order as grid.cells)
    std::vector<Opening> openings;      // windows and doors placed by the "openings" rule (walls)
    std::vector<ShareResult> shares;    // one per share, in list order
    std::vector<Diagnostic> warnings;   // tolerance exceeded, remainder without fill, ...
};

/**
 * Assigns the shares to the cells of `grid`:
 * - fixed rule order openings -> band -> panels -> grid -> central -> perimeter -> scatter -> fill,
 *   list order within a rule; each rule ranks its candidate cells by its rule value and breaks
 *   ties with `seed`; it takes cells greedily while the excess stays below the shortfall;
 * - exhausted candidates: the rest via scatter, with a warning;
 * - tolerance per share (decision P2-05-9 B): |achieved - target| <= max(largest cell area / total
 *   area * 100 + 0.5, half the share's largest opening or panel area / total area * 100) points,
 *   else a warning; without a fill share the rest stays with the first share's material (warning).
 * Fails for an empty share list or a percent sum above 100.
 * `walls` and `heightM` serve the wall rules (band, panels, openings, `walls: [...]`).
 * Deterministic for equal input; single-threaded; thread-safe for distinct outputs.
 */
Result<DistributionResult> distribute(const SurfaceGrid& grid, std::span<const ResolvedShare> shares,
                                      std::span<const WallInfo> walls, double heightM, uint64_t seed);
} // namespace nowave::generator
