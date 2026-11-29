#include <nowave/engine/RaytracingWorker.h>

#include "sim/RaytraceParameters.h"
#include "sim/VulkanContext.h"
#include "sim/VulkanRaytracer.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <glm/geometric.hpp>

namespace nowave
{
namespace
{
constexpr float kPositionChangeDeltaM   = 0.01f;  // 1 cm threshold
constexpr int   kDebounceMs             = 40;     // ~25 Hz max update rate
constexpr float kSpeedOfSound           = 343.0f; // m/s
constexpr float kListenerRadius         = 0.2f;   // metres
constexpr float kRotationChangeDeltaDeg = 1.0f;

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

void setVector(float (&destination)[4], const glm::vec3& value, float w) noexcept
{
    destination[0] = value.x;
    destination[1] = value.y;
    destination[2] = value.z;
    destination[3] = w;
}

RaytraceParameters makeRaytraceParameters(const SimulationSetup& setup,
                                          double sampleRate,
                                          int maxIRSamples) noexcept
{
    RaytraceParameters result {};
    const auto outputType = setup.outputType;
    const auto inputType = setup.inputType;
    const auto microphonePattern = setup.microphonePattern;
    const auto leftPattern = setup.paMicrophonePatterns[0];
    const auto rightPattern = setup.paMicrophonePatterns[1];

    const glm::vec3 sourceCenter = setup.source.position;
    const glm::vec3 receiverCenter = setup.receiver.position;
    const float sourceYaw = setup.source.yawDegrees;
    const float sourcePitch = setup.source.pitchDegrees;
    const float receiverYaw = setup.receiver.yawDegrees;
    const float receiverPitch = setup.receiver.pitchDegrees;
    const glm::vec3 sourceRight = rightFromYaw(sourceYaw);
    const glm::vec3 receiverRight = rightFromYaw(receiverYaw);

    const int sourceCount = outputType == OutputType::Vocal ? 1 : 2;
    const int receiverCount = inputType == InputType::Microphone ? 1 : 2;
    result.configuration[0] = sourceCount;
    result.configuration[1] = receiverCount;
    result.configuration[2] = static_cast<int>(outputType);
    result.configuration[3] = static_cast<int>(inputType);
    result.patterns[0] = static_cast<int>(MicrophonePattern::Cardioid);

    for (int source = 0; source < sourceCount; ++source)
    {
        const bool left = source == 0;
        const float side = left ? -1.0f : 1.0f;
        if (outputType == OutputType::PA)
        {
            // PA: each speaker has its own placement and orientation.
            const EmitterPose& pose = setup.paSources[static_cast<size_t>(source)];
            setVector(result.sourcePositions[source], pose.position, 1.0f);
            setVector(result.sourceDirections[source],
                      directionFromYawPitch(pose.yawDegrees, pose.pitchDegrees), 0.0f);
            continue;
        }

        float offset = 0.0f;
        float yawOffset = 0.0f;
        if (outputType == OutputType::SpeakerBox)
        {
            offset = 0.06f;
            yawOffset = side * 30.0f;
        }
        setVector(result.sourcePositions[source],
                  sourceCenter + sourceRight * (side * offset), 1.0f);
        setVector(result.sourceDirections[source],
                  directionFromYawPitch(sourceYaw + yawOffset, sourcePitch), 0.0f);
    }

    for (int receiver = 0; receiver < receiverCount; ++receiver)
    {
        const bool left = receiver == 0;
        const float side = left ? -1.0f : 1.0f;
        if (inputType == InputType::PA)
        {
            // PA: each microphone has its own placement and orientation.
            const EmitterPose& pose = setup.paReceivers[static_cast<size_t>(receiver)];
            setVector(result.receiverPositions[receiver], pose.position, 1.0f);
            setVector(result.receiverDirections[receiver],
                      directionFromYawPitch(pose.yawDegrees, pose.pitchDegrees), 0.0f);
            result.patterns[receiver + 1] = static_cast<int>(left ? leftPattern : rightPattern);
            continue;
        }

        float offset = 0.0f;
        float yawOffset = 0.0f;
        if (inputType == InputType::Ears)
        {
            offset = 0.09f;
            yawOffset = side * 10.0f;
        }
        setVector(result.receiverPositions[receiver],
                  receiverCenter + receiverRight * (side * offset), 1.0f);
        setVector(result.receiverDirections[receiver],
                  directionFromYawPitch(receiverYaw + yawOffset, receiverPitch), 0.0f);
        result.patterns[receiver + 1] = static_cast<int>(
            inputType == InputType::Microphone ? microphonePattern
                                               : MicrophonePattern::Cardioid);
    }

    result.physics[0] = kListenerRadius;
    result.physics[1] = kSpeedOfSound;
    result.physics[2] = static_cast<float>(sampleRate);
    result.physics[3] = setup.recordRayPaths ? 1.0f : 0.0f;
    result.limits[0] = maxIRSamples;
    result.limits[1] = kMaxRayTaps;
    result.limits[2] = setup.rayCount;
    result.limits[3] = setup.rayBounces;
    return result;
}
} // namespace

RaytracingWorker::RaytracingWorker(SetupProvider simulationSetupProvider,
                                   IrSink impulseResponseSink,
                                   MeshProvider roomProvider,
                                   int maxIrSamples,
                                   LogCallback logCallback)
    : setupProvider(std::move(simulationSetupProvider)),
      irSink(std::move(impulseResponseSink)),
      meshProvider(std::move(roomProvider)),
      log(std::move(logCallback))
{
    ir.allocate(maxIrSamples);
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
            bool publish = false;
            if (newStatus == SimulationStatus::Computing && sceneReady)
            {
                ir.clear();
                const RaytraceParameters traceParameters =
                    makeRaytraceParameters(setup, sampleRate, static_cast<int>(ir.channels[0].size()));
                const bool traced = raytracer->trace(
                    traceParameters,
                    traceParameters.limits[2],
                    traceParameters.limits[3],
                    ir,
                    rayPaths);
                if (!traced)
                {
                    rayPaths.clear();
                    ir.clear();
                    newStatus = SimulationStatus::Failed;
                    logMessage(LogLevel::Error,
                               "NoWave: GPU raytrace failed. " + raytracer->getLastError());
                }
                else
                {
                    newStatus = SimulationStatus::Ready;
                }
                publish = true;
            }
            else if (hasPublishedIR)
            {
                // Without a GPU result an empty IR is published, so the signal stays dry.
                ir.clear();
                publish = true;
            }

            if (publish)
            {
                // The sink takes over the IR (the plugin prepares its convolution buffers there).
                const bool accepted = !irSink || irSink(ir);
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