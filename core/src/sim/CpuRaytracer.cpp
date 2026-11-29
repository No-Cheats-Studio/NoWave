#include "sim/CpuRaytracer.h"

#include "sim/ShaderMath.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <exception>
#include <mutex>
#include <system_error>
#include <thread>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#elif defined(__linux__)
#include <sched.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>
#elif defined(__APPLE__)
#include <pthread.h>
#include <pthread/qos.h>
#endif

namespace nowave
{
namespace
{
using shader::cross;
using shader::dot;
using shader::length;
using shader::normalize;
using shader::vec3;

constexpr int kTapDirect = 0;   // RayTapKind::Direct
constexpr int kTapSpecular = 1; // RayTapKind::Specular
constexpr int kTapDiffuse = 2;  // RayTapKind::Diffuse
constexpr float kOpenSegment = 1e30f;
constexpr int kBlockSize = 64; // work items per block (local_size_x of the shader)
constexpr int kMaxThreads = 64;

// Energy per octave band (shader: vec4 a = 125..1000 Hz, vec2 b = 2000, 4000 Hz).
struct Bands
{
    float e[kBandCount];
};

Bands scaled(const Bands& energy, float factor) noexcept
{
    Bands result;
    for (int band = 0; band < kBandCount; ++band)
        result.e[band] = energy.e[band] * factor;
    return result;
}

float maxBand(const Bands& e) noexcept
{
    return std::max(std::max(std::max(e.e[0], e.e[1]), std::max(e.e[2], e.e[3])),
                    std::max(e.e[4], e.e[5]));
}

float meanBand(const Bands& e) noexcept
{
    return (e.e[0] + e.e[1] + e.e[2] + e.e[3] + e.e[4] + e.e[5]) * (1.0f / 6.0f);
}

vec3 xyz(const float (&v)[4]) noexcept { return { v[0], v[1], v[2] }; }

bool slab(float origin, float direction, float lower, float upper, float& nearT, float& farT) noexcept
{
    if (std::abs(direction) < 1e-8f)
        return origin >= lower && origin <= upper;

    const float t0 = (lower - origin) / direction;
    const float t1 = (upper - origin) / direction;
    nearT = std::max(nearT, std::min(t0, t1));
    farT = std::min(farT, std::max(t0, t1));
    return farT >= std::max(nearT, 0.0f);
}

bool rayAABB(const vec3& ro, const vec3& rd, const vec3& bmin, const vec3& bmax, float& nearT) noexcept
{
    nearT = 0.0f;
    float farT = 1e30f;
    return slab(ro.x, rd.x, bmin.x, bmax.x, nearT, farT) &&
           slab(ro.y, rd.y, bmin.y, bmax.y, nearT, farT) &&
           slab(ro.z, rd.z, bmin.z, bmax.z, nearT, farT);
}

bool rayTriangle(const vec3& ro, const vec3& rd, const vec3& v0, const vec3& v1, const vec3& v2,
                 float& t) noexcept
{
    const float EPS = 1e-7f;
    const vec3 e1 = v1 - v0;
    const vec3 e2 = v2 - v0;
    const vec3 h = cross(rd, e2);
    const float a = dot(e1, h);
    if (std::abs(a) < EPS)
        return false;
    const float f = 1.0f / a;
    const vec3 s = ro - v0;
    const float u = f * dot(s, h);
    if (u < 0.0f || u > 1.0f)
        return false;
    const vec3 q = cross(s, e1);
    const float v = f * dot(rd, q);
    if (v < 0.0f || u + v > 1.0f)
        return false;
    t = f * dot(e2, q);
    return t > EPS;
}

/** Taps and recorded segments of one block of work items, in work-index order. */
struct BlockOutput
{
    std::vector<RayTap> taps;
    std::vector<RaySegment> segments;
};

/**
 * The shader's main() and its helpers for one work item. `simulation` is the same parameter
 * block the GPU receives; the scene is the same BVH.
 */
class WorkItemTracer
{
public:
    WorkItemTracer(const BVHBuildResult& sceneData, const RaytraceParameters& parameters,
                   BlockOutput& blockOutput) noexcept
        : nodes(sceneData.nodes.data()),
          tris(sceneData.triangles.data()),
          materials(sceneData.materials.data()),
          simulation(parameters),
          out(blockOutput)
    {
    }

