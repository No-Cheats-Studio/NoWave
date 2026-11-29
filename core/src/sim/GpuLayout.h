#pragma once

// GPU-compatible struct layouts (std430 / 16-byte aligned on both CPU and GPU).
// CPU-side versions mirror GLSL std430 layout exactly so we can memcpy to Vulkan buffers
// (shaders/raytracer.comp). RaySegment is public: <nowave/sim/RaySegment.h>.

#include <nowave/sim/RaySegment.h>
#include <nowave/types.h>

#include <bit>
#include <cstddef>
#include <cstdint>

namespace nowave
{
// ---- BVH node (48 bytes, 16-byte aligned) -----------------------------------
// GLSL equivalent:
//   struct BVHNode {
//     vec4 minLeft;   // xyz = aabbMin,  w = int(leftChild) packed as float bits
//     vec4 maxRight;  // xyz = aabbMax,  w = int(rightChild) packed as float bits
//     int  triIndex;  // -1 = inner node, >= 0 = leaf
//     int  pad[3];
//   };
struct alignas(16) GPUBVHNode
{
    float aabbMinX, aabbMinY, aabbMinZ;
    float leftChildBits;    // std::bit_cast<float>(int32_t leftChild)
    float aabbMaxX, aabbMaxY, aabbMaxZ;
    float rightChildBits;   // std::bit_cast<float>(int32_t rightChild)
    int32_t triIndex;       // -1 = inner, >= 0 = leaf
    int32_t pad[3];

    static float packChild(int32_t child) noexcept
    {
        return std::bit_cast<float>(child);
    }
};
static_assert(sizeof(GPUBVHNode) == 48);
static_assert(offsetof(GPUBVHNode, aabbMinX) == 0);
static_assert(offsetof(GPUBVHNode, leftChildBits) == 12);
static_assert(offsetof(GPUBVHNode, aabbMaxX) == 16);
static_assert(offsetof(GPUBVHNode, rightChildBits) == 28);
static_assert(offsetof(GPUBVHNode, triIndex) == 32);

// ---- Triangle (80 bytes, 16-byte aligned) -----------------------------------
// GLSL equivalent:
//   struct GPUTriangle {
//     vec4 v0;
//     vec4 v1;
//     vec4 v2;
//     vec4 n;
//     int materialIndex;
//     int pad[3];
//   };
struct alignas(16) GPUTriangle
{
    float v0x, v0y, v0z, pad0;
    float v1x, v1y, v1z, pad1;
    float v2x, v2y, v2z, pad2;
    float nx,  ny,  nz,  pad3;
    int32_t materialIndex;
    int32_t padding[3];
};
static_assert(sizeof(GPUTriangle) == 80);
static_assert(offsetof(GPUTriangle, v0x) == 0);
static_assert(offsetof(GPUTriangle, v1x) == 16);
static_assert(offsetof(GPUTriangle, v2x) == 32);
static_assert(offsetof(GPUTriangle, nx) == 48);
static_assert(offsetof(GPUTriangle, materialIndex) == 64);

// ---- Material (32 bytes) -----------------------------------------------------
// GLSL equivalent:
//   struct GPUMaterial {
//     vec4 absorptionA;  // absorption 125, 250, 500, 1000 Hz (energy coefficients)
//     vec4 absorptionB;  // x, y = absorption 2000, 4000 Hz, z = scattering, w = unused
//   };
struct alignas(16) GPUMaterial
{
    float absorption[kBandCount];
    float scattering;
    float pad;
};
static_assert(sizeof(GPUMaterial) == 32);
static_assert(offsetof(GPUMaterial, absorption) == 0);
static_assert(offsetof(GPUMaterial, scattering) == 24);
static_assert(offsetof(GPUMaterial, pad) == 28);

// ---- Energy tap (48 bytes) ----------------------------------------------------
// One contribution of one ray to one receiver: an energy per octave band in a time bin.
// GLSL equivalent:
//   struct RayTap {
//     ivec4 info;     // x = bin, y = source, z = receiver, w = kind (RayTapKind)
//     vec4 energyA;   // energy 125, 250, 500, 1000 Hz
//     vec4 energyB;   // x, y = energy 2000, 4000 Hz, z = arrival time in s, w = unused
//   };
enum class RayTapKind : int32_t
{
    Direct = 0,   // line of sight, deterministic (ray 0 of each source), exact arrival time
    Specular = 1, // receiver-sphere hit on a segment that starts at a specular reflection
    Diffuse = 2   // next-event estimate from a reflection point (scattered share)
};

struct alignas(16) RayTap
{
    int32_t bin;
    int32_t source;
    int32_t receiver;
    int32_t kind; // RayTapKind
    float energy[kBandCount];
    float timeSeconds;
    float pad;
};
static_assert(sizeof(RayTap) == 48);
static_assert(offsetof(RayTap, bin) == 0);
static_assert(offsetof(RayTap, source) == 4);
static_assert(offsetof(RayTap, receiver) == 8);
static_assert(offsetof(RayTap, kind) == 12);
static_assert(offsetof(RayTap, energy) == 16);
static_assert(offsetof(RayTap, timeSeconds) == 40);
static_assert(offsetof(RayTap, pad) == 44);
} // namespace nowave

