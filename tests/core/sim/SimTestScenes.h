// Scenes and helpers shared by the raytracer tests (nowave_tests_sim), for the GPU raytracer and
// its CPU port.
#pragma once

#include "sim/CpuRaytracer.h"
#include "sim/RaytraceBackend.h"
#include "sim/RaytraceParameters.h"
#include "sim/VulkanRaytracer.h"

#include <nowave/EnergyResponse.h>
#include <nowave/scene/RoomMesh.h>
#include <nowave/sim/EmitterLayout.h>

#include "support/Schroeder.h"
#include "support/Shoebox.h"

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cmath>
#include <cstdio>
#include <cstddef>
#include <memory>
#include <span>
#include <vector>

namespace nowave::test
{
inline AcousticMaterial makeMaterial(const BandAbsorption& absorption, float scattering)
{
    AcousticMaterial material;
    material.name = "Test";
    material.absorption = absorption;
    material.scattering = scattering;
    return material;
}

inline AcousticMaterial uniformMaterial(float absorption, float scattering)
{
    BandAbsorption bands {};
    bands.fill(absorption);
    return makeMaterial(bands, scattering);
}

/** Closed box (0,0,0)..(size), normals inwards after recomputeNormals. */
inline RoomMesh makeShoeboxMesh(const Shoebox& box, const AcousticMaterial& material)
{
    RoomMesh mesh;
    mesh.name = "Shoebox";
    mesh.materials.push_back(material);
    for (const auto& corner : box.vertices())
    {
        Vertex v;
        v.position = { corner[0], corner[1], corner[2] };
        mesh.vertices.push_back(v);
    }
    for (const auto& t : Shoebox::triangles())
        mesh.triangles.push_back({ t[0], t[1], t[2], 0 });
    mesh.recomputeBounds();
    mesh.recomputeNormals();
    return mesh;
}

/** One horizontal square at y = 0 from -halfSize to +halfSize in x and z (open space above). */
inline RoomMesh makeFloorMesh(float halfSize, const AcousticMaterial& material)
{
    RoomMesh mesh;
    mesh.name = "Floor";
    mesh.materials.push_back(material);
    for (const auto& p : std::array<glm::vec3, 4> { glm::vec3 { -halfSize, 0.0f, -halfSize },
                                                    glm::vec3 { halfSize, 0.0f, -halfSize },
                                                    glm::vec3 { halfSize, 0.0f, halfSize },
                                                    glm::vec3 { -halfSize, 0.0f, halfSize } })
    {
        Vertex v;
        v.position = p;
        mesh.vertices.push_back(v);
    }
    mesh.triangles.push_back({ 0, 2, 1, 0 });
    mesh.triangles.push_back({ 0, 3, 2, 0 });
    mesh.recomputeBounds();
    mesh.recomputeNormals();
    return mesh;
}

inline Emitter emitter(glm::vec3 position, glm::vec3 direction,
                       MicrophonePattern pattern = MicrophonePattern::Omnidirectional)
{
    return { position, direction, pattern };
}

/** Initialises the GPU raytracer with the scene; SKIPs the test without a Vulkan device. */
inline void prepareRaytracer(VulkanRaytracer& raytracer, const RoomMesh& mesh)
{
    if (!raytracer.initialize())
        SKIP("no Vulkan GPU available (" << raytracer.getLastError() << ")");
    std::printf("GPU: %s\n", raytracer.getDeviceName().c_str());
    const bool sceneSet = raytracer.setScene(mesh);
    INFO("setScene: " << raytracer.getLastError());
    REQUIRE(sceneSet);
}

/** Backend of a test that runs on both raytracers (the CPU port mirrors the shader, P06). */
enum class Backend
{
    Gpu,
    Cpu
};

/** Thread count of the CPU raytracer in tests: fixed, so results do not depend on the machine. */
inline constexpr int kTestCpuThreads = 3;

/** Creates the raytracer with the scene; SKIPs a GPU test without a Vulkan device. */
inline std::unique_ptr<RaytraceBackend> prepareBackend(Backend backend, const RoomMesh& mesh,
                                                       int cpuThreads = kTestCpuThreads)
{
    std::unique_ptr<RaytraceBackend> raytracer;
    if (backend == Backend::Cpu)
    {
        raytracer = std::make_unique<CpuRaytracer>(cpuThreads);
    }
    else
    {
        auto gpu = std::make_unique<VulkanRaytracer>();
        if (!gpu->initialize())
            SKIP("no Vulkan GPU available (" << gpu->getLastError() << ")");
        raytracer = std::move(gpu);
    }
    std::printf("%s: %s\n", backend == Backend::Cpu ? "CPU" : "GPU", raytracer->info().name.c_str());
    const bool sceneSet = raytracer->setScene(mesh);
    INFO("setScene: " << raytracer->getLastError());
    REQUIRE(sceneSet);
    return raytracer;
}

inline EnergyResponse traceOrFail(RaytraceBackend& raytracer, const TraceRequest& request,
                                  std::vector<RayTap>* rawTaps = nullptr,
                                  std::vector<RaySegment>* rayPaths = nullptr)
{
    EnergyResponse response;
    const bool traced = raytracer.trace(request, response, rayPaths, rawTaps);
    INFO("trace: " << raytracer.getLastError());
    REQUIRE(traced);
    return response;
}

/** Sum of the histogram of one path and band (reflected sound, without the direct sound). */
inline double bandEnergy(const EnergyResponse& response, int source, int receiver, int band)
{
    double sum = 0.0;
    const float* histogram = response.histogram(source, receiver, band);
    for (int bin = 0; bin < response.numBins; ++bin)
        sum += histogram[bin];
    return sum;
}

inline double toDb(double ratio) { return 10.0 * std::log10(ratio); }

/**
 * T60 of one path and band from the Schroeder decay (-5 to -25 dB) of the histogram with the
 * direct sound added in its bin. 0 if the direct sound is not visible or outside the histogram.
 */
inline double bandRt60(const EnergyResponse& response, int source, int receiver, int band)
{
    const DirectPath& direct = response.directAt(source, receiver);
    const auto directBin = static_cast<std::size_t>(direct.delaySeconds / response.binSeconds);
    if (!direct.visible || directBin >= static_cast<std::size_t>(response.numBins))
        return 0.0;
    // Amplitude-like sequence whose squares are the bin energies (Schroeder squares them).
    std::vector<float> amplitude(static_cast<std::size_t>(response.numBins));
    const float* histogram = response.histogram(source, receiver, band);
    for (int bin = 0; bin < response.numBins; ++bin)
    {
        double energy = histogram[bin];
        if (static_cast<std::size_t>(bin) == directBin)
            energy += direct.energy;
        amplitude[static_cast<std::size_t>(bin)] = static_cast<float>(std::sqrt(energy));
    }
    return measureRt60(std::span<const float>(amplitude), 1.0 / response.binSeconds, -5.0, -25.0);
}
} // namespace nowave::test
