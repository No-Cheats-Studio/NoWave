#pragma once

#include "sim/BVHBuilder.h"
#include "sim/ChunkPlan.h"
#include "sim/RaytraceBackend.h"

#include <atomic>
#include <string>
#include <vector>

namespace nowave
{
/**
 * CPU raytracer: a 1:1 port of shaders/raytracer.comp (decision P1-Q2) on the same BVH, with the
 * same traversal (stack of 32), the same ray directions and random sequence per global work
 * index, the same estimators and the same tap filter. It is the fallback without a usable GPU
 * and the reference for the GPU.
 *
 * Threads work on blocks of consecutive work indices; the blocks of a chunk are merged in
 * work-index order, so the result is bit-identical for any thread count. Chunks follow the same
 * per-ray tap bound as the GPU (ChunkPlan), which bounds the memory of the collected taps.
 * Worker threads run at a lowered priority (decision E5).
 */
class CpuRaytracer final : public RaytraceBackend
{
public:
    /** threads: 0 = defaultThreadCount() (decision E5); otherwise clamped to 1..64. */
    explicit CpuRaytracer(int threads = 0);

    bool setScene(const RoomMesh& mesh) override;
    bool trace(const TraceRequest& request, EnergyResponse& output,
               std::vector<RaySegment>* rayPaths = nullptr,
               std::vector<RayTap>* rawTaps = nullptr) override;
    DeviceInfo info() const override;
    const std::string& getLastError() const noexcept override { return lastError; }

    void setThreadCount(int threads) noexcept;
    int getThreadCount() const noexcept { return threadCount; }

    /**
     * Optional cancellation: while *flag is true, trace() stops after the current blocks and
     * fails with "cancelled". The flag must outlive the raytracer (or be reset to nullptr).
     */
    void setCancelFlag(const std::atomic<bool>* flag) noexcept { cancelFlag = flag; }

    /** Logical cores the process may run on (affinity mask; hardware concurrency if unknown). */
    static int availableCores() noexcept;
    /** Decision E5: half of availableCores(), at least 1. */
    static int defaultThreadCount() noexcept;

    /** Chunk plan of the last trace (diagnostics). */
    const ChunkPlan& getLastChunkPlan() const noexcept { return lastChunkPlan; }

private:
    BVHBuildResult scene;
    int threadCount { 1 };
    const std::atomic<bool>* cancelFlag { nullptr };
    ChunkPlan lastChunkPlan;
    std::string lastError;
};
} // namespace nowave
