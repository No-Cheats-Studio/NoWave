// IR length from the energy decay (phase-1 plan 3.6, decision E2).
#pragma once

#include <nowave/EnergyResponse.h>

#include <cstddef>

namespace nowave
{
struct IrLength
{
    int samples = 0;         // length of every path in samples
    bool truncated = false;  // the natural length exceeded the cap or the memory budget
};

/**
 * Length at which all paths and bands have fallen below `dynamicRangeDb` under the global
 * maximum of the histograms, plus 10 %. Never shorter than 0.1 s (direct-sound delays included),
 * at most `capSeconds`, and at most `budgetBytes` for `routes` paths of floats. `truncated` is set
 * when the cap or the budget made the result shorter than the natural length.
 */
IrLength estimateIrLength(const EnergyResponse& energy, double dynamicRangeDb, double capSeconds,
                          std::size_t budgetBytes, int routes, double sampleRate);
} // namespace nowave
