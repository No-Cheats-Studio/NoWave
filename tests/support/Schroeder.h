// Reverberation time from an impulse response (Schroeder backward integration + linear fit).
#pragma once

#include <span>
#include <vector>

namespace nowave::test
{
/**
 * Energy decay curve in dB: backward-integrated squared IR, normalised to 0 dB at the first
 * sample. Empty if the IR is empty or carries no energy.
 */
std::vector<double> energyDecayCurveDb(std::span<const float> ir);

/**
 * T60 in seconds, extrapolated from a least-squares line through the decay curve between
 * startDb and endDb (e.g. -5 and -25 dB). Returns -1 if fewer than 10 samples fall in that range
 * or the curve does not decay.
 */
double measureRt60(std::span<const float> ir, double sampleRate, double startDb, double endDb);
} // namespace nowave::test
