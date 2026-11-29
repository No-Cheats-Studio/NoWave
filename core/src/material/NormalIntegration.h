// Frankot-Chellappa integration of a normal map's slopes into a height field (phase-2 plan 3.5).
// Private to nowave_material. Not frozen (P2-01-5); P2-04 added `sigmaM`.
#pragma once

#include <nowave/material/Diagnostics.h>

#include <cstdint>
#include <span>
#include <vector>

namespace nowave::pbr
{
struct HeightField
{
    std::vector<double> heights; // size x size, row-major, mean 0, metres
    double sigmaM = 0.0;         // RMS height, from the spectrum (Parseval)
    double integrabilityResidual = 0.0; // |grad h - (p, q)| / |(p, q)|, spectral, 0 for zero slopes
};

/**
 * Integrates the slopes p = dh/dx (along a row) and q = dh/dy (along a column, downwards in the
 * image), both size x size, row-major, pixel spacing spacingM, with a periodic 2D FFT (PFFFT,
 * complex): H(k) = -i (kx P + ky Q) / (kx^2 + ky^2), H(0) = 0. `size` must be a power of two in
 * [16, 4096] and the spans must have size * size values, otherwise the result is an error.
 */
Result<HeightField> integrateSlopes(std::span<const double> p, std::span<const double> q, uint32_t size,
                                    double spacingM);
} // namespace nowave::pbr
