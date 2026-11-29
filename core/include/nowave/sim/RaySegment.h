// One segment of a recorded ray path, for visualisation (3D view, adapters).
// GPU layout (std430, 64 bytes): mirrors struct RaySegment in core/src/sim/shaders/raytracer.comp:
//   struct RaySegment {
//     vec4 startPosition;   // xyz = start, w = broadband level 0..1
//     vec4 endPosition;     // xyz = end,   w = broadband level 0..1
//     vec4 energyA;         // energy 125, 250, 500, 1000 Hz
//     vec2 energyB;         // energy 2000, 4000 Hz
//     int reflectionIndex;
//     int pad;
//   };
#pragma once

#include <nowave/types.h>

#include <cstddef>
#include <cstdint>

namespace nowave
{
/**
 * start / end: xyz = segment end points in metres, w = broadband level 0..1 (amplitude-like).
 * reflectionIndex >= 0: segment of the ray path itself, energy = energy per ray and band
 * (source pattern^2 times the product of (1 - absorption) of the reflections so far).
 * reflectionIndex < 0: helper segment ending at a receiver, reflections = -1 - reflectionIndex,
 * energy = the energy this contribution delivers to the receiver (same unit as EnergyResponse:
 * 1.0 = direct sound at 1 m), per band in kBandCenters order.
 */
struct alignas(16) RaySegment
{
    float start[4];
    float end[4];
    float energy[kBandCount];
    int32_t reflectionIndex;
    int32_t pad;
};
static_assert(sizeof(RaySegment) == 64);
static_assert(offsetof(RaySegment, start) == 0);
static_assert(offsetof(RaySegment, end) == 16);
static_assert(offsetof(RaySegment, energy) == 32);
static_assert(offsetof(RaySegment, reflectionIndex) == 56);
static_assert(offsetof(RaySegment, pad) == 60);
} // namespace nowave
