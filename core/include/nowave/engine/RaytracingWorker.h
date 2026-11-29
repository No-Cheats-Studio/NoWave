#pragma once

#include <nowave/EnergyResponse.h>
#include <nowave/ImpulseResponseSet.h>
#include <nowave/engine/SimulationSetup.h>
#include <nowave/scene/RoomMesh.h>
#include <nowave/sim/RaySegment.h>
#include <nowave/types.h>

#include <cstddef>
#include <cstdint>

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace nowave
{
class VulkanRaytracer;

/**
 * Runs in a dedicated background thread. Polls the simulation setup and the room every 40 ms and
 * triggers a GPU raytrace pass whenever they change significantly (1 cm, 1 degree, or any change
 * of type, pattern, ray setting or room). Each pass: emitter layout from the plugin types,
 * raytrace into a six-band EnergyResponse, IR length (-60 dB, at most kMaxIrSeconds and
 * kIrMemoryBudgetBytes), synthesis of one broadband IR per path and normalisation per receiver
 * (decision E1). The resulting ImpulseResponseSet goes to the IR sink.
 *
 * All callbacks (setup provider, IR sink, mesh provider, log) are called on the worker thread.
 * The worker is independent of any plugin framework; the plugin connects it to its parameters
 * and its IR queue.
 */
class RaytracingWorker
{
public:
    using MeshProvider = std::function<std::shared_ptr<const RoomMesh>()>;
    using SetupProvider = std::function<SimulationSetup()>;
    /**
     * Receives every published IR set ([receiver][source] paths at the sample rate given to
     * start()); it is only valid during the call. An empty set (empty()) means "no IR, stay dry".
     * Return false if the IR could not be taken over: the worker then reports
     * SimulationStatus::Failed (the sink logs the reason itself).
     */
    using IrSink = std::function<bool(const ImpulseResponseSet&)>;

    /** Memory budget of one IR set (decision E2); longer IRs are shortened and flagged. */
    static constexpr std::size_t kIrMemoryBudgetBytes = std::size_t(1) << 30;
    /** Base seed of the IR synthesis: the same scene gives the same IR (phase-1 A7). */
    static constexpr std::uint32_t kSynthesisSeed = 0x4e6f5761u;

    RaytracingWorker(SetupProvider setupProvider,
                     IrSink        irSink,
                     MeshProvider  meshProvider,
                     LogCallback   log = {});

    ~RaytracingWorker();

    RaytracingWorker(const RaytracingWorker&)            = delete;
    RaytracingWorker& operator=(const RaytracingWorker&) = delete;

    void start(double sampleRate);
    void stop();

    /** Names of all Vulkan devices with a compute queue. */
    static std::vector<std::string> listComputeDevices();

    /** Empty = automatic. Takes effect immediately by re-initialising the GPU context. */
    void setPreferredGpu(const std::string& deviceName);
    std::string getActiveGpuName() const;

    bool isVulkanAvailable() const noexcept;
    SimulationStatus getStatus() const noexcept;
    std::shared_ptr<const std::vector<RaySegment>> getRayPathsSnapshot() const;

private:
    void threadFunc();
    void publishRayPaths(std::vector<RaySegment> paths);
    bool simulate(const SimulationSetup& setup, ImpulseResponseSet& irs,
                  std::vector<RaySegment>& rayPaths);
    void logMessage(LogLevel level, const std::string& message) const;

    SetupProvider setupProvider;
    IrSink        irSink;
    MeshProvider  meshProvider;
    LogCallback   log;
    double        sampleRate { 44100.0 };

    std::thread       thread;
    std::atomic<bool> running { false };
    std::atomic<bool> vulkanAvailable { false };
    std::atomic<SimulationStatus> status { SimulationStatus::NoDevice };

    // Worker-thread state: last simulated inputs (change detection).
    std::optional<SimulationSetup>  lastSetup;
    std::shared_ptr<const RoomMesh> lastMesh;

    mutable std::mutex gpuMutex;
    std::string preferredGpu;
    std::string activeGpu;
    std::atomic<int> gpuGeneration { 0 };

    mutable std::mutex rayPathsMutex;
    std::shared_ptr<const std::vector<RaySegment>> rayPathsSnapshot;

    std::unique_ptr<VulkanRaytracer> raytracer;
};
} // namespace nowave
