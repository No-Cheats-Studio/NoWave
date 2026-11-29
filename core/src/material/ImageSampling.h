// Checking and resampling of PBR maps (phase-2 plan 3.5 steps 1 and 2).
// Private to nowave_material. Stub from P2-01; P2-04 implements it and may change these
// declarations (not frozen).
#pragma once

#include <nowave/material/Diagnostics.h>
#include <nowave/material/PbrEstimator.h>

#include <cstdint>
#include <string_view>
#include <vector>

namespace nowave::pbr
{
/** Checks `image` against plan 3.5 step 1 (64-bit products); appends errors at `pointer`. */
bool validateImage(const ImageView& image, std::string_view pointer, std::vector<Diagnostic>& diagnostics);

/**
 * Channel `channel` of a validated image as values in [0, 1], resampled to size x size by area
 * averaging with a periodic boundary (tileable textures). Empty for invalid input.
 */
std::vector<double> resampleChannel(const ImageView& image, uint32_t channel, uint32_t size);
} // namespace nowave::pbr
