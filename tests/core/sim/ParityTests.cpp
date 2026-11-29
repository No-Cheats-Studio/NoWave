// CPU port against the GPU shader (phase-1 P06, decision P1-Q2): the same first hit per ray, the
// same T60 and band energy per band, and the same convergence of the specular and diffuse shares
// over the ray count. Needs a Vulkan GPU; skipped without one.

#include "SimTestScenes.h"

#include "sim/ShaderMath.h"

#include <nowave/scene/RoomPresets.h>
#include <nowave/sim/EmitterLayout.h>

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <limits>
#include <map>
#include <vector>

using namespace nowave;
using namespace nowave::test;

namespace
{
double dot3(const glm::dvec3& a, const glm::dvec3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }

// Triangle of the mesh that contains the point (within 1 mm of its plane and inside its edges with
// a small tolerance); the closest plane wins. -1 if none.
int triangleAt(const RoomMesh& mesh, const glm::dvec3& point)
{
    int best = -1;
    double bestDistance = 1.0e-3;
    for (std::size_t i = 0; i < mesh.triangles.size(); ++i)
    {
        const Triangle& t = mesh.triangles[i];
        const glm::dvec3 a(mesh.vertices[t.i0].position);
        const glm::dvec3 b(mesh.vertices[t.i1].position);
        const glm::dvec3 c(mesh.vertices[t.i2].position);
        const glm::dvec3 e0 = b - a, e1 = c - a, p = point - a;
        const glm::dvec3 n { e0.y * e1.z - e0.z * e1.y, e0.z * e1.x - e0.x * e1.z,
                             e0.x * e1.y - e0.y * e1.x };
        const double area2 = std::sqrt(dot3(n, n));
        if (area2 <= 0.0)
            continue;
        const double distance = std::abs(dot3(p, n)) / area2;
        if (distance >= bestDistance)
            continue;
        // Barycentric coordinates of the projected point.
        const double d00 = dot3(e0, e0), d01 = dot3(e0, e1), d11 = dot3(e1, e1);
        const double d20 = dot3(p, e0), d21 = dot3(p, e1);
        const double denominator = d00 * d11 - d01 * d01;
        const double v = (d11 * d20 - d01 * d21) / denominator;
        const double w = (d00 * d21 - d01 * d20) / denominator;
        constexpr double kEdgeTolerance = -1.0e-5;
        if (v >= kEdgeTolerance && w >= kEdgeTolerance && 1.0 - v - w >= kEdgeTolerance)
        {
            best = static_cast<int>(i);
            bestDistance = distance;
        }
    }
    return best;
}

// First-hit triangle per ray index (-1 = no first hit recorded). The ray of a recorded bounce-0
// segment is the Fibonacci direction closest to the segment direction (the segment layout has
// no ray index; neighbouring directions are ~0.05 rad apart at 4096 rays).
std::vector<int> firstHitTriangles(const RoomMesh& mesh, const std::vector<RaySegment>& segments,
                                   int rays, const glm::vec3& sourceAxis)
{
    std::vector<glm::dvec3> directions(static_cast<std::size_t>(rays));
    for (int i = 0; i < rays; ++i)
        directions[static_cast<std::size_t>(i)] =
            glm::dvec3(shader::fibonacciDirection(i, rays, shader::normalize(sourceAxis)));

    std::vector<int> triangles(static_cast<std::size_t>(rays), -1);
    for (const RaySegment& segment : segments)
    {
        if (segment.reflectionIndex != 0)
            continue;
        const glm::dvec3 start(segment.start[0], segment.start[1], segment.start[2]);
        const glm::dvec3 end(segment.end[0], segment.end[1], segment.end[2]);
        glm::dvec3 direction = end - start;
        direction /= std::sqrt(dot3(direction, direction));
        int ray = -1;
        double bestDot = -2.0;
        for (int i = 0; i < rays; ++i)
        {
            const double d = dot3(direction, directions[static_cast<std::size_t>(i)]);
            if (d > bestDot)
            {
                bestDot = d;
                ray = i;
            }
        }
        if (ray >= 0 && bestDot > 0.999)
            triangles[static_cast<std::size_t>(ray)] = triangleAt(mesh, end);
    }
    return triangles;
}

// Share of rays whose first hit is the same triangle, GPU ray i against CPU ray i + offset.
double sameTriangleShare(const std::vector<int>& gpu, const std::vector<int>& cpu, int offset)
{
    int same = 0;
    int compared = 0;
    for (std::size_t i = 0; i + static_cast<std::size_t>(offset) < gpu.size(); ++i)
    {
        ++compared;
        if (gpu[i] >= 0 && gpu[i] == cpu[i + static_cast<std::size_t>(offset)])
            ++same;
    }
    return compared > 0 ? static_cast<double>(same) / compared : 0.0;
}

struct TimedResponse
{
    EnergyResponse response;
    double seconds { 0.0 };
};

TimedResponse timedTrace(RaytraceBackend& raytracer, const TraceRequest& request,
                         std::vector<RayTap>* rawTaps = nullptr,
                         std::vector<RaySegment>* rayPaths = nullptr)
{
    const auto start = std::chrono::steady_clock::now();
    TimedResponse result;
    result.response = traceOrFail(raytracer, request, rawTaps, rayPaths);
    result.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    return result;
}

// Reflected energy of one tap kind per band (direct taps excluded), path 0 -> 0.
std::array<double, kBandCount> kindEnergy(const std::vector<RayTap>& taps, RayTapKind kind)
{
    std::array<double, kBandCount> energy {};
    for (const auto& tap : taps)
        if (tap.kind == static_cast<int32_t>(kind) && tap.source == 0 && tap.receiver == 0)
            for (int band = 0; band < kBandCount; ++band)
                energy[static_cast<std::size_t>(band)] += tap.energy[band];
    return energy;
}

const Shoebox kRoom { 6.0f, 4.0f, 5.0f };
} // namespace

