// [generator][acoustic] (phase-2 P2-07, plan 3.9 and the P2-07 test list): acoustic checks of
// meshes that buildScene() produces, on the CPU raytracer (no GPU test here).
// - Leak test: 4096 rays, 2 bounces, recorded paths in N = 3, 5, 8, the Studio and the Atrium; every
//   segment end point is finite and inside the bounding box + 1e-3, no ray escapes. The same check
//   finds a hole of about 1.5 x 1.5 m (sensitivity).
// - RT60: a generated shoebox (N = 4, 6 x 5 x 4 m) with the same material in every band
//   (alpha about 0.20, 0.35, 0.50) against Eyring +-20 % as in tests/core/sim/ReverbTimeTest.cpp,
//   and a generated hexagon (N = 6) against Eyring with the analytic volume and surface, +-25 %.
#include <nowave/EnergyResponse.h>
#include <nowave/generator/SceneBuilder.h>
#include <nowave/generator/RoomPresets.h>
#include <nowave/sim/RaySegment.h>

#include "generator/FloorPlan.h"
#include "sim/CpuRaytracer.h"
#include "sim/RaytraceParameters.h"
#include "support/Schroeder.h"
#include "support/Shoebox.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <numbers>
#include <span>
#include <string>
#include <vector>

#include <glm/geometric.hpp>

using namespace nowave;