    void trace(int workIndex)
    {
        const int numRays = simulation.configuration[2];
        const int sourceIndex = workIndex / numRays;
        const int rayIndex = workIndex - sourceIndex * numRays;
        const int maxBounces = simulation.configuration[3];
        vec3 origin = xyz(simulation.sourcePositions[sourceIndex]);
        const vec3 sourceAxis = normalize(xyz(simulation.sourceDirections[sourceIndex]));
        vec3 direction = shader::fibonacciDirection(rayIndex, numRays, sourceAxis);
        const float sourceGain =
            shader::patternGain(sourcePattern(sourceIndex), dot(sourceAxis, direction));
        Bands energy;
        for (float& e : energy.e)
            e = sourceGain * sourceGain;
        std::uint32_t randomState = shader::seedOf(workIndex);

        // Direct sound: deterministic, exactly once per source.
        if (rayIndex == 0)
            directSound(sourceIndex);
        if (sourceGain <= 0.0f)
            return;

        float pathDistance = 0.0f;
        bool countSphereHits = false; // the segment leaving the source is never counted
        for (int bounce = 0; bounce <= maxBounces; ++bounce)
        {
            float hitT = 0.0f;
            int hitTri = -1;
            vec3 hitNormal;
            const bool hit = traverseBVH(origin, direction, kOpenSegment, hitT, hitTri, hitNormal);

            // An escaping segment (no hit, open geometry) can still pass a receiver.
            if (countSphereHits)
                sphereHits(origin, direction, hit ? hitT : kOpenSegment, pathDistance, energy,
                           sourceIndex, bounce);
            if (!hit)
                break;

            recordSegment(origin, origin + direction * hitT, energy,
                          std::sqrt(meanBand(energy)) / std::max(pathDistance + hitT, 0.1f), bounce);
            if (bounce == maxBounces)
                break;

            const vec3 hitPoint = origin + direction * hitT;
            pathDistance += hitT;
            const GPUMaterial& material = materials[tris[hitTri].materialIndex];
            for (int band = 0; band < kBandCount; ++band)
                energy.e[band] *= std::clamp(1.0f - material.absorption[band], 0.0f, 1.0f);
            if (maxBand(energy) < 1e-10f)
                break;

            const vec3 normal = dot(hitNormal, direction) < 0.0f ? hitNormal : -hitNormal;
            const float scattering = std::clamp(material.scattering, 0.0f, 1.0f);
            const vec3 surfacePoint = hitPoint + normal * 1e-4f;

            if (scattering > 0.0f)
                diffuseToReceivers(surfacePoint, normal, pathDistance, energy, scattering,
                                   sourceIndex, bounce + 1);

            // Diffuse with probability = scattering, otherwise specular; full energy either way.
            if (shader::random01(randomState) < scattering)
            {
                direction = shader::randomHemisphere(normal, randomState);
                countSphereHits = false;
            }
            else
            {
                direction = normalize(shader::reflect(direction, normal));
                countSphereHits = true;
            }
            origin = surfacePoint;
        }
    }

private:
    bool traverseBVH(const vec3& ro, const vec3& rd, float maxDistance, float& hitT, int& hitTri,
                     vec3& hitNormal) const noexcept
    {
        hitT = maxDistance;
        hitTri = -1;
        hitNormal = vec3(0.0f);

        int stack[32];
        int stackSize = 1;
        stack[0] = 0;
        while (stackSize > 0)
        {
            const int nodeIndex = stack[--stackSize];
            const GPUBVHNode& node = nodes[nodeIndex];
            float nodeNear = 0.0f;
            if (!rayAABB(ro, rd, vec3(node.aabbMinX, node.aabbMinY, node.aabbMinZ),
                         vec3(node.aabbMaxX, node.aabbMaxY, node.aabbMaxZ), nodeNear) ||
                nodeNear >= hitT)
                continue;

            if (node.triIndex >= 0)
            {
                const GPUTriangle& tri = tris[node.triIndex];
                float t = 0.0f;
                if (rayTriangle(ro, rd, vec3(tri.v0x, tri.v0y, tri.v0z),
                                vec3(tri.v1x, tri.v1y, tri.v1z), vec3(tri.v2x, tri.v2y, tri.v2z), t) &&
                    t < hitT)
                {
                    hitT = t;
                    hitTri = node.triIndex;
                    hitNormal = vec3(tri.nx, tri.ny, tri.nz);
                }
            }
            else
            {
                const int left = std::bit_cast<std::int32_t>(node.leftChildBits);
                const int right = std::bit_cast<std::int32_t>(node.rightChildBits);
                if (left >= 0 && stackSize < 32)
                    stack[stackSize++] = left;
                if (right >= 0 && stackSize < 32)
                    stack[stackSize++] = right;
            }
        }
        return hitTri >= 0;
    }

