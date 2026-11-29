// [generator][presets] (phase-2 P2-07, plan 3.9): the six room presets as scenes.
// - Keys, legacy keys, display names and order are unchanged; every preset builds without warning.
// - Keep-clear zones: no furniture closer than 0.25 m (plan view) to a reference point. The points
//   are the plugin default positions with their PA, SpeakerBox and Ears offsets (all presets) and
//   the points of ParityTests and EngineTests (Studio). A copy of the Studio without keep-clear
//   zones must violate the check, so the check is known to bite.
// - At most 60000 triangles per preset (printed), Eyring RT60 at 500 Hz and 1 kHz from areas and
//   absorption of the built mesh inside the bands of plan 3.9 (A19), sceneDocument() round trip.
#include <nowave/generator/RoomPresets.h>
#include <nowave/generator/SceneBuilder.h>
#include <nowave/generator/SceneJson.h>

#include "generator/FloorPlan.h"
#include "support/Shoebox.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <limits>
#include <string>
#include <vector>

#include <glm/geometric.hpp>

using namespace nowave;

namespace
{
constexpr double kMinClearanceM = 0.25;
constexpr std::size_t kMaxPresetTriangles = 60000;

struct Point
{
    double x, y, z;
};

struct PresetExpectation
{
    RoomPresetId id;
    const char* key;
    const char* displayName;
    double rt60Min, rt60Max;
};

// Keys, display names (unchanged since 0.9.1) and the RT60 bands of plan 3.9.
const std::array<PresetExpectation, 6> kExpected { {
    { RoomPresetId::Studio, "studio", "Treated Studio", 0.15, 0.5 },
    { RoomPresetId::ConcertHall, "concert_hall", "Concert Hall", 1.5, 3.2 },
    { RoomPresetId::GlassAtrium, "glass_atrium", "Glass Atrium", 1.5, 6.0 },
    { RoomPresetId::LivingRoom, "living_room", "Living Room", 0.3, 0.8 },
    { RoomPresetId::ParkingGarage, "parking_garage", "Underground Garage", 3.0, 9.0 },
    { RoomPresetId::Classroom, "classroom", "Classroom", 0.4, 1.0 },
} };

/** Plugin default source (-2, 1.5, 0) and listener (2, 1.5, 0) with PA (+-0.15), SpeakerBox (+-0.06)
 *  and Ears (+-0.09) offsets, in both axes of the plan view. */
std::vector<Point> pluginPoints()
{
    std::vector<Point> points;
    for (const double centerX : { -2.0, 2.0 })
        for (const double dx : { -0.15, -0.09, -0.06, 0.0, 0.06, 0.09, 0.15 })
            for (const double dz : { -0.15, -0.09, -0.06, 0.0, 0.06, 0.09, 0.15 })
                points.push_back({ centerX + dx, 1.5, dz });
    return points;
}

/** ParityTests (source (0.4, 1.3, -0.7), listener (-1.5, 1.2, 1.5)) and the 8 x 8 positions of
 *  EngineTests (sources x in [-2, -1.3], listeners x in [1.3, 2], z in [-1.5, 1.3], 1.2-1.5 m). */
std::vector<Point> studioPoints()
{
    std::vector<Point> points { { 0.4, 1.3, -0.7 }, { -1.5, 1.2, 1.5 } };
    for (int i = 0; i < 8; ++i)
        for (int j = 0; j < 8; ++j)
        {
            const double z = -1.5 + 2.8 * j / 7.0;
            const double y = 1.2 + 0.3 * i / 7.0;
            points.push_back({ -2.0 + 0.7 * i / 7.0, y, z });
            points.push_back({ 1.3 + 0.7 * i / 7.0, y, z });
        }
    return points;
}

double distanceToSegment(double px, double pz, double ax, double az, double bx, double bz)
{
    const double dx = bx - ax;
    const double dz = bz - az;
    const double lengthSquared = dx * dx + dz * dz;
    double t = lengthSquared > 0.0 ? ((px - ax) * dx + (pz - az) * dz) / lengthSquared : 0.0;
    t = std::clamp(t, 0.0, 1.0);
    return std::hypot(px - (ax + t * dx), pz - (az + t * dz));
}

/** Plan-view distance from a point to a triangle (0 if inside). */
double distanceToTriangle(double px, double pz, const glm::vec3& a, const glm::vec3& b, const glm::vec3& c)
{
    const auto side = [&](const glm::vec3& p, const glm::vec3& q) {
        return (q.x - p.x) * (pz - p.z) - (q.z - p.z) * (px - p.x);
    };
    const double s0 = side(a, b), s1 = side(b, c), s2 = side(c, a);
    if ((s0 >= 0 && s1 >= 0 && s2 >= 0) || (s0 <= 0 && s1 <= 0 && s2 <= 0))
        return 0.0;
    return std::min({ distanceToSegment(px, pz, a.x, a.z, b.x, b.z), distanceToSegment(px, pz, b.x, b.z, c.x, c.z),
                      distanceToSegment(px, pz, c.x, c.z, a.x, a.z) });
}

/** Smallest plan-view distance between the points and the triangles of all furniture. */
double minClearance(const BuiltScene& built, const std::vector<Point>& points)
{
    double best = std::numeric_limits<double>::infinity();
    const RoomMesh& mesh = *built.mesh;
    for (const FurnitureInstance& piece : built.furniture)
        for (uint32_t i = piece.firstTriangle; i < piece.firstTriangle + piece.triangleCount; ++i)
        {
            const Triangle& t = mesh.triangles[i];
            for (const Point& p : points)
                best = std::min(best, distanceToTriangle(p.x, p.z, mesh.vertices[t.i0].position,
                                                         mesh.vertices[t.i1].position, mesh.vertices[t.i2].position));
        }
    return best;
}

bool insideRoom(const generator::Polygon2& plan, double height, const Point& p)
{
    if (!(p.y > 0.0 && p.y < height))
        return false;
    // Convex polygon: the point is inside if it is on the same side of every edge (either winding).
    const std::size_t n = plan.vertices.size();
    bool anyPositive = false, anyNegative = false;
    for (std::size_t i = 0; i < n; ++i)
    {
        const glm::dvec2 a = plan.vertices[i];
        const glm::dvec2 b = plan.vertices[(i + 1) % n];
        const double side = (b.x - a.x) * (p.z - a.y) - (b.y - a.y) * (p.x - a.x);
        anyPositive = anyPositive || side > 0.0;
        anyNegative = anyNegative || side < 0.0;
    }
    return !(anyPositive && anyNegative);
}

struct Rt60
{
    double volume = 0.0;
    double surface = 0.0;
    double t500 = 0.0;
    double t1k = 0.0;
};

/** Eyring RT60 from the built mesh: V = floor area x height (the floor triangles are the ones at
 *  y = 0), S = all triangle areas (furniture included), alpha = area-weighted absorption. */
Rt60 eyring(const RoomMesh& mesh)
{
    double floorArea = 0.0, surface = 0.0, absorption500 = 0.0, absorption1k = 0.0;
    for (const Triangle& t : mesh.triangles)
    {
        const glm::vec3& a = mesh.vertices[t.i0].position;
        const glm::vec3& b = mesh.vertices[t.i1].position;
        const glm::vec3& c = mesh.vertices[t.i2].position;
        const double area = 0.5 * static_cast<double>(glm::length(glm::cross(b - a, c - a)));
        surface += area;
        if (a.y == 0.0f && b.y == 0.0f && c.y == 0.0f)
            floorArea += area;
        const AcousticMaterial& m = mesh.materials[t.materialId];
        absorption500 += area * static_cast<double>(m.absorption[2]);
        absorption1k += area * static_cast<double>(m.absorption[3]);
    }
    Rt60 result;
    result.volume = floorArea * static_cast<double>(mesh.bounds.max.y);
    result.surface = surface;
    result.t500 = test::eyringRt60(result.volume, surface, absorption500 / surface);
    result.t1k = test::eyringRt60(result.volume, surface, absorption1k / surface);
    return result;
}

std::string describe(const std::vector<Diagnostic>& diagnostics)
{
    std::string text;
    for (const Diagnostic& d : diagnostics)
        text += d.code + " " + d.path + " (" + d.message + "); ";
    return text.empty() ? "(none)" : text;
}

uint64_t hashMesh(const RoomMesh& mesh)
{
    uint64_t hash = 0xcbf29ce484222325ull;
    const auto mix = [&](const void* data, std::size_t size) {
        const auto* bytes = static_cast<const unsigned char*>(data);
        for (std::size_t i = 0; i < size; ++i)
            hash = (hash ^ bytes[i]) * 0x00000100000001b3ull;
    };
    mix(mesh.vertices.data(), mesh.vertices.size() * sizeof(Vertex));
    mix(mesh.triangles.data(), mesh.triangles.size() * sizeof(Triangle));
    for (const AcousticMaterial& m : mesh.materials)
    {
        mix(m.id.data(), m.id.size());
        mix(m.absorption.data(), m.absorption.size() * sizeof(float));
        mix(&m.scattering, sizeof(float));
    }
    return hash;
}

/** All checks of one preset scene; used for the presets and for the negative control. */
struct PresetReport
{
    Result<BuiltScene> built;
    double clearance = 0.0;
    bool pointsInRoom = true;
    Rt60 rt60;
};

PresetReport examine(const SceneDocument& scene, bool studio)
{
    PresetReport report;
    report.built = buildScene(scene, MaterialLibrary::builtIn());
    if (!report.built.ok())
        return report;
    std::vector<Point> points = pluginPoints();
    if (studio)
    {
        const std::vector<Point> more = studioPoints();
        points.insert(points.end(), more.begin(), more.end());
    }
    const generator::Polygon2 plan = generator::makeFloorPlan(static_cast<double>(scene.room.width),
                                                              static_cast<double>(scene.room.length), scene.room.floorPlan);
    for (const Point& p : points)
        report.pointsInRoom = report.pointsInRoom && insideRoom(plan, static_cast<double>(scene.room.height), p);
    report.clearance = minClearance(*report.built.value, points);
    report.rt60 = eyring(*report.built.value->mesh);
    return report;
}
} // namespace

