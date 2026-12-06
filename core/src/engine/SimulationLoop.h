// Simulation side of the engine: the simulation thread with debounce, the backend (GPU or CPU
// with fallback) and the pass pipeline raytrace -> IR length -> synthesis -> normalisation ->
// handover (phase-1 P09). Private to nowave_engine.
#pragma once

#include "engine/AudioPath.h"
#include "scene/RoomStatistics.h"

#include <nowave/EnergyResponse.h>
#include <nowave/ImpulseResponseSet.h>
#include <nowave/engine/EngineConfig.h>
#include <nowave/scene/RoomMesh.h>
#include <nowave/sim/Devices.h>
#include <nowave/sim/EmitterLayout.h>
#include <nowave/sim/RaySegment.h>

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <thread>
#include <vector>

namespace nowave
{
class RaytraceBackend;
}

namespace nowave::engine
{
/** What a pass traces. */
struct SimulationInputs
{
    std::shared_ptr<const RoomMesh> scene;
    EmitterLayout emitters;
    SimulationSettings settings;
};

/**
 * True if `current` differs from `last` enough for a new trace (1 cm per axis, 1 degree, ...).
 * With source slots a change of the slots counts, of an inactive source's emitter not.
 */
bool significantChange(const SimulationInputs& current, const SimulationInputs& last) noexcept;

/**
 * The simulation thread and the passes. A pass runs either on the thread or synchronously
 * (simulate(), resynthesis in prepare()), never both at once (passMutex). Results, the status and
 * the tail are published under resultMutex. Callbacks run inside the pass, so passMutex is held
 * (never inputMutex or resultMutex); no member a callback may call takes passMutex: simulate()
 * and prepare() see the running pass and fail or defer the resynthesis, stop() from the thread
 * fails. stop() and detach() from another thread wait for the pass and so for its callbacks
 * (lock inversion if the caller holds a lock a callback takes, see Engine).
 *
 * Idle load (review R2-5b, P3-02): the thread waits without a timeout while at most one kernel
 * set is alive (nothing to free) and only polls every 40 ms while more are alive. Only this
 * thread builds kernel sets while it runs, so the count cannot rise behind its back. Every
 * input change, a resynthesis request and stop() wake it through `wake`. A second set that
 * outlives the longest switch (warm-up at 44.1 kHz plus crossfade plus 250 ms) waits for a host
 * that no longer calls process(): the poll interval then doubles up to 1 s (review R4a-M3) and
 * starts again at 40 ms after the next wake-up with work.
 *
 * Source slots: a pass traces only the active sources (compacted), synthesises and normalises
 * them per group and expands the IR set back into the slot order with silent inactive paths.
 *
 * IR serials (P3-05): every handover of an IR takes the next serial (passMutex, so they rise in
 * submission order) as the convolver tag. After the publication the serial becomes
 * publishedIrSerial(), then the IR callback runs, then the audio path releases the tag for
 * Engine::audibleIrSerial(). The silence of a failed pass has the tag 0.
 */
class SimulationLoop : public std::enable_shared_from_this<SimulationLoop>
{
public:
    SimulationLoop(EngineConfig config, std::shared_ptr<AudioPath> audio);
    ~SimulationLoop();

    SimulationLoop(const SimulationLoop&) = delete;
    SimulationLoop& operator=(const SimulationLoop&) = delete;

    void setScene(std::shared_ptr<const RoomMesh> scene);
    bool setEmitters(std::span<const Emitter> sources, std::span<const Emitter> receivers);
    bool setEmitters(std::span<const Emitter> sources, std::span<const Emitter> receivers,
                     std::span<const SourceSlot> slots);
    void setSettings(const SimulationSettings& settings);
    void setCallbacks(StatusCallback onStatus, IrReadyCallback onIrReady);
    void setDevice(const DeviceId& device);

    bool start();
    bool stop();
    /**
     * Destructor of the Engine: no more callbacks; stops the thread, or, on the simulation thread
     * itself (destroyed from a callback), lets it end after the callback without joining (logged).
     */
    void detach();
    bool isSimulationThread() const noexcept;

    SimulationResult simulate();
    /** The audio path was prepared for a new sample rate: synthesise again (no new trace). */
    void sampleRateChanged();