TEST_CASE("CPU and GPU hit the same triangle first for >= 99 % of 4096 rays", "[sim][gpu][parity]")
{
    const auto studio = RoomPresets::createMesh(RoomPresetId::Studio);
    REQUIRE(studio != nullptr);
    const auto gpu = prepareBackend(Backend::Gpu, *studio);
    const auto cpu = prepareBackend(Backend::Cpu, *studio);

    constexpr int kRays = 4096;
    TraceRequest request;
    request.emitters.sources = { emitter({ 0.4f, 1.3f, -0.7f }, { 0.3f, 0.1f, 1.0f }) };
    request.emitters.receivers = { emitter({ -1.5f, 1.2f, 1.5f }, { 0.0f, 0.0f, -1.0f }) };
    request.raysPerSource = kRays;
    request.maxBounces = 0; // one segment per ray: source to first hit
    request.maxSeconds = 0.1;
    request.recordRayPaths = true;

    std::vector<RaySegment> gpuPaths, cpuPaths;
    traceOrFail(*gpu, request, nullptr, &gpuPaths);
    traceOrFail(*cpu, request, nullptr, &cpuPaths);

    const glm::vec3 axis = request.emitters.sources[0].direction;
    const auto gpuHits = firstHitTriangles(*studio, gpuPaths, kRays, axis);
    const auto cpuHits = firstHitTriangles(*studio, cpuPaths, kRays, axis);
    int gpuFound = 0, cpuFound = 0;
    for (int i = 0; i < kRays; ++i)
    {
        gpuFound += gpuHits[static_cast<std::size_t>(i)] >= 0 ? 1 : 0;
        cpuFound += cpuHits[static_cast<std::size_t>(i)] >= 0 ? 1 : 0;
    }
    const double same = sameTriangleShare(gpuHits, cpuHits, 0);
    const double shifted = sameTriangleShare(gpuHits, cpuHits, 1);
    std::printf("first hits: GPU %d / CPU %d of %d rays assigned; same triangle %.2f %%, "
                "ray offset 1: %.2f %% (%zu triangles)\n",
                gpuFound, cpuFound, kRays, same * 100.0, shifted * 100.0, studio->triangles.size());

    CHECK(gpuFound >= kRays * 99 / 100);
    CHECK(cpuFound >= kRays * 99 / 100);
    CHECK(same >= 0.99);
    // Built-in counter-check: the comparison tells neighbouring rays apart.
    CHECK(shifted < 0.50);
}

