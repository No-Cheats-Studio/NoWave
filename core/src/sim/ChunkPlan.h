// Splits a trace into dispatches ("chunks") whose taps always fit into the tap buffer.
// Private to nowave_sim; shared by the GPU raytracer and (phase-1 P06) the CPU raytracer.
#pragma once

#include <cstdint>
#include <string>

namespace nowave
{
/**
 * Upper bound of the taps one ray can emit, each at most once per receiver: the direct sound
 * (ray 0 of a source), a receiver-sphere hit on each of its maxBounces + 1 segments and a
 * next-event estimate at each of its maxBounces reflections, i.e. (2 (maxBounces + 1) + 1) M.
 */
constexpr std::int64_t maxTapsPerRay(int maxBounces, int receivers) noexcept
{
    return (2 * (static_cast<std::int64_t>(maxBounces) + 1) + 1) * receivers;
}

struct ChunkPlan
{
    std::int64_t tapsPerRay = 0;  // maxTapsPerRay(...)
    std::int64_t raysPerChunk = 0; // work items per dispatch
    std::int64_t chunkCount = 0;
};

/**
 * Plans chunks for totalWork work items (rays x sources) and a tap buffer of tapCapacity taps:
 * raysPerChunk = floor(tapCapacity / tapsPerRay), at most maxRaysPerChunk (dispatch limit).
 * Returns false with a message if a single ray could exceed the capacity or an input is invalid.
 */
bool planChunks(std::int64_t totalWork, int maxBounces, int receivers, std::int64_t tapCapacity,
                std::int64_t maxRaysPerChunk, ChunkPlan& plan, std::string& error);
} // namespace nowave
