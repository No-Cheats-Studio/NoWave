// Room shell (phase-2 plan 3.6): floor plan -> surface grids -> distribution -> triangles.
// Private to nowave_generator; frozen after P2-01 (implementation: P2-05).
#pragma once

#include "generator/GeneratorTypes.h"

namespace nowave::generator
{
/**
 * Builds walls, floor and ceiling of `input` with the materials of its shares. The streams are
 * subSeed(input.seed, "walls" | "floor" | "ceiling"). Normals point into the room (for the
 * viewport; the ray tracer is two-sided). T-junctions at wall/floor edges are allowed (leak test
 * in P2-07). Fails for invalid input or share errors (see distribute()). Deterministic.
 */
Result<ShellResult> buildRoomShell(const ShellInput& input);
} // namespace nowave::generator
