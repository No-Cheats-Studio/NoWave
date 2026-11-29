// Level normalisation of synthesised impulse responses (phase-1 plan 3.6, decision E1).
#pragma once

#include <nowave/ImpulseResponseSet.h>

namespace nowave
{
enum class NormalizationMode
{
    None,        // leave the energy as the simulation produced it
    PerReceiver  // for every receiver m: sum over sources k of ||h_km||^2 = 1
};

/** Scales the paths in place. Receivers without any energy stay silent. */
void normalize(ImpulseResponseSet& irs, NormalizationMode mode);
} // namespace nowave
