// Rule values of the material distribution (phase-2 plan 3.6), used by Distribution.cpp.
// Private to nowave_generator. Stub from P2-01; P2-05 implements it and may change these
// declarations (not frozen).
#pragma once

#include "generator/GeneratorTypes.h"
#include "generator/Random.h"
#include "generator/SurfaceGrid.h"

#include <cstddef>
#include <span>
#include <vector>

namespace nowave::generator
{
/** Position of a rule in the order openings, band, panels, grid, central, perimeter, scatter, fill. */
int ruleOrder(PlacementRule rule) noexcept;

/** Candidate cells of `share` on `grid`, best first; ties broken with `random`. */
std::vector<std::size_t> rankCandidates(const SurfaceGrid& grid, const ResolvedShare& share,
                                        std::span<const WallInfo> walls, double heightM, SplitMix64& random);
} // namespace nowave::generator