    // True if geometry blocks the straight path of the given length.
    bool occluded(const vec3& origin, const vec3& direction, float distance) const noexcept
    {
        float t = 0.0f;
        int tri = -1;
        vec3 normal;
        return traverseBVH(origin, direction, std::max(0.0f, distance - 1e-4f), t, tri, normal);
    }

    int sourcePattern(int sourceIndex) const noexcept { return simulation.sourcePatterns[sourceIndex]; }
    int receiverPattern(int receiverIndex) const noexcept
    {
        return simulation.receiverPatterns[receiverIndex];
    }

    // Receiver pattern gain for sound travelling along `travel` (unit vector) into receiver m.
    float receiverGain(int receiverIndex, const vec3& travel) const noexcept
    {
        return shader::patternGain(receiverPattern(receiverIndex),
                                   dot(normalize(xyz(simulation.receiverDirections[receiverIndex])),
                                       -travel));
    }

    void recordSegment(const vec3& start, const vec3& end, const Bands& energy, float level,
                       int reflectionIndex)
    {
        if (simulation.physics[3] <= 0.5f)
            return;

        const float broadband = std::clamp(level, 0.0f, 1.0f);
        RaySegment segment {};
        segment.start[0] = start.x;
        segment.start[1] = start.y;
        segment.start[2] = start.z;
        segment.start[3] = broadband;
        segment.end[0] = end.x;
        segment.end[1] = end.y;
        segment.end[2] = end.z;
        segment.end[3] = broadband;
        for (int band = 0; band < kBandCount; ++band)
            segment.energy[band] = energy.e[band];
        segment.reflectionIndex = reflectionIndex;
        segment.pad = 0;
        out.segments.push_back(segment);
    }

    // Taps after the histogram end are dropped, except the direct sound (it carries its exact
    // time and is kept separately).
    void addTap(int kind, float totalDistance, const Bands& energy, int sourceIndex, int receiverIndex)
    {
        const float timeSeconds = totalDistance / simulation.physics[1];
        const float bin = std::floor(timeSeconds / simulation.physics[2]);
        const bool inHistogram = bin >= 0.0f && bin < static_cast<float>(simulation.work[3]);
        if (kind != kTapDirect && (!inHistogram || maxBand(energy) <= 0.0f))
            return;

        RayTap tap {};
        tap.bin = inHistogram ? static_cast<std::int32_t>(bin) : -1;
        tap.source = sourceIndex;
        tap.receiver = receiverIndex;
        tap.kind = kind;
        for (int band = 0; band < kBandCount; ++band)
            tap.energy[band] = energy.e[band];
        tap.timeSeconds = timeSeconds;
        tap.pad = 0.0f;
        out.taps.push_back(tap);
    }

