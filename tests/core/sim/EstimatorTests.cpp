// Energy estimators of the GPU raytracer and its CPU port (phase-1 plan 3.5): direct sound for
// 8 x 8 paths, specular and diffuse estimators against closed-form references, independence of the
// ray count (cause U2 of the level differences) and of the chunk size (GPU). Without a Vulkan GPU
// the GPU tests skip.

#include "SimTestScenes.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <map>
#include <string>
#include <vector>

using namespace nowave;
using namespace nowave::test;

namespace
{
// Amplitude patterns written out independently of the shader and its CPU mirror.
double expectedPattern(MicrophonePattern pattern, double cosine)
{
    switch (pattern)
    {
        case MicrophonePattern::Omnidirectional: return 1.0;
        case MicrophonePattern::Cardioid: return 0.5 + 0.5 * cosine;
        case MicrophonePattern::Supercardioid: return std::max(0.0, 0.37 + 0.63 * cosine);
        case MicrophonePattern::FigureEight: return std::abs(cosine);
    }
    return 0.0;
}

double dot3(const glm::dvec3& a, const glm::dvec3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }

// Shoebox used for the ray-count and chunk tests (plugin-like: cardioid source, 10 bounces).
const Shoebox kBox { 6.0f, 4.0f, 5.0f };
const BandAbsorption kBoxAbsorption { 0.10f, 0.15f, 0.20f, 0.25f, 0.30f, 0.35f };

TraceRequest boxRequest(int rays)
{
    TraceRequest request;
    request.emitters.sources = { emitter({ 1.5f, 1.2f, 1.0f }, { 1.0f, 0.0f, 1.0f },
                                         MicrophonePattern::Cardioid) };
    request.emitters.receivers = { emitter({ 4.2f, 1.5f, 3.6f }, { -1.0f, 0.0f, -1.0f }) };
    request.raysPerSource = rays;
    request.maxBounces = 10;
    request.maxSeconds = 1.5;
    return request;
}

// Old method (amplitude taps, phase-1 analysis U2) emulated from the energy taps: per bin the
// amplitudes sqrt(e) of all reflected taps are summed and the sum is squared.
std::array<double, kBandCount> amplitudeSumEnergy(const std::vector<RayTap>& taps)
{
    std::map<int, std::array<double, kBandCount>> amplitudePerBin;
    for (const auto& tap : taps)
    {
        if (tap.kind == static_cast<int32_t>(RayTapKind::Direct))
            continue;
        auto& bin = amplitudePerBin[tap.bin];
        for (int band = 0; band < kBandCount; ++band)
            bin[static_cast<size_t>(band)] += std::sqrt(static_cast<double>(tap.energy[band]));
    }
    std::array<double, kBandCount> energy {};
    for (const auto& [bin, amplitudes] : amplitudePerBin)
        for (int band = 0; band < kBandCount; ++band)
            energy[static_cast<size_t>(band)] +=
                amplitudes[static_cast<size_t>(band)] * amplitudes[static_cast<size_t>(band)];
    return energy;
}
} // namespace

