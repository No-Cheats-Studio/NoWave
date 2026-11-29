#pragma once

#include <nowave/EnergyResponse.h>
#include <nowave/ImpulseResponseSet.h>
#include <nowave/engine/SimulationSetup.h>
#include <nowave/scene/RoomMesh.h>
#include <nowave/sim/Devices.h>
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
class RaytraceBackend;

/**
 * Runs in a dedicated background thread. Polls the simulation setup and the room every 40 ms and
 * triggers a raytrace pass whenever they change significantly (1 cm, 1 degree, or any change
 * of type, pattern, ray setting or room). Each pass: emitter layout from the plugin types,
 * raytrace into a six-band EnergyResponse, IR length (-60 dB, at most kMaxIrSeconds and
 * kIrMemoryBudgetBytes), synthesis of one broadband IR per path and normalisation per receiver
 * (decision E1). The resulting ImpulseResponseSet goes to the IR sink.
 *
 * Device: setDevice() chooses "auto" (default), "cpu" or a GPU ("gpu:<uuid>", see listDevices());
 * a change takes effect on the next pass. A wanted GPU that is not present is replaced by the
 * automatic choice. Without a usable GPU, or if the GPU fails while tracing (the pass is then
 * repeated once), the worker falls back to the CPU raytracer (logged; isFallbackActive()).
 * stop() cancels a running CPU trace between blocks.
 *
 * An exception during a pass (std::bad_alloc, a throwing callback) does not end the thread: the
 * pass reports SimulationStatus::Failed, an empty IR is published if an IR was published before,
 * and the next change of the setup or the room starts a new pass (review R1-W1).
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

    /** All compute devices (GPUs, then the CPU), see nowave::listDevices(). */
    static std::vector<DeviceInfo> listDevices();

    /** Wanted device ("auto" by default). Takes effect on the next pass (re-initialises it). */
    void setDevice(const DeviceId& device);
    DeviceId getDevice() const;

    /** CPU raytracer threads: 0 = default (half of the cores in the affinity mask, decision E5). */
    void setCpuThreads(int threads);

    /** Device of the last initialisation (nullopt before the first pass or without a device). */
    std::optional<DeviceInfo> getActiveDevice() const;
    /** True if the CPU runs although another device was wanted (GPU missing or failed). */
    bool isFallbackActive() const noexcept;

    SimulationStatus getStatus() const noexcept;
    std::shared_ptr<const std::vector<RaySegment>> getRayPathsSnapshot() const;

private:
    void threadFunc();
    void selectBackend();
    bool fallBackToCpu(const std::string& reason);
    void publishRayPaths(std::vector<RaySegment> paths);
    bool simulate(const SimulationSetup& setup, ImpulseResponseSet& irs,
                  std::vector<RaySegment>& rayPaths);
    void logMessage(LogLevel level, const std::string& message) const noexcept;
    void recoverFromException(const char* what, bool& hasPublishedIR) noexcept;

    SetupProvider setupProvider;
    IrSink        irSink;
    MeshProvider  meshProvider;
    LogCallback   log;
    double        sampleRate { 44100.0 };

    std::thread       thread;
    std::atomic<bool> running { false };
    std::atomic<bool> cancelTrace { false }; // set by stop(): aborts a running CPU trace
    std::atomic<bool> fallbackActive { false };
    std::atomic<SimulationStatus> status { SimulationStatus::NoDevice };

    // Worker-thread state: last simulated inputs (change detection).
    std::optional<SimulationSetup>  lastSetup;
    std::shared_ptr<const RoomMesh> lastMesh;

    mutable std::mutex deviceMutex;
    DeviceId wantedDevice;
    int cpuThreads { 0 };
    std::optional<DeviceInfo> activeDevice;
    std::atomic<int> deviceGeneration { 0 };

    mutable std::mutex rayPathsMutex;
    std::shared_ptr<const std::vector<RaySegment>> rayPathsSnapshot;

    std::unique_ptr<RaytraceBackend> backend;
};
} // namespace nowave
