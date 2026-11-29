// Common interface of the GPU (Vulkan) and CPU raytracers and the helpers both share, so that
// the same TraceRequest gives the same rays, parameters, histogram grid and tap checks on both.
// Private to the core (nowave_sim / nowave_engine / white-box tests).
#pragma once

#include "sim/GpuLayout.h"
#include "sim/RaytraceParameters.h"

#include <nowave/EnergyResponse.h>
#include <nowave/scene/RoomMesh.h>
#include <nowave/sim/Devices.h>
#include <nowave/sim/RaySegment.h>

#include <cstddef>
#include <memory>
#include <string>
#include <vector>

namespace nowave
{
class RaytraceBackend
{
public:
    virtual ~RaytraceBackend() = default;

    /** Builds the BVH of the room and makes it the scene of the following traces. */
    virtual bool setScene(const RoomMesh& mesh) = 0;

    /**
     * Traces the request. output is resized to the request (sources, receivers, bins) and filled:
     * energy = reflected sound per band and bin (the direct sound is not in the histogram),
     * direct = line-of-sight paths (energy and exact delay; delay d / c also for blocked paths).
     * rayPaths (optional) receives the recorded segments if request.recordRayPaths is set.
     * rawTaps (optional, diagnostics and tests) receives every tap.
     * Returns false with getLastError() on invalid input, a backend error, an invalid tap or a
     * cancelled trace; output is then left empty.
     */
    virtual bool trace(const TraceRequest& request, EnergyResponse& output,
                       std::vector<RaySegment>* rayPaths = nullptr,
                       std::vector<RayTap>* rawTaps = nullptr) = 0;

    /** The device this backend runs on. */
    virtual DeviceInfo info() const = 0;

    virtual const std::string& getLastError() const noexcept = 0;
};

/**
 * Creates and initialises the backend for `device`: "cpu" = CpuRaytracer with cpuThreads threads
 * (0 = default, decision E5), "auto" = the best hardware Vulkan GPU (resolveDevice(); nullptr if
 * there is only a software Vulkan device), "gpu:<uuid>" = that GPU. No fallback here: returns
 * nullptr with `error` if the device cannot be used; the caller then uses the CPU.
 */
std::unique_ptr<RaytraceBackend> createRaytraceBackend(const DeviceId& device, int cpuThreads,
                                                       std::string& error);

// ---- Shared by both backends ---------------------------------------------------------------

/** Checks emitters (1..8 each, finite, valid pattern), ray settings and histogram grid. */
bool validateTraceRequest(const TraceRequest& request, std::string& error);

/** Shader parameters of a request (work offset and count are set per chunk). */
RaytraceParameters makeRaytraceParameters(const TraceRequest& request, int numBins, int tapCapacity);

/** Sizes `response` for the request and sets the direct delays d / c (also for blocked paths). */
void prepareEnergyResponse(const TraceRequest& request, int numBins, EnergyResponse& response);

/**
 * Sums taps into a response prepared by prepareEnergyResponse: direct taps set response.direct,
 * all others are added to `energy` (double, same layout as response.energy). Returns false with
 * `error` on an invalid tap (index out of range, non-finite or negative energy or time).
 */
bool accumulateTaps(const RayTap* taps, std::size_t count, EnergyResponse& response,
                    std::vector<double>& energy, std::string& error);
} // namespace nowave