namespace
{
// ------------------------------------------------------------------------------ scenes
MaterialShare fillShare(const char* id)
{
    MaterialShare share;
    share.materialId = id;
    share.fill = true;
    return share;
}

SceneDocument polygonRoom(const char* name, float width, float length, float height, int32_t walls, float rotation,
                          bool furnished)
{
    SceneDocument scene;
    scene.name = name;
    scene.room.width = width;
    scene.room.length = length;
    scene.room.height = height;
    scene.room.floorPlan.walls = walls;
    scene.room.floorPlan.rotationDegrees = rotation;
    scene.room.patchSizeM = 0.5f;
    scene.room.seed = 3;
    scene.room.walls = { fillShare("plaster") };
    scene.room.floor = { fillShare("concrete_floor") };
    scene.room.ceiling = { fillShare("concrete_rough") };
    scene.furnishing.enabled = furnished;
    scene.furnishing.style = "lobby";
    scene.furnishing.density = 0.5f;
    scene.furnishing.seed = 4;
    return scene;
}

BuiltScene buildOrFail(const SceneDocument& scene)
{
    Result<BuiltScene> built = buildScene(scene, MaterialLibrary::builtIn());
    INFO("scene " << scene.name);
    for (const Diagnostic& d : built.diagnostics)
        INFO(d.code << " " << d.path << ": " << d.message);
    REQUIRE(built.ok());
    return std::move(*built.value);
}

// ------------------------------------------------------------------------------ leak test
struct LeakResult
{
    long escaped = 0;
    long outside = 0;
    std::size_t segments = 0;
};

constexpr int kLeakRays = 4096;
constexpr int kLeakBounces = 2;

LeakResult traceLeaks(const RoomMesh& mesh, const SceneDocument& scene)
{
    const generator::Polygon2 plan = generator::makeFloorPlan(static_cast<double>(scene.room.width),
                                                              static_cast<double>(scene.room.length), scene.room.floorPlan);
    const glm::dvec2 c = generator::centroid(plan);
    const double width = scene.room.width, length = scene.room.length, height = scene.room.height;

    CpuRaytracer raytracer(3); // fixed thread count (a 3-core slot, resource rules)
    REQUIRE(raytracer.setScene(mesh));
    TraceRequest request;
    request.emitters.sources = { Emitter { glm::vec3(static_cast<float>(c.x + 0.07 * width), static_cast<float>(0.37 * height),
                                                     static_cast<float>(c.y - 0.05 * length)),
                                           glm::vec3(0.0f, 0.0f, -1.0f), MicrophonePattern::Omnidirectional } };
    request.emitters.receivers = { Emitter { glm::vec3(static_cast<float>(c.x - 0.1 * width), static_cast<float>(0.55 * height),
                                                       static_cast<float>(c.y + 0.08 * length)),
                                             glm::vec3(0.0f, 0.0f, 1.0f), MicrophonePattern::Omnidirectional } };
    request.raysPerSource = kLeakRays;
    request.maxBounces = kLeakBounces;
    request.maxSeconds = 0.5;
    request.recordRayPaths = true;
    EnergyResponse response;
    std::vector<RaySegment> paths;
    const bool traced = raytracer.trace(request, response, &paths);
    INFO(raytracer.getLastError());
    REQUIRE(traced);

    LeakResult result;
    std::array<long, kLeakBounces + 1> perBounce {};
    const glm::vec3 lo = mesh.bounds.min - glm::vec3(1e-3f);
    const glm::vec3 hi = mesh.bounds.max + glm::vec3(1e-3f);
    for (const RaySegment& segment : paths)
    {
        if (segment.reflectionIndex < 0)
            continue; // helper segment to a receiver
        ++result.segments;
        if (segment.reflectionIndex <= kLeakBounces)
            ++perBounce[static_cast<std::size_t>(segment.reflectionIndex)];
        for (const float* p : { segment.start, segment.end })
            for (int axis = 0; axis < 3; ++axis)
                if (!std::isfinite(p[axis]) || p[axis] < lo[axis] || p[axis] > hi[axis])
                    ++result.outside;
    }
    // The materials never end a path early (absorption stays below 1 in every band): every ray that
    // stays inside records one segment per hit (bounce 0..2); an escaping ray records no further one.
    for (const long count : perBounce)
        result.escaped += kLeakRays - count;
    return result;
}

void checkNoLeak(const SceneDocument& scene)
{
    INFO(scene.name << (scene.furnishing.enabled ? " furnished" : " bare"));
    const BuiltScene built = buildOrFail(scene);
    const LeakResult leaks = traceLeaks(*built.mesh, scene);
    std::printf("leak test %-18s %-9s: %zu triangles, %zu path segments, %ld escaped, %ld endpoints outside\n",
                scene.name.c_str(), scene.furnishing.enabled ? "furnished" : "bare", built.mesh->triangles.size(),
                leaks.segments, leaks.escaped, leaks.outside);
    CHECK(leaks.escaped == 0);
    CHECK(leaks.outside == 0);
    CHECK(leaks.segments == static_cast<std::size_t>(kLeakRays * (kLeakBounces + 1)));
}

// ------------------------------------------------------------------------------ RT60
/** A material with six given absorption values and scattering 0.3 in every band (plaster copy). */
MaterialDefinition testMaterial(const char* id, const BandAbsorption& absorption)
{
    MaterialDefinition material = *MaterialLibrary::builtIn().find("plaster");
    material.id = id;
    material.name = id;
    material.absorption = absorption;
    material.scattering = { 0.3f, 0.3f, 0.3f, 0.3f, 0.3f, 0.3f };
    material.provenance = Provenance::User;
    material.references.clear();
    material.estimatedFields = 0;
    return material;
}

BandAbsorption spreadAround(float mid)
{
    return { mid - 0.05f, mid - 0.025f, mid, mid, mid + 0.05f, mid + 0.10f };
}

SceneDocument uniformRoom(const char* name, float width, float length, float height, int32_t walls,
                          const MaterialDefinition& material)
{
    SceneDocument scene = polygonRoom(name, width, length, height, walls, 0.0f, false);
    scene.room.patchSizeM = 1.0f;
    scene.materials = { material };
    scene.room.walls = { fillShare(material.id.c_str()) };
    scene.room.floor = { fillShare(material.id.c_str()) };
    scene.room.ceiling = { fillShare(material.id.c_str()) };
    return scene;
}

/** Traces the mesh and compares the T60 of every band with Eyring (tolerance `tolerance`). */
void checkReverbTime(const RoomMesh& mesh, const BandAbsorption& absorption, double volume, double surface,
                     glm::vec3 source, glm::vec3 receiver, int bounces, double tolerance)
{
    CpuRaytracer raytracer(3);
    REQUIRE(raytracer.setScene(mesh));
    TraceRequest request;
    request.emitters.sources = { Emitter { source, glm::vec3(0.0f, 0.0f, 1.0f), MicrophonePattern::Omnidirectional } };
    request.emitters.receivers = { Emitter { receiver, glm::vec3(0.0f, 0.0f, -1.0f), MicrophonePattern::Omnidirectional } };
    request.raysPerSource = kMaxRayCount / 2;
    request.maxBounces = bounces;
    request.maxSeconds = 1.5;
    EnergyResponse response;
    const bool traced = raytracer.trace(request, response, nullptr, nullptr);
    INFO("trace: " << raytracer.getLastError());
    REQUIRE(traced);

    const DirectPath& direct = response.directAt(0, 0);
    REQUIRE(direct.visible);
    const auto directBin = static_cast<std::size_t>(direct.delaySeconds / response.binSeconds);
    REQUIRE(directBin < static_cast<std::size_t>(response.numBins));

    for (int band = 0; band < kBandCount; ++band)
    {
        std::vector<float> amplitude(static_cast<std::size_t>(response.numBins));
        const float* histogram = response.histogram(0, 0, band);
        for (int bin = 0; bin < response.numBins; ++bin)
        {
            double energy = histogram[bin];
            if (static_cast<std::size_t>(bin) == directBin)
                energy += direct.energy;
            amplitude[static_cast<std::size_t>(bin)] = static_cast<float>(std::sqrt(energy));
        }
        const double measured =
            test::measureRt60(std::span<const float>(amplitude), 1.0 / response.binSeconds, -5.0, -25.0);
        const double alpha = absorption[static_cast<std::size_t>(band)];
        const double eyring = test::eyringRt60(volume, surface, alpha);
        const double error = measured > 0.0 ? (measured - eyring) / eyring : 1.0;
        std::printf("band %4.0f Hz, alpha=%.3f: measured T60=%.3f s, Eyring=%.3f s, deviation=%+.1f %%\n",
                    kBandCenters[static_cast<std::size_t>(band)], alpha, measured, eyring, error * 100.0);
        INFO("band " << band << ": measured T60 " << measured << " s, Eyring " << eyring << " s");
        CHECK(measured > 0.0);
        CHECK(std::abs(error) <= tolerance);
    }
}

/** Area and perimeter of the regular N-gon of plan 3.6 scaled to width x length (computed here from
 *  the formula, independent of the generator). */
struct Polygon
{
    double area = 0.0;
    double perimeter = 0.0;
};

Polygon analyticPolygon(int n, double width, double length)
{
    std::vector<std::array<double, 2>> p;
    double minX = 1e9, maxX = -1e9, minZ = 1e9, maxZ = -1e9;
    for (int i = 0; i < n; ++i)
    {
        const double theta = std::numbers::pi / n + 2.0 * std::numbers::pi * i / n;
        p.push_back({ std::cos(theta), -std::sin(theta) });
        minX = std::min(minX, p.back()[0]);
        maxX = std::max(maxX, p.back()[0]);
        minZ = std::min(minZ, p.back()[1]);
        maxZ = std::max(maxZ, p.back()[1]);
    }
    const double sx = width / (maxX - minX);
    const double sz = length / (maxZ - minZ);
    Polygon result;
    for (int i = 0; i < n; ++i)
    {
        const auto& a = p[static_cast<std::size_t>(i)];
        const auto& b = p[static_cast<std::size_t>((i + 1) % n)];
        result.area += 0.5 * (a[0] * sx * b[1] * sz - b[0] * sx * a[1] * sz);
        result.perimeter += std::hypot((b[0] - a[0]) * sx, (b[1] - a[1]) * sz);
    }
    result.area = std::abs(result.area);
    return result;
}
} // namespace