static void checkDirectSound(Backend backend)
{
    const auto raytracer =
        prepareBackend(backend, makeShoeboxMesh({ 10.0f, 6.0f, 8.0f }, uniformMaterial(0.2f, 0.3f)));

    constexpr std::array<MicrophonePattern, 4> patterns { MicrophonePattern::Omnidirectional,
                                                          MicrophonePattern::Cardioid,
                                                          MicrophonePattern::Supercardioid,
                                                          MicrophonePattern::FigureEight };
    TraceRequest request;
    for (int i = 0; i < kMaxSources; ++i)
    {
        // Sources near z = 1 facing +z, receivers near z = 7 facing -z, all tilted towards the
        // other group; every index has its own position, direction and pattern, so swapped
        // indices change the energies.
        const float f = static_cast<float>(i);
        request.emitters.sources.push_back(
            emitter({ 1.0f + 1.1f * f, 1.0f + 0.4f * f, 1.0f + 0.15f * f },
                    { -0.1f * (f - 3.5f), 0.05f * f, 1.0f },
                    patterns[static_cast<size_t>((i + 1) % 4)]));
        request.emitters.receivers.push_back(
            emitter({ 9.0f - 1.05f * f, 1.2f + 0.5f * f, 7.0f - 0.2f * f },
                    { 0.08f * (f - 3.5f), -0.03f * f, -1.0f },
                    patterns[static_cast<size_t>(i % 4)]));
    }
    request.raysPerSource = 128;
    request.maxBounces = 0; // direct sound only: no reflection estimators
    request.maxSeconds = 0.1;

    const EnergyResponse response = traceOrFail(*raytracer, request);
    REQUIRE(response.numSources == 8);
    REQUIRE(response.numReceivers == 8);

    int checked = 0;
    for (int k = 0; k < 8; ++k)
    {
        for (int m = 0; m < 8; ++m)
        {
            const Emitter& s = request.emitters.sources[static_cast<size_t>(k)];
            const Emitter& r = request.emitters.receivers[static_cast<size_t>(m)];
            const glm::dvec3 toReceiver = glm::dvec3(r.position) - glm::dvec3(s.position);
            const double d = std::sqrt(dot3(toReceiver, toReceiver));
            const glm::dvec3 travel = toReceiver / d;
            const glm::dvec3 sourceAxis = glm::dvec3(s.direction)
                                          / std::sqrt(dot3(glm::dvec3(s.direction), glm::dvec3(s.direction)));
            const glm::dvec3 receiverAxis = glm::dvec3(r.direction)
                                            / std::sqrt(dot3(glm::dvec3(r.direction), glm::dvec3(r.direction)));
            const double gain = expectedPattern(s.pattern, dot3(sourceAxis, travel))
                                * expectedPattern(r.pattern, -dot3(receiverAxis, travel));
            const double expected = gain * gain / (d * d);
            const DirectPath& direct = response.directAt(k, m);
            INFO("source " << k << ", receiver " << m << ": expected " << expected << ", got "
                           << direct.energy);
            REQUIRE(direct.visible);
            REQUIRE(expected > 1.0e-6);
            CHECK(std::abs(direct.energy - expected) <= 1.0e-4 * expected);
            CHECK(std::abs(direct.delaySeconds - d / 343.0) <= 1.0e-4 * (d / 343.0));
            for (int band = 0; band < kBandCount; ++band)
                CHECK(bandEnergy(response, k, m, band) == 0.0); // not in the histogram
            ++checked;
        }
    }
    CHECK(checked == 64);
}

TEST_CASE("Direct sound of 8 x 8 paths is exact: e = (s R)^2 / d^2", "[sim][gpu]")
{
    checkDirectSound(Backend::Gpu);
}

TEST_CASE("CPU: Direct sound of 8 x 8 paths is exact: e = (s R)^2 / d^2", "[sim][cpu]")
{
    checkDirectSound(Backend::Cpu);
}

static void checkMirrorPlane(Backend backend)
{
    const auto raytracer =
        prepareBackend(backend, makeFloorMesh(500.0f, uniformMaterial(0.0f, 0.0f)));

    // Source and receiver 0.3 m above the floor, 0.8 m apart: image distance exactly 1.0 m.
    TraceRequest request;
    request.emitters.sources = { emitter({ 0.0f, 0.3f, 0.0f }, { 1.0f, 0.0f, 0.0f }) };
    request.emitters.receivers = { emitter({ 0.8f, 0.3f, 0.0f }, { -1.0f, 0.0f, 0.0f }) };
    request.raysPerSource = 8192;
    request.maxBounces = 1;
    request.maxSeconds = 0.05;

    const EnergyResponse response = traceOrFail(*raytracer, request);
    const double imageDistance = 1.0;
    const double expected = 1.0 / (imageDistance * imageDistance);
    for (int band = 0; band < kBandCount; ++band)
    {
        const double energy = bandEnergy(response, 0, 0, band);
        std::printf("mirror plane band %d: energy %.4f, expected %.4f (%+.2f %%)\n", band, energy,
                    expected, (energy / expected - 1.0) * 100.0);
        CHECK(std::abs(energy / expected - 1.0) <= 0.10);
    }
    // Direct sound separately: 1 / 0.8^2.
    CHECK(std::abs(response.directAt(0, 0).energy - 1.5625f) <= 1.0e-4f * 1.5625f);
}

TEST_CASE("Specular estimator: first reflection of a mirror plane has energy 1 / d_image^2", "[sim][gpu]")
{
    checkMirrorPlane(Backend::Gpu);
}

TEST_CASE("CPU: Specular estimator: first reflection of a mirror plane has energy 1 / d_image^2", "[sim][cpu]")
{
    checkMirrorPlane(Backend::Cpu);
}

