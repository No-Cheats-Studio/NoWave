// Rectangular test room ("shoebox") and the classical reverberation-time formulas.
// Geometry only: tests turn it into a scene with their own materials.
#pragma once

#include <array>
#include <cstdint>

namespace nowave::test
{
/** Axis-aligned box from (0,0,0) to (sizeX, sizeY, sizeZ) in metres. */
struct Shoebox
{
    float sizeX = 6.0f;
    float sizeY = 4.0f;
    float sizeZ = 5.0f;

    double volume() const noexcept;
    double surface() const noexcept;

    /** Corner i has x = sizeX if (i & 1), y = sizeY if (i & 2), z = sizeZ if (i & 4). */
    std::array<std::array<float, 3>, 8> vertices() const noexcept;

    /** Two triangles per wall, indices into vertices(). */
    static const std::array<std::array<std::uint32_t, 3>, 12>& triangles() noexcept;
};

/** Sabine: T60 = 0.161 V / (S alpha). */
double sabineRt60(double volume, double surface, double absorption) noexcept;

/** Eyring: T60 = 0.161 V / (-S ln(1 - alpha)). */
double eyringRt60(double volume, double surface, double absorption) noexcept;
} // namespace nowave::test
