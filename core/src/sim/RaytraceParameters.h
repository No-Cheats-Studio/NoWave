#pragma once

// Parameters of one GPU trace (uniform buffer of shaders/raytracer.comp) and CPU mirrors of
// shader helpers. Private to the core (nowave_sim / nowave_engine).

#include <nowave/types.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace nowave
{
// Capacity of the GPU buffers: recorded ray-path segments and impulse-response taps.
inline constexpr int kMaxRaySegments =
    kMaxRayCount * 2 * (kMaxRayBounces + 2 * (kMaxRayBounces + 1));
inline constexpr int kMaxRayTaps = 1048576;

// std430 mirror of ParametersBuf in shaders/raytracer.comp (192 bytes):
//   configuration = { sourceCount, receiverCount, OutputType, InputType }
//   patterns      = { source pattern, receiver 0 pattern, receiver 1 pattern, unused }
//   physics       = { receiver radius m, speed of sound m/s, sample rate Hz, record ray paths }
//   limits        = { max IR samples, max taps, rays per source, max bounces }
struct alignas(16) RaytraceParameters
{
    float sourcePositions[2][4] {};
    float sourceDirections[2][4] {};
    float receiverPositions[2][4] {};
    float receiverDirections[2][4] {};
    int32_t configuration[4] {};
    int32_t patterns[4] {};
    float physics[4] {};
    int32_t limits[4] {};
};
static_assert(sizeof(RaytraceParameters) == 192);

// CPU mirror of patternGain() in shaders/raytracer.comp.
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
