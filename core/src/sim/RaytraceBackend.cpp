#include "sim/RaytraceBackend.h"

#include "sim/CpuRaytracer.h"
#include "sim/VulkanRaytracer.h"

#include <nowave/sim/Devices.h>

#include <cmath>
#include <glm/geometric.hpp>

namespace nowave
{
namespace
{
constexpr int kMaxTraceRays = 1 << 20;  // rays per source accepted by trace()
constexpr int kMaxTraceBounces = 1024;
constexpr int kMaxTraceBins = 10'000'000;

void setVector(float (&destination)[4], const glm::vec3& value) noexcept
{
    destination[0] = value.x;
    destination[1] = value.y;
    destination[2] = value.z;
    destination[3] = 0.0f;
}

bool isFinite(const glm::vec3& value) noexcept
{
    return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
}

glm::vec3 axisOf(const Emitter& emitter) noexcept
{
    const float length = glm::length(emitter.direction);
    return length > 1.0e-6f ? emitter.direction / length : glm::vec3(0.0f, 0.0f, -1.0f);
}
} // namespace

std::unique_ptr<RaytraceBackend> createRaytraceBackend(const DeviceId& device, int cpuThreads,
                                                       std::string& error)
{
    try
    {
        if (device.isCpu())
            return std::make_unique<CpuRaytracer>(cpuThreads);

        DeviceId gpuId = device;
        if (device.isAutomatic())
        {
            const auto chosen = resolveDevice(device, listDevices());
            if (!chosen.has_value() || chosen->kind == DeviceKind::Cpu)
            {
                error = "No hardware GPU with Vulkan compute support was found "
                        "(software Vulkan devices are only used when chosen explicitly).";
                return nullptr;
            }
            gpuId = chosen->id;
        }
        auto gpu = std::make_unique<VulkanRaytracer>();
        if (!gpu->initialize(gpuId))
        {
            error = gpu->getLastError();
            return nullptr;
        }
        return gpu;
    }
    catch (const std::exception& exception)
    {
        error = std::string("Could not create the raytracer: ") + exception.what();
        return nullptr;
    }
}

bool validateTraceRequest(const TraceRequest& request, std::string& error)
{
    const auto& sources = request.emitters.sources;
    const auto& receivers = request.emitters.receivers;
    if (sources.empty() || sources.size() > static_cast<size_t>(kMaxSources) ||
        receivers.empty() || receivers.size() > static_cast<size_t>(kMaxReceivers))
    {
        error = "Trace needs 1.." + std::to_string(kMaxSources) + " sources and 1.."
                + std::to_string(kMaxReceivers) + " receivers (got "
                + std::to_string(sources.size()) + " x " + std::to_string(receivers.size())
                + ").";
        return false;
    }
    if (request.raysPerSource < 1 || request.raysPerSource > kMaxTraceRays ||
        request.maxBounces < 0 || request.maxBounces > kMaxTraceBounces)
    {
        error = "Invalid ray settings (" + std::to_string(request.raysPerSource) + " rays, "
                + std::to_string(request.maxBounces) + " bounces).";
        return false;
    }
    const int bins = binCount(request);
    if (bins <= 0 || bins > kMaxTraceBins || !(request.receiverRadius > 0.0f) ||
        !(request.speedOfSound > 0.0f))
    {
        error = "Invalid histogram or physics settings.";
        return false;
    }
    for (const auto* list : { &sources, &receivers })
        for (const auto& emitter : *list)
            if (!isFinite(emitter.position) || !isFinite(emitter.direction) ||
                static_cast<int>(emitter.pattern) < 0 ||
                emitter.pattern > MicrophonePattern::FigureEight)
            {
                error = "Emitter with an invalid position, direction or pattern.";
                return false;
            }
    return true;
}

RaytraceParameters makeRaytraceParameters(const TraceRequest& request, int numBins, int tapCapacity)
{
    RaytraceParameters parameters {};
    const auto& sources = request.emitters.sources;
    const auto& receivers = request.emitters.receivers;
    for (size_t i = 0; i < sources.size(); ++i)
    {
        setVector(parameters.sourcePositions[i], sources[i].position);
        setVector(parameters.sourceDirections[i], axisOf(sources[i]));
        parameters.sourcePatterns[i] = static_cast<int32_t>(sources[i].pattern);
    }
    for (size_t i = 0; i < receivers.size(); ++i)
    {
        setVector(parameters.receiverPositions[i], receivers[i].position);
        setVector(parameters.receiverDirections[i], axisOf(receivers[i]));
        parameters.receiverPatterns[i] = static_cast<int32_t>(receivers[i].pattern);
    }
    parameters.configuration[0] = static_cast<int32_t>(sources.size());
    parameters.configuration[1] = static_cast<int32_t>(receivers.size());
    parameters.configuration[2] = request.raysPerSource;
    parameters.configuration[3] = request.maxBounces;
    parameters.work[0] = 0;
    parameters.work[1] = 0;
    parameters.work[2] = tapCapacity;
    parameters.work[3] = numBins;
    parameters.physics[0] = request.receiverRadius;
    parameters.physics[1] = request.speedOfSound;
    parameters.physics[2] = static_cast<float>(request.binSeconds);
    parameters.physics[3] = request.recordRayPaths ? 1.0f : 0.0f;
    return parameters;
}

void prepareEnergyResponse(const TraceRequest& request, int numBins, EnergyResponse& response)
{
    const int numSources = static_cast<int>(request.emitters.sources.size());
    const int numReceivers = static_cast<int>(request.emitters.receivers.size());
    response = EnergyResponse {};
    response.binSeconds = request.binSeconds;
    response.rays = request.raysPerSource;
    response.bounces = request.maxBounces;
    response.resize(numSources, numReceivers, numBins);
    for (int source = 0; source < numSources; ++source)
        for (int receiver = 0; receiver < numReceivers; ++receiver)
        {
            const float distance =
                glm::distance(request.emitters.sources[static_cast<size_t>(source)].position,
                              request.emitters.receivers[static_cast<size_t>(receiver)].position);
            response.directAt(source, receiver).delaySeconds = distance / request.speedOfSound;
        }
}

bool accumulateTaps(const RayTap* taps, std::size_t count, EnergyResponse& response,
                    std::vector<double>& energy, std::string& error)
{
    for (std::size_t i = 0; i < count; ++i)
    {
        const RayTap& tap = taps[i];
        bool valid = tap.source >= 0 && tap.source < response.numSources && tap.receiver >= 0 &&
                     tap.receiver < response.numReceivers && tap.kind >= 0 &&
                     tap.kind <= static_cast<int32_t>(RayTapKind::Diffuse) &&
                     std::isfinite(tap.timeSeconds);
        for (int band = 0; band < kBandCount && valid; ++band)
            valid = std::isfinite(tap.energy[band]) && tap.energy[band] >= 0.0f;
        if (valid && tap.kind != static_cast<int32_t>(RayTapKind::Direct))
            valid = tap.bin >= 0 && tap.bin < response.numBins;
        if (!valid)
        {
            error = "The raytracer produced an invalid tap (index, time or energy out of range).";
            return false;
        }

        if (tap.kind == static_cast<int32_t>(RayTapKind::Direct))
        {
            DirectPath& direct = response.directAt(tap.source, tap.receiver);
            direct.visible = true;
            direct.energy = tap.energy[0];
            direct.delaySeconds = tap.timeSeconds;
            continue;
        }
        for (int band = 0; band < kBandCount; ++band)
            energy[response.energyIndex(tap.source, tap.receiver, band, tap.bin)] += tap.energy[band];
    }
    return true;
}
} // namespace nowave
