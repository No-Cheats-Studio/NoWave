#pragma once

#include <nowave/types.h>

#include <array>
#include <cstdint>
#include <string>

namespace nowave
{
enum class SurfaceTexture : int32_t
{
    Neutral = 0,
    Stone = 1,
    Glass = 2,
    Brick = 3,
    Wood = 4,
    Curtain = 5,
    MineralWool = 6,
    Concrete = 7,
    Carpet = 8,
    Plaster = 9,
    CeilingTile = 10
};

/** Absorption per octave band (kBandCenters order), energy coefficients 0..1. */
using BandAbsorption = std::array<float, kBandCount>;

/**
 * Six-band absorption from the former three-band values (phase-1 rule A2 until the literature
 * values of phase 2): 125 Hz = low, 250 Hz = (low + mid) / 2, 500 Hz = 1 kHz = mid,
 * 2 kHz = (mid + high) / 2, 4 kHz = high.
 */
constexpr BandAbsorption bandAbsorptionFromLowMidHigh(float low, float mid, float high) noexcept
{
    return { low, 0.5f * (low + mid), mid, mid, 0.5f * (mid + high), high };
}

/**
 * Frequency-dependent acoustic properties and procedural viewport material.
 * Stored per material slot and referenced by Triangle::materialId.
 */
struct AcousticMaterial
{
    std::string name { "Default" };
    BandAbsorption absorption { bandAbsorptionFromLowMidHigh(0.15f, 0.12f, 0.18f) };
    float scattering { 0.10f }; // share of the reflected energy that is scattered diffusely
    SurfaceTexture texture { SurfaceTexture::Neutral };
};
} // namespace nowave
