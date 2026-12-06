// IR length from the energy decay (phase-1 plan 3.6, decision E2) and the statistical
// continuation of the late decay (phase-5 P5-07b, decision P5-Q11 A2).
#pragma once

#include <nowave/EnergyResponse.h>
#include <nowave/types.h>

#include <array>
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

/** Statistical late decay of a room, the input of continueDecay. */
struct DecayContinuation
{
    std::array<double, kBandCount> t60Seconds {}; // decay per band; <= 0 or not finite: band stays as traced
    double meanFreeTimeSeconds = 0.0;             // mean free path / speed of sound; <= 0: nothing continued
};

/**
 * Continues the late decay of every histogram where the traced reflection orders run out
 * (hybrid reverberation: the early part is traced, the late part statistical). With
 * N = energy.bounces and the mean free time tau, arrivals until about (N - 3) tau carry all
 * reflection orders, later ones lack the orders above N and fall off too fast. Per path and band:
 * - window [tFrom, tTo] = [max(K - 2, 0) tau, K tau] with K = max(N - 3, N / 2): the last two mean
 *   free times with all orders, at least kMinFitBins bins (widened towards earlier bins), shifted
 *   behind the first bin with energy if that comes later;
 * - anchor: the exponential A exp(-k t), k = 6 ln(10) / T60, t = bin centre, whose energy in the
 *   window equals the traced energy there (energy-preserving fit with a fixed slope, so the
 *   continuation starts at the level of the traced decay);
 * - from the window's end on every bin becomes max(bin, A exp(-k t)) while the exponential lies
 *   above `dynamicRangeDb` under the maximum of all histograms (the threshold of
 *   estimateIrLength), up to the last bin. Single strong taps stay as they are.
 * Bins before the window's end are not changed. A histogram stays as it is if N < 1, tau or its
 * band's T60 is not positive and finite, or it has no energy in the window. The direct sound is
 * not touched. Deterministic; allocates nothing. Returns the number of continued histograms.
 */
int continueDecay(EnergyResponse& energy, const DecayContinuation& continuation, double dynamicRangeDb) noexcept;

/** Smallest fit window of continueDecay in bins. */
inline constexpr int kMinFitBins = 8;
} // namespace nowave