TEST_CASE("Leak test: no ray escapes the generated rooms (CPU raytracer, 4096 rays, 2 bounces)",
          "[generator][acoustic][leak]")
{
    for (const bool furnished : { false, true })
    {
        checkNoLeak(polygonRoom("N=3", 8.0f, 7.0f, 3.0f, 3, 0.0f, furnished));
        checkNoLeak(polygonRoom("N=5", 9.0f, 8.0f, 3.0f, 5, 10.0f, furnished));
        checkNoLeak(polygonRoom("N=8", 12.0f, 10.0f, 4.0f, 8, 0.0f, furnished));
    }
    for (const RoomPresetId id : { RoomPresetId::Studio, RoomPresetId::GlassAtrium })
    {
        const Result<SceneDocument> scene = RoomPresets::sceneDocument(id);
        REQUIRE(scene.ok());
        checkNoLeak(*scene.value);
    }
}

TEST_CASE("Leak test: the check finds a hole of 1.5 x 1.5 m in a wall", "[generator][acoustic][leak]")
{
    const SceneDocument scene = polygonRoom("N=4 hole", 6.0f, 5.5f, 3.0f, 4, 0.0f, false);
    BuiltScene built = buildOrFail(scene);
    RoomMesh mesh = *built.mesh;
    const LeakResult closed = traceLeaks(mesh, scene);
    CHECK(closed.escaped == 0);

    // Wall 0 lies at z = -L/2; take out the triangles around its middle at 1.5 m height.
    std::vector<Triangle> kept;
    for (const Triangle& t : mesh.triangles)
    {
        const glm::vec3 centre = (mesh.vertices[t.i0].position + mesh.vertices[t.i1].position + mesh.vertices[t.i2].position) / 3.0f;
        const bool onWall0 = std::abs(centre.z + 2.75f) < 1e-3f;
        if (onWall0 && std::abs(centre.x) < 0.75f && std::abs(centre.y - 1.5f) < 0.75f)
            continue;
        kept.push_back(t);
    }
    REQUIRE(kept.size() < mesh.triangles.size());
    mesh.triangles = kept;
    const LeakResult holed = traceLeaks(mesh, scene);
    std::printf("leak test N=4 with a hole: %ld escaped\n", holed.escaped);
    CHECK(holed.escaped > 0);
}

