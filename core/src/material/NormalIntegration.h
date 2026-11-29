// Frankot-Chellappa integration of a normal map's slopes into a height field (phase-2 plan 3.5).
// Private to nowave_material. Stub from P2-01; P2-04 implements it and may change these
// declarations (not frozen).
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
    double integrabilityResidual = 0.0; // |grad h - (p, q)| / |(p, q)|
};

/**
 * Integrates the slopes p = dh/dx and q = dh/dy (size x size, row-major, pixel spacing spacingM)
 * with a periodic 2D FFT: H(k) = -i (kx P + ky Q) / (kx^2 + ky^2), H(0) = 0.
 */
Result<HeightField> integrateSlopes(std::span<const double> p, std::span<const double> q, uint32_t size,
                                    double spacingM);
} // namespace nowave::pbr
