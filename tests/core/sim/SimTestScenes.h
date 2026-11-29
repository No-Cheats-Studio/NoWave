// Scenes and helpers shared by the raytracer tests (nowave_tests_sim).
#pragma once

#include "sim/RaytraceParameters.h"
#include "sim/VulkanRaytracer.h"

#include <nowave/EnergyResponse.h>
#include <nowave/scene/RoomMesh.h>
#include <nowave/sim/EmitterLayout.h>

#include "support/Shoebox.h"

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cmath>
#include <cstdio>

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

inline EnergyResponse traceOrFail(VulkanRaytracer& raytracer, const TraceRequest& request,
                                  std::vector<RayTap>* rawTaps = nullptr)
{
    EnergyResponse response;
    const bool traced = raytracer.trace(request, response, nullptr, rawTaps);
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
} // namespace nowave::test