TEST_CASE("Presets: keys, legacy keys, display names and order are unchanged", "[generator][presets]")
{
    const std::vector<RoomPresetInfo>& all = RoomPresets::getAll();
    REQUIRE(all.size() == kExpected.size());
    for (std::size_t i = 0; i < kExpected.size(); ++i)
    {
        INFO(kExpected[i].key);
        CHECK(all[i].id == kExpected[i].id);
        CHECK(std::string(all[i].key) == kExpected[i].key);
        CHECK(std::string(all[i].displayName) == kExpected[i].displayName);
        const std::string description = all[i].description;
        CHECK_FALSE(description.empty());
        CHECK(description.size() <= 512);
        CHECK(std::string(RoomPresets::toKey(kExpected[i].id)) == kExpected[i].key);
        CHECK(RoomPresets::fromKey(kExpected[i].key) == kExpected[i].id);
    }
    CHECK(RoomPresets::fromKey("small_room") == RoomPresetId::Studio);
    CHECK(RoomPresets::fromKey("cathedral") == RoomPresetId::GlassAtrium);
    CHECK_FALSE(RoomPresets::fromKey("no_such_room").has_value());
    CHECK_FALSE(RoomPresets::fromKey("").has_value());
    // The list is the same object on every call (built once).
    CHECK(&RoomPresets::getAll() == &all);
}