static void checkLambertPlane(Backend backend)
{
    const auto raytracer =
        prepareBackend(backend, makeFloorMesh(500.0f, uniformMaterial(0.0f, 1.0f)));

    const glm::dvec3 source { 0.0, 1.0, 0.0 };
    const glm::dvec3 receiver { 1.5, 0.5, 0.0 };
    TraceRequest request;
    request.emitters.sources = { emitter(glm::vec3(source), { 1.0f, 0.0f, 0.0f }) };
    request.emitters.receivers = { emitter(glm::vec3(receiver), { -1.0f, 0.0f, 0.0f }) };
    request.raysPerSource = 8192;
    request.maxBounces = 1;
    request.maxSeconds = 0.5;

    // E = integral over the floor of cos(theta_in) cos(theta_out) / (pi d1^2 d2^2) dA
    // (irradiance from the source times Lambert radiance towards the receiver).
    double expected = 0.0;
    const double step = 0.01;
    const double extent = 20.0;
    for (double x = -extent + 0.5 * step; x < extent; x += step)
    {
        for (double z = -extent + 0.5 * step; z < extent; z += step)
        {
            const double d1Squared = (x - source.x) * (x - source.x) + source.y * source.y
                                     + (z - source.z) * (z - source.z);
            const double d2Squared = (x - receiver.x) * (x - receiver.x)
                                     + receiver.y * receiver.y + (z - receiver.z) * (z - receiver.z);
            const double cosIn = source.y / std::sqrt(d1Squared);
            const double cosOut = receiver.y / std::sqrt(d2Squared);
            expected += cosIn * cosOut / (3.14159265358979323846 * d1Squared * d2Squared);
        }
    }
    expected *= step * step;

    const EnergyResponse response = traceOrFail(*raytracer, request);
    for (int band = 0; band < kBandCount; ++band)
    {
        const double energy = bandEnergy(response, 0, 0, band);
        std::printf("Lambert plane band %d: energy %.5f, quadrature %.5f (%+.2f %%)\n", band,
                    energy, expected, (energy / expected - 1.0) * 100.0);
        CHECK(std::abs(energy / expected - 1.0) <= 0.10);
    }
}

TEST_CASE("Diffuse estimator: Lambert plane matches numerical quadrature", "[sim][gpu]")
{
    checkLambertPlane(Backend::Gpu);
}

TEST_CASE("CPU: Diffuse estimator: Lambert plane matches numerical quadrature", "[sim][cpu]")
{
    checkLambertPlane(Backend::Cpu);
}

static void checkRayCountIndependence(Backend backend)
{
    const auto raytracer =
        prepareBackend(backend, makeShoeboxMesh(kBox, makeMaterial(kBoxAbsorption, 0.3f)));

    std::map<int, EnergyResponse> responses;
    std::map<int, std::array<double, kBandCount>> amplitudeSums;
    for (const int rays : { 1024, 4096, 8192 })
    {
        std::vector<RayTap> taps;
        responses[rays] = traceOrFail(*raytracer, boxRequest(rays), &taps);
        amplitudeSums[rays] = amplitudeSumEnergy(taps);
    }

    for (int band = 0; band < kBandCount; ++band)
    {
        const double e1024 = bandEnergy(responses[1024], 0, 0, band);
        const double e4096 = bandEnergy(responses[4096], 0, 0, band);
        const double e8192 = bandEnergy(responses[8192], 0, 0, band);
        const double old1024 = amplitudeSums[1024][static_cast<size_t>(band)];
        const double old8192 = amplitudeSums[8192][static_cast<size_t>(band)];
        std::printf("band %4.0f Hz: energy 1024/4096/8192 rays = %+.2f / %+.2f / %+.2f dB "
                    "(1024 vs 8192: %+.2f dB); amplitude sum 1024 vs 8192: %+.2f dB\n",
                    kBandCenters[static_cast<size_t>(band)], toDb(e1024), toDb(e4096),
                    toDb(e8192), toDb(e1024 / e8192), toDb(old1024 / old8192));
        INFO("band " << band);
        REQUIRE(e8192 > 0.0);
        CHECK(std::abs(toDb(e1024 / e8192)) <= 1.0);
        // Built-in counter-check: the old amplitude method on the same taps is not stable, so
        // this test can tell a biased estimator from an unbiased one.
        CHECK(std::abs(toDb(old1024 / old8192)) > 3.0);
    }
}

