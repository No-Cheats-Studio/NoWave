// Input of one simulation besides the room and the sample rate: emitter types, placements and
// ray settings. Plain data, produced by the host (the plugin builds it from its parameters) and
// turned into Engine emitters (makeEmitterLayout) and simulation settings.
#pragma once

#include <nowave/sim/EmitterLayout.h>
#include <nowave/types.h>

namespace nowave
{
/**
 * Emitter types and poses (EmitterTypeSetup, expanded by makeEmitterLayout) plus ray settings.
 * Defaults match the plugin's parameter defaults. The worker clamps rayCount to
 * [kMinRayCount, kMaxRayCount], rayBounces to [0, kMaxRayBounces] and enum values to their range.
 */
struct SimulationSetup : EmitterTypeSetup
{
    int rayCount { kDefaultRayCount }; // rays per source
    int rayBounces { kDefaultRayBounces };
    bool recordRayPaths { true }; // capture ray segments for visualisation
};
} // namespace nowave