TEST_CASE("CPU and GPU agree per band: T60 within 5 %, band energy within 0.5 dB",
          "[sim][gpu][parity]")
{
    struct Scene
    {
        float midAbsorption;
        int bounces;
    };
    for (const Scene scene : { Scene { 0.20f, 64 }, Scene { 0.35f, 48 }, Scene { 0.50f, 32 } })
    {
        const BandAbsorption absorption { scene.midAbsorption - 0.05f, scene.midAbsorption - 0.025f,
                                          scene.midAbsorption, scene.midAbsorption,
                                          scene.midAbsorption + 0.05f, scene.midAbsorption + 0.10f };
        const RoomMesh mesh = makeShoeboxMesh(kRoom, makeMaterial(absorption, 0.30f));
        const auto gpu = prepareBackend(Backend::Gpu, mesh);
        const auto cpu = prepareBackend(Backend::Cpu, mesh);

        TraceRequest request;
        request.emitters.sources = { emitter({ 1.5f, 1.2f, 1.0f }, { 0.0f, 0.0f, 1.0f }) };
        request.emitters.receivers = { emitter({ 4.2f, 1.5f, 3.6f }, { 0.0f, 0.0f, -1.0f }) };
        request.raysPerSource = kMaxRayCount / 2;
        request.maxBounces = scene.bounces;
        request.maxSeconds = 1.5;

        const TimedResponse onGpu = timedTrace(*gpu, request);
        const TimedResponse onCpu = timedTrace(*cpu, request);
        std::printf("alpha %.2f, %d rays, %d bounces: GPU %.3f s, CPU (%d threads) %.3f s\n",
                    scene.midAbsorption, request.raysPerSource, request.maxBounces, onGpu.seconds,
                    kTestCpuThreads, onCpu.seconds);

        for (int band = 0; band < kBandCount; ++band)
        {
            const double t60Gpu = bandRt60(onGpu.response, 0, 0, band);
            const double t60Cpu = bandRt60(onCpu.response, 0, 0, band);
            const double energyGpu = bandEnergy(onGpu.response, 0, 0, band);
            const double energyCpu = bandEnergy(onCpu.response, 0, 0, band);
            const double t60Deviation = t60Gpu > 0.0 ? t60Cpu / t60Gpu - 1.0 : 1.0;
            const double energyDb = energyGpu > 0.0 && energyCpu > 0.0 ? toDb(energyCpu / energyGpu) : 99.0;
            std::printf("  band %4.0f Hz: T60 GPU %.4f s, CPU %.4f s (%+.2f %%); energy CPU/GPU %+.3f dB\n",
                        kBandCenters[static_cast<std::size_t>(band)], t60Gpu, t60Cpu,
                        t60Deviation * 100.0, energyDb);
            INFO("alpha " << scene.midAbsorption << ", band " << band);
            CHECK(t60Gpu > 0.0);
            CHECK(std::abs(t60Deviation) <= 0.05);
            CHECK(std::abs(energyDb) <= 0.5);
        }
        const DirectPath& directGpu = onGpu.response.directAt(0, 0);
        const DirectPath& directCpu = onCpu.response.directAt(0, 0);
        CHECK(directGpu.visible == directCpu.visible);
        CHECK(std::abs(directCpu.energy - directGpu.energy) <= 1.0e-5f * directGpu.energy);
    }
}

