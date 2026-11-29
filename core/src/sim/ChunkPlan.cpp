#include "sim/ChunkPlan.h"

#include <algorithm>

namespace nowave
{
bool planChunks(std::int64_t totalWork, int maxBounces, int receivers, std::int64_t tapCapacity,
                std::int64_t maxRaysPerChunk, ChunkPlan& plan, std::string& error)
{
    plan = {};
    if (totalWork <= 0 || maxBounces < 0 || receivers <= 0 || maxRaysPerChunk <= 0)
    {
        error = "Invalid chunk plan input (work " + std::to_string(totalWork) + ", bounces "
                + std::to_string(maxBounces) + ", receivers " + std::to_string(receivers) + ").";
        return false;
    }

    plan.tapsPerRay = maxTapsPerRay(maxBounces, receivers);
    if (tapCapacity < plan.tapsPerRay)
    {
        error = "Tap capacity " + std::to_string(tapCapacity) + " is below the per-ray bound of "
                + std::to_string(plan.tapsPerRay) + " taps (" + std::to_string(maxBounces)
                + " bounces, " + std::to_string(receivers) + " receivers).";
        plan = {};
        return false;
    }

    plan.raysPerChunk = std::min({ tapCapacity / plan.tapsPerRay, maxRaysPerChunk, totalWork });
    plan.chunkCount = (totalWork + plan.raysPerChunk - 1) / plan.raysPerChunk;
    return true;
}
} // namespace nowave
