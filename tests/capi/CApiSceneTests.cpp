// C API nw_ for scenes (phase-2 P2-09) against the static library NoWave::c: the scene document
// (JSON round trip byte for byte against writeSceneJson, presets), room, surface mix and furnishing
// with their limits, the build (mesh arrays bit for bit against buildScene, buffer protocol), furniture
// changes, the share report, the diagnostic lists of scenes and material folders, the hand-over to the
// engine (same IR as nw_engine_set_mesh) and exceptions at the boundary. Expected values come from the
// header contract and from the C++ core.

#include <nowave/nowave.h>

#include <nowave/engine/Engine.h>
#include <nowave/generator/FurnitureCatalog.h>
#include <nowave/generator/GeneratorLimits.h>
#include <nowave/generator/RoomPresets.h>
#include <nowave/generator/SceneBuilder.h>
#include <nowave/generator/SceneJson.h>
#include <nowave/material/MaterialJson.h>
#include <nowave/material/MaterialLibrary.h>
#include <nowave/sim/EmitterLayout.h>

#include <catch2/catch_message.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <limits>
#include <random>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace nowave::capi_testing
{
void setInjectedException(int kind) noexcept;
}

using namespace nowave;
namespace fs = std::filesystem;

namespace
{
constexpr float kNaN = std::numeric_limits<float>::quiet_NaN();
constexpr int kTestCpuThreads = 3;

std::string lastError()
{
    return nw_last_error_message();
}

#define CHECK_CODE(call, code)                                                  \
    do                                                                          \
    {                                                                           \
        const nw_result nwResult = (call);                                      \
        INFO(#call << " -> " << nwResult << ": " << lastError());               \
        CHECK(nwResult == (code));                                              \
    } while (0)

#define REQUIRE_OK(call)                                                        \
    do                                                                          \
    {                                                                           \
        const nw_result nwResult = (call);                                      \
        INFO(#call << " -> " << nwResult << ": " << lastError());               \
        REQUIRE(nwResult == NW_OK);                                             \
    } while (0)

/** Fails with `code` and a non-empty message. */
#define CHECK_FAILS(call, code)                                                 \
    do                                                                          \
    {                                                                           \
        const nw_result nwResult = (call);                                      \
        INFO(#call << " -> " << nwResult << ": " << lastError());               \
        CHECK(nwResult == (code));                                              \
        CHECK_FALSE(lastError().empty());                                       \
    } while (0)

struct SceneHandle
{
    SceneHandle()
    {
        REQUIRE_OK(nw_scene_create(&scene));
        REQUIRE(scene != nullptr);
    }
    explicit SceneHandle(const char* preset) : SceneHandle()
    {
        REQUIRE_OK(nw_scene_load_preset(scene, preset));
    }
    ~SceneHandle() { nw_scene_destroy(scene); }
    SceneHandle(const SceneHandle&) = delete;
    SceneHandle& operator=(const SceneHandle&) = delete;
    operator nw_scene*() const { return scene; }

    nw_scene* scene = nullptr;
};

struct LibraryHandle
{
    LibraryHandle()
    {
        REQUIRE_OK(nw_material_library_create(1, &library));
    }
    ~LibraryHandle() { nw_material_library_destroy(library); }
    LibraryHandle(const LibraryHandle&) = delete;
    LibraryHandle& operator=(const LibraryHandle&) = delete;
    operator nw_material_library*() const { return library; }

    nw_material_library* library = nullptr;
};

std::string sceneJson(const nw_scene* scene, const nw_material_library* library = nullptr)
{
    size_t needed = 0;
    REQUIRE_OK(nw_scene_to_json(scene, library, nullptr, 0, &needed));
    REQUIRE(needed >= 2);
    std::string text(needed, 'x');
    size_t written = 0;
    REQUIRE_OK(nw_scene_to_json(scene, library, text.data(), text.size(), &written));
    REQUIRE(written == needed);
    REQUIRE(text.back() == '\0');
    text.pop_back();
    return text;
}

SceneDocument parse(const std::string& json)
{
    Result<SceneDocument> parsed = parseSceneJson(json);
    INFO(json);
    REQUIRE(parsed.ok());
    return *parsed.value;
}

nw_diagnostic diagnosticOf(const nw_scene* scene, int32_t index)
{
    nw_diagnostic diagnostic {};
    diagnostic.struct_size = sizeof(diagnostic);
    REQUIRE_OK(nw_scene_diagnostic_get(scene, index, &diagnostic));
    return diagnostic;
}

int32_t diagnosticCount(const nw_scene* scene)
{
    int32_t count = -1;
    REQUIRE_OK(nw_scene_diagnostic_count(scene, &count));
    return count;
}

struct FlatBuilt
{
    std::vector<float> vertices;
    std::vector<uint32_t> indices;
    std::vector<uint32_t> materialPerTriangle;
    std::vector<nw_material> materials;
};

FlatBuilt getMesh(const nw_scene* scene)
{
    nw_mesh_counts counts {};
    counts.struct_size = sizeof(counts);
    REQUIRE_OK(nw_scene_mesh_counts(scene, &counts));
    FlatBuilt flat;
    flat.vertices.resize(counts.num_vertices * 3);
    flat.indices.resize(counts.num_indices);
    flat.materialPerTriangle.resize(counts.num_indices / 3);
    flat.materials.resize(counts.num_materials);
    nw_mesh_counts needed {};
    needed.struct_size = sizeof(needed);
    REQUIRE_OK(nw_scene_get_mesh(scene, flat.vertices.data(), counts.num_vertices, flat.indices.data(),
                                 counts.num_indices, flat.materialPerTriangle.data(), flat.materials.data(),
                                 counts.num_materials, &needed));
    CHECK(needed.num_vertices == counts.num_vertices);
    CHECK(needed.num_indices == counts.num_indices);
    CHECK(needed.num_materials == counts.num_materials);
    return flat;
}

/** The mesh as nw_engine_set_mesh takes it (the same conversion as the C API does for the engine). */
FlatBuilt flatten(const RoomMesh& mesh)
{
    FlatBuilt flat;
    for (const Vertex& v : mesh.vertices)
    {
        flat.vertices.push_back(v.position.x);
        flat.vertices.push_back(v.position.y);
        flat.vertices.push_back(v.position.z);
    }
    for (const Triangle& t : mesh.triangles)
    {
        flat.indices.insert(flat.indices.end(), { t.i0, t.i1, t.i2 });
        flat.materialPerTriangle.push_back(t.materialId);
    }
    for (const AcousticMaterial& m : mesh.materials)
    {
        nw_material material {};
        std::copy(m.absorption.begin(), m.absorption.end(), material.absorption);
        material.scattering = m.scattering;
        flat.materials.push_back(material);
    }
    return flat;
}

bool sameMesh(const FlatBuilt& a, const FlatBuilt& b)
{
    return a.vertices == b.vertices && a.indices == b.indices && a.materialPerTriangle == b.materialPerTriangle
           && a.materials.size() == b.materials.size()
           && (a.materials.empty()
               || std::memcmp(a.materials.data(), b.materials.data(), a.materials.size() * sizeof(nw_material)) == 0);
}

nw_surface_share share(const char* id, float percent, bool fill = false)
{
    nw_surface_share result {};
    REQUIRE_OK(nw_surface_share_init(&result));
    std::snprintf(result.material_id, sizeof(result.material_id), "%s", id);
    result.percent = percent;
    result.fill = fill ? 1 : 0;
    return result;
}

std::vector<std::string> presetKeys()
{
    int32_t count = 0;
    REQUIRE_OK(nw_room_preset_count(&count));
    std::vector<std::string> keys;
    for (int32_t i = 0; i < count; ++i)
    {
        const char* key = nullptr;
        REQUIRE_OK(nw_room_preset_key(i, &key));
        keys.emplace_back(key);
    }
    return keys;
}

int32_t furnitureCount(const nw_scene* scene)
{
    int32_t count = -1;
    REQUIRE_OK(nw_scene_furniture_count(scene, &count));
    return count;
}

nw_furniture_info furnitureAt(const nw_scene* scene, int32_t index)
{
    nw_furniture_info info {};
    info.struct_size = sizeof(info);
    REQUIRE_OK(nw_scene_furniture_info(scene, index, &info));
    return info;
}

std::optional<nw_furniture_info> findFurniture(const nw_scene* scene, const std::string& id)
{
    for (int32_t i = 0; i < furnitureCount(scene); ++i)
    {
        const nw_furniture_info info = furnitureAt(scene, i);
        if (id == info.id)
            return info;
    }
    return std::nullopt;
}

/** A temporary folder that is removed again; the data folder variable is never touched. */
struct TempDir
{
    TempDir()
    {
        std::random_device random;
        path = fs::temp_directory_path() / ("nowave_p209_" + std::to_string(random()) + std::to_string(random()));
        fs::create_directories(path);
    }
    ~TempDir()
    {
        std::error_code ignored;
        fs::remove_all(path, ignored);
    }
    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;
    fs::path path;
};

void writeFile(const fs::path& file, const std::string& text)
{
    std::ofstream out(file, std::ios::binary);
    out << text;
}

std::string utf8(const fs::path& path)
{
    const std::u8string text = path.u8string();
    return std::string(reinterpret_cast<const char*>(text.data()), text.size());
}

nw_emitter toC(const Emitter& emitter)
{
    nw_emitter result {};
    result.position[0] = emitter.position.x;
    result.position[1] = emitter.position.y;
    result.position[2] = emitter.position.z;
    result.direction[0] = emitter.direction.x;
    result.direction[1] = emitter.direction.y;
    result.direction[2] = emitter.direction.z;
    result.pattern = static_cast<int32_t>(emitter.pattern);
    return result;
}

struct CpuEngine
{
    CpuEngine()
    {
        nw_engine_config config {};
        REQUIRE_OK(nw_engine_config_init(&config));
        config.device = "cpu";
        config.cpu_threads = kTestCpuThreads;
        REQUIRE_OK(nw_engine_create(&config, &engine));
        const EmitterLayout layout = makeEmitterLayout(EmitterTypeSetup {});
        const nw_emitter source = toC(layout.sources.at(0));
        const nw_emitter receiver = toC(layout.receivers.at(0));
        REQUIRE_OK(nw_engine_set_emitters(engine, &source, 1, &receiver, 1));
        nw_simulation_settings settings {};
        REQUIRE_OK(nw_simulation_settings_init(&settings));
        settings.rays = 512;
        settings.bounces = 8;
        REQUIRE_OK(nw_engine_set_settings(engine, &settings));
    }
    ~CpuEngine() { nw_engine_destroy(engine); }
    CpuEngine(const CpuEngine&) = delete;
    CpuEngine& operator=(const CpuEngine&) = delete;

    std::vector<float> simulateAndGetIr()
    {
        REQUIRE_OK(nw_engine_simulate(engine));
        std::size_t length = 0;
        REQUIRE_OK(nw_engine_get_ir(engine, 0, 0, nullptr, 0, &length));
        std::vector<float> ir(length);
        REQUIRE_OK(nw_engine_get_ir(engine, 0, 0, ir.data(), ir.size(), &length));
        return ir;
    }

    nw_engine* engine = nullptr;
};
} // namespace

// ----------------------------------------------------------------------------------- documents
TEST_CASE("scene: presets round trip byte for byte against writeSceneJson", "[capi][scene]")
{
    const std::vector<std::string> keys = presetKeys();
    REQUIRE(keys.size() == RoomPresets::getAll().size());
    REQUIRE(keys.size() == 6);
    for (const std::string& key : keys)
    {
        INFO(key);
        SceneHandle scene(key.c_str());
        const std::optional<RoomPresetId> id = RoomPresets::fromKey(key);
        REQUIRE(id.has_value());
        const Result<SceneDocument> expected = RoomPresets::sceneDocument(*id);
        REQUIRE(expected.ok());
        const std::string json = sceneJson(scene);
        CHECK(json == writeSceneJson(*expected.value));

        // load_json(to_json) is the identity
        SceneHandle copy;
        REQUIRE_OK(nw_scene_load_json(copy, json.data(), json.size()));
        CHECK(sceneJson(copy) == json);
    }
    // legacy keys
    for (const auto& [legacy, current] : { std::pair<const char*, const char*>("small_room", "studio"),
                                           std::pair<const char*, const char*>("cathedral", "glass_atrium") })
    {
        SceneHandle a(legacy);
        SceneHandle b(current);
        CHECK(sceneJson(a) == sceneJson(b));
    }
}

TEST_CASE("scene: a new scene is buildable and its JSON is canonical", "[capi][scene]")
{
    SceneHandle scene;
    const std::string json = sceneJson(scene);
    const SceneDocument document = parse(json);
    CHECK(writeSceneJson(document) == json);
    REQUIRE_OK(nw_scene_build(scene, nullptr));
    CHECK(furnitureCount(scene) == 0);
    nw_scene_info info {};
    info.struct_size = sizeof(info);
    REQUIRE_OK(nw_scene_get_info(scene, &info));
    CHECK(std::string(info.name) == document.name);
}

TEST_CASE("scene: load_preset, load_json and to_json argument rules", "[capi][scene]")
{
    SceneHandle scene("studio");
    const std::string before = sceneJson(scene);
    CHECK_FAILS(nw_scene_load_preset(scene, "no_such_preset"), NW_ERROR_NOT_FOUND);
    CHECK_FAILS(nw_scene_load_preset(scene, nullptr), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS(nw_scene_load_preset(nullptr, "studio"), NW_ERROR_INVALID_ARGUMENT);
    const std::string unterminated(NW_MAX_INPUT_STRING, 'a');
    CHECK_FAILS(nw_scene_load_preset(scene, unterminated.data()), NW_ERROR_INVALID_ARGUMENT);

    CHECK_FAILS(nw_scene_load_json(scene, nullptr, 5), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS(nw_scene_load_json(scene, "{}", 0), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS(nw_scene_load_json(scene, "{}", static_cast<size_t>(NW_MAX_JSON_SIZE) + 1), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS(nw_scene_load_json(nullptr, "{}", 2), NW_ERROR_INVALID_ARGUMENT);
    CHECK(sceneJson(scene) == before);

    // text output protocol
    size_t needed = 0;
    CHECK_FAILS(nw_scene_to_json(scene, nullptr, nullptr, 0, nullptr), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS(nw_scene_to_json(scene, nullptr, nullptr, 4, &needed), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS(nw_scene_to_json(nullptr, nullptr, nullptr, 0, &needed), NW_ERROR_INVALID_ARGUMENT);
    REQUIRE_OK(nw_scene_to_json(scene, nullptr, nullptr, 0, &needed));
    CHECK(needed == before.size() + 1);
    std::vector<char> small(needed - 1, 'x');
    size_t reported = 0;
    CHECK_FAILS(nw_scene_to_json(scene, nullptr, small.data(), small.size(), &reported), NW_ERROR_BUFFER_TOO_SMALL);
    CHECK(reported == needed);
    CHECK(std::all_of(small.begin(), small.end(), [](char c) { return c == 'x'; }));
}

TEST_CASE("scene: a rejected document keeps the scene and fills the diagnostics", "[capi][scene]")
{
    SceneHandle scene("studio");
    REQUIRE_OK(nw_scene_build(scene, nullptr));
    const std::string before = sceneJson(scene);
    const int32_t buildDiagnostics = diagnosticCount(scene);
    (void)buildDiagnostics;

    const std::string broken = "{ \"format\": \"nowave-scene\", \"version\": 1, \"name\": \"x\" }";
    CHECK_FAILS(nw_scene_load_json(scene, broken.data(), broken.size()), NW_ERROR_INVALID_ARGUMENT);
    CHECK(lastError().find("room") != std::string::npos); // names the first error (code, pointer, text)
    REQUIRE(diagnosticCount(scene) >= 1);
    const nw_diagnostic first = diagnosticOf(scene, 0);
    CHECK(first.severity == NW_DIAGNOSTIC_ERROR);
    CHECK(std::string(first.code) == "missing_field");
    CHECK(std::string(first.pointer) == "/room");
    CHECK(std::string(first.message).find("room") != std::string::npos);
    CHECK(sceneJson(scene) == before);
    // the build of the unchanged document is still current
    CHECK(furnitureCount(scene) >= 0);

    // not JSON at all
    const std::string garbage = "not json";
    CHECK_FAILS(nw_scene_load_json(scene, garbage.data(), garbage.size()), NW_ERROR_INVALID_ARGUMENT);
    CHECK(diagnosticCount(scene) >= 1);
    CHECK(sceneJson(scene) == before);
}

TEST_CASE("scene: warnings of the parser are retrievable and do not fail the load", "[capi][scene]")
{
    SceneHandle source("studio");
    std::string json = sceneJson(source);
    const std::size_t brace = json.find('{');
    json.insert(brace + 1, "\n  \"bogus_key\": 1,");
    SceneHandle scene;
    REQUIRE_OK(nw_scene_load_json(scene, json.data(), json.size()));
    REQUIRE(diagnosticCount(scene) == 1);
    const nw_diagnostic warning = diagnosticOf(scene, 0);
    CHECK(warning.severity == NW_DIAGNOSTIC_WARNING);
    CHECK(std::string(warning.code) == "unknown_key");
    CHECK(std::string(warning.pointer) == "/bogus_key");
    CHECK_FALSE(std::string(warning.message).empty());
    // a later successful load without warnings replaces the list
    SceneHandle clean("studio");
    REQUIRE_OK(nw_scene_load_json(scene, sceneJson(clean).data(), sceneJson(clean).size()));
    CHECK(diagnosticCount(scene) == 0);
}

TEST_CASE("scene: info", "[capi][scene]")
{
    SceneHandle scene;
    REQUIRE_OK(nw_scene_set_info(scene, "Meine Halle \xC3\xA4", "text"));
    nw_scene_info info {};
    info.struct_size = sizeof(info);
    REQUIRE_OK(nw_scene_get_info(scene, &info));
    CHECK(std::string(info.name) == "Meine Halle \xC3\xA4");
    CHECK(std::string(info.description) == "text");
    CHECK(parse(sceneJson(scene)).name == "Meine Halle \xC3\xA4");
    REQUIRE_OK(nw_scene_set_info(scene, "n", nullptr));
    REQUIRE_OK(nw_scene_get_info(scene, &info));
    CHECK(std::string(info.description).empty());

    const std::string before = sceneJson(scene);
    CHECK_FAILS(nw_scene_set_info(scene, "", "d"), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS(nw_scene_set_info(scene, nullptr, "d"), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS(nw_scene_set_info(scene, "\xC3", "d"), NW_ERROR_INVALID_ARGUMENT); // cut UTF-8 sequence
    CHECK_FAILS(nw_scene_set_info(scene, "n", "\xFF"), NW_ERROR_INVALID_ARGUMENT);
    const std::string longName(NW_SCENE_NAME_SIZE, 'a'); // 128 bytes + NUL: no NUL within the array
    CHECK_FAILS(nw_scene_set_info(scene, longName.c_str(), nullptr), NW_ERROR_INVALID_ARGUMENT);
    const std::string longText(NW_SCENE_DESCRIPTION_SIZE, 'a');
    CHECK_FAILS(nw_scene_set_info(scene, "n", longText.c_str()), NW_ERROR_INVALID_ARGUMENT);
    CHECK(sceneJson(scene) == before);
    nw_scene_info bad {};
    CHECK_FAILS(nw_scene_get_info(scene, &bad), NW_ERROR_INVALID_ARGUMENT); // struct_size 0
    CHECK_FAILS(nw_scene_get_info(scene, nullptr), NW_ERROR_INVALID_ARGUMENT);
}

// ----------------------------------------------------------------------------------------- room
TEST_CASE("scene: room parameters with every limit", "[capi][scene]")
{
    SceneHandle scene;
    nw_room_params room {};
    REQUIRE_OK(nw_room_params_init(&room));
    CHECK(room.width == 6.0f);
    CHECK(room.walls == 4);
    room.width = 12.5f;
    room.length = 9.0f;
    room.height = 4.25f;
    room.walls = 7;
    room.rotation_degrees = -45.0f;
    room.patch_size_m = 1.0f;
    room.seed = 4242u;
    REQUIRE_OK(nw_scene_set_room(scene, &room));
    nw_room_params read {};
    read.struct_size = sizeof(read);
    REQUIRE_OK(nw_scene_get_room(scene, &read));
    CHECK(std::memcmp(&room, &read, sizeof(room)) == 0);
    const SceneDocument document = parse(sceneJson(scene));
    CHECK(document.room.width == 12.5f);
    CHECK(document.room.floorPlan.walls == 7);
    CHECK(document.room.floorPlan.rotationDegrees == -45.0f);
    CHECK(document.room.seed == 4242u);
    REQUIRE_OK(nw_scene_build(scene, nullptr));

    const std::string before = sceneJson(scene);
    const auto rejects = [&](const char* what, auto&& mutate)
    {
        nw_room_params bad = room;
        mutate(bad);
        INFO(what);
        CHECK_FAILS(nw_scene_set_room(scene, &bad), NW_ERROR_INVALID_ARGUMENT);
        CHECK(sceneJson(scene) == before);
    };
    rejects("struct_size", [](nw_room_params& p) { p.struct_size = 1; });
    rejects("width low", [](nw_room_params& p) { p.width = 0.99f; });
    rejects("width high", [](nw_room_params& p) { p.width = 100.01f; });
    rejects("width nan", [](nw_room_params& p) { p.width = kNaN; });
    rejects("length low", [](nw_room_params& p) { p.length = 0.0f; });
    rejects("length high", [](nw_room_params& p) { p.length = 101.0f; });
    rejects("height low", [](nw_room_params& p) { p.height = 1.79f; });
    rejects("height high", [](nw_room_params& p) { p.height = 40.1f; });
    rejects("walls low", [](nw_room_params& p) { p.walls = 2; });
    rejects("walls high", [](nw_room_params& p) { p.walls = 33; });
    rejects("rotation low", [](nw_room_params& p) { p.rotation_degrees = -360.5f; });
    rejects("rotation high", [](nw_room_params& p) { p.rotation_degrees = 361.0f; });
    rejects("rotation inf", [](nw_room_params& p) { p.rotation_degrees = std::numeric_limits<float>::infinity(); });
    rejects("patch low", [](nw_room_params& p) { p.patch_size_m = 0.24f; });
    rejects("patch high", [](nw_room_params& p) { p.patch_size_m = 4.5f; });
    // the limits themselves are valid
    nw_room_params edge = room;
    edge.width = 1.0f;
    edge.length = 100.0f;
    edge.height = 1.8f;
    edge.walls = 32;
    edge.rotation_degrees = 360.0f;
    edge.patch_size_m = 4.0f;
    CHECK_CODE(nw_scene_set_room(scene, &edge), NW_OK);
    CHECK_FAILS(nw_scene_set_room(nullptr, &room), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS(nw_scene_set_room(scene, nullptr), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS(nw_room_params_init(nullptr), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS(nw_scene_get_room(scene, nullptr), NW_ERROR_INVALID_ARGUMENT);
    nw_room_params unsized {};
    CHECK_FAILS(nw_scene_get_room(scene, &unsized), NW_ERROR_INVALID_ARGUMENT);
}

TEST_CASE("scene: a mix that was set loads again, a loaded mix can be set again (R3-H2)", "[capi][scene]")
{
    // The setter and the parser sum the shares as written (four decimals, 0.001 tolerance).
    // Equal splits 100 / n used to fail in load_json with percent_sum for n = 6 and 15.
    for (int n = 1; n <= NW_MAX_SURFACE_SHARES; ++n)
    {
        INFO("equal split into " << n);
        SceneHandle scene;
        const std::vector<nw_surface_share> shares(static_cast<std::size_t>(n),
                                                   share("plaster", static_cast<float>(100.0 / n)));
        REQUIRE_OK(nw_scene_set_surface_mix(scene, NW_SURFACE_WALL, shares.data(), n));
        REQUIRE_OK(nw_scene_build(scene, nullptr));
        const std::string json = sceneJson(scene);
        SceneHandle copy;
        REQUIRE_OK(nw_scene_load_json(copy, json.data(), json.size()));
        CHECK(sceneJson(copy) == json);
    }

    // Random mixes: whatever the setter accepts loads again, byte for byte.
    std::mt19937 random(20261129u);
    std::uniform_real_distribution<double> unit(0.0, 1.0);
    SceneHandle scene;
    int accepted = 0;
    for (int round = 0; round < 400; ++round)
    {
        const int count = 1 + static_cast<int>(random() % NW_MAX_SURFACE_SHARES);
        std::vector<double> weights(static_cast<std::size_t>(count));
        double weightSum = 0.0;
        for (double& weight : weights)
        {
            weight = unit(random) + 1e-6;
            weightSum += weight;
        }
        const double total = round % 2 == 0 ? 100.0 : 100.0 * unit(random);
        std::vector<nw_surface_share> shares;
        for (const double weight : weights)
            shares.push_back(share("plaster", static_cast<float>(total * weight / weightSum)));
        if (nw_scene_set_surface_mix(scene, NW_SURFACE_FLOOR, shares.data(), count) != NW_OK)
            continue;
        ++accepted;
        const std::string json = sceneJson(scene);
        SceneHandle copy;
        REQUIRE_OK(nw_scene_load_json(copy, json.data(), json.size()));
        CHECK(sceneJson(copy) == json);
    }
    CHECK(accepted >= 390);

    // A loaded mix of 7 x 14.2858 (100.0006 as written) is read back and set again, and it builds.
    SceneDocument document = parse(sceneJson(scene));
    document.room.walls.clear();
    for (int i = 0; i < 7; ++i)
    {
        MaterialShare item;
        item.materialId = "plaster";
        item.percent = 14.2858f;
        document.room.walls.push_back(item);
    }
    const std::string sevenJson = writeSceneJson(document);
    SceneHandle loaded;
    REQUIRE_OK(nw_scene_load_json(loaded, sevenJson.data(), sevenJson.size()));
    std::vector<nw_surface_share> read(7);
    for (auto& item : read)
        item.struct_size = sizeof(item);
    int32_t count = -1;
    REQUIRE_OK(nw_scene_get_surface_mix(loaded, NW_SURFACE_WALL, read.data(), 7, &count));
    REQUIRE(count == 7);
    REQUIRE_OK(nw_scene_set_surface_mix(loaded, NW_SURFACE_WALL, read.data(), count));
    REQUIRE_OK(nw_scene_build(loaded, nullptr));

    // The limit itself stays: 50 + 50.0009 is accepted, 50 + 50.0011 and 16 x 6.2501 are not.
    nw_surface_share pair[2] = { share("plaster", 50.0f), share("plaster", 50.0009f) };
    CHECK_CODE(nw_scene_set_surface_mix(loaded, NW_SURFACE_FLOOR, pair, 2), NW_OK);
    pair[1].percent = 50.0011f;
    CHECK_FAILS(nw_scene_set_surface_mix(loaded, NW_SURFACE_FLOOR, pair, 2), NW_ERROR_INVALID_ARGUMENT);
    const std::vector<nw_surface_share> sixteen(16, share("plaster", 6.2501f));
    CHECK_FAILS(nw_scene_set_surface_mix(loaded, NW_SURFACE_FLOOR, sixteen.data(), 16), NW_ERROR_INVALID_ARGUMENT);
}

TEST_CASE("scene: surface mix, 16 shares are the limit", "[capi][scene]")
{
    SceneHandle scene;
    // 16 shares of 5 percent: valid; 17: error
    std::vector<nw_surface_share> shares;
    for (int i = 0; i < 16; ++i)
        shares.push_back(share(i % 2 == 0 ? "plaster" : "concrete_rough", 5.0f));
    REQUIRE_OK(nw_scene_set_surface_mix(scene, NW_SURFACE_WALL, shares.data(), 16));
    std::vector<nw_surface_share> extended = shares;
    extended.push_back(share("plaster", 1.0f));
    const std::string before = sceneJson(scene);
    CHECK_FAILS(nw_scene_set_surface_mix(scene, NW_SURFACE_WALL, extended.data(), 17), NW_ERROR_INVALID_ARGUMENT);
    CHECK(sceneJson(scene) == before);

    // read back
    int32_t count = -1;
    REQUIRE_OK(nw_scene_get_surface_mix(scene, NW_SURFACE_WALL, nullptr, 0, &count));
    CHECK(count == 16);
    std::vector<nw_surface_share> read(16);
    for (auto& item : read)
        item.struct_size = sizeof(item);
    REQUIRE_OK(nw_scene_get_surface_mix(scene, NW_SURFACE_WALL, read.data(), 16, &count));
    CHECK(count == 16);
    for (int i = 0; i < 16; ++i)
    {
        CHECK(std::string(read[static_cast<std::size_t>(i)].material_id) == (i % 2 == 0 ? "plaster" : "concrete_rough"));
        CHECK(read[static_cast<std::size_t>(i)].percent == 5.0f);
        CHECK(read[static_cast<std::size_t>(i)].fill == 0);
    }
    std::vector<nw_surface_share> few(15);
    for (auto& item : few)
        item.struct_size = sizeof(item);
    count = -1;
    CHECK_FAILS(nw_scene_get_surface_mix(scene, NW_SURFACE_WALL, few.data(), 15, &count), NW_ERROR_BUFFER_TOO_SMALL);
    CHECK(count == 16);
    // the document contains them in the JSON
    CHECK(parse(sceneJson(scene)).room.walls.size() == 16);

    // sums, fill, ids, flags, surface
    const nw_surface_share fillShare = share("plaster", 0.0f, true);
    nw_surface_share two[2] = { share("plaster", 60.0f), share("concrete_rough", 41.0f) };
    CHECK_FAILS(nw_scene_set_surface_mix(scene, NW_SURFACE_FLOOR, two, 2), NW_ERROR_INVALID_ARGUMENT); // 101 %
    two[1].percent = 40.0f;
    CHECK_CODE(nw_scene_set_surface_mix(scene, NW_SURFACE_FLOOR, two, 2), NW_OK); // exactly 100 %
    nw_surface_share fills[2] = { fillShare, fillShare };
    CHECK_FAILS(nw_scene_set_surface_mix(scene, NW_SURFACE_FLOOR, fills, 2), NW_ERROR_INVALID_ARGUMENT);
    nw_surface_share bad = share("plaster", 10.0f);
    bad.struct_size = 3;
    CHECK_FAILS(nw_scene_set_surface_mix(scene, NW_SURFACE_FLOOR, &bad, 1), NW_ERROR_INVALID_ARGUMENT);
    bad = share("plaster", kNaN);
    CHECK_FAILS(nw_scene_set_surface_mix(scene, NW_SURFACE_FLOOR, &bad, 1), NW_ERROR_INVALID_ARGUMENT);
    bad = share("plaster", 100.5f);
    CHECK_FAILS(nw_scene_set_surface_mix(scene, NW_SURFACE_FLOOR, &bad, 1), NW_ERROR_INVALID_ARGUMENT);
    bad = share("plaster", -1.0f);
    CHECK_FAILS(nw_scene_set_surface_mix(scene, NW_SURFACE_FLOOR, &bad, 1), NW_ERROR_INVALID_ARGUMENT);
    bad = share("Not Valid", 10.0f);
    CHECK_FAILS(nw_scene_set_surface_mix(scene, NW_SURFACE_FLOOR, &bad, 1), NW_ERROR_INVALID_ARGUMENT);
    bad = share("plaster", 10.0f);
    bad.fill = 2;
    CHECK_FAILS(nw_scene_set_surface_mix(scene, NW_SURFACE_FLOOR, &bad, 1), NW_ERROR_INVALID_ARGUMENT);
    bad = share("plaster", 10.0f);
    std::memset(bad.material_id, 'a', sizeof(bad.material_id)); // no NUL
    CHECK_FAILS(nw_scene_set_surface_mix(scene, NW_SURFACE_FLOOR, &bad, 1), NW_ERROR_INVALID_ARGUMENT);
    bad = share("plaster", 10.0f);
    CHECK_FAILS(nw_scene_set_surface_mix(scene, NW_SURFACE_FURNITURE, &bad, 1), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS(nw_scene_set_surface_mix(scene, 0, &bad, 1), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS(nw_scene_set_surface_mix(scene, NW_SURFACE_WALL, nullptr, 1), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS(nw_scene_set_surface_mix(scene, NW_SURFACE_WALL, &bad, -1), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS(nw_scene_set_surface_mix(nullptr, NW_SURFACE_WALL, &bad, 1), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS(nw_surface_share_init(nullptr), NW_ERROR_INVALID_ARGUMENT);
    // fill: the percent of a fill share is not stored
    nw_surface_share filled = share("plaster", 33.0f, true);
    REQUIRE_OK(nw_scene_set_surface_mix(scene, NW_SURFACE_CEILING, &filled, 1));
    nw_surface_share readFill {};
    readFill.struct_size = sizeof(readFill);
    REQUIRE_OK(nw_scene_get_surface_mix(scene, NW_SURFACE_CEILING, &readFill, 1, &count));
    CHECK(readFill.fill == 1);
    CHECK(readFill.percent == 0.0f);
    // get arguments
    CHECK_FAILS(nw_scene_get_surface_mix(scene, 3, &readFill, 1, &count), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS(nw_scene_get_surface_mix(scene, NW_SURFACE_WALL, &readFill, 1, nullptr), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS(nw_scene_get_surface_mix(scene, NW_SURFACE_WALL, nullptr, 1, &count), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS(nw_scene_get_surface_mix(scene, NW_SURFACE_WALL, &readFill, -1, &count), NW_ERROR_INVALID_ARGUMENT);
}

// ------------------------------------------------------------------------------------ furnishing
TEST_CASE("scene: furnishing, keep-clear zones and the key lists", "[capi][scene]")
{
    // key lists equal the core
    int32_t count = 0;
    REQUIRE_OK(nw_furniture_style_count(&count));
    REQUIRE(static_cast<std::size_t>(count) == furnitureStyleKeys().size());
    for (int32_t i = 0; i < count; ++i)
    {
        const char* key = nullptr;
        REQUIRE_OK(nw_furniture_style_key(i, &key));
        CHECK(std::string(key) == furnitureStyleKeys()[static_cast<std::size_t>(i)]);
    }
    REQUIRE_OK(nw_furniture_item_count(&count));
    REQUIRE(static_cast<std::size_t>(count) == furnitureItemKeys().size());
    REQUIRE(count > 0);
    for (int32_t i = 0; i < count; ++i)
    {
        const char* key = nullptr;
        REQUIRE_OK(nw_furniture_item_key(i, &key));
        CHECK(std::string(key) == furnitureItemKeys()[static_cast<std::size_t>(i)]);
    }
    const char* key = nullptr;
    CHECK_FAILS(nw_furniture_style_key(-1, &key), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS(nw_furniture_style_key(1000, &key), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS(nw_furniture_style_key(0, nullptr), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS(nw_furniture_item_key(1000, &key), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS(nw_furniture_item_key(0, nullptr), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS(nw_furniture_style_count(nullptr), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS(nw_furniture_item_count(nullptr), NW_ERROR_INVALID_ARGUMENT);

    SceneHandle scene;
    nw_furnishing_params params {};
    REQUIRE_OK(nw_furnishing_params_init(&params));
    CHECK(params.enabled == 1);
    CHECK(std::string(params.style) == "none");
    CHECK(params.density == 0.5f);
    nw_keep_clear_zone zones[2] = {};
    REQUIRE_OK(nw_keep_clear_zone_init(&zones[0]));
    REQUIRE_OK(nw_keep_clear_zone_init(&zones[1]));
    zones[0].center[0] = 1.0f;
    zones[0].center[1] = -0.5f;
    zones[0].half_size[0] = 0.75f;
    zones[0].half_size[1] = 0.25f;
    zones[1].shape = NW_KEEP_CLEAR_CIRCLE;
    zones[1].radius = 1.5f;
    std::snprintf(params.style, sizeof(params.style), "%s", "living");
    params.density = 0.75f;
    params.seed = 99;
    params.keep_clear = zones;
    params.keep_clear_count = 2;
    REQUIRE_OK(nw_scene_set_furnishing(scene, &params));

    nw_furnishing_params read {};
    read.struct_size = sizeof(read);
    REQUIRE_OK(nw_scene_get_furnishing(scene, &read));
    CHECK(read.enabled == 1);
    CHECK(std::string(read.style) == "living");
    CHECK(read.density == 0.75f);
    CHECK(read.seed == 99u);
    CHECK(read.keep_clear == nullptr);
    CHECK(read.keep_clear_count == 2);
    nw_keep_clear_zone zone {};
    zone.struct_size = sizeof(zone);
    REQUIRE_OK(nw_scene_get_keep_clear(scene, 1, &zone));
    CHECK(zone.shape == NW_KEEP_CLEAR_CIRCLE);
    CHECK(zone.radius == 1.5f);
    REQUIRE_OK(nw_scene_get_keep_clear(scene, 0, &zone));
    CHECK(zone.center[0] == 1.0f);
    CHECK(zone.half_size[1] == 0.25f);
    const SceneDocument document = parse(sceneJson(scene));
    CHECK(document.furnishing.style == "living");
    CHECK(document.furnishing.keepClear.size() == 2);

    const std::string before = sceneJson(scene);
    const auto rejects = [&](const char* what, auto&& mutate)
    {
        nw_furnishing_params bad = params;
        nw_keep_clear_zone badZones[2] = { zones[0], zones[1] };
        bad.keep_clear = badZones;
        mutate(bad, badZones);
        INFO(what);
        CHECK_FAILS(nw_scene_set_furnishing(scene, &bad), NW_ERROR_INVALID_ARGUMENT);
        CHECK(sceneJson(scene) == before);
    };
    rejects("struct_size", [](nw_furnishing_params& p, nw_keep_clear_zone*) { p.struct_size = 8; });
    rejects("enabled", [](nw_furnishing_params& p, nw_keep_clear_zone*) { p.enabled = 2; });
    rejects("style unknown", [](nw_furnishing_params& p, nw_keep_clear_zone*) { std::snprintf(p.style, sizeof(p.style), "%s", "nonsense"); });
    rejects("style empty", [](nw_furnishing_params& p, nw_keep_clear_zone*) { p.style[0] = '\0'; });
    rejects("style unterminated", [](nw_furnishing_params& p, nw_keep_clear_zone*) { std::memset(p.style, 'a', sizeof(p.style)); });
    rejects("density high", [](nw_furnishing_params& p, nw_keep_clear_zone*) { p.density = 1.01f; });
    rejects("density low", [](nw_furnishing_params& p, nw_keep_clear_zone*) { p.density = -0.01f; });
    rejects("density nan", [](nw_furnishing_params& p, nw_keep_clear_zone*) { p.density = kNaN; });
    rejects("zone count high", [](nw_furnishing_params& p, nw_keep_clear_zone*) { p.keep_clear_count = NW_MAX_KEEP_CLEAR_ZONES + 1; });
    rejects("zone count negative", [](nw_furnishing_params& p, nw_keep_clear_zone*) { p.keep_clear_count = -1; });
    rejects("zones null", [](nw_furnishing_params& p, nw_keep_clear_zone*) { p.keep_clear = nullptr; });
    rejects("zone struct_size", [](nw_furnishing_params&, nw_keep_clear_zone* z) { z[1].struct_size = 4; });
    rejects("zone shape", [](nw_furnishing_params&, nw_keep_clear_zone* z) { z[0].shape = 2; });
    rejects("zone nan", [](nw_furnishing_params&, nw_keep_clear_zone* z) { z[0].center[0] = kNaN; });
    rejects("zone negative half size", [](nw_furnishing_params&, nw_keep_clear_zone* z) { z[0].half_size[0] = -1.0f; });
    rejects("zone negative radius", [](nw_furnishing_params&, nw_keep_clear_zone* z) { z[1].radius = -0.5f; });
    CHECK_FAILS(nw_scene_set_furnishing(scene, nullptr), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS(nw_scene_set_furnishing(nullptr, &params), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS(nw_furnishing_params_init(nullptr), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS(nw_keep_clear_zone_init(nullptr), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS(nw_scene_get_keep_clear(scene, 2, &zone), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS(nw_scene_get_keep_clear(scene, -1, &zone), NW_ERROR_INVALID_ARGUMENT);
    nw_furnishing_params unsized {};
    CHECK_FAILS(nw_scene_get_furnishing(scene, &unsized), NW_ERROR_INVALID_ARGUMENT);
    // 32 zones are fine
    std::vector<nw_keep_clear_zone> many(NW_MAX_KEEP_CLEAR_ZONES, zones[0]);
    params.keep_clear = many.data();
    params.keep_clear_count = NW_MAX_KEEP_CLEAR_ZONES;
    CHECK_CODE(nw_scene_set_furnishing(scene, &params), NW_OK);
}

// ---------------------------------------------------------------------------------------- build
TEST_CASE("scene: build, mesh counts and get_mesh are bit for bit buildScene", "[capi][scene]")
{
    for (const std::string& key : presetKeys())
    {
        INFO(key);
        SceneHandle scene(key.c_str());
        const Result<SceneDocument> document = RoomPresets::sceneDocument(*RoomPresets::fromKey(key));
        REQUIRE(document.ok());
        const Result<BuiltScene> expected = buildScene(*document.value);
        REQUIRE(expected.ok());

        REQUIRE_OK(nw_scene_build(scene, nullptr));
        const FlatBuilt flat = getMesh(scene);
        CHECK(sameMesh(flat, flatten(*expected.value->mesh)));
        REQUIRE(!flat.indices.empty());

        // furniture and shares equal the C++ report
        REQUIRE(static_cast<std::size_t>(furnitureCount(scene)) == expected.value->furniture.size());
        for (std::size_t i = 0; i < expected.value->furniture.size(); ++i)
        {
            const nw_furniture_info info = furnitureAt(scene, static_cast<int32_t>(i));
            const FurnitureInstance& piece = expected.value->furniture[i];
            CHECK(std::string(info.id) == piece.id);
            CHECK(std::string(info.item) == piece.item);
            CHECK(info.position[0] == piece.transform.position.x);
            CHECK(info.position[2] == piece.transform.position.z);
            CHECK(info.first_triangle == piece.firstTriangle);
            CHECK(info.triangle_count == piece.triangleCount);
            CHECK(info.manual == (piece.manual ? 1 : 0));
        }
        int32_t shareCount = -1;
        REQUIRE_OK(nw_scene_share_count(scene, &shareCount));
        REQUIRE(static_cast<std::size_t>(shareCount) == expected.value->shares.size());
        for (int32_t i = 0; i < shareCount; ++i)
        {
            nw_surface_share_report report {};
            report.struct_size = sizeof(report);
            REQUIRE_OK(nw_scene_share_get(scene, i, &report));
            const SurfaceShareReport& share = expected.value->shares[static_cast<std::size_t>(i)];
            CHECK(report.surface == static_cast<int32_t>(share.surface));
            CHECK(std::string(report.material_id) == share.materialId);
            CHECK(report.target_percent == share.targetPercent);
            CHECK(report.achieved_percent == share.achievedPercent);
        }
        // diagnostics = warnings of the C++ build
        REQUIRE(static_cast<std::size_t>(diagnosticCount(scene)) == expected.value->warnings.size());
        for (std::size_t i = 0; i < expected.value->warnings.size(); ++i)
        {
            const nw_diagnostic d = diagnosticOf(scene, static_cast<int32_t>(i));
            CHECK(d.severity == NW_DIAGNOSTIC_WARNING);
            CHECK(std::string(d.code) == expected.value->warnings[i].code);
            CHECK(std::string(d.pointer) == expected.value->warnings[i].path);
        }
    }
}

TEST_CASE("scene: get_mesh buffer protocol", "[capi][scene]")
{
    SceneHandle scene("living_room");
    nw_mesh_counts counts {};
    counts.struct_size = sizeof(counts);
    CHECK_FAILS(nw_scene_mesh_counts(scene, &counts), NW_ERROR_INVALID_STATE); // not built yet
    REQUIRE_OK(nw_scene_build(scene, nullptr));
    REQUIRE_OK(nw_scene_mesh_counts(scene, &counts));
    REQUIRE(counts.num_vertices > 0);
    REQUIRE(counts.num_indices % 3 == 0);
    REQUIRE(counts.num_materials > 0);

    std::vector<float> vertices(counts.num_vertices * 3, 7.0f);
    std::vector<uint32_t> indices(counts.num_indices, 7u);
    std::vector<uint32_t> perTriangle(counts.num_indices / 3, 7u);
    std::vector<nw_material> materials(counts.num_materials);
    nw_mesh_counts needed {};
    needed.struct_size = sizeof(needed);

    // each capacity one too small: BUFFER_TOO_SMALL with the needed sizes, nothing copied
    const auto tooSmall = [&](size_t v, size_t i, size_t m)
    {
        needed.num_vertices = needed.num_indices = needed.num_materials = 0;
        CHECK_FAILS(nw_scene_get_mesh(scene, vertices.data(), v, indices.data(), i, perTriangle.data(), materials.data(), m,
                                      &needed),
                    NW_ERROR_BUFFER_TOO_SMALL);
        CHECK(needed.num_vertices == counts.num_vertices);
        CHECK(needed.num_indices == counts.num_indices);
        CHECK(needed.num_materials == counts.num_materials);
        CHECK(std::all_of(vertices.begin(), vertices.end(), [](float f) { return f == 7.0f; }));
        CHECK(std::all_of(indices.begin(), indices.end(), [](uint32_t f) { return f == 7u; }));
        CHECK(std::all_of(perTriangle.begin(), perTriangle.end(), [](uint32_t f) { return f == 7u; }));
    };
    tooSmall(counts.num_vertices - 1, counts.num_indices, counts.num_materials);
    tooSmall(counts.num_vertices, counts.num_indices - 1, counts.num_materials);
    tooSmall(counts.num_vertices, counts.num_indices, counts.num_materials - 1);
    tooSmall(0, 0, 0);

    // size query with all arrays NULL and capacity 0
    needed.num_vertices = 0;
    CHECK_FAILS(nw_scene_get_mesh(scene, nullptr, 0, nullptr, 0, nullptr, nullptr, 0, &needed), NW_ERROR_BUFFER_TOO_SMALL);
    CHECK(needed.num_vertices == counts.num_vertices);

    // argument errors
    CHECK_FAILS(nw_scene_get_mesh(scene, vertices.data(), counts.num_vertices, indices.data(), counts.num_indices,
                                  perTriangle.data(), materials.data(), counts.num_materials, nullptr),
                NW_ERROR_INVALID_ARGUMENT);
    nw_mesh_counts unsized {};
    CHECK_FAILS(nw_scene_get_mesh(scene, vertices.data(), counts.num_vertices, indices.data(), counts.num_indices,
                                  perTriangle.data(), materials.data(), counts.num_materials, &unsized),
                NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS(nw_scene_get_mesh(scene, nullptr, 5, indices.data(), counts.num_indices, perTriangle.data(),
                                  materials.data(), counts.num_materials, &needed),
                NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS(nw_scene_get_mesh(scene, vertices.data(), counts.num_vertices, indices.data(), counts.num_indices,
                                  nullptr, materials.data(), counts.num_materials, &needed),
                NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS(nw_scene_get_mesh(scene, vertices.data(), counts.num_vertices, nullptr, 5, nullptr, materials.data(),
                                  counts.num_materials, &needed),
                NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS(nw_scene_get_mesh(scene, vertices.data(), counts.num_vertices, indices.data(), counts.num_indices,
                                  perTriangle.data(), nullptr, 3, &needed),
                NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS(nw_scene_get_mesh(nullptr, vertices.data(), counts.num_vertices, indices.data(), counts.num_indices,
                                  perTriangle.data(), materials.data(), counts.num_materials, &needed),
                NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS(nw_scene_mesh_counts(scene, nullptr), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS(nw_scene_mesh_counts(scene, &unsized), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS(nw_scene_mesh_counts(nullptr, &counts), NW_ERROR_INVALID_ARGUMENT);

    // exact buffers work and every index is valid
    REQUIRE_OK(nw_scene_get_mesh(scene, vertices.data(), counts.num_vertices, indices.data(), counts.num_indices,
                                 perTriangle.data(), materials.data(), counts.num_materials, &needed));
    CHECK(std::all_of(indices.begin(), indices.end(), [&](uint32_t i) { return i < counts.num_vertices; }));
    CHECK(std::all_of(perTriangle.begin(), perTriangle.end(), [&](uint32_t m) { return m < counts.num_materials; }));
}

TEST_CASE("scene: a stale build gives INVALID_STATE, a failed build keeps the diagnostics", "[capi][scene]")
{
    SceneHandle scene("living_room");
    int32_t count = 0;
    CHECK_FAILS(nw_scene_furniture_count(scene, &count), NW_ERROR_INVALID_STATE);
    CHECK_FAILS(nw_scene_share_count(scene, &count), NW_ERROR_INVALID_STATE);
    nw_furniture_info info {};
    info.struct_size = sizeof(info);
    CHECK_FAILS(nw_scene_furniture_info(scene, 0, &info), NW_ERROR_INVALID_STATE);
    nw_surface_share_report report {};
    report.struct_size = sizeof(report);
    CHECK_FAILS(nw_scene_share_get(scene, 0, &report), NW_ERROR_INVALID_STATE);
    REQUIRE_OK(nw_scene_build(scene, nullptr));
    REQUIRE_OK(nw_scene_furniture_count(scene, &count));

    // each kind of change makes the build stale
    nw_room_params room {};
    REQUIRE_OK(nw_room_params_init(&room));
    REQUIRE_OK(nw_scene_set_room(scene, &room));
    CHECK_FAILS(nw_scene_furniture_count(scene, &count), NW_ERROR_INVALID_STATE);
    REQUIRE_OK(nw_scene_build(scene, nullptr));
    REQUIRE_OK(nw_scene_set_info(scene, "renamed", nullptr));
    CHECK_FAILS(nw_scene_furniture_count(scene, &count), NW_ERROR_INVALID_STATE);
    REQUIRE_OK(nw_scene_build(scene, nullptr));

    // an unknown material fails the build with the pointer, and the earlier build stays
    nw_surface_share unknown = share("no_such_material", 0.0f, true);
    REQUIRE_OK(nw_scene_set_surface_mix(scene, NW_SURFACE_CEILING, &unknown, 1));
    CHECK_FAILS(nw_scene_build(scene, nullptr), NW_ERROR_INVALID_ARGUMENT);
    CHECK(lastError().find("/room/ceiling/0/material") != std::string::npos);
    REQUIRE(diagnosticCount(scene) >= 1);
    const nw_diagnostic error = diagnosticOf(scene, 0);
    CHECK(error.severity == NW_DIAGNOSTIC_ERROR);
    CHECK(std::string(error.code) == "unknown_material");
    CHECK(std::string(error.pointer) == "/room/ceiling/0/material");
    CHECK_FAILS(nw_scene_furniture_count(scene, &count), NW_ERROR_INVALID_STATE); // stale because of the change

    // a library with the material resolves it
    LibraryHandle library;
    nw_material_definition definition {};
    REQUIRE_OK(nw_material_definition_init(&definition));
    std::snprintf(definition.id, sizeof(definition.id), "%s", "no_such_material");
    std::snprintf(definition.name, sizeof(definition.name), "%s", "Added");
    REQUIRE_OK(nw_material_library_add(library, &definition, 0, nullptr));
    CHECK_CODE(nw_scene_build(scene, library), NW_OK);
    // to_json embeds it from the library
    const std::string json = sceneJson(scene, library);
    CHECK(parse(json).materials.size() == 1);
    CHECK(parse(sceneJson(scene)).materials.empty()); // without the library nothing to embed
    CHECK_FAILS(nw_scene_build(nullptr, nullptr), NW_ERROR_INVALID_ARGUMENT);
}

TEST_CASE("scene: build warnings are retrievable with code, pointer and text", "[capi][scene]")
{
    SceneHandle scene;
    nw_room_params room {};
    REQUIRE_OK(nw_room_params_init(&room));
    room.width = 3.0f;
    room.length = 3.0f;
    REQUIRE_OK(nw_scene_set_room(scene, &room));
    nw_furnishing_params furnishing {};
    REQUIRE_OK(nw_furnishing_params_init(&furnishing));
    std::snprintf(furnishing.style, sizeof(furnishing.style), "%s", "concert");
    furnishing.density = 1.0f;
    REQUIRE_OK(nw_scene_set_furnishing(scene, &furnishing));
    REQUIRE_OK(nw_scene_build(scene, nullptr));

    const Result<BuiltScene> expected = buildScene(parse(sceneJson(scene)));
    REQUIRE(expected.ok());
    REQUIRE_FALSE(expected.value->warnings.empty()); // the scenario must produce warnings
    REQUIRE(static_cast<std::size_t>(diagnosticCount(scene)) == expected.value->warnings.size());
    for (std::size_t i = 0; i < expected.value->warnings.size(); ++i)
    {
        const nw_diagnostic d = diagnosticOf(scene, static_cast<int32_t>(i));
        const Diagnostic& w = expected.value->warnings[i];
        CHECK(d.severity == NW_DIAGNOSTIC_WARNING);
        CHECK(std::string(d.code) == w.code);
        CHECK(std::string(d.pointer) == w.path);
        CHECK(std::string(d.message) == w.message.substr(0, sizeof(d.message) - 1));
    }
    // arguments
    int32_t count = 0;
    nw_diagnostic d {};
    CHECK_FAILS(nw_scene_diagnostic_get(scene, 0, &d), NW_ERROR_INVALID_ARGUMENT); // struct_size 0
    d.struct_size = sizeof(d);
    CHECK_FAILS(nw_scene_diagnostic_get(scene, -1, &d), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS(nw_scene_diagnostic_get(scene, diagnosticCount(scene), &d), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS(nw_scene_diagnostic_get(scene, 0, nullptr), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS(nw_scene_diagnostic_get(nullptr, 0, &d), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS(nw_scene_diagnostic_count(scene, nullptr), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS(nw_scene_diagnostic_count(nullptr, &count), NW_ERROR_INVALID_ARGUMENT);
}

// -------------------------------------------------------------------------------------- furniture
TEST_CASE("scene: move, remove and add furniture show up after the build and in the JSON", "[capi][scene]")
{
    SceneHandle scene("living_room");
    REQUIRE_OK(nw_scene_build(scene, nullptr));
    const int32_t initial = furnitureCount(scene);
    REQUIRE(initial >= 2);
    const nw_furniture_info first = furnitureAt(scene, 0);
    const std::string movedId = first.id;
    const std::string removedId = furnitureAt(scene, 1).id;

    // move
    const float target[3] = { 0.7f, 0.0f, -0.3f };
    REQUIRE_OK(nw_scene_move_furniture(scene, movedId.c_str(), target, 33.0f));
    int32_t count = 0;
    CHECK_FAILS(nw_scene_furniture_count(scene, &count), NW_ERROR_INVALID_STATE); // stale
    {
        const SceneDocument document = parse(sceneJson(scene));
        const auto it = std::find_if(document.overrides.begin(), document.overrides.end(),
                                     [&](const FurnitureOverride& o) { return o.id == movedId; });
        REQUIRE(it != document.overrides.end());
        REQUIRE(it->transform.has_value());
        CHECK(std::abs(it->transform->position.x - 0.7f) < 1e-3f);
        CHECK(std::abs(it->transform->position.z + 0.3f) < 1e-3f);
        CHECK(std::abs(it->transform->yawDegrees - 33.0f) < 1e-3f);
        CHECK_FALSE(it->removed);
    }
    // moving again replaces the earlier override
    const float target2[3] = { -0.4f, 0.0f, 0.2f };
    REQUIRE_OK(nw_scene_move_furniture(scene, movedId.c_str(), target2, 10.0f));
    REQUIRE(parse(sceneJson(scene)).overrides.size() == 1);

    // remove another piece
    REQUIRE_OK(nw_scene_remove_furniture(scene, removedId.c_str()));
    REQUIRE_OK(nw_scene_build(scene, nullptr));
    CHECK(furnitureCount(scene) == initial - 1);
    CHECK_FALSE(findFurniture(scene, removedId).has_value());
    const std::optional<nw_furniture_info> moved = findFurniture(scene, movedId);
    REQUIRE(moved.has_value());
    CHECK(moved->manual == 0); // core: only added pieces are manual (SceneBuilder.h says moved too)
    CHECK(std::abs(moved->position[0] + 0.4f) < 1e-3f);
    CHECK(std::abs(moved->position[2] - 0.2f) < 1e-3f);
    {
        const SceneDocument document = parse(sceneJson(scene));
        REQUIRE(document.overrides.size() == 2);
        const auto it = std::find_if(document.overrides.begin(), document.overrides.end(),
                                     [&](const FurnitureOverride& o) { return o.id == removedId; });
        REQUIRE(it != document.overrides.end());
        CHECK(it->removed);
    }
    // moving a removed piece brings it back
    REQUIRE_OK(nw_scene_move_furniture(scene, removedId.c_str(), target, 0.0f));
    REQUIRE_OK(nw_scene_build(scene, nullptr));
    CHECK(furnitureCount(scene) == initial);
    CHECK(findFurniture(scene, removedId).has_value());

    // add
    const char* item = nullptr;
    REQUIRE_OK(nw_furniture_item_key(0, &item));
    char id[NW_FURNITURE_ID_SIZE] = {};
    const float where[3] = { 0.1f, 0.0f, 0.1f };
    REQUIRE_OK(nw_scene_add_furniture(scene, item, where, 90.0f, id));
    CHECK(std::string(id) == std::string(item) + "-added-1");
    char id2[NW_FURNITURE_ID_SIZE] = {};
    REQUIRE_OK(nw_scene_add_furniture(scene, item, where, 0.0f, id2));
    CHECK(std::string(id2) == std::string(item) + "-added-2");
    CHECK_CODE(nw_scene_add_furniture(scene, item, where, 0.0f, nullptr), NW_OK); // id_out is optional
    REQUIRE(parse(sceneJson(scene)).added.size() == 3);
    REQUIRE_OK(nw_scene_build(scene, nullptr));
    CHECK(furnitureCount(scene) == initial + 3);
    const std::optional<nw_furniture_info> added = findFurniture(scene, id);
    REQUIRE(added.has_value());
    CHECK(added->manual == 1);
    CHECK(std::string(added->item) == item);
    CHECK(std::abs(added->yaw_degrees - 90.0f) < 1e-3f);
    // moving an added piece changes its transform, removing one deletes it
    REQUIRE_OK(nw_scene_move_furniture(scene, id, target, 5.0f));
    CHECK(parse(sceneJson(scene)).added.size() == 3);
    CHECK(parse(sceneJson(scene)).overrides.size() == 2); // no override for an added piece
    REQUIRE_OK(nw_scene_remove_furniture(scene, id2));
    REQUIRE(parse(sceneJson(scene)).added.size() == 2);
    REQUIRE_OK(nw_scene_build(scene, nullptr));
    CHECK_FALSE(findFurniture(scene, id2).has_value());
    CHECK(findFurniture(scene, id).has_value());
}

TEST_CASE("scene: furniture argument rules and limits", "[capi][scene]")
{
    SceneHandle scene("studio");
    const float where[3] = { 0.0f, 0.0f, 0.0f };
    const char* item = nullptr;
    REQUIRE_OK(nw_furniture_item_key(0, &item));
    const std::string before = sceneJson(scene);

    CHECK_FAILS(nw_scene_move_furniture(scene, nullptr, where, 0.0f), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS(nw_scene_move_furniture(scene, "a-1", nullptr, 0.0f), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS(nw_scene_move_furniture(scene, "", where, 0.0f), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS(nw_scene_move_furniture(nullptr, "a-1", where, 0.0f), NW_ERROR_INVALID_ARGUMENT);
    const std::string longId(NW_FURNITURE_ID_SIZE, 'a'); // 64 characters + NUL: id too long
    CHECK_FAILS(nw_scene_move_furniture(scene, longId.c_str(), where, 0.0f), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS(nw_scene_move_furniture(scene, "a\xFF", where, 0.0f), NW_ERROR_INVALID_ARGUMENT);
    const float negativeY[3] = { 0.0f, -0.1f, 0.0f };
    CHECK_FAILS(nw_scene_move_furniture(scene, "a-1", negativeY, 0.0f), NW_ERROR_INVALID_ARGUMENT);
    const float nanPosition[3] = { kNaN, 0.0f, 0.0f };
    CHECK_FAILS(nw_scene_move_furniture(scene, "a-1", nanPosition, 0.0f), NW_ERROR_INVALID_ARGUMENT);
    const float far[3] = { 1000.5f, 0.0f, 0.0f };
    CHECK_FAILS(nw_scene_move_furniture(scene, "a-1", far, 0.0f), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS(nw_scene_move_furniture(scene, "a-1", where, 361.0f), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS(nw_scene_move_furniture(scene, "a-1", where, kNaN), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS(nw_scene_remove_furniture(scene, nullptr), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS(nw_scene_remove_furniture(scene, ""), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS(nw_scene_remove_furniture(nullptr, "a-1"), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS(nw_scene_add_furniture(scene, nullptr, where, 0.0f, nullptr), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS(nw_scene_add_furniture(scene, "not_an_item", where, 0.0f, nullptr), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS(nw_scene_add_furniture(scene, item, nullptr, 0.0f, nullptr), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS(nw_scene_add_furniture(scene, item, negativeY, 0.0f, nullptr), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS(nw_scene_add_furniture(nullptr, item, where, 0.0f, nullptr), NW_ERROR_INVALID_ARGUMENT);
    CHECK(sceneJson(scene) == before);

    // the manual limit: 200 added pieces, then INVALID_STATE
    for (int i = 0; i < 200; ++i)
        REQUIRE_OK(nw_scene_add_furniture(scene, item, where, 0.0f, nullptr));
    CHECK_FAILS(nw_scene_add_furniture(scene, item, where, 0.0f, nullptr), NW_ERROR_INVALID_STATE);
    CHECK(parse(sceneJson(scene)).added.size() == 200);
    // output accessors
    REQUIRE_OK(nw_scene_build(scene, nullptr));
    nw_furniture_info info {};
    CHECK_FAILS(nw_scene_furniture_info(scene, 0, &info), NW_ERROR_INVALID_ARGUMENT); // struct_size 0
    info.struct_size = sizeof(info);
    CHECK_FAILS(nw_scene_furniture_info(scene, -1, &info), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS(nw_scene_furniture_info(scene, furnitureCount(scene), &info), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS(nw_scene_furniture_info(scene, 0, nullptr), NW_ERROR_INVALID_ARGUMENT);
    int32_t count = 0;
    CHECK_FAILS(nw_scene_furniture_count(scene, nullptr), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS(nw_scene_furniture_count(nullptr, &count), NW_ERROR_INVALID_ARGUMENT);
    nw_surface_share_report report {};
    CHECK_FAILS(nw_scene_share_get(scene, 0, &report), NW_ERROR_INVALID_ARGUMENT); // struct_size 0
    report.struct_size = sizeof(report);
    CHECK_FAILS(nw_scene_share_get(scene, 1000, &report), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS(nw_scene_share_get(scene, -1, &report), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS(nw_scene_share_get(scene, 0, nullptr), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS(nw_scene_share_count(scene, nullptr), NW_ERROR_INVALID_ARGUMENT);
}

// ---------------------------------------------------------------------- diagnostics of a material folder
TEST_CASE("material library: rejected files are retrievable through the diagnostic list", "[capi][scene][material]")
{
    TempDir folder;
    // a user material that loads, a built-in id and a broken file that are rejected
    LibraryHandle writer;
    nw_material_definition definition {};
    REQUIRE_OK(nw_material_definition_init(&definition));
    std::snprintf(definition.id, sizeof(definition.id), "%s", "p209_user");
    std::snprintf(definition.name, sizeof(definition.name), "%s", "P209 user");
    REQUIRE_OK(nw_material_library_add(writer, &definition, 0, nullptr));
    size_t needed = 0;
    REQUIRE_OK(nw_material_library_to_json(writer, "p209_user", nullptr, 0, &needed));
    std::string userJson(needed, 'x');
    REQUIRE_OK(nw_material_library_to_json(writer, "p209_user", userJson.data(), userJson.size(), &needed));
    userJson.pop_back();
    writeFile(folder.path / "c_good.json", userJson);
    writeFile(folder.path / "a_builtin.json", writeMaterialJson(*MaterialLibrary::builtIn().find("concrete_rough")));
    writeFile(folder.path / "b_bad.json", "{ nope");
    writeFile(folder.path / "ignored.txt", "x");

    LibraryHandle library;
    int32_t count = -1;
    REQUIRE_OK(nw_material_library_diagnostic_count(library, &count));
    CHECK(count == 0); // a new library has none
    int32_t loaded = -1;
    int32_t rejected = -1;
    const std::string path = utf8(folder.path);
    REQUIRE_OK(nw_material_library_load_directory(library, path.c_str(), &loaded, &rejected));
    CHECK(loaded == 1);
    CHECK(rejected == 2);
    REQUIRE_OK(nw_material_library_diagnostic_count(library, &count));
    REQUIRE(count >= 2);

    bool sawBuiltin = false;
    bool sawBad = false;
    for (int32_t i = 0; i < count; ++i)
    {
        nw_diagnostic d {};
        d.struct_size = sizeof(d);
        REQUIRE_OK(nw_material_library_diagnostic_get(library, i, &d));
        const std::string message = d.message;
        INFO(d.code << " | " << d.pointer << " | " << d.message);
        CHECK_FALSE(std::string(d.code).empty());
        // never the full path of the folder
        CHECK(message.find(path) == std::string::npos);
        // a file can carry warnings besides its errors (here the file name differs from the id)
        if (message.rfind("a_builtin.json: ", 0) == 0 && d.severity == NW_DIAGNOSTIC_ERROR && std::string(d.code) == "builtin_id")
            sawBuiltin = true;
        if (message.rfind("b_bad.json: ", 0) == 0 && d.severity == NW_DIAGNOSTIC_ERROR)
            sawBad = true;
    }
    CHECK(sawBuiltin);
    CHECK(sawBad);

    // the list is replaced by the next load (an empty folder), also by add_json
    TempDir empty;
    const std::string emptyPath = utf8(empty.path);
    REQUIRE_OK(nw_material_library_load_directory(library, emptyPath.c_str(), &loaded, &rejected));
    REQUIRE_OK(nw_material_library_diagnostic_count(library, &count));
    CHECK(count == 0);
    const std::string badJson = "{ \"format\": \"nowave-material\" }";
    CHECK_FAILS(nw_material_library_add_json(library, badJson.data(), badJson.size(), 0, nullptr),
                NW_ERROR_INVALID_ARGUMENT);
    REQUIRE_OK(nw_material_library_diagnostic_count(library, &count));
    CHECK(count >= 1);
    nw_diagnostic d {};
    d.struct_size = sizeof(d);
    REQUIRE_OK(nw_material_library_diagnostic_get(library, 0, &d));
    CHECK(d.severity == NW_DIAGNOSTIC_ERROR);

    // a missing folder is not an error of the call: NW_OK and nothing loaded
    const std::string missing = utf8(folder.path / "missing_folder");
    int32_t kept = -1;
    REQUIRE_OK(nw_material_library_load_directory(library, missing.c_str(), &kept, nullptr)); // missing = nothing loaded
    CHECK(kept == 0);

    // arguments
    CHECK_FAILS(nw_material_library_diagnostic_count(nullptr, &count), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS(nw_material_library_diagnostic_count(library, nullptr), NW_ERROR_INVALID_ARGUMENT);
    nw_diagnostic unsized {};
    CHECK_FAILS(nw_material_library_diagnostic_get(library, 0, &unsized), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS(nw_material_library_diagnostic_get(library, 0, nullptr), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS(nw_material_library_diagnostic_get(nullptr, 0, &d), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS(nw_material_library_diagnostic_get(library, -1, &d), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS(nw_material_library_diagnostic_get(library, 100000, &d), NW_ERROR_INVALID_ARGUMENT);
}

// --------------------------------------------------------------------------------- the engine
TEST_CASE("scene: nw_engine_set_scene needs a current build", "[capi][scene]")
{
    CpuEngine engine;
    SceneHandle scene("studio");
    CHECK_FAILS(nw_engine_set_scene(engine.engine, scene), NW_ERROR_INVALID_STATE);
    REQUIRE_OK(nw_scene_build(scene, nullptr));
    CHECK_CODE(nw_engine_set_scene(engine.engine, scene), NW_OK);
    // a change makes the scene stale again
    nw_room_params room {};
    REQUIRE_OK(nw_room_params_init(&room));
    REQUIRE_OK(nw_scene_set_room(scene, &room));
    CHECK_FAILS(nw_engine_set_scene(engine.engine, scene), NW_ERROR_INVALID_STATE);
    CHECK_FAILS(nw_engine_set_scene(nullptr, scene), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS(nw_engine_set_scene(engine.engine, nullptr), NW_ERROR_INVALID_ARGUMENT);
}

TEST_CASE("scene: get_mesh -> nw_engine_set_mesh and nw_engine_set_scene give the same IR", "[capi][scene]")
{
    SceneHandle scene("studio");
    // change the seed first: the room differs from the preset, the comparison is on the changed scene
    nw_room_params room {};
    room.struct_size = sizeof(room);
    REQUIRE_OK(nw_scene_get_room(scene, &room));
    room.seed += 5;
    REQUIRE_OK(nw_scene_set_room(scene, &room));
    REQUIRE_OK(nw_scene_build(scene, nullptr));
    const FlatBuilt flat = getMesh(scene);

    std::vector<float> viaMesh;
    {
        CpuEngine engine;
        REQUIRE_OK(nw_engine_set_mesh(engine.engine, flat.vertices.data(), flat.vertices.size() / 3,
                                      flat.indices.data(), flat.indices.size(), flat.materialPerTriangle.data(),
                                      flat.materials.data(), flat.materials.size()));
        viaMesh = engine.simulateAndGetIr();
    }
    std::vector<float> viaScene;
    {
        CpuEngine engine;
        REQUIRE_OK(nw_engine_set_scene(engine.engine, scene));
        viaScene = engine.simulateAndGetIr();
    }
    REQUIRE(viaMesh.size() > 1000);
    REQUIRE(viaMesh.size() == viaScene.size());
    CHECK(std::memcmp(viaMesh.data(), viaScene.data(), viaMesh.size() * sizeof(float)) == 0);

    // the seed matters: a different seed gives a different IR (the comparison is not trivial)
    room.seed += 1;
    REQUIRE_OK(nw_scene_set_room(scene, &room));
    REQUIRE_OK(nw_scene_build(scene, nullptr));
    CpuEngine other;
    REQUIRE_OK(nw_engine_set_scene(other.engine, scene));
    const std::vector<float> different = other.simulateAndGetIr();
    CHECK((different.size() != viaScene.size()
           || std::memcmp(different.data(), viaScene.data(), viaScene.size() * sizeof(float)) != 0));
}

// ------------------------------------------------------------------------------------ exceptions
TEST_CASE("scene: every new function turns exceptions into result codes", "[capi][scene]")
{
    SceneHandle scene("living_room");
    REQUIRE_OK(nw_scene_build(scene, nullptr));
    LibraryHandle library;
    CpuEngine engine;

    const std::string json = sceneJson(scene);
    nw_scene* created = nullptr;
    char buffer[8] = {};
    size_t needed = 0;
    nw_scene_info info {};
    info.struct_size = sizeof(info);
    nw_room_params room {};
    REQUIRE_OK(nw_room_params_init(&room));
    nw_surface_share shareValue = share("plaster", 10.0f);
    nw_surface_share readShare {};
    readShare.struct_size = sizeof(readShare);
    nw_furnishing_params furnishing {};
    REQUIRE_OK(nw_furnishing_params_init(&furnishing));
    nw_furnishing_params readFurnishing {};
    readFurnishing.struct_size = sizeof(readFurnishing);
    nw_keep_clear_zone zone {};
    REQUIRE_OK(nw_keep_clear_zone_init(&zone));
    nw_keep_clear_zone readZone {};
    readZone.struct_size = sizeof(readZone);
    int32_t count = 0;
    const char* key = nullptr;
    nw_mesh_counts counts {};
    counts.struct_size = sizeof(counts);
    nw_mesh_counts neededCounts {};
    neededCounts.struct_size = sizeof(neededCounts);
    nw_furniture_info furniture {};
    furniture.struct_size = sizeof(furniture);
    nw_surface_share_report report {};
    report.struct_size = sizeof(report);
    nw_diagnostic diagnostic {};
    diagnostic.struct_size = sizeof(diagnostic);
    nw_surface_share noShares[1] = {};
    const float where[3] = { 0.1f, 0.0f, 0.1f };
    char id[NW_FURNITURE_ID_SIZE] = {};

    // the build must be current for the queries; the mutating calls are listed last
    const std::vector<std::pair<const char*, std::function<nw_result()>>> calls = {
        { "scene_create", [&] { return nw_scene_create(&created); } },
        { "scene_load_json", [&] { return nw_scene_load_json(scene, json.data(), json.size()); } },
        { "scene_load_preset", [&] { return nw_scene_load_preset(scene, "studio"); } },
        { "scene_to_json", [&] { return nw_scene_to_json(scene, library, buffer, sizeof(buffer), &needed); } },
        { "scene_set_info", [&] { return nw_scene_set_info(scene, "x", nullptr); } },
        { "scene_get_info", [&] { return nw_scene_get_info(scene, &info); } },
        { "room_params_init", [&] { return nw_room_params_init(&room); } },
        { "scene_set_room", [&] { return nw_scene_set_room(scene, &room); } },
        { "scene_get_room", [&] { return nw_scene_get_room(scene, &room); } },
        { "surface_share_init", [&] { return nw_surface_share_init(&readShare); } },
        { "scene_set_surface_mix", [&] { return nw_scene_set_surface_mix(scene, NW_SURFACE_FLOOR, &shareValue, 1); } },
        { "scene_get_surface_mix", [&] { return nw_scene_get_surface_mix(scene, NW_SURFACE_FLOOR, noShares, 0, &count); } },
        { "furnishing_params_init", [&] { return nw_furnishing_params_init(&furnishing); } },
        { "keep_clear_zone_init", [&] { return nw_keep_clear_zone_init(&zone); } },
        { "scene_set_furnishing", [&] { return nw_scene_set_furnishing(scene, &furnishing); } },
        { "scene_get_furnishing", [&] { return nw_scene_get_furnishing(scene, &readFurnishing); } },
        { "scene_get_keep_clear", [&] { return nw_scene_get_keep_clear(scene, 0, &readZone); } },
        { "furniture_style_count", [&] { return nw_furniture_style_count(&count); } },
        { "furniture_style_key", [&] { return nw_furniture_style_key(0, &key); } },
        { "furniture_item_count", [&] { return nw_furniture_item_count(&count); } },
        { "furniture_item_key", [&] { return nw_furniture_item_key(0, &key); } },
        { "scene_build", [&] { return nw_scene_build(scene, library); } },
        { "scene_mesh_counts", [&] { return nw_scene_mesh_counts(scene, &counts); } },
        { "scene_get_mesh", [&] { return nw_scene_get_mesh(scene, nullptr, 0, nullptr, 0, nullptr, nullptr, 0, &neededCounts); } },
        { "scene_furniture_count", [&] { return nw_scene_furniture_count(scene, &count); } },
        { "scene_furniture_info", [&] { return nw_scene_furniture_info(scene, 0, &furniture); } },
        { "scene_move_furniture", [&] { return nw_scene_move_furniture(scene, "x-1", where, 0.0f); } },
        { "scene_remove_furniture", [&] { return nw_scene_remove_furniture(scene, "x-1"); } },
        { "scene_add_furniture", [&] { return nw_scene_add_furniture(scene, "armchair", where, 0.0f, id); } },
        { "scene_share_count", [&] { return nw_scene_share_count(scene, &count); } },
        { "scene_share_get", [&] { return nw_scene_share_get(scene, 0, &report); } },
        { "scene_diagnostic_count", [&] { return nw_scene_diagnostic_count(scene, &count); } },
        { "scene_diagnostic_get", [&] { return nw_scene_diagnostic_get(scene, 0, &diagnostic); } },
        { "material_library_diagnostic_count", [&] { return nw_material_library_diagnostic_count(library, &count); } },
        { "material_library_diagnostic_get", [&] { return nw_material_library_diagnostic_get(library, 0, &diagnostic); } },
        { "engine_set_scene", [&] { return nw_engine_set_scene(engine.engine, scene); } },
        { "scene_destroy", [&] { return nw_scene_destroy(scene); } }, // the scene survives the injected throw
    };
    const struct
    {
        int kind;
        nw_result expected;
        const char* text;
    } kinds[] = { { 1, NW_ERROR_INTERNAL, "injected" }, { 2, NW_ERROR_OUT_OF_MEMORY, "memory" },
                  { 3, NW_ERROR_INTERNAL, "unknown" } };
    const std::string before = sceneJson(scene);
    for (const auto& kind : kinds)
    {
        for (const auto& [name, call] : calls)
        {
            capi_testing::setInjectedException(kind.kind);
            const nw_result result = call();
            capi_testing::setInjectedException(0);
            INFO(name << " with injected exception " << kind.kind << " -> " << result << ": " << lastError());
            CHECK(result == kind.expected);
            CHECK(lastError().find(kind.text) != std::string::npos);
        }
    }
    CHECK(created == nullptr);
    // nothing was changed by the injected throws
    CHECK(sceneJson(scene) == before);
    CHECK_CODE(nw_scene_build(scene, nullptr), NW_OK);
}