// Follow-up of P05: the specular receiver-sphere hits are noisy (4096 rays 0.6-1.1 dB below 8192
// on the GPU). Both backends must converge the same way, i.e. the deviation is a property of the
// estimator and the ray directions, not of the GPU.
TEST_CASE("CPU and GPU converge the same way over the ray count (specular and diffuse shares)",
          "[sim][gpu][parity]")
{
    const BandAbsorption absorption { 0.10f, 0.15f, 0.20f, 0.25f, 0.30f, 0.35f };
    const RoomMesh mesh = makeShoeboxMesh(kRoom, makeMaterial(absorption, 0.3f));
    const auto gpu = prepareBackend(Backend::Gpu, mesh);
    const auto cpu = prepareBackend(Backend::Cpu, mesh);

    constexpr std::array<int, 5> kRayCounts { 1024, 4096, 8192, 16384, 65536 };
    constexpr int kReference = 65536;
    std::map<int, std::array<std::array<double, kBandCount>, 2>> specular, diffuse; // [rays][gpu, cpu]
    for (const int rays : kRayCounts)
    {
        TraceRequest request;
        request.emitters.sources = { emitter({ 1.5f, 1.2f, 1.0f }, { 1.0f, 0.0f, 1.0f },
                                             MicrophonePattern::Cardioid) };
        request.emitters.receivers = { emitter({ 4.2f, 1.5f, 3.6f }, { -1.0f, 0.0f, -1.0f }) };
        request.raysPerSource = rays;
        request.maxBounces = 10;
        request.maxSeconds = 1.5;
        for (int backend = 0; backend < 2; ++backend)
        {
            std::vector<RayTap> taps;
            traceOrFail(backend == 0 ? *gpu : *cpu, request, &taps);
            specular[rays][static_cast<std::size_t>(backend)] = kindEnergy(taps, RayTapKind::Specular);
            diffuse[rays][static_cast<std::size_t>(backend)] = kindEnergy(taps, RayTapKind::Diffuse);
        }
    }

    for (int band = 0; band < kBandCount; ++band)
    {
        const auto b = static_cast<std::size_t>(band);
        std::printf("band %4.0f Hz, relative to %d rays of the same backend (GPU / CPU):\n",
                    kBandCenters[b], kReference);
        for (const int rays : kRayCounts)
        {
            const auto& s = specular[rays];
            const auto& d = diffuse[rays];
            const auto& sRef = specular[kReference];
            const auto& dRef = diffuse[kReference];
            const double specularGpuDb = toDb(s[0][b] / sRef[0][b]);
            const double specularCpuDb = toDb(s[1][b] / sRef[1][b]);
            const double diffuseGpuDb = toDb(d[0][b] / dRef[0][b]);
            const double diffuseCpuDb = toDb(d[1][b] / dRef[1][b]);
            std::printf("  %6d rays: specular %+.3f / %+.3f dB, diffuse %+.3f / %+.3f dB; "
                        "CPU vs GPU: specular %+.3f dB, diffuse %+.3f dB\n",
                        rays, specularGpuDb, specularCpuDb, diffuseGpuDb, diffuseCpuDb,
                        toDb(s[1][b] / s[0][b]), toDb(d[1][b] / d[0][b]));
            INFO("band " << band << ", " << rays << " rays");
            REQUIRE(s[0][b] > 0.0);
            REQUIRE(d[0][b] > 0.0);
            // Same rays, same random sequence: the shares agree at every ray count, so both
            // backends follow the same convergence curve.
            CHECK(std::abs(toDb(s[1][b] / s[0][b])) <= 0.5);
            CHECK(std::abs(toDb(d[1][b] / d[0][b])) <= 0.5);
            CHECK(std::abs(specularCpuDb - specularGpuDb) <= 0.5);
        }
    }
}

// Heaviest plugin load (2 x 2 paths, maximum rays and bounces) in a tessellated preset room:
// band energies agree per path; the run times of both backends are printed (P06 report).
TEST_CASE("CPU and GPU agree on a 2 x 2 plugin scene at maximum load (run time printed)",
          "[sim][gpu][parity]")
{
    const auto studio = RoomPresets::createMesh(RoomPresetId::Studio);
    REQUIRE(studio != nullptr);
    const auto gpu = prepareBackend(Backend::Gpu, *studio);
    const auto cpu = prepareBackend(Backend::Cpu, *studio);

    EmitterTypeSetup types;
    types.outputType = OutputType::SpeakerBox;
    types.inputType = InputType::Ears;
    TraceRequest request;
    request.emitters = makeEmitterLayout(types);
    request.raysPerSource = kMaxRayCount;
    request.maxBounces = kMaxRayBounces;
    request.maxSeconds = 2.0;
    REQUIRE(request.emitters.sources.size() == 2);
    REQUIRE(request.emitters.receivers.size() == 2);

    const TimedResponse warmUp = timedTrace(*gpu, request); // pipeline and buffers on first use
    const TimedResponse onGpu = timedTrace(*gpu, request);
    const TimedResponse onCpu = timedTrace(*cpu, request);
    std::printf("Studio 2 x 2, %d rays, %d bounces: GPU %.3f s (first trace %.3f s), "
                "CPU (%d threads) %.3f s\n",
                request.raysPerSource, request.maxBounces, onGpu.seconds, warmUp.seconds,
                kTestCpuThreads, onCpu.seconds);
    for (int s = 0; s < 2; ++s)
        for (int m = 0; m < 2; ++m)
            for (int band = 0; band < kBandCount; ++band)
            {
                const double energyGpu = bandEnergy(onGpu.response, s, m, band);
                const double energyCpu = bandEnergy(onCpu.response, s, m, band);
                INFO("path " << s << " -> " << m << ", band " << band << ": GPU " << energyGpu
                             << ", CPU " << energyCpu);
                REQUIRE(energyGpu > 0.0);
                REQUIRE(energyCpu > 0.0);
                CHECK(std::abs(toDb(energyCpu / energyGpu)) <= 0.5);
            }
}