TEST_CASE("Presets: every preset scene builds without a warning", "[generator][presets]")
{
    for (const PresetExpectation& expected : kExpected)
    {
        INFO(expected.key);
        const Result<SceneDocument> scene = RoomPresets::sceneDocument(expected.id);
        INFO(describe(scene.diagnostics));
        REQUIRE(scene.ok());
        CHECK(scene.diagnostics.empty()); // the embedded scenes are clean, no unknown keys either
        CHECK(scene.value->name == expected.displayName);
        CHECK(scene.value->furnishing.enabled); // decision E2: furniture is on in the presets
        CHECK(scene.value->furnishing.style != "none");

        const Result<BuiltScene> built = buildScene(*scene.value, MaterialLibrary::builtIn());
        INFO(describe(built.diagnostics));
        REQUIRE(built.ok());
        INFO(describe(built.value->warnings));
        CHECK(built.value->warnings.empty());
        CHECK(built.diagnostics.empty());
        REQUIRE(built.value->mesh != nullptr);
        CHECK(built.value->mesh->isValid());
        CHECK_FALSE(built.value->furniture.empty());
        CHECK(built.value->mesh->name == expected.displayName);

        const std::shared_ptr<RoomMesh> mesh = RoomPresets::createMesh(expected.id);
        REQUIRE(mesh != nullptr);
        CHECK(hashMesh(*mesh) == hashMesh(*built.value->mesh));
        CHECK(RoomPresets::createMesh(expected.id) != mesh); // a new mesh per call
    }
}

