// Validates the GPU raytracer against the classical reverberation-time formulas
// (Sabine / Eyring) in a shoebox room. Without a Vulkan GPU the tests are skipped.

#include "audio/IRBuffer.h"
#include "raytracing/AcousticSimulation.h"
#include "raytracing/BVHNode.h"
#include "raytracing/VulkanRaytracer.h"
#include "scene/RoomMesh.h"

#include "support/Schroeder.h"
#include "support/Shoebox.h"

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <cstddef>
#include <cstdio>
#include <span>
#include <string>
#include <vector>

using namespace nowave;

// C++ side of the GPU layouts (the GLSL structs in raytracer.comp must match).
static_assert(offsetof(RayTap, gainLow) == 16);
static_assert(offsetof(RaySegment, energyLow) == 32);
static_assert(offsetof(RaySegment, reflectionIndex) == 44);
static_assert(offsetof(GPUTriangle, materialIndex) == 64);
static_assert(offsetof(GPUBVHNode, triIndex) == 32);
static_assert(offsetof(RaytraceParameters, configuration) == 128);
static_assert(offsetof(RaytraceParameters, limits) == 176);

namespace
{
constexpr double kSampleRate = 48000.0;
const test::Shoebox kRoom { 6.0f, 4.0f, 5.0f };

RoomMesh makeShoeboxMesh(float absorption, float scattering)
{
    RoomMesh mesh;
    mesh.name = "Shoebox";
    AcousticMaterial material;
    material.absorptionLow = material.absorptionMid = material.absorptionHigh = absorption;
    material.scattering = scattering;
    mesh.materials.push_back(material);

    for (const auto& corner : kRoom.vertices())
    {
        Vertex v;
        v.position = { corner[0], corner[1], corner[2] };
        mesh.vertices.push_back(v);
    }
    for (const auto& t : test::Shoebox::triangles())
        mesh.triangles.push_back({ t[0], t[1], t[2], 0 });
    mesh.recomputeBounds();
    mesh.recomputeNormals();
    return mesh;
}

void setVec(float (&dst)[4], float x, float y, float z, float w)
{
    dst[0] = x; dst[1] = y; dst[2] = z; dst[3] = w;
}

struct Case { float absorption; float scattering; int bounces; };

// Traces the shoebox and checks the measured T60 against Eyring (Sabine below alpha 0.15),
// tolerance +-20 %. Skips without a Vulkan GPU.
void checkReverbTime(const Case& c)
{
    VulkanRaytracer raytracer;
    if (!raytracer.initialize())
        SKIP("no Vulkan GPU available (" << raytracer.getLastError() << ")");
    std::printf("GPU: %s\n", raytracer.getDeviceName().c_str());

    const RoomMesh mesh = makeShoeboxMesh(c.absorption, c.scattering);
    const bool sceneSet = raytracer.setScene(mesh);
    INFO("setScene: " << raytracer.getLastError());
    REQUIRE(sceneSet);

    const double sabine = test::sabineRt60(kRoom.volume(), kRoom.surface(), c.absorption);
    const double eyring = test::eyringRt60(kRoom.volume(), kRoom.surface(), c.absorption);

    const int irLength = static_cast<int>(kSampleRate * 1.5);
    IRBuffer ir;
    ir.allocate(irLength);

    RaytraceParameters p {};
    setVec(p.sourcePositions[0], 1.5f, 1.2f, 1.0f, 1.0f);
    setVec(p.sourceDirections[0], 0.0f, 0.0f, 1.0f, 0.0f);
    setVec(p.receiverPositions[0], 4.2f, 1.5f, 3.6f, 1.0f);
    setVec(p.receiverDirections[0], 0.0f, 0.0f, -1.0f, 0.0f);
    p.configuration[0] = 1;
    p.configuration[1] = 1;
    p.patterns[0] = static_cast<int>(MicrophonePattern::Omnidirectional);
    p.patterns[1] = static_cast<int>(MicrophonePattern::Omnidirectional);
    p.physics[0] = 0.2f;
    p.physics[1] = 343.0f;
    p.physics[2] = static_cast<float>(kSampleRate);
    p.limits[0] = irLength;
    p.limits[1] = kMaxRayTaps;

    std::vector<RaySegment> paths;
    const bool traced = raytracer.trace(p, kMaxRayCount / 2, c.bounces, ir, paths);
    INFO("trace: " << raytracer.getLastError());
    REQUIRE(traced);
    REQUIRE_FALSE(ir.isEmpty());

    const auto& channel = ir.channels[IRBuffer::channelIndex(1, 0, 0)];
    const double measured = test::measureRt60(
        std::span<const float>(channel.data(), static_cast<std::size_t>(ir.sampleLength)), kSampleRate,
        -5.0, -25.0);
    const double reference = c.absorption < 0.15f ? sabine : eyring;
    const double error = measured > 0.0 ? (measured - reference) / reference : 1.0;
    std::printf("alpha=%.2f scatter=%.2f: measured T60=%.3f s, Sabine=%.3f s, Eyring=%.3f s, "
                "deviation vs reference=%+.1f %%\n",
                c.absorption, c.scattering, measured, sabine, eyring, error * 100.0);

    INFO("measured T60 " << measured << " s, reference " << reference << " s");
    CHECK(measured > 0.0);
    CHECK(std::abs(error) <= 0.20);
}
} // namespace

TEST_CASE("RT60 of a shoebox matches Eyring, alpha 0.20", "[sim][gpu][rt60]")
{
    checkReverbTime({ 0.20f, 0.30f, 64 });
}

TEST_CASE("RT60 of a shoebox matches Eyring, alpha 0.35", "[sim][gpu][rt60]")
{
    checkReverbTime({ 0.35f, 0.30f, 48 });
}

TEST_CASE("RT60 of a shoebox matches Eyring, alpha 0.50", "[sim][gpu][rt60]")
{
    checkReverbTime({ 0.50f, 0.30f, 32 });
}
