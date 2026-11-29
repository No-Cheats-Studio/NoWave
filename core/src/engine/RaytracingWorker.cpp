#include <nowave/engine/RaytracingWorker.h>

#include "sim/RaytraceParameters.h"
#include "sim/VulkanContext.h"
#include "sim/VulkanRaytracer.h"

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
    gpuGeneration.fetch_add(1, std::memory_order_acq_rel);
    publishRayPaths({});
    vulkanAvailable.store(false, std::memory_order_release);
    status.store(SimulationStatus::NoDevice, std::memory_order_release);
    running.store(true, std::memory_order_release);
    thread = std::thread(&RaytracingWorker::threadFunc, this);
}

void RaytracingWorker::stop()
{
    running.store(false, std::memory_order_release);
    if (thread.joinable())
        thread.join();
}

std::vector<std::string> RaytracingWorker::listComputeDevices()
{
    return VulkanContext::listComputeDevices();
}

SimulationStatus RaytracingWorker::getStatus() const noexcept
{
    return status.load(std::memory_order_acquire);
}

void RaytracingWorker::setPreferredGpu(const std::string& deviceName)
{
    {
        const std::lock_guard<std::mutex> lock(gpuMutex);
        if (preferredGpu == deviceName)
            return;
        preferredGpu = deviceName;
    }
    gpuGeneration.fetch_add(1, std::memory_order_acq_rel);
}

std::string RaytracingWorker::getActiveGpuName() const
{
    const std::lock_guard<std::mutex> lock(gpuMutex);
    return activeGpu;
}

bool RaytracingWorker::isVulkanAvailable() const noexcept
{
    return vulkanAvailable.load(std::memory_order_acquire);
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

void RaytracingWorker::logMessage(LogLevel level, const std::string& message) const
{
    if (log)
        log(level, message);
}

// One pass on the worker thread: trace, IR length (E2), synthesis, normalisation per receiver (E1).
bool RaytracingWorker::simulate(const SimulationSetup& setup, ImpulseResponseSet& irs,
                                std::vector<RaySegment>& rayPaths)
{
    const TraceRequest request = makeTraceRequest(setup);
    EnergyResponse energy;
    if (!raytracer->trace(request, energy, &rayPaths))
    {
        logMessage(LogLevel::Error, "NoWave: GPU raytrace failed. " + raytracer->getLastError());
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

void RaytracingWorker::threadFunc()
{
    bool gpuReady = false;
    int appliedGeneration = -1;
    bool hasPublishedIR = false;
    bool sceneReady = false;
    while (running.load(std::memory_order_acquire))
    {
        const bool gpuChanged = appliedGeneration != gpuGeneration.load(std::memory_order_acquire);
        if (gpuChanged)
        {
            appliedGeneration = gpuGeneration.load(std::memory_order_acquire);
            std::string wanted;
            {
                const std::lock_guard<std::mutex> lock(gpuMutex);
                wanted = preferredGpu;
            }
            raytracer.reset();
            raytracer = std::make_unique<VulkanRaytracer>();
            gpuReady = raytracer->initialize(wanted);
            sceneReady = false;
            lastMesh.reset();
            vulkanAvailable.store(gpuReady, std::memory_order_release);
            {
                const std::lock_guard<std::mutex> lock(gpuMutex);
                activeGpu = gpuReady ? raytracer->getDeviceName() : std::string();
            }
            if (gpuReady)
                logMessage(LogLevel::Info, "NoWave: Using GPU " + raytracer->getDeviceName());
            else
            {
                status.store(SimulationStatus::NoDevice, std::memory_order_release);
                logMessage(LogLevel::Warning,
                           "NoWave: Vulkan raytracing unavailable; no impulse response will be produced. " +
                               raytracer->getLastError());
            }
        }

        const auto mesh = meshProvider ? meshProvider() : nullptr;
        const bool meshChanged = mesh != lastMesh || (gpuChanged && mesh != nullptr);
        // One snapshot per pass: change detection, trace and the recorded state use the same values.
        const SimulationSetup setup = sanitized(setupProvider ? setupProvider() : SimulationSetup {});
        const bool parametersChanged = !lastSetup || simulationSetupChanged(setup, *lastSetup);
        if (meshChanged || parametersChanged || gpuChanged)
        {
            publishRayPaths({});
            const bool meshValid = mesh != nullptr && mesh->isValid();
            auto newStatus = !gpuReady ? SimulationStatus::NoDevice
                                       : (meshValid ? SimulationStatus::Computing
                                                    : SimulationStatus::NoRoom);
            status.store(newStatus, std::memory_order_release);

            if (meshChanged)
            {
                sceneReady = meshValid && gpuReady && raytracer->setScene(*mesh);
                if (meshValid && gpuReady && !sceneReady)
                {
                    newStatus = SimulationStatus::Failed;
                    logMessage(LogLevel::Error,
                               "NoWave: Failed to upload room BVH. " + raytracer->getLastError());
                }
            }

            std::vector<RaySegment> rayPaths;
            ImpulseResponseSet irs;
            bool publish = false;
            if (newStatus == SimulationStatus::Computing && sceneReady)
            {
                if (simulate(setup, irs, rayPaths))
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
                // Without a GPU result an empty IR is published, so the signal stays dry.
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

        std::this_thread::sleep_for(std::chrono::milliseconds(kDebounceMs));
    }

    vulkanAvailable.store(false, std::memory_order_release);
    status.store(SimulationStatus::NoDevice, std::memory_order_release);
    raytracer.reset();
}
} // namespace nowave