// Level normalisation of synthesised impulse responses (phase-1 plan 3.6, decision E1; groups:
// phase-3 P3-02, decision P3-Q2).
#pragma once

#include <nowave/ImpulseResponseSet.h>

#include <cstdint>
#include <span>

namespace nowave
{
enum class NormalizationMode
{
    None,        // leave the energy as the simulation produced it
    PerReceiver  // for every receiver m and source group g: sum over the sources k of g of ||h_km||^2 = 1
};

/**
 * Scales the paths in place. A receiver (or a group at a receiver) without any energy stays silent.
 *
 * groupOfSource assigns every source to a source group (any value; in the engine the main input is
 * group 0 and sidechain n is group n). Empty means every source is in group 0, which is the
 * phase-1 behaviour bit for bit: the summed energy of all sources at a receiver becomes 1. With
 * groups every group reaches each receiver with the energy 1 on its own (level neutral per source,
 * P3-Q2), so adding a sidechain does not change the level of the main input. Otherwise the size
 * must be irs.numSources: std::invalid_argument (nothing changed) for any other size.
 */
void normalize(ImpulseResponseSet& irs, NormalizationMode mode, std::span<const std::uint8_t> groupOfSource = {});
} // namespace nowave