    // Direct sound of one source to every receiver with line of sight: e = (s R)^2 / d^2
    // (d at least 0.1 m), the same for all bands, exact time.
    void directSound(int sourceIndex)
    {
        const vec3 source = xyz(simulation.sourcePositions[sourceIndex]);
        const vec3 sourceAxis = normalize(xyz(simulation.sourceDirections[sourceIndex]));
        for (int receiverIndex = 0; receiverIndex < simulation.configuration[1]; ++receiverIndex)
        {
            const vec3 receiver = xyz(simulation.receiverPositions[receiverIndex]);
            const vec3 toReceiver = receiver - source;
            const float distance = length(toReceiver);
            if (distance < 1e-6f)
                continue;
            const vec3 travel = toReceiver / distance;
            if (occluded(source, travel, distance))
                continue;

            const float gain = shader::patternGain(sourcePattern(sourceIndex), dot(sourceAxis, travel)) *
                               receiverGain(receiverIndex, travel);
            const float spreading = std::max(distance, 0.1f);
            const float energy = gain * gain / (spreading * spreading);
            Bands contribution;
            for (float& e : contribution.e)
                e = energy;
            addTap(kTapDirect, distance, contribution, sourceIndex, receiverIndex);
            recordSegment(source, receiver, contribution, std::sqrt(energy), -1);
        }
    }

    // Specular estimator: the ray segment from origin (length segmentLength) passes through the
    // sphere of radius r around a receiver. reflections = reflections before this segment.
    void sphereHits(const vec3& origin, const vec3& direction, float segmentLength,
                    float pathDistance, const Bands& energy, int sourceIndex, int reflections)
    {
        const float radius = simulation.physics[0];
        const float weight = 4.0f / (static_cast<float>(simulation.configuration[2]) * radius * radius);
        for (int receiverIndex = 0; receiverIndex < simulation.configuration[1]; ++receiverIndex)
        {
            const vec3 receiver = xyz(simulation.receiverPositions[receiverIndex]);
            const vec3 toReceiver = receiver - origin;
            const float along = dot(toReceiver, direction);
            if (along <= 0.0f || along >= segmentLength)
                continue;
            if (length(toReceiver - direction * along) > radius)
                continue;
            const float gain = receiverGain(receiverIndex, direction);
            const Bands contribution = scaled(energy, weight * gain * gain);
            addTap(kTapSpecular, pathDistance + along, contribution, sourceIndex, receiverIndex);
            recordSegment(origin, origin + direction * along, contribution,
                          std::sqrt(meanBand(contribution)), -1 - reflections);
        }
    }

    // Diffuse estimator (next-event estimation) at a reflection point with the given surface
    // normal (towards the incoming ray). energy is the energy after the reflection.
    void diffuseToReceivers(const vec3& point, const vec3& normal, float pathDistance,
                            const Bands& energy, float scattering, int sourceIndex, int reflections)
    {
        const float radius = simulation.physics[0];
        const float numRays = static_cast<float>(simulation.configuration[2]);
        for (int receiverIndex = 0; receiverIndex < simulation.configuration[1]; ++receiverIndex)
        {
            const vec3 receiver = xyz(simulation.receiverPositions[receiverIndex]);
            const vec3 toReceiver = receiver - point;
            const float distance = length(toReceiver);
            if (distance < 1e-6f)
                continue;
            const vec3 travel = toReceiver / distance;
            const float cosine = dot(normal, travel);
            if (cosine <= 0.0f)
                continue;
            const float gain = receiverGain(receiverIndex, travel);
            if (gain <= 0.0f || occluded(point, travel, distance))
                continue;

            const float spreading = std::max(distance, radius);
            const Bands contribution = scaled(energy, scattering * 4.0f * cosine * gain * gain /
                                                          (numRays * spreading * spreading));
            addTap(kTapDiffuse, pathDistance + distance, contribution, sourceIndex, receiverIndex);
            recordSegment(point, receiver, contribution, std::sqrt(meanBand(contribution)),
                          -1 - reflections);
        }
    }