    EngineStatus status() const noexcept;
    std::shared_ptr<const ImpulseResponseSet> impulseResponses() const;
    std::shared_ptr<const std::vector<RaySegment>> rayPaths() const;
    double tailSeconds() const noexcept { return tail.load(std::memory_order_acquire); }
    /** Serial of the latest IR passed to the IR callback (see Engine::publishedIrSerial()). */
    std::uint64_t publishedIrSerial() const noexcept { return publishedSerial.load(std::memory_order_acquire); }

    void log(LogLevel level, const std::string& message) const noexcept;

private:
    struct Snapshot
    {
        SimulationInputs inputs;
        DeviceId device;
        std::uint64_t deviceGeneration = 0;
    };
    enum class Outcome
    {
        Finished, // final status published (Ready or an error status)
        Skipped,  // nothing changed significantly
        Cancelled // stop() or a newer sample rate: nothing published
    };

    static void threadMain(std::shared_ptr<SimulationLoop> self);
    bool storeEmitters(std::span<const Emitter> sources, std::span<const Emitter> receivers,
                       std::span<const SourceSlot> slots);
    void run();
    Snapshot takeSnapshot();

    // Pass pipeline (passMutex held).
    Outcome runPass(const Snapshot& snapshot, bool force, std::string& error) noexcept;
    Outcome tracePass(const Snapshot& snapshot, bool force, std::string& error);
    Outcome synthesizeAndPublish(std::string& error);
    void resynthesize() noexcept;
    bool takeResynthesisRequest();
    void finish(SimulationStatus status, const std::string& error) noexcept;
    void publishSilence() noexcept;
    void selectBackend(const DeviceId& wanted);
    bool fallBackToCpu(const std::string& reason);
    int maxIrLengthForBudget(int occupiedPaths) const;
    bool cancelled() const noexcept { return cancel.load(std::memory_order_acquire); }
    void notifyStatus() noexcept;
    void notifyIr(const std::shared_ptr<const ImpulseResponseSet>& irs) noexcept;
    void setStatus(SimulationStatus status) noexcept;

    const EngineConfig config;
    const std::shared_ptr<AudioPath> audio;

    // Inputs (control thread -> passes).
    mutable std::mutex inputMutex;
    std::condition_variable wake;
    SimulationInputs inputs;
    DeviceId wantedDevice;
    std::uint64_t inputGeneration = 1;
    std::uint64_t deviceGeneration = 1;
    bool resynthesisRequested = false;
    bool stopRequested = false;
    StatusCallback statusCallback;
    IrReadyCallback irCallback;

    // Thread.
    std::thread thread;
    std::atomic<bool> running { false };
    std::atomic<bool> cancel { false };
    std::atomic<bool> synchronousBusy { false };
    std::atomic<bool> callbacksEnabled { true };
    std::atomic<std::thread::id> simulationThreadId {};

    // Pass state (passMutex).
    std::mutex passMutex;
    std::unique_ptr<RaytraceBackend> backend;
    std::uint64_t appliedDeviceGeneration = 0;    // device wish the backend (or the last pass) used
    std::shared_ptr<const RoomMesh> sceneOnBackend;
    std::shared_ptr<const RoomMesh> statisticsScene; // scene of roomStatistics (P5-07b late decay)
    RoomStatistics sceneStatistics;
    std::optional<SimulationInputs> lastTraced;
    std::shared_ptr<const EnergyResponse> energy; // cached for the resynthesis at a new rate
    std::vector<SourceSlot> energySlots;          // slots of the inputs `energy` was traced for
    bool silencePublished = true;                 // the audio path plays no IR
    std::uint64_t irSerial = 0;                   // serial of the latest IR handover (tag, P3-05)
    std::atomic<std::uint64_t> publishedSerial { 0 }; // written only by a pass, read anywhere

    // Results (resultMutex).
    mutable std::mutex resultMutex;
    EngineStatus engineStatus;
    std::atomic<SimulationStatus> statusMirror { SimulationStatus::Idle }; // for status() without memory
    std::shared_ptr<const ImpulseResponseSet> currentIr;
    std::uint64_t publishedGeneration = 0; // AudioPath::generation() of the handover of currentIr
    std::shared_ptr<const std::vector<RaySegment>> currentRayPaths;
    std::atomic<double> tail { 0.0 }; // written under resultMutex (finish(): just before), read without
};
} // namespace nowave::engine