TEST_CASE("RT60 of a generated shoebox matches Eyring in all bands, alpha around 0.20", "[generator][acoustic][rt60]")
{
    const MaterialDefinition material = testMaterial("rt_test_020", spreadAround(0.20f));
    const BuiltScene built = buildOrFail(uniformRoom("shoebox", 6.0f, 5.0f, 4.0f, 4, material));
    checkReverbTime(*built.mesh, material.absorption, 6.0 * 5.0 * 4.0, 2.0 * (6.0 * 5.0 + 6.0 * 4.0 + 5.0 * 4.0),
                    { -1.5f, 1.2f, -1.5f }, { 1.2f, 1.5f, 1.1f }, 64, 0.20);
}

TEST_CASE("RT60 of a generated shoebox matches Eyring in all bands, alpha around 0.35", "[generator][acoustic][rt60]")
{
    const MaterialDefinition material = testMaterial("rt_test_035", spreadAround(0.35f));
    const BuiltScene built = buildOrFail(uniformRoom("shoebox", 6.0f, 5.0f, 4.0f, 4, material));
    checkReverbTime(*built.mesh, material.absorption, 6.0 * 5.0 * 4.0, 2.0 * (6.0 * 5.0 + 6.0 * 4.0 + 5.0 * 4.0),
                    { -1.5f, 1.2f, -1.5f }, { 1.2f, 1.5f, 1.1f }, 48, 0.20);
}

TEST_CASE("RT60 of a generated shoebox matches Eyring in all bands, alpha around 0.50", "[generator][acoustic][rt60]")
{
    const MaterialDefinition material = testMaterial("rt_test_050", spreadAround(0.50f));
    const BuiltScene built = buildOrFail(uniformRoom("shoebox", 6.0f, 5.0f, 4.0f, 4, material));
    checkReverbTime(*built.mesh, material.absorption, 6.0 * 5.0 * 4.0, 2.0 * (6.0 * 5.0 + 6.0 * 4.0 + 5.0 * 4.0),
                    { -1.5f, 1.2f, -1.5f }, { 1.2f, 1.5f, 1.1f }, 32, 0.20);
}

TEST_CASE("RT60 of a generated hexagon (N = 6) matches Eyring with the analytic volume and surface",
          "[generator][acoustic][rt60]")
{
    const MaterialDefinition material = testMaterial("rt_test_hex", spreadAround(0.30f));
    const double width = 8.0, length = 6.0, height = 3.5;
    const BuiltScene built = buildOrFail(uniformRoom("hexagon", 8.0f, 6.0f, 3.5f, 6, material));
    const Polygon polygon = analyticPolygon(6, width, length);
    const double volume = polygon.area * height;
    const double surface = 2.0 * polygon.area + polygon.perimeter * height;
    std::printf("hexagon: area %.3f m2, perimeter %.3f m, V %.2f m3, S %.2f m2\n", polygon.area, polygon.perimeter, volume, surface);

    // The built mesh has the analytic surface (walls, floor and ceiling only; furniture is off).
    double meshSurface = 0.0;
    for (const Triangle& t : built.mesh->triangles)
    {
        const glm::vec3& a = built.mesh->vertices[t.i0].position;
        const glm::vec3& b = built.mesh->vertices[t.i1].position;
        const glm::vec3& c = built.mesh->vertices[t.i2].position;
        meshSurface += 0.5 * static_cast<double>(glm::length(glm::cross(b - a, c - a)));
    }
    CHECK(std::abs(meshSurface - surface) <= 0.005 * surface);

    checkReverbTime(*built.mesh, material.absorption, volume, surface, { -1.5f, 1.2f, -0.8f }, { 1.5f, 1.5f, 0.9f }, 48, 0.25);
}
