#pragma once

// Parameters of one GPU trace (storage buffer ParametersBuf of shaders/raytracer.comp), the trace
// request they are made from, and CPU mirrors of shader helpers. Private to the core
// (nowave_sim / nowave_engine / white-box tests).

#include <nowave/sim/EmitterLayout.h>
#include <nowave/types.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace nowave
{
// Capacity of the recorded ray-path segments (visualisation only; further segments are dropped).
inline constexpr int kMaxRaySegments =
    kMaxRayCount * 2 * (kMaxRayBounces + 2 * (kMaxRayBounces + 1));
// Default capacity of the tap buffer per dispatch (48 MiB); traces are split into chunks that
// cannot exceed it (ChunkPlan).
inline constexpr int kDefaultTapCapacity = 1 << 20;

// Receiver sphere radius and speed of sound used by the plugin.
inline constexpr float kDefaultReceiverRadius = 0.2f; // metres
inline constexpr float kDefaultSpeedOfSound = 343.0f; // m/s

/** One raytrace: emitters, ray settings and the histogram grid of the EnergyResponse. */
struct TraceRequest
{
    EmitterLayout emitters;                 // 1..kMaxSources sources, 1..kMaxReceivers receivers
    int raysPerSource = kDefaultRayCount;
    int maxBounces = kDefaultRayBounces;    // reflections per ray
    double binSeconds = 0.001;              // histogram bin width
    double maxSeconds = kMaxIrSeconds;      // histogram length; later arrivals are dropped
    float receiverRadius = kDefaultReceiverRadius;
    float speedOfSound = kDefaultSpeedOfSound;
    bool recordRayPaths = false;
};

// std430 mirror of ParametersBuf in shaders/raytracer.comp (624 bytes). Positions/directions:
// xyz used, w unused. Patterns are MicrophonePattern values (GLSL: ivec4[2] each).
//   configuration = { sourceCount, receiverCount, raysPerSource, maxBounces }
//   work          = { workOffset, workCount, tapCapacity, numBins }
//   physics       = { receiver radius m, speed of sound m/s, bin width s, record ray paths 0/1 }
struct alignas(16) RaytraceParameters
{
    float sourcePositions[kMaxSources][4] {};
    float sourceDirections[kMaxSources][4] {};
    float receiverPositions[kMaxReceivers][4] {};
    float receiverDirections[kMaxReceivers][4] {};
    int32_t sourcePatterns[kMaxSources] {};
    int32_t receiverPatterns[kMaxReceivers] {};
    int32_t configuration[4] {};
    int32_t work[4] {};
    float physics[4] {};
};
static_assert(sizeof(RaytraceParameters) == 624);
static_assert(offsetof(RaytraceParameters, sourcePositions) == 0);
static_assert(offsetof(RaytraceParameters, sourceDirections) == 128);
static_assert(offsetof(RaytraceParameters, receiverPositions) == 256);
static_assert(offsetof(RaytraceParameters, receiverDirections) == 384);
static_assert(offsetof(RaytraceParameters, sourcePatterns) == 512);
static_assert(offsetof(RaytraceParameters, receiverPatterns) == 544);
static_assert(offsetof(RaytraceParameters, configuration) == 576);
static_assert(offsetof(RaytraceParameters, work) == 592);
static_assert(offsetof(RaytraceParameters, physics) == 608);

/** Number of histogram bins of a request: ceil(maxSeconds / binSeconds), at least 1. */
inline int binCount(const TraceRequest& request) noexcept
{
    if (!(request.binSeconds > 0.0) || !(request.maxSeconds > 0.0))
        return 0;
    return std::max(1, static_cast<int>(std::ceil(request.maxSeconds / request.binSeconds - 1.0e-9)));
}

// CPU mirror of patternGain() in shaders/raytracer.comp (amplitude gain).
inline float patternGain(MicrophonePattern pattern, float forwardDot) noexcept
{
    const float cosine = std::clamp(forwardDot, -1.0f, 1.0f);
    switch (pattern)
    {
        case MicrophonePattern::Omnidirectional:
            return 1.0f;
        case MicrophonePattern::Cardioid:
            return std::max(0.0f, 0.5f * (1.0f + cosine));
        case MicrophonePattern::Supercardioid:
            return std::max(0.0f, 0.37f + 0.63f * cosine);
        case MicrophonePattern::FigureEight:
            return std::abs(cosine);
    }
    return 1.0f;
}
} // namespace nowave