TEST_CASE("Presets: reference points are inside the room and clear of the furniture", "[generator][presets]")
{
    for (const PresetExpectation& expected : kExpected)
    {
        INFO(expected.key);
        const Result<SceneDocument> scene = RoomPresets::sceneDocument(expected.id);
        REQUIRE(scene.ok());
        const PresetReport report = examine(*scene.value, expected.id == RoomPresetId::Studio);
        REQUIRE(report.built.ok());
        CHECK(report.pointsInRoom);
        std::printf("preset %-15s: %zu furniture pieces, closest furniture to a reference point %.3f m\n", expected.key,
                    report.built.value->furniture.size(), report.clearance);
        CHECK(report.clearance >= kMinClearanceM);
    }
}

TEST_CASE("Presets: the clearance check finds furniture once the keep-clear zones are gone", "[generator][presets]")
{
    // Negative control (throw-away copy of the Studio): without the zones the same check must fail.
    Result<SceneDocument> studio = RoomPresets::sceneDocument(RoomPresetId::Studio);
    REQUIRE(studio.ok());
    REQUIRE_FALSE(studio.value->furnishing.keepClear.empty());
    SceneDocument unprotected = *studio.value;
    unprotected.furnishing.keepClear.clear();
    const PresetReport report = examine(unprotected, true);
    REQUIRE(report.built.ok());
    std::printf("studio without keep-clear zones: closest furniture to a reference point %.3f m\n", report.clearance);
    CHECK(report.clearance < kMinClearanceM);
}

TEST_CASE("Presets: triangle counts stay below 60000", "[generator][presets]")
{
    for (const PresetExpectation& expected : kExpected)
    {
        INFO(expected.key);
        const std::shared_ptr<RoomMesh> mesh = RoomPresets::createMesh(expected.id);
        REQUIRE(mesh != nullptr);
        std::printf("preset %-15s: %zu triangles, %zu vertices, %zu materials\n", expected.key, mesh->triangles.size(),
                    mesh->vertices.size(), mesh->materials.size());
        CHECK(mesh->triangles.size() <= kMaxPresetTriangles);
    }
}

TEST_CASE("Presets: Eyring RT60 at 500 Hz and 1 kHz lies in the plausible bands (A19)", "[generator][presets][acoustic]")
{
    for (const PresetExpectation& expected : kExpected)
    {
        INFO(expected.key);
        const Result<SceneDocument> scene = RoomPresets::sceneDocument(expected.id);
        REQUIRE(scene.ok());
        const PresetReport report = examine(*scene.value, false);
        REQUIRE(report.built.ok());
        std::printf("preset %-15s: V %.0f m3, S %.0f m2, Eyring RT60 %.2f s (500 Hz) %.2f s (1 kHz), band %.2f-%.2f s\n",
                    expected.key, report.rt60.volume, report.rt60.surface, report.rt60.t500, report.rt60.t1k,
                    expected.rt60Min, expected.rt60Max);
        CHECK(report.rt60.t500 >= expected.rt60Min);
        CHECK(report.rt60.t500 <= expected.rt60Max);
        CHECK(report.rt60.t1k >= expected.rt60Min);
        CHECK(report.rt60.t1k <= expected.rt60Max);
    }
}

TEST_CASE("Presets: sceneDocument round trips through the canonical JSON", "[generator][presets]")
{
    for (const PresetExpectation& expected : kExpected)
    {
        INFO(expected.key);
        const Result<SceneDocument> scene = RoomPresets::sceneDocument(expected.id);
        REQUIRE(scene.ok());
        const std::string text = writeSceneJson(*scene.value);
        const Result<SceneDocument> parsed = parseSceneJson(text);
        INFO(describe(parsed.diagnostics));
        REQUIRE(parsed.ok());
        CHECK(writeSceneJson(*parsed.value) == text);

        const Result<BuiltScene> original = buildScene(*scene.value, MaterialLibrary::builtIn());
        const Result<BuiltScene> again = buildScene(*parsed.value, MaterialLibrary::builtIn());
        REQUIRE(original.ok());
        REQUIRE(again.ok());
        CHECK(hashMesh(*again.value->mesh) == hashMesh(*original.value->mesh));
    }
    CHECK_FALSE(RoomPresets::sceneDocument(static_cast<RoomPresetId>(99)).ok());
}