    const GPUBVHNode* nodes;
    const GPUTriangle* tris;
    const GPUMaterial* materials;
    const RaytraceParameters& simulation;
    BlockOutput& out;
};

void lowerCurrentThreadPriority() noexcept
{
#if defined(_WIN32)
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
#elif defined(__APPLE__)
    pthread_set_qos_class_self_np(QOS_CLASS_UTILITY, 0);
#elif defined(__linux__)
    // Linux: a thread id as PRIO_PROCESS target changes the nice value of that thread only.
    setpriority(PRIO_PROCESS, static_cast<id_t>(syscall(SYS_gettid)), 10);
#endif
}

bool isCancelled(const std::atomic<bool>* flag) noexcept
{
    return flag != nullptr && flag->load(std::memory_order_relaxed);
}
} // namespace

CpuRaytracer::CpuRaytracer(int threads)
{
    setThreadCount(threads);
}

void CpuRaytracer::setThreadCount(int threads) noexcept
{
    threadCount = threads <= 0 ? defaultThreadCount() : std::clamp(threads, 1, kMaxThreads);
}

int CpuRaytracer::availableCores() noexcept
{
#if defined(_WIN32)
    DWORD_PTR processMask = 0;
    DWORD_PTR systemMask = 0;
    if (GetProcessAffinityMask(GetCurrentProcess(), &processMask, &systemMask) && processMask != 0)
        return std::popcount(static_cast<std::uint64_t>(processMask));
#elif defined(__linux__)
    cpu_set_t set;
    CPU_ZERO(&set);
    if (sched_getaffinity(0, sizeof(set), &set) == 0 && CPU_COUNT(&set) > 0)
        return CPU_COUNT(&set);
#endif
    const unsigned concurrency = std::thread::hardware_concurrency();
    return concurrency > 0 ? static_cast<int>(concurrency) : 1;
}

int CpuRaytracer::defaultThreadCount() noexcept
{
    return std::clamp(availableCores() / 2, 1, kMaxThreads);
}

DeviceInfo CpuRaytracer::info() const
{
    return cpuDeviceInfo();
}

bool CpuRaytracer::setScene(const RoomMesh& mesh)
{
    auto build = BVHBuilder::build(mesh);
    if (!build.success)
    {
        lastError = "Could not build a BVH for the loaded room mesh.";
        return false;
    }
    scene = std::move(build);
    return true;
}

bool CpuRaytracer::trace(const TraceRequest& request, EnergyResponse& output,
                         std::vector<RaySegment>* rayPaths, std::vector<RayTap>* rawTaps)
{
    output = EnergyResponse {};
    if (rayPaths != nullptr)
        rayPaths->clear();
    if (rawTaps != nullptr)
        rawTaps->clear();
    if (!scene.success)
    {
        lastError = "Raytracer is not initialized with a valid scene.";
        return false;
    }
    if (!validateTraceRequest(request, lastError))
        return false;

    const int numReceivers = static_cast<int>(request.emitters.receivers.size());
    const int numBins = binCount(request);
    const std::int64_t totalWork =
        static_cast<std::int64_t>(request.raysPerSource) * static_cast<std::int64_t>(request.emitters.sources.size());

    // Same per-ray tap bound as the GPU: a chunk never collects more than kDefaultTapCapacity taps.
    ChunkPlan plan;
    if (!planChunks(totalWork, request.maxBounces, numReceivers, kDefaultTapCapacity, totalWork,
                    plan, lastError))
        return false;
    lastChunkPlan = plan;

    EnergyResponse result;
    prepareEnergyResponse(request, numBins, result);
    std::vector<double> energy(result.energy.size(), 0.0);
    const bool recordPaths = request.recordRayPaths && rayPaths != nullptr;
    std::vector<RaySegment> segments;
    std::vector<RayTap> collectedTaps;

    try
    {
        for (std::int64_t chunk = 0; chunk < plan.chunkCount; ++chunk)
        {
            const std::int64_t offset = chunk * plan.raysPerChunk;
            const std::int64_t count = std::min(plan.raysPerChunk, totalWork - offset);
            RaytraceParameters parameters = makeRaytraceParameters(request, numBins, kDefaultTapCapacity);
            parameters.work[0] = static_cast<std::int32_t>(offset);
            parameters.work[1] = static_cast<std::int32_t>(count);
            // Like the GPU's ray-path buffer: recording stops once kMaxRaySegments are collected.
            parameters.physics[3] =
                recordPaths && segments.size() < static_cast<size_t>(kMaxRaySegments) ? 1.0f : 0.0f;

            const int blocks = static_cast<int>((count + kBlockSize - 1) / kBlockSize);
            std::vector<BlockOutput> outputs(static_cast<size_t>(blocks));
            std::atomic<int> nextBlock { 0 };
            std::atomic<bool> failed { false };
            std::mutex errorMutex;
            std::string threadError;

            const auto work = [&]
            {
                try
                {
                    for (;;)
                    {
                        if (failed.load(std::memory_order_relaxed) || isCancelled(cancelFlag))
                            return;
                        const int block = nextBlock.fetch_add(1, std::memory_order_relaxed);
                        if (block >= blocks)
                            return;
                        BlockOutput& blockOutput = outputs[static_cast<size_t>(block)];
                        WorkItemTracer tracer(scene, parameters, blockOutput);
                        const std::int64_t first = static_cast<std::int64_t>(block) * kBlockSize;
                        const std::int64_t last = std::min<std::int64_t>(first + kBlockSize, count);
                        for (std::int64_t local = first; local < last; ++local)
                            tracer.trace(static_cast<int>(offset + local));
                    }
                }
                catch (const std::exception& exception)
                {
                    const std::lock_guard<std::mutex> lock(errorMutex);
                    threadError = exception.what();
                    failed.store(true, std::memory_order_relaxed);
                }
            };

            std::vector<std::thread> pool;
            const int workers = std::min(threadCount, blocks);
            pool.reserve(static_cast<size_t>(workers));
            try
            {
                for (int i = 0; i < workers; ++i)
                    pool.emplace_back([&work]
                    {
                        lowerCurrentThreadPriority();
                        work();
                    });
            }
            catch (const std::system_error&)
            {
                // Fewer threads than asked for: the started ones (or this thread) do all blocks.
            }
            if (pool.empty())
                work();
            for (auto& thread : pool)
                thread.join();

            if (failed.load())
            {
                lastError = "CPU raytrace failed: " + threadError;
                return false;
            }
            if (isCancelled(cancelFlag))
            {
                lastError = "CPU raytrace cancelled.";
                return false;
            }

            // Merge in work-index order: the sums do not depend on the thread count.
            for (auto& blockOutput : outputs)
            {
                if (!accumulateTaps(blockOutput.taps.data(), blockOutput.taps.size(), result,
                                    energy, lastError))
                    return false;
                if (rawTaps != nullptr)
                    collectedTaps.insert(collectedTaps.end(), blockOutput.taps.begin(),
                                         blockOutput.taps.end());
                if (recordPaths)
                {
                    const size_t room = static_cast<size_t>(kMaxRaySegments) - std::min(
                        segments.size(), static_cast<size_t>(kMaxRaySegments));
                    const size_t take = std::min(room, blockOutput.segments.size());
                    segments.insert(segments.end(), blockOutput.segments.begin(),
                                    blockOutput.segments.begin() + static_cast<std::ptrdiff_t>(take));
                }
                blockOutput = BlockOutput {};
            }
        }
    }
    catch (const std::bad_alloc&)
    {
        lastError = "CPU raytrace ran out of memory.";
        return false;
    }

    for (size_t i = 0; i < energy.size(); ++i)
        result.energy[i] = static_cast<float>(energy[i]);
    if (rawTaps != nullptr)
        *rawTaps = std::move(collectedTaps);
    if (recordPaths)
        *rayPaths = std::move(segments);
    output = std::move(result);
    return true;
}
} // namespace nowave