TEST_CASE("Band energy is independent of the ray count (cause U2), amplitude sums are not", "[sim][gpu]")
{
    checkRayCountIndependence(Backend::Gpu);
}

TEST_CASE("CPU: Band energy is independent of the ray count (cause U2), amplitude sums are not", "[sim][cpu]")
{
    checkRayCountIndependence(Backend::Cpu);
}

TEST_CASE("Chunk size does not change the energies", "[sim][gpu][chunk]")
{
    VulkanRaytracer raytracer;
    prepareRaytracer(raytracer, makeShoeboxMesh(kBox, makeMaterial(kBoxAbsorption, 0.3f)));

    // 2 sources x 3 receivers: the per-ray bound is (2 (10 + 1) + 1) * 3 = 69 taps.
    TraceRequest request = boxRequest(2048);
    request.emitters.sources.push_back(
        emitter({ 2.0f, 2.5f, 4.0f }, { 0.0f, 0.0f, -1.0f }, MicrophonePattern::Supercardioid));
    request.emitters.receivers.push_back(
        emitter({ 1.0f, 1.0f, 4.0f }, { 1.0f, 0.0f, 0.0f }, MicrophonePattern::Cardioid));
    request.emitters.receivers.push_back(
        emitter({ 5.0f, 3.0f, 1.0f }, { 0.0f, -1.0f, 0.0f }, MicrophonePattern::FigureEight));

    const EnergyResponse reference = traceOrFail(raytracer, request);
    const auto defaultChunks = raytracer.getLastChunkPlan().chunkCount;

    REQUIRE(raytracer.setTapCapacity(4096));
    const EnergyResponse chunked = traceOrFail(raytracer, request);
    const auto smallChunks = raytracer.getLastChunkPlan().chunkCount;
    std::printf("chunks: default capacity %lld, capacity 4096 -> %lld\n",
                static_cast<long long>(defaultChunks), static_cast<long long>(smallChunks));
    CHECK(defaultChunks == 1);
    CHECK(smallChunks == (2 * 2048 + 59 - 1) / 59); // floor(4096 / 69) = 59 rays per chunk

    REQUIRE(chunked.energy.size() == reference.energy.size());
    double maxRelative = 0.0;
    double total = 0.0;
    for (size_t i = 0; i < reference.energy.size(); ++i)
    {
        const double a = reference.energy[i];
        const double b = chunked.energy[i];
        total += a;
        if (a != b)
            maxRelative = std::max(maxRelative, std::abs(a - b) / std::max(std::abs(a), std::abs(b)));
    }
    std::printf("chunk invariance: max relative difference %.3g\n", maxRelative);
    CHECK(total > 0.0);
    CHECK(maxRelative <= 1.0e-5);
    for (int k = 0; k < 2; ++k)
        for (int m = 0; m < 3; ++m)
            CHECK(chunked.directAt(k, m).energy == reference.directAt(k, m).energy);
}

TEST_CASE("A tap capacity below the per-ray bound and a tap overflow are errors",
          "[sim][gpu][chunk]")
{
    VulkanRaytracer raytracer;
    prepareRaytracer(raytracer, makeShoeboxMesh(kBox, makeMaterial(kBoxAbsorption, 0.3f)));
    TraceRequest request = boxRequest(2048);
    EnergyResponse response;

    // Capacity below one ray's bound (23 taps for 10 bounces and 1 receiver).
    REQUIRE(raytracer.setTapCapacity(22));
    CHECK_FALSE(raytracer.trace(request, response));
    INFO("error: " << raytracer.getLastError());
    CHECK(raytracer.getLastError().find("below the per-ray bound") != std::string::npos);
    CHECK(response.empty());

    // Too many rays per chunk (test hook ignores the bound): the overflow counter must fail it.
    REQUIRE(raytracer.setTapCapacity(4096));
    raytracer.setForcedRaysPerChunk(2048);
    CHECK_FALSE(raytracer.trace(request, response));
    INFO("error: " << raytracer.getLastError());
    CHECK(raytracer.getLastError().find("overflow") != std::string::npos);
    CHECK(response.empty());

    // With the plan the same capacity works.
    raytracer.setForcedRaysPerChunk(0);
    CHECK(raytracer.trace(request, response));
}
