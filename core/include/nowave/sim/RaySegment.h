// One segment of a recorded ray path, for visualisation (3D view, adapters).
// GPU layout (std430, 48 bytes): mirrors struct RaySegment in core/src/sim/shaders/raytracer.comp.
#pragma once

#include <cstddef>
#include <cstdint>

namespace nowave
{
/**
 * start / end: xyz = segment end points in metres, w = broadband energy 0..1.
 * reflectionIndex >= 0: segment of the ray path itself, energy* = power per ray (amp^2).
 * reflectionIndex < 0: helper segment ending at a receiver, reflections = -1 - reflectionIndex,
 * energy* = level at the receiver including 1/r.
 */
struct alignas(16) RaySegment
{
    float start[4];
    float end[4];
    float energyLow;
    float energyMid;
    float energyHigh;
    int32_t reflectionIndex;
};
static_assert(sizeof(RaySegment) == 48);
static_assert(offsetof(RaySegment, start) == 0);
static_assert(offsetof(RaySegment, end) == 16);
static_assert(offsetof(RaySegment, energyLow) == 32);
static_assert(offsetof(RaySegment, energyMid) == 36);
static_assert(offsetof(RaySegment, energyHigh) == 40);
static_assert(offsetof(RaySegment, reflectionIndex) == 44);
} // namespace nowave
