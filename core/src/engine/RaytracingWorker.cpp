#include <nowave/engine/RaytracingWorker.h>

#include "sim/CpuRaytracer.h"
#include "sim/RaytraceBackend.h"
#include "sim/RaytraceParameters.h"

#include <nowave/sim/EmitterLayout.h>
#include <nowave/synthesis/IrLength.h>
#include <nowave/synthesis/IrSynthesizer.h>
#include <nowave/synthesis/LevelNormalizer.h>

#include <algorithm>
#include <chrono>
#include <cmath>

namespace nowave
{
namespace
{
constexpr float kPositionChangeDeltaM   = 0.01f;  // 1 cm threshold
constexpr int   kDebounceMs             = 40;     // ~25 Hz max update rate
constexpr float kRotationChangeDeltaDeg = 1.0f;
constexpr double kIrDynamicRangeDb      = 60.0;   // IR ends 60 dB below the maximum (E2)

template <typename Enum>
Enum clampEnum(Enum value, Enum maximum) noexcept
{
    return static_cast<Enum>(std::clamp(static_cast<int>(value), 0, static_cast<int>(maximum)));
}

SimulationSetup sanitized(SimulationSetup setup) noexcept
{
    setup.outputType = clampEnum(setup.outputType, OutputType::PA);
    setup.inputType = clampEnum(setup.inputType, InputType::PA);
    setup.microphonePattern = clampEnum(setup.microphonePattern, MicrophonePattern::FigureEight);
    for (auto& pattern : setup.paMicrophonePatterns)
        pattern = clampEnum(pattern, MicrophonePattern::FigureEight);
    setup.rayCount = std::clamp(setup.rayCount, kMinRayCount, kMaxRayCount);
    setup.rayBounces = std::clamp(setup.rayBounces, 0, kMaxRayBounces);
    return setup;
}

bool poseChanged(const EmitterPose& current, const EmitterPose& last) noexcept
{
    return std::abs(current.position.x - last.position.x) >= kPositionChangeDeltaM ||
           std::abs(current.position.y - last.position.y) >= kPositionChangeDeltaM ||
           std::abs(current.position.z - last.position.z) >= kPositionChangeDeltaM ||
           std::abs(current.yawDegrees - last.yawDegrees) >= kRotationChangeDeltaDeg ||
           std::abs(current.pitchDegrees - last.pitchDegrees) >= kRotationChangeDeltaDeg;
}

bool simulationSetupChanged(const SimulationSetup& current, const SimulationSetup& last) noexcept
{
    return poseChanged(current.source, last.source) ||
           poseChanged(current.receiver, last.receiver) ||
           current.outputType != last.outputType ||
           current.inputType != last.inputType ||
           current.microphonePattern != last.microphonePattern ||
           current.paMicrophonePatterns != last.paMicrophonePatterns ||
           current.rayCount != last.rayCount ||
           current.rayBounces != last.rayBounces ||
           current.recordRayPaths != last.recordRayPaths ||
           poseChanged(current.paSources[0], last.paSources[0]) ||
           poseChanged(current.paSources[1], last.paSources[1]) ||
           poseChanged(current.paReceivers[0], last.paReceivers[0]) ||
           poseChanged(current.paReceivers[1], last.paReceivers[1]);
}

TraceRequest makeTraceRequest(const SimulationSetup& setup)
{
    TraceRequest request;
    request.emitters = makeEmitterLayout(setup);
    request.raysPerSource = setup.rayCount;
    request.maxBounces = setup.rayBounces;
    request.maxSeconds = kMaxIrSeconds;
    request.recordRayPaths = setup.recordRayPaths;
    return request;
}
} // namespace

RaytracingWorker::RaytracingWorker(SetupProvider simulationSetupProvider,
                                   IrSink impulseResponseSink,
                                   MeshProvider roomProvider,
                                   LogCallback logCallback)
    : setupProvider(std::move(simulationSetupProvider)),
      irSink(std::move(impulseResponseSink)),
      meshProvider(std::move(roomProvider)),
      log(std::move(logCallback))
{
}

RaytracingWorker::~RaytracingWorker()
{
    stop();
}

void RaytracingWorker::start(double rate)
{
    stop();
    sampleRate = rate > 0.0 ? rate : 44100.0;
    lastMesh.reset();
    lastSetup.reset();
    deviceGeneration.fetch_add(1, std::memory_order_acq_rel);
    publishRayPaths({});
    status.store(SimulationStatus::NoDevice, std::memory_order_release);
    cancelTrace.store(false, std::memory_order_release);
    running.store(true, std::memory_order_release);
    thread = std::thread(&RaytracingWorker::threadFunc, this);
}

void RaytracingWorker::stop()
{
    running.store(false, std::memory_order_release);
    cancelTrace.store(true, std::memory_order_release);
    if (thread.joinable())
        thread.join();
}

std::vector<DeviceInfo> RaytracingWorker::listDevices()
{
    return nowave::listDevices();
}

SimulationStatus RaytracingWorker::getStatus() const noexcept
{
    return status.load(std::memory_order_acquire);
}

void RaytracingWorker::setDevice(const DeviceId& device)
{
    {
        const std::lock_guard<std::mutex> lock(deviceMutex);
        if (wantedDevice == device)
            return;
        wantedDevice = device;
    }
    deviceGeneration.fetch_add(1, std::memory_order_acq_rel);
}

DeviceId RaytracingWorker::getDevice() const
{
    const std::lock_guard<std::mutex> lock(deviceMutex);
    return wantedDevice;
}

void RaytracingWorker::setCpuThreads(int threads)
{
    {
        const std::lock_guard<std::mutex> lock(deviceMutex);
        if (cpuThreads == threads)
            return;
        cpuThreads = threads;
    }
    deviceGeneration.fetch_add(1, std::memory_order_acq_rel);
}

std::optional<DeviceInfo> RaytracingWorker::getActiveDevice() const
{
    const std::lock_guard<std::mutex> lock(deviceMutex);
    return activeDevice;
}

bool RaytracingWorker::isFallbackActive() const noexcept
{
    return fallbackActive.load(std::memory_order_acquire);
}

std::shared_ptr<const std::vector<RaySegment>>
RaytracingWorker::getRayPathsSnapshot() const
{
    const std::lock_guard<std::mutex> lock(rayPathsMutex);
    return rayPathsSnapshot;
}

void RaytracingWorker::publishRayPaths(std::vector<RaySegment> paths)
{
    auto snapshot =
        std::make_shared<const std::vector<RaySegment>>(std::move(paths));
    const std::lock_guard<std::mutex> lock(rayPathsMutex);
    rayPathsSnapshot = std::move(snapshot);
}

void RaytracingWorker::logMessage(LogLevel level, const std::string& message) const noexcept
{
    try
    {
        if (log)
            log(level, message);
    }
    catch (...)
    {
        // A throwing log callback must not end the worker thread (review R1-W1).
    }
}

// Worker thread: a pass threw (std::bad_alloc, an exception from a callback). The host keeps
// running: status Failed, an empty IR if one was published (dry signal), and the inputs of the
// pass count as handled, so the same state is not retried every 40 ms (review R1-W1).
void RaytracingWorker::recoverFromException(const char* what, bool& hasPublishedIR) noexcept
{
    logMessage(LogLevel::Error, std::string("NoWave: The simulation pass failed with an exception (")
                                    + (what != nullptr ? what : "unknown") + ").");
    status.store(SimulationStatus::Failed, std::memory_order_release);
    try
    {
        publishRayPaths({});
        if (hasPublishedIR && (!irSink || irSink(ImpulseResponseSet {})))
            hasPublishedIR = false;
    }
    catch (...)
    {
        logMessage(LogLevel::Error, "NoWave: Publishing the empty impulse response failed as well.");
    }
}

// One pass on the worker thread: trace, IR length (E2), synthesis, normalisation per receiver (E1).
bool RaytracingWorker::simulate(const SimulationSetup& setup, ImpulseResponseSet& irs,
                                std::vector<RaySegment>& rayPaths)
{
    const TraceRequest request = makeTraceRequest(setup);
    EnergyResponse energy;
    if (!backend->trace(request, energy, &rayPaths))
    {
        if (running.load(std::memory_order_acquire))
            logMessage(LogLevel::Error, "NoWave: Raytrace on " + backend->info().name + " failed. "
                                            + backend->getLastError());
        return false;
    }

    const IrLength length = estimateIrLength(energy, kIrDynamicRangeDb, kMaxIrSeconds,
                                             kIrMemoryBudgetBytes,
                                             energy.numSources * energy.numReceivers, sampleRate);
    SynthesisSettings settings;
    settings.sampleRate = sampleRate;
    settings.lengthSamples = length.samples;
    settings.seed = kSynthesisSeed;
    settings.truncated = length.truncated;
    irs = synthesizeIr(energy, settings);
    normalize(irs, NormalizationMode::PerReceiver);
    if (length.truncated)
        logMessage(LogLevel::Warning,
                   "NoWave: Impulse response shortened to " + std::to_string(irs.durationSeconds())
                       + " s (length cap or memory budget).");
    return true;
}

// Worker thread: (re)creates the backend for the wanted device. A GPU that is missing or cannot
// be initialised is replaced by the CPU raytracer (fallback, logged and visible in the status).
void RaytracingWorker::selectBackend()
{
    DeviceId wanted;
    int threads = 0;
    {
        const std::lock_guard<std::mutex> lock(deviceMutex);
        wanted = wantedDevice;
        threads = cpuThreads;
    }

    backend.reset();
    std::string error;
    if (!wanted.isCpu())
    {
        backend = createRaytraceBackend(wanted, threads, error);
        // A stored GPU that is missing (project from another machine) uses the best GPU instead,
        // like the name preference before P06.
        if (backend == nullptr && wanted.isGpu())
        {
            logMessage(LogLevel::Warning, "NoWave: " + error + " Using the automatic device choice.");
            backend = createRaytraceBackend(DeviceId::automatic(), threads, error);
        }
        if (backend == nullptr)
            logMessage(LogLevel::Warning, "NoWave: GPU raytracing unavailable. " + error
                                              + " Falling back to the CPU raytracer.");
    }
    if (backend == nullptr)
    {
        backend = createRaytraceBackend(DeviceId::cpu(), threads, error);
        if (backend == nullptr)
            logMessage(LogLevel::Error, "NoWave: CPU raytracer unavailable. " + error);
    }

    auto* cpu = dynamic_cast<CpuRaytracer*>(backend.get());
    if (cpu != nullptr)
        cpu->setCancelFlag(&cancelTrace);
    const bool fallback = cpu != nullptr && !wanted.isCpu();
    fallbackActive.store(fallback, std::memory_order_release);
    {
        const std::lock_guard<std::mutex> lock(deviceMutex);
        activeDevice = backend != nullptr ? std::optional<DeviceInfo>(backend->info()) : std::nullopt;
    }
    if (cpu != nullptr)
        logMessage(LogLevel::Info, "NoWave: Using the CPU raytracer (" + std::to_string(cpu->getThreadCount())
                                       + " threads)" + (fallback ? " as fallback." : "."));
    else if (backend != nullptr)
        logMessage(LogLevel::Info, "NoWave: Using GPU " + backend->info().name);
}

// Worker thread: replaces a failed GPU backend by the CPU raytracer. False if already on the CPU.
bool RaytracingWorker::fallBackToCpu(const std::string& reason)
{
    if (backend == nullptr || dynamic_cast<CpuRaytracer*>(backend.get()) != nullptr)
        return false;
    int threads = 0;
    {
        const std::lock_guard<std::mutex> lock(deviceMutex);
        threads = cpuThreads;
    }
    logMessage(LogLevel::Warning, "NoWave: " + reason + " Falling back to the CPU raytracer.");
    std::string error;
    backend = createRaytraceBackend(DeviceId::cpu(), threads, error);
    auto* cpu = dynamic_cast<CpuRaytracer*>(backend.get());
    if (cpu == nullptr)
    {
        logMessage(LogLevel::Error, "NoWave: CPU raytracer unavailable. " + error);
        backend.reset();
        fallbackActive.store(false, std::memory_order_release);
        const std::lock_guard<std::mutex> lock(deviceMutex);
        activeDevice.reset();
        return false;
    }
    cpu->setCancelFlag(&cancelTrace);
    fallbackActive.store(true, std::memory_order_release);
    const std::lock_guard<std::mutex> lock(deviceMutex);
    activeDevice = backend->info();
    return true;
}

void RaytracingWorker::threadFunc()
{
    int appliedGeneration = -1;
    bool hasPublishedIR = false;
    bool sceneReady = false;
    bool reuploadScene = false; // after an exception the scene state is unknown
    while (running.load(std::memory_order_acquire))
    {
        // Inputs of this pass, recorded as handled if the pass throws.
        std::shared_ptr<const RoomMesh> passMesh;
        std::optional<SimulationSetup> passSetup;
        try
        {
            const bool deviceChanged = appliedGeneration != deviceGeneration.load(std::memory_order_acquire);
            if (deviceChanged)
            {
                appliedGeneration = deviceGeneration.load(std::memory_order_acquire);
                selectBackend();
                sceneReady = false;
                lastMesh.reset();
                if (backend == nullptr)
                    status.store(SimulationStatus::NoDevice, std::memory_order_release);
            }

            const auto mesh = meshProvider ? meshProvider() : nullptr;
            passMesh = mesh;
            const bool meshChanged = mesh != lastMesh || (deviceChanged && mesh != nullptr);
            // One snapshot per pass: change detection, trace and the recorded state use the same values.
            const SimulationSetup setup = sanitized(setupProvider ? setupProvider() : SimulationSetup {});
            passSetup = setup;
            const bool parametersChanged = !lastSetup || simulationSetupChanged(setup, *lastSetup);
            if (meshChanged || parametersChanged || deviceChanged)
            {
                publishRayPaths({});
                const bool meshValid = mesh != nullptr && mesh->isValid();
                auto newStatus = backend == nullptr ? SimulationStatus::NoDevice
                                                    : (meshValid ? SimulationStatus::Computing
                                                                 : SimulationStatus::NoRoom);
                status.store(newStatus, std::memory_order_release);

                if (meshChanged || reuploadScene)
                {
                    reuploadScene = false;
                    sceneReady = meshValid && backend != nullptr && backend->setScene(*mesh);
                    if (meshValid && backend != nullptr && !sceneReady
                        && fallBackToCpu("Failed to upload the room BVH to " + backend->info().name + ". "
                                         + backend->getLastError()))
                        sceneReady = backend->setScene(*mesh);
                    if (meshValid && backend != nullptr && !sceneReady)
                    {
                        newStatus = SimulationStatus::Failed;
                        logMessage(LogLevel::Error, "NoWave: Failed to build the room BVH. " + backend->getLastError());
                    }
                }

                std::vector<RaySegment> rayPaths;
                ImpulseResponseSet irs;
                bool publish = false;
                if (newStatus == SimulationStatus::Computing && sceneReady)
                {
                    bool simulated = simulate(setup, irs, rayPaths);
                    if (!running.load(std::memory_order_acquire))
                        break; // stop() during the trace: publish nothing
                    // A failing GPU (device lost, out of memory) is replaced by the CPU for this pass.
                    if (!simulated && fallBackToCpu("Raytracing on the GPU failed."))
                    {
                        rayPaths.clear();
                        sceneReady = backend->setScene(*mesh);
                        simulated = sceneReady && simulate(setup, irs, rayPaths);
                        if (!running.load(std::memory_order_acquire))
                            break;
                    }
                    if (simulated)
                    {
                        newStatus = SimulationStatus::Ready;
                    }
                    else
                    {
                        rayPaths.clear();
                        irs = ImpulseResponseSet {};
                        newStatus = SimulationStatus::Failed;
                    }
                    publish = true;
                }
                else if (hasPublishedIR)
                {
                    // Without a result an empty IR is published, so the signal stays dry.
                    publish = true;
                }

                if (publish)
                {
                    // The sink takes over the IR (the plugin prepares its convolution buffers there).
                    const bool accepted = !irSink || irSink(irs);
                    if (!accepted && newStatus == SimulationStatus::Ready)
                        newStatus = SimulationStatus::Failed;
                    hasPublishedIR = newStatus == SimulationStatus::Ready;
                }

                status.store(newStatus, std::memory_order_release);
                publishRayPaths(std::move(rayPaths));
                lastMesh = mesh;
                lastSetup = setup;
            }
        }
        catch (const std::exception& exception)
        {
            recoverFromException(exception.what(), hasPublishedIR);
            sceneReady = false;
            reuploadScene = true;
            lastMesh = passMesh;
            if (passSetup)
                lastSetup = passSetup;
        }
        catch (...)
        {
            recoverFromException(nullptr, hasPublishedIR);
            sceneReady = false;
            reuploadScene = true;
            lastMesh = passMesh;
            if (passSetup)
                lastSetup = passSetup;
        }

        std::this_thread::sleep_for(std::chrono::milliseconds(kDebounceMs));
    }

    status.store(SimulationStatus::NoDevice, std::memory_order_release);
    fallbackActive.store(false, std::memory_order_release);
    backend.reset();
    const std::lock_guard<std::mutex> lock(deviceMutex);
    activeDevice.reset();
}
} // namespace nowave
