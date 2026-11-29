// CPU ports of the helper functions of shaders/raytracer.comp, statement by statement in single
// precision (same constants, same order of operations, same random sequence). Private to
// nowave_sim and white-box tests. Keep in sync with the shader.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <glm/vec3.hpp>

namespace nowave::shader
{
using vec3 = glm::vec3;

inline float dot(const vec3& a, const vec3& b) noexcept { return a.x * b.x + a.y * b.y + a.z * b.z; }

inline vec3 cross(const vec3& a, const vec3& b) noexcept
{
    return { a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x };
}

inline float length(const vec3& v) noexcept { return std::sqrt(dot(v, v)); }

// GLSL normalize(x) = x / length(x).
inline vec3 normalize(const vec3& v) noexcept
{
    const float l = length(v);
    return { v.x / l, v.y / l, v.z / l };
}

// GLSL reflect(I, N) = I - 2 dot(N, I) N.
inline vec3 reflect(const vec3& incident, const vec3& normal) noexcept
{
    const float d = 2.0f * dot(normal, incident);
    return { incident.x - d * normal.x, incident.y - d * normal.y, incident.z - d * normal.z };
}

// hash() of the shader (lowbias32), uint32 arithmetic with wrap-around.
inline std::uint32_t hash(std::uint32_t value) noexcept
{
    value ^= value >> 16;
    value *= 0x7feb352du;
    value ^= value >> 15;
    value *= 0x846ca68bu;
    value ^= value >> 16;
    return value;
}

// random01(): float(state) * (1.0 / 4294967295.0) with GLSL float literals, i.e. * 2^-32.
inline float random01(std::uint32_t& state) noexcept
{
    state = hash(state);
    return static_cast<float>(state) * (1.0f / 4294967295.0f);
}

// Seed of the random sequence of a work item: uint(workIndex + 1) * 0x9e3779b9u.
inline std::uint32_t seedOf(int workIndex) noexcept
{
    return static_cast<std::uint32_t>(workIndex + 1) * 0x9e3779b9u;
}

inline vec3 fibonacciDirection(int index, int count, const vec3& axis) noexcept
{
    const float cosine = 1.0f - 2.0f * (static_cast<float>(index) + 0.5f) / static_cast<float>(count);
    const float radius = std::sqrt(std::max(0.0f, 1.0f - cosine * cosine));
    const float angle = 2.39996323f * static_cast<float>(index);
    const vec3 normal = normalize(axis);
    const vec3 helper = std::abs(normal.y) < 0.99f ? vec3(0.0f, 1.0f, 0.0f) : vec3(1.0f, 0.0f, 0.0f);
    const vec3 tangent = normalize(cross(helper, normal));
    const vec3 bitangent = cross(normal, tangent);
    const float c = radius * std::cos(angle);
    const float s = radius * std::sin(angle);
    return normalize(vec3(normal.x * cosine + tangent.x * c + bitangent.x * s,
                          normal.y * cosine + tangent.y * c + bitangent.y * s,
                          normal.z * cosine + tangent.z * c + bitangent.z * s));
}

inline vec3 randomHemisphere(const vec3& normal, std::uint32_t& state) noexcept
{
    const float z = std::sqrt(random01(state)); // cosine-weighted (Lambert)
    const float angle = 6.28318530718f * random01(state);
    const float radius = std::sqrt(std::max(0.0f, 1.0f - z * z));
    const vec3 helper = std::abs(normal.y) < 0.99f ? vec3(0.0f, 1.0f, 0.0f) : vec3(1.0f, 0.0f, 0.0f);
    const vec3 tangent = normalize(cross(helper, normal));
    const vec3 bitangent = cross(normal, tangent);
    const float c = radius * std::cos(angle);
    const float s = radius * std::sin(angle);
    return normalize(vec3(tangent.x * c + bitangent.x * s + normal.x * z,
                          tangent.y * c + bitangent.y * s + normal.y * z,
                          tangent.z * c + bitangent.z * s + normal.z * z));
}

// patternGain() of the shader on the raw pattern value (0 omni, 1 cardioid, 2 supercardioid,
// anything else figure eight).
inline float patternGain(int pattern, float forwardDot) noexcept
{
    const float cosine = std::clamp(forwardDot, -1.0f, 1.0f);
    if (pattern == 0)
        return 1.0f;
    if (pattern == 1)
        return std::max(0.0f, 0.5f * (1.0f + cosine));
    if (pattern == 2)
        return std::max(0.0f, 0.37f + 0.63f * cosine);
    return std::abs(cosine);
}
} // namespace nowave::shader
