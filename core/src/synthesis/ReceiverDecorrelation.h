// Decorrelation of the band signals of one source at its receivers (phase 5, P5-07c). Private to
// the synthesis module (and its white-box tests).
#pragma once

#include <vector>

namespace nowave
{
/**
 * Smallest eigenvalue of the receiver correlation matrix that decorrelateReceivers inverts in
 * full: two receivers are decorrelated completely up to |rho| = 0.9, and no signal is amplified by
 * more than 1 / sqrt(0.1) = 3.2 before it is scaled back to its energy.
 */
inline constexpr double kMinCorrelationEigenvalue = 0.1;

/**
 * Decorrelates signals of equal length in place, typically the band signals of one source at its
 * receivers. Why: the plugin sums two receivers to mono power-preserving with a gain of at most
 * 1/sqrt(2) (PowerPreservingDownmix), so receiver IRs that are negatively correlated by chance
 * lose 10 log10(1 + rho). The low bands have few degrees of freedom, and independent noise per
 * receiver gave the Studio Vocal -> Ears IRs rho = -0.21, -1.0 dB in mono.
 *
 * Symmetric (Loewdin) orthogonalisation of the energy-normalised signals,
 * y'_j = sum_i y_i T_ij sqrt(E_j / E_i) with T = R^(-1/2) of their correlation matrix R, each then
 * scaled back to its own energy E_j: afterwards sum_n y_a[n] y_b[n] = 0 for every pair and every
 * signal keeps its energy. The symmetric form changes the signals least (least squares) and
 * treats all of them alike: no order as in Gram-Schmidt, swapped inputs give swapped outputs.
 * Eigenvalues of R below kMinCorrelationEigenvalue are raised to it, so one call decorrelates
 * nearly collinear signals only in part (rho 0.99 -> about 0.8) instead of replacing them by their
 * amplified difference, and identical (or opposite) signals stay as they are instead of becoming
 * NaN. The synthesis calls it twice with a refit in between, which completes the rest (one-bin
 * bursts with rho up to 0.93 end below 1e-4).
 *
 * Silent or non-finite signals stay untouched and out of the transform. Deterministic (only +, -,
 * *, / and sqrt). Returns whether it changed anything, i.e. whether at least two signals carry
 * energy. Allocates; not for the audio thread.
 */
bool decorrelateReceivers(std::vector<std::vector<float>>& signals);
} // namespace nowave
