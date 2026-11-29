// C API nw_ (phase-1 P10) against the static library NoWave::c: argument validation per rule
// (null pointers, struct_size, counts, indices, NaN/Inf, ranges, sizes), callbacks with the user
// pointer, the simulation thread, destroy from a callback and with a running thread, exceptions at
// the boundary (test hook), allocation-free process(), and the same impulse responses as
// nowave::Engine. Expected values come from the header contract and from the C++ engine.

#include <nowave/nowave.h>

#include <nowave/engine/Engine.h>
#include <nowave/material/MaterialLibrary.h>
#include <nowave/scene/RoomPresets.h>
#include <nowave/sim/EmitterLayout.h>
#include <nowave/version.h>

#include "support/AllocationCounter.h"

#include <catch2/catch_message.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <iterator>
#include <limits>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

// Layout lists of header_c.c (compiled as C11) and header_cpp.cpp (compiled as C++).
extern "C" std::size_t nw_test_layout_c(std::size_t* values, std::size_t capacity);
extern "C" int nw_test_prototypes_c(void);
std::size_t nw_test_layout_cpp(std::size_t* values, std::size_t capacity);

// Test hook of nowave_c.cpp (not exported from the shared library): while set, every nw_ function
// that can fail throws on the calling thread before doing anything else. 0 off, 1 std::runtime_error,
// 2 std::bad_alloc, 3 a non-std exception.
namespace nowave::capi_testing
{
void setInjectedException(int kind) noexcept;
}

using namespace nowave;

namespace
{
using Clock = std::chrono::steady_clock;
constexpr int kTestCpuThreads = 3; // resource rules: a test uses at most one slot of 3 cores
constexpr float kNaN = std::numeric_limits<float>::quiet_NaN();
constexpr float kInf = std::numeric_limits<float>::infinity();

bool waitFor(const std::function<bool()>& done, double seconds)
{
    const auto end = Clock::now() + std::chrono::duration<double>(seconds);
    while (!done())
    {
        if (Clock::now() > end)
            return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return true;
}

std::string lastError()
{
    return nw_last_error_message();
}

nw_engine_config cpuConfig(int sources, int receivers)
{
    nw_engine_config config {};
    REQUIRE(nw_engine_config_init(&config) == NW_OK);
    config.num_sources = sources;
    config.num_receivers = receivers;
    config.device = "cpu";
    config.cpu_threads = kTestCpuThreads;
    return config;
}

/** Owns an engine; destroys it at the end of the scope. */
struct EngineHandle
{
    explicit EngineHandle(const nw_engine_config& config)
    {
        const nw_result result = nw_engine_create(&config, &engine);
        INFO(lastError());
        REQUIRE(result == NW_OK);
        REQUIRE(engine != nullptr);
    }
    ~EngineHandle() { nw_engine_destroy(engine); }
    EngineHandle(const EngineHandle&) = delete;
    EngineHandle& operator=(const EngineHandle&) = delete;

    nw_engine* engine = nullptr;
};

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

struct CEmitters
{
    std::vector<nw_emitter> sources;
    std::vector<nw_emitter> receivers;
};

CEmitters toC(const EmitterLayout& layout)
{
    CEmitters result;
    for (const auto& e : layout.sources)
        result.sources.push_back(toC(e));
    for (const auto& e : layout.receivers)
        result.receivers.push_back(toC(e));
    return result;
}

std::vector<nw_source_slot> toC(const std::vector<SourceSlot>& slots)
{
    std::vector<nw_source_slot> result;
    for (const SourceSlot& slot : slots)
        result.push_back(nw_source_slot { slot.active ? 1 : 0, static_cast<int32_t>(slot.group) });
    return result;
}

/**
 * The 8 slots of the plugin (P3-02): main SpeakerBox (slots 0, 1), sidechain 1 Vocal (slot 2, slot 3
 * inactive), sidechain 2 off (4, 5 inactive), sidechain 3 SpeakerBox (6, 7); Ears receivers.
 */
EmitterLayout slottedLayout()
{
    MultiSourceSetup setup;
    setup.receiverAndMain.outputType = OutputType::SpeakerBox;
    setup.receiverAndMain.inputType = InputType::Ears;
    setup.groups[1] = { true, OutputType::Vocal, EmitterPose { { -2.0f, 1.5f, 1.5f }, 90.0f, 0.0f }, {} };
    setup.groups[2] = { false, OutputType::SpeakerBox, EmitterPose { { -2.0f, 1.5f, -1.5f }, 90.0f, 0.0f }, {} };
    setup.groups[3] = { true, OutputType::SpeakerBox, EmitterPose { { 0.0f, 1.5f, -2.0f }, 45.0f, 0.0f }, {} };
    return makeSlottedEmitterLayout(setup);
}

/** SpeakerBox -> Ears: 2 x 2 paths that all differ (source/receiver swaps become visible). */
EmitterLayout stereoLayout()
{
    EmitterTypeSetup types;
    types.outputType = OutputType::SpeakerBox;
    types.inputType = InputType::Ears;
    return makeEmitterLayout(types);
}

nw_simulation_settings quickSettings()
{
    nw_simulation_settings settings {};
    REQUIRE(nw_simulation_settings_init(&settings) == NW_OK);
    settings.rays = 512;
    settings.bounces = 8;
    return settings;
}

/** Studio preset, the plugin's default 1 x 1 emitters, quick settings. */
void setDefaultScene(nw_engine* engine)
{
    REQUIRE(nw_engine_load_room_preset(engine, "studio") == NW_OK);
    const CEmitters emitters = toC(makeEmitterLayout(EmitterTypeSetup {}));
    REQUIRE(nw_engine_set_emitters(engine, emitters.sources.data(), static_cast<int32_t>(emitters.sources.size()),
                                   emitters.receivers.data(), static_cast<int32_t>(emitters.receivers.size()))
            == NW_OK);
    const nw_simulation_settings settings = quickSettings();
    REQUIRE(nw_engine_set_settings(engine, &settings) == NW_OK);
}

std::vector<float> getIr(const nw_engine* engine, int source, int receiver)
{
    std::size_t length = 0;
    REQUIRE(nw_engine_get_ir(engine, source, receiver, nullptr, 0, &length) == NW_OK);
    std::vector<float> ir(length);
    std::size_t copied = 0;
    REQUIRE(nw_engine_get_ir(engine, source, receiver, ir.data(), ir.size(), &copied) == NW_OK);
    REQUIRE(copied == length);
    return ir;
}

double energy(const std::vector<float>& h)
{
    double sum = 0.0;
    for (const float v : h)
        sum += static_cast<double>(v) * v;
    return sum;
}

nw_engine_status getStatus(const nw_engine* engine)
{
    nw_engine_status status {};
    status.struct_size = sizeof(status);
    REQUIRE(nw_engine_get_status(engine, &status) == NW_OK);
    return status;
}

/** A RoomMesh as the flat arrays of nw_engine_set_mesh(). */
struct FlatMesh
{
    std::vector<float> vertices;
    std::vector<uint32_t> indices;
    std::vector<uint32_t> materialPerTriangle;
    std::vector<nw_material> materials;

    nw_result apply(nw_engine* engine) const
    {
        return nw_engine_set_mesh(engine, vertices.data(), vertices.size() / 3, indices.data(), indices.size(),
                                  materialPerTriangle.data(), materials.data(), materials.size());
    }
};

FlatMesh flatten(const RoomMesh& mesh)
{
    FlatMesh flat;
    for (const auto& v : mesh.vertices)
    {
        flat.vertices.push_back(v.position.x);
        flat.vertices.push_back(v.position.y);
        flat.vertices.push_back(v.position.z);
    }
    for (const auto& t : mesh.triangles)
    {
        flat.indices.push_back(t.i0);
        flat.indices.push_back(t.i1);
        flat.indices.push_back(t.i2);
        flat.materialPerTriangle.push_back(t.materialId);
    }
    for (const auto& m : mesh.materials)
    {
        nw_material material {};
        for (int band = 0; band < NW_BAND_COUNT; ++band)
            material.absorption[band] = m.absorption[static_cast<std::size_t>(band)];
        material.scattering = m.scattering;
        flat.materials.push_back(material);
    }
    return flat;
}

/** A 4 x 3 x 5 m box: 8 vertices, 12 triangles, materials 0 (walls) and 1 (floor). */
FlatMesh shoebox()
{
    FlatMesh box;
    box.vertices = { 0, 0, 0, 4, 0, 0, 4, 0, 5, 0, 0, 5, 0, 3, 0, 4, 3, 0, 4, 3, 5, 0, 3, 5 };
    box.indices = { 0, 2, 1, 0, 3, 2, 4, 5, 6, 4, 6, 7, 0, 1, 5, 0, 5, 4,
                    3, 7, 6, 3, 6, 2, 0, 4, 7, 0, 7, 3, 1, 2, 6, 1, 6, 5 };
    box.materialPerTriangle = { 1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
    box.materials = { nw_material { { 0.1f, 0.1f, 0.1f, 0.1f, 0.1f, 0.1f }, 0.2f },
                      nw_material { { 0.3f, 0.3f, 0.3f, 0.3f, 0.3f, 0.3f }, 0.2f } };
    return box;
}

/** Checks an expected failure: the code, a message, and the engine pointer left alone. */
#define CHECK_FAILS_WITH(call, expected)                                                                    \
    do                                                                                                      \
    {                                                                                                       \
        const nw_result failsWithResult = (call);                                                           \
        INFO(#call << " -> " << failsWithResult << " (" << nw_result_string(failsWithResult) << ")");       \
        CHECK(failsWithResult == (expected));                                                               \
        CHECK_FALSE(lastError().empty());                                                                   \
    } while (false)

/** Records what a callback saw. */
struct CallbackLog
{
    std::mutex mutex;
    nw_engine* engine = nullptr;
    std::atomic<int> statusCalls { 0 };
    std::atomic<int> irCalls { 0 };
    std::atomic<int> logCalls { 0 };
    std::atomic<int> lastStatus { -1 };
    std::atomic<bool> wrongUser { false };
    std::atomic<bool> wrongEngine { false };
    std::atomic<bool> wrongStructSize { false };
    std::atomic<int32_t> irLength { 0 };
    std::atomic<std::size_t> irLengthFromGetIr { 0 };
    double irSampleRate = 0.0;
    std::thread::id statusThread;
    std::vector<std::string> messages;
};

void onStatus(nw_engine* engine, const nw_engine_status* status, void* user)
{
    auto* log = static_cast<CallbackLog*>(user);
    if (log == nullptr)
        return;
    log->wrongEngine = log->wrongEngine || engine != log->engine;
    log->wrongStructSize = log->wrongStructSize || status == nullptr || status->struct_size != sizeof(nw_engine_status);
    if (status != nullptr)
        log->lastStatus = status->status;
    {
        const std::lock_guard<std::mutex> lock(log->mutex);
        log->statusThread = std::this_thread::get_id();
    }
    ++log->statusCalls;
}

void onIrReady(nw_engine* engine, int32_t length, double sampleRate, void* user)
{
    auto* log = static_cast<CallbackLog*>(user);
    if (log == nullptr)
        return;
    log->wrongEngine = log->wrongEngine || engine != log->engine;
    log->irLength = length;
    // The new IR is already readable from inside the callback.
    std::size_t fromGetIr = 0;
    if (nw_engine_get_ir(engine, 0, 0, nullptr, 0, &fromGetIr) == NW_OK)
        log->irLengthFromGetIr = fromGetIr;
    {
        const std::lock_guard<std::mutex> lock(log->mutex);
        log->irSampleRate = sampleRate;
    }
    ++log->irCalls;
}

void onLog(nw_engine* engine, int32_t level, const char* message, void* user)
{
    auto* log = static_cast<CallbackLog*>(user);
    if (log == nullptr)
        return;
    log->wrongEngine = log->wrongEngine || engine != log->engine;
    const std::lock_guard<std::mutex> lock(log->mutex);
    log->messages.push_back(std::to_string(level) + " " + (message != nullptr ? message : "<null>"));
    ++log->logCalls;
}
} // namespace

// ------------------------------------------------------------------------------- header, version
TEST_CASE("nw_version_string() is NOWAVE_VERSION_STRING", "[capi]")
{
    REQUIRE(nw_version_string() != nullptr);
    CHECK(std::string(nw_version_string()) == NOWAVE_VERSION_STRING);
}

TEST_CASE("The header compiles alone as C11 and as C++ with identical struct layouts", "[capi]")
{
    CHECK(nw_test_prototypes_c() == 80); // 26 engine + 16 material (P2-08) + 37 scene, diagnostic and engine_set_scene (P2-09) + set_emitters_slotted (P3-02)
    std::vector<std::size_t> c(256), cpp(256);
    const std::size_t nc = nw_test_layout_c(c.data(), c.size());
    const std::size_t ncpp = nw_test_layout_cpp(cpp.data(), cpp.size());
    REQUIRE(nc == 137); // 38 engine + 36 material (P2-08) + 60 scene entries (P2-09) + 3 nw_source_slot (P3-02)
    REQUIRE(ncpp == nc);
    c.resize(nc);
    cpp.resize(ncpp);
    CHECK(c == cpp);
    if constexpr (sizeof(void*) == 8)
    {
        // Written out by hand from the header (64-bit): no hidden padding in the config.
        CHECK(sizeof(nw_engine_config) == 56);
        CHECK(offsetof(nw_engine_config, sample_rate) == 16);
        CHECK(offsetof(nw_engine_config, device) == 48);
        CHECK(sizeof(nw_emitter) == 28);
        CHECK(sizeof(nw_material) == 28);
        CHECK(sizeof(nw_engine_status) == 24 + NW_DEVICE_ID_SIZE + NW_DEVICE_NAME_SIZE + 16);
        // Material structs (P2-08), written out by hand from the header: no hidden padding.
        CHECK(sizeof(nw_material_definition) == 8 * 4 + 2 * 4 * NW_BAND_COUNT + NW_MATERIAL_ID_SIZE + NW_MATERIAL_NAME_SIZE);
        CHECK(offsetof(nw_material_definition, absorption) == 32);
        CHECK(offsetof(nw_material_definition, scattering) == 56);
        CHECK(offsetof(nw_material_definition, id) == 80);
        CHECK(offsetof(nw_material_definition, name) == 144);
        CHECK(sizeof(nw_image) == 40);
        CHECK(offsetof(nw_image, data) == 24);
        CHECK(offsetof(nw_image, row_stride_bytes) == 32);
        CHECK(sizeof(nw_pbr_input) == 40);
        CHECK(offsetof(nw_pbr_input, height) == 24);
        CHECK(offsetof(nw_pbr_input, normal) == 32);
        CHECK(sizeof(nw_pbr_report) == 24);
        CHECK(offsetof(nw_pbr_report, sigma_height_m) == 8);
        CHECK(offsetof(nw_pbr_report, integrability_residual) == 16);
    }
}

TEST_CASE("Result codes have distinct descriptions", "[capi]")
{
    const nw_result codes[] = { NW_OK, NW_ERROR_INVALID_ARGUMENT, NW_ERROR_INVALID_STATE, NW_ERROR_OUT_OF_MEMORY,
                                NW_ERROR_BUFFER_TOO_SMALL, NW_ERROR_NOT_FOUND, NW_ERROR_NO_DATA,
                                NW_ERROR_SIMULATION_FAILED, NW_ERROR_INTERNAL };
    std::set<std::string> texts;
    for (const nw_result code : codes)
    {
        REQUIRE(nw_result_string(code) != nullptr);
        CHECK_FALSE(std::string(nw_result_string(code)).empty());
        texts.insert(nw_result_string(code));
    }
    CHECK(texts.size() == std::size(codes));
    REQUIRE(nw_result_string(12345) != nullptr);
    CHECK(texts.count(nw_result_string(12345)) == 0);
}

TEST_CASE("Defaults of nw_engine_config_init and nw_simulation_settings_init", "[capi]")
{
    nw_engine_config config;
    std::memset(&config, 0xAB, sizeof(config));
    REQUIRE(nw_engine_config_init(&config) == NW_OK);
    CHECK(config.struct_size == sizeof(nw_engine_config));
    CHECK(config.num_sources == 1);
    CHECK(config.num_receivers == 1);
    CHECK(config.max_block_size == 512);
    CHECK(config.sample_rate == 48000.0);
    CHECK(config.max_ir_seconds == 10.0);
    CHECK(config.memory_budget_bytes == 0);
    CHECK(config.normalization == NW_NORMALIZATION_PER_RECEIVER);
    CHECK(config.cpu_threads == 0);
    CHECK(static_cast<const void*>(config.device) == nullptr);

    nw_simulation_settings settings;
    std::memset(&settings, 0xAB, sizeof(settings));
    REQUIRE(nw_simulation_settings_init(&settings) == NW_OK);
    CHECK(settings.struct_size == sizeof(nw_simulation_settings));
    CHECK(settings.rays == NW_DEFAULT_RAYS);
    CHECK(settings.bounces == NW_DEFAULT_BOUNCES);

    CHECK_FAILS_WITH(nw_engine_config_init(nullptr), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS_WITH(nw_simulation_settings_init(nullptr), NW_ERROR_INVALID_ARGUMENT);
}

// ---------------------------------------------------------------------------------- validation
TEST_CASE("nw_engine_create validates every config field", "[capi]")
{
    const nw_engine_config good = cpuConfig(2, 2);
    const auto rejects = [&](const char* what, auto&& mutate)
    {
        nw_engine_config config = good;
        mutate(config);
        nw_engine* engine = reinterpret_cast<nw_engine*>(static_cast<std::uintptr_t>(0x1));
        const nw_result result = nw_engine_create(&config, &engine);
        INFO(what << " -> " << result);
        CHECK(result == NW_ERROR_INVALID_ARGUMENT);
        CHECK(engine == nullptr);
        CHECK_FALSE(lastError().empty());
        if (result == NW_OK && engine != nullptr && engine != reinterpret_cast<nw_engine*>(static_cast<std::uintptr_t>(0x1)))
            nw_engine_destroy(engine);
    };
    rejects("struct_size 0", [](nw_engine_config& c) { c.struct_size = 0; });
    rejects("struct_size - 1", [](nw_engine_config& c) { c.struct_size = sizeof(nw_engine_config) - 1; });
    rejects("struct_size + 8", [](nw_engine_config& c) { c.struct_size = sizeof(nw_engine_config) + 8; });
    rejects("0 sources", [](nw_engine_config& c) { c.num_sources = 0; });
    rejects("9 sources", [](nw_engine_config& c) { c.num_sources = NW_MAX_SOURCES + 1; });
    rejects("0 receivers", [](nw_engine_config& c) { c.num_receivers = 0; });
    rejects("9 receivers", [](nw_engine_config& c) { c.num_receivers = NW_MAX_RECEIVERS + 1; });
    rejects("rate NaN", [](nw_engine_config& c) { c.sample_rate = std::nan(""); });
    rejects("rate +Inf", [](nw_engine_config& c) { c.sample_rate = std::numeric_limits<double>::infinity(); });
    rejects("rate too low", [](nw_engine_config& c) { c.sample_rate = 44099.0; });
    rejects("rate too high", [](nw_engine_config& c) { c.sample_rate = 192001.0; });
    rejects("block 0", [](nw_engine_config& c) { c.max_block_size = 0; });
    rejects("block 8193", [](nw_engine_config& c) { c.max_block_size = NW_MAX_BLOCK_SIZE + 1; });
    rejects("ir 0 s", [](nw_engine_config& c) { c.max_ir_seconds = 0.0; });
    rejects("ir NaN", [](nw_engine_config& c) { c.max_ir_seconds = std::nan(""); });
    rejects("ir 10.5 s", [](nw_engine_config& c) { c.max_ir_seconds = 10.5; });
    rejects("budget 1 byte", [](nw_engine_config& c) { c.memory_budget_bytes = 1; });
    rejects("normalization 2", [](nw_engine_config& c) { c.normalization = 2; });
    rejects("normalization -1", [](nw_engine_config& c) { c.normalization = -1; });
    rejects("threads -1", [](nw_engine_config& c) { c.cpu_threads = -1; });
    rejects("threads 65", [](nw_engine_config& c) { c.cpu_threads = NW_MAX_CPU_THREADS + 1; });
    rejects("device bogus", [](nw_engine_config& c) { c.device = "bogus"; });
    rejects("device gpu:short", [](nw_engine_config& c) { c.device = "gpu:1234"; });
    static const std::string unterminated(NW_MAX_INPUT_STRING + 16, 'a');
    rejects("device too long", [](nw_engine_config& c) { c.device = unterminated.c_str(); });

    CHECK_FAILS_WITH(nw_engine_create(nullptr, nullptr), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS_WITH(nw_engine_create(&good, nullptr), NW_ERROR_INVALID_ARGUMENT);
    nw_engine* engine = reinterpret_cast<nw_engine*>(static_cast<std::uintptr_t>(0x1));
    CHECK_FAILS_WITH(nw_engine_create(nullptr, &engine), NW_ERROR_INVALID_ARGUMENT);
    CHECK(engine == nullptr);

    // The good config and the accepted edge values work.
    for (const char* device : { "cpu", "auto", "", static_cast<const char*>(nullptr) })
    {
        nw_engine_config config = good;
        config.device = device;
        config.sample_rate = NW_MAX_SAMPLE_RATE;
        config.max_block_size = NW_MAX_BLOCK_SIZE;
        config.memory_budget_bytes = NW_MIN_MEMORY_BUDGET;
        config.normalization = NW_NORMALIZATION_NONE;
        nw_engine* created = nullptr;
        INFO(lastError());
        REQUIRE(nw_engine_create(&config, &created) == NW_OK);
        CHECK(created != nullptr);
        CHECK(nw_engine_destroy(created) == NW_OK);
    }
    CHECK(nw_engine_destroy(nullptr) == NW_OK);
}

TEST_CASE("nw_engine_set_mesh validates pointers, counts, indices, values and sizes", "[capi]")
{
    EngineHandle handle(cpuConfig(1, 1));
    nw_engine* e = handle.engine;
    const FlatMesh box = shoebox();
    const float* v = box.vertices.data();
    const std::size_t nv = box.vertices.size() / 3;
    const uint32_t* idx = box.indices.data();
    const std::size_t ni = box.indices.size();
    const uint32_t* mat = box.materialPerTriangle.data();
    const nw_material* mats = box.materials.data();
    const std::size_t nm = box.materials.size();

    CHECK_FAILS_WITH(nw_engine_set_mesh(nullptr, v, nv, idx, ni, mat, mats, nm), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS_WITH(nw_engine_set_mesh(e, nullptr, nv, idx, ni, mat, mats, nm), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS_WITH(nw_engine_set_mesh(e, v, 0, idx, ni, mat, mats, nm), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS_WITH(nw_engine_set_mesh(e, v, nv, nullptr, ni, mat, mats, nm), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS_WITH(nw_engine_set_mesh(e, v, nv, idx, 0, mat, mats, nm), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS_WITH(nw_engine_set_mesh(e, v, nv, idx, ni - 1, mat, mats, nm), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS_WITH(nw_engine_set_mesh(e, v, nv, idx, ni, mat, nullptr, nm), NW_ERROR_INVALID_ARGUMENT);
    // Sizes: rejected before anything is read (the buffers are far smaller than the counts).
    CHECK_FAILS_WITH(nw_engine_set_mesh(e, v, std::size_t(NW_MAX_VERTICES) + 1, idx, ni, mat, mats, nm),
                     NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS_WITH(nw_engine_set_mesh(e, v, nv, idx, 3 * (std::size_t(NW_MAX_TRIANGLES) + 1), mat, mats, nm),
                     NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS_WITH(nw_engine_set_mesh(e, v, nv, idx, SIZE_MAX, mat, mats, nm), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS_WITH(nw_engine_set_mesh(e, v, SIZE_MAX, idx, ni, mat, mats, nm), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS_WITH(nw_engine_set_mesh(e, v, nv, idx, ni, mat, mats, std::size_t(NW_MAX_MATERIALS) + 1),
                     NW_ERROR_INVALID_ARGUMENT);

    const auto withVertex = [&](std::size_t component, float value)
    {
        FlatMesh bad = box;
        bad.vertices[component] = value;
        return bad.apply(e);
    };
    CHECK_FAILS_WITH(withVertex(4, kNaN), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS_WITH(withVertex(5, kInf), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS_WITH(withVertex(6, -kInf), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS_WITH(withVertex(7, 2.0f * NW_MAX_COORDINATE), NW_ERROR_INVALID_ARGUMENT);

    const auto withIndex = [&](std::size_t i, uint32_t value)
    {
        FlatMesh bad = box;
        bad.indices[i] = value;
        return bad.apply(e);
    };
    CHECK_FAILS_WITH(withIndex(5, static_cast<uint32_t>(nv)), NW_ERROR_INVALID_ARGUMENT); // == nv
    CHECK_FAILS_WITH(withIndex(35, 0xFFFFFFFFu), NW_ERROR_INVALID_ARGUMENT);

    const auto withMaterialIndex = [&](std::size_t triangle, uint32_t value)
    {
        FlatMesh bad = box;
        bad.materialPerTriangle[triangle] = value;
        return bad.apply(e);
    };
    CHECK_FAILS_WITH(withMaterialIndex(11, static_cast<uint32_t>(nm)), NW_ERROR_INVALID_ARGUMENT); // == nm
    // Material indices without materials.
    CHECK_FAILS_WITH(nw_engine_set_mesh(e, v, nv, idx, ni, mat, nullptr, 0), NW_ERROR_INVALID_ARGUMENT);

    const auto withMaterial = [&](auto&& mutate)
    {
        FlatMesh bad = box;
        mutate(bad.materials[1]);
        return bad.apply(e);
    };
    CHECK_FAILS_WITH(withMaterial([](nw_material& m) { m.absorption[3] = kNaN; }), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS_WITH(withMaterial([](nw_material& m) { m.absorption[5] = 1.01f; }), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS_WITH(withMaterial([](nw_material& m) { m.absorption[0] = -0.01f; }), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS_WITH(withMaterial([](nw_material& m) { m.scattering = kInf; }), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS_WITH(withMaterial([](nw_material& m) { m.scattering = 1.5f; }), NW_ERROR_INVALID_ARGUMENT);

    // Nothing was applied: without a room the simulation reports NoRoom.
    const CEmitters emitters = toC(makeEmitterLayout(EmitterTypeSetup {}));
    REQUIRE(nw_engine_set_emitters(e, emitters.sources.data(), 1, emitters.receivers.data(), 1) == NW_OK);
    const nw_simulation_settings settings = quickSettings();
    REQUIRE(nw_engine_set_settings(e, &settings) == NW_OK);
    CHECK_FAILS_WITH(nw_engine_simulate(e), NW_ERROR_SIMULATION_FAILED);
    CHECK(getStatus(e).status == NW_STATUS_NO_ROOM);

    // Valid: with materials, without material indices, and without any materials.
    CHECK(box.apply(e) == NW_OK);
    CHECK(nw_engine_set_mesh(e, v, nv, idx, ni, nullptr, mats, nm) == NW_OK);
    CHECK(nw_engine_set_mesh(e, v, nv, idx, ni, nullptr, nullptr, 0) == NW_OK);
    INFO(lastError());
    CHECK(nw_engine_simulate(e) == NW_OK);
    CHECK(getStatus(e).status == NW_STATUS_READY);
}

TEST_CASE("Room presets: keys, loading, unknown and unterminated keys", "[capi]")
{
    int32_t count = 0;
    REQUIRE(nw_room_preset_count(&count) == NW_OK);
    CHECK(count == static_cast<int32_t>(RoomPresets::getAll().size()));
    std::set<std::string> keys;
    for (int32_t i = 0; i < count; ++i)
    {
        const char* key = nullptr;
        REQUIRE(nw_room_preset_key(i, &key) == NW_OK);
        REQUIRE(key != nullptr);
        keys.insert(key);
    }
    CHECK(keys.count("studio") == 1);
    CHECK(keys.count("concert_hall") == 1);
    const char* key = "unchanged";
    CHECK_FAILS_WITH(nw_room_preset_key(-1, &key), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS_WITH(nw_room_preset_key(count, &key), NW_ERROR_INVALID_ARGUMENT);
    CHECK(std::string(key) == "unchanged");
    CHECK_FAILS_WITH(nw_room_preset_key(0, nullptr), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS_WITH(nw_room_preset_count(nullptr), NW_ERROR_INVALID_ARGUMENT);

    EngineHandle handle(cpuConfig(1, 1));
    for (const std::string& k : keys)
        CHECK(nw_engine_load_room_preset(handle.engine, k.c_str()) == NW_OK);
    CHECK_FAILS_WITH(nw_engine_load_room_preset(handle.engine, "no_such_room"), NW_ERROR_NOT_FOUND);
    CHECK_FAILS_WITH(nw_engine_load_room_preset(handle.engine, ""), NW_ERROR_NOT_FOUND);
    CHECK_FAILS_WITH(nw_engine_load_room_preset(handle.engine, nullptr), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS_WITH(nw_engine_load_room_preset(nullptr, "studio"), NW_ERROR_INVALID_ARGUMENT);
    const std::string unterminated(NW_MAX_INPUT_STRING + 16, 's');
    CHECK_FAILS_WITH(nw_engine_load_room_preset(handle.engine, unterminated.c_str()), NW_ERROR_INVALID_ARGUMENT);
}

TEST_CASE("nw_engine_set_emitters validates counts, values and patterns", "[capi]")
{
    EngineHandle handle(cpuConfig(2, 1));
    nw_engine* e = handle.engine;
    const CEmitters stereo = toC(stereoLayout()); // 2 sources, 2 receivers
    const nw_emitter* s = stereo.sources.data();
    const nw_emitter* r = stereo.receivers.data();
    std::vector<nw_emitter> nine(9, stereo.sources[0]);

    CHECK_FAILS_WITH(nw_engine_set_emitters(nullptr, s, 1, r, 1), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS_WITH(nw_engine_set_emitters(e, nullptr, 1, r, 1), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS_WITH(nw_engine_set_emitters(e, s, 1, nullptr, 1), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS_WITH(nw_engine_set_emitters(e, s, 0, r, 1), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS_WITH(nw_engine_set_emitters(e, s, 1, r, 0), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS_WITH(nw_engine_set_emitters(e, s, -1, r, 1), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS_WITH(nw_engine_set_emitters(e, s, 1, r, 2), NW_ERROR_INVALID_ARGUMENT);  // > config receivers
    CHECK_FAILS_WITH(nw_engine_set_emitters(e, nine.data(), 9, r, 1), NW_ERROR_INVALID_ARGUMENT); // > 8
    CHECK_FAILS_WITH(nw_engine_set_emitters(e, nine.data(), 3, r, 1), NW_ERROR_INVALID_ARGUMENT); // > config

    const auto withSource = [&](auto&& mutate)
    {
        nw_emitter bad[2] = { stereo.sources[0], stereo.sources[1] };
        mutate(bad[1]);
        return nw_engine_set_emitters(e, bad, 2, r, 1);
    };
    CHECK_FAILS_WITH(withSource([](nw_emitter& x) { x.position[0] = kNaN; }), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS_WITH(withSource([](nw_emitter& x) { x.position[2] = kInf; }), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS_WITH(withSource([](nw_emitter& x) { x.direction[1] = kNaN; }), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS_WITH(withSource([](nw_emitter& x) { x.direction[0] = -kInf; }), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS_WITH(withSource([](nw_emitter& x) { x.position[1] = -2.0f * NW_MAX_COORDINATE; }),
                     NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS_WITH(withSource([](nw_emitter& x) { x.pattern = -1; }), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS_WITH(withSource([](nw_emitter& x) { x.pattern = NW_PATTERN_FIGURE_EIGHT + 1; }),
                     NW_ERROR_INVALID_ARGUMENT);
    nw_emitter badReceiver = stereo.receivers[0];
    badReceiver.position[0] = kNaN;
    CHECK_FAILS_WITH(nw_engine_set_emitters(e, s, 1, &badReceiver, 1), NW_ERROR_INVALID_ARGUMENT);

    // Valid: full and partial layouts; a zero direction is allowed (the default axis is used).
    CHECK(nw_engine_set_emitters(e, s, 2, r, 1) == NW_OK);
    nw_emitter zeroAxis = stereo.sources[0];
    zeroAxis.direction[0] = zeroAxis.direction[1] = zeroAxis.direction[2] = 0.0f;
    CHECK(nw_engine_set_emitters(e, &zeroAxis, 1, r, 1) == NW_OK);
}

TEST_CASE("nw_engine_set_emitters_slotted validates pointers, counts, slots and values", "[capi][sources]")
{
    EngineHandle handle(cpuConfig(8, 2));
    nw_engine* e = handle.engine;
    REQUIRE(nw_engine_load_room_preset(e, "studio") == NW_OK);
    const nw_simulation_settings settings = quickSettings();
    REQUIRE(nw_engine_set_settings(e, &settings) == NW_OK);
    const EmitterLayout layout = slottedLayout();
    const CEmitters emitters = toC(layout);
    const std::vector<nw_source_slot> slots = toC(layout.slots);
    const nw_emitter* s = emitters.sources.data();
    const nw_emitter* r = emitters.receivers.data();
    std::vector<nw_emitter> nine(9, emitters.sources[0]);
    std::vector<nw_source_slot> nineSlots(9, nw_source_slot { 1, 0 });

    // Valid first: the state every rejected call below must leave alone.
    REQUIRE(nw_engine_set_emitters_slotted(e, s, 8, r, 2, slots.data()) == NW_OK);
    INFO(lastError());
    REQUIRE(nw_engine_simulate(e) == NW_OK);
    const std::vector<float> before = getIr(e, 0, 0);

    CHECK_FAILS_WITH(nw_engine_set_emitters_slotted(nullptr, s, 8, r, 2, slots.data()), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS_WITH(nw_engine_set_emitters_slotted(e, nullptr, 8, r, 2, slots.data()), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS_WITH(nw_engine_set_emitters_slotted(e, s, 8, nullptr, 2, slots.data()), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS_WITH(nw_engine_set_emitters_slotted(e, s, 8, r, 2, nullptr), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS_WITH(nw_engine_set_emitters_slotted(e, s, 0, r, 2, slots.data()), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS_WITH(nw_engine_set_emitters_slotted(e, s, -1, r, 2, slots.data()), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS_WITH(nw_engine_set_emitters_slotted(e, nine.data(), 9, r, 2, nineSlots.data()), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS_WITH(nw_engine_set_emitters_slotted(e, s, 8, r, 0, slots.data()), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS_WITH(nw_engine_set_emitters_slotted(e, s, 8, r, 3, slots.data()), NW_ERROR_INVALID_ARGUMENT); // > config

    const auto withSlot = [&](int index, nw_source_slot slot)
    {
        std::vector<nw_source_slot> bad = slots;
        bad[static_cast<std::size_t>(index)] = slot;
        return nw_engine_set_emitters_slotted(e, s, 8, r, 2, bad.data());
    };
    CHECK_FAILS_WITH(withSlot(3, { 2, 1 }), NW_ERROR_INVALID_ARGUMENT);  // active must be 0 or 1
    CHECK(lastError().find("slot 3") != std::string::npos);
    CHECK_FAILS_WITH(withSlot(0, { -1, 0 }), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS_WITH(withSlot(5, { 0, -1 }), NW_ERROR_INVALID_ARGUMENT); // group below 0, also when inactive
    CHECK_FAILS_WITH(withSlot(6, { 1, NW_MAX_SOURCES }), NW_ERROR_INVALID_ARGUMENT);
    CHECK(lastError().find("slot 6") != std::string::npos);
    std::vector<nw_source_slot> allInactive = slots;
    for (nw_source_slot& slot : allInactive)
        slot.active = 0;
    CHECK_FAILS_WITH(nw_engine_set_emitters_slotted(e, s, 8, r, 2, allInactive.data()), NW_ERROR_INVALID_ARGUMENT);
    CHECK(lastError().find("at least one slot") != std::string::npos);

    // Emitters are validated in inactive slots as well (slot 4 is inactive).
    const auto withSource = [&](int index, auto&& mutate)
    {
        std::vector<nw_emitter> bad = emitters.sources;
        mutate(bad[static_cast<std::size_t>(index)]);
        return nw_engine_set_emitters_slotted(e, bad.data(), 8, r, 2, slots.data());
    };
    CHECK_FAILS_WITH(withSource(4, [](nw_emitter& x) { x.position[0] = kNaN; }), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS_WITH(withSource(0, [](nw_emitter& x) { x.direction[2] = kInf; }), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS_WITH(withSource(2, [](nw_emitter& x) { x.pattern = NW_PATTERN_FIGURE_EIGHT + 1; }),
                     NW_ERROR_INVALID_ARGUMENT);
    nw_emitter badReceivers[2] = { emitters.receivers[0], emitters.receivers[1] };
    badReceivers[1].position[1] = -2.0f * NW_MAX_COORDINATE;
    CHECK_FAILS_WITH(nw_engine_set_emitters_slotted(e, s, 8, badReceivers, 2, slots.data()), NW_ERROR_INVALID_ARGUMENT);

    // Nothing of the rejected calls arrived: the same pass gives the same IR.
    REQUIRE(nw_engine_simulate(e) == NW_OK);
    CHECK(getIr(e, 0, 0) == before);

    // Valid as well: fewer sources than channels, any group up to NW_MAX_SOURCES - 1.
    const nw_source_slot ownGroups[2] = { { 1, 7 }, { 0, 6 } };
    CHECK(nw_engine_set_emitters_slotted(e, s, 2, r, 1, ownGroups) == NW_OK);
}

TEST_CASE("Slotted emitters through the C API: inactive paths are silent, every group has the energy 1",
          "[capi][level][sources]")
{
    const EmitterLayout layout = slottedLayout();
    const std::shared_ptr<const RoomMesh> studio = RoomPresets::createMesh(RoomPresetId::Studio);

    // Reference: nowave::Engine with the same slots.
    EngineConfig reference;
    reference.numSources = 8;
    reference.numReceivers = 2;
    reference.device = DeviceId::cpu();
    reference.cpuThreads = kTestCpuThreads;
    Engine engine(reference);
    engine.setScene(studio);
    REQUIRE(engine.setEmitters(layout.sources, layout.receivers, layout.slots));
    SimulationSettings settings;
    settings.rays = 512;
    settings.bounces = 8;
    engine.setSettings(settings);
    const SimulationResult expected = engine.simulate();
    REQUIRE(expected.status == SimulationStatus::Ready);

    EngineHandle handle(cpuConfig(8, 2));
    REQUIRE(nw_engine_load_room_preset(handle.engine, "studio") == NW_OK);
    const CEmitters emitters = toC(layout);
    const std::vector<nw_source_slot> slots = toC(layout.slots);
    REQUIRE(nw_engine_set_emitters_slotted(handle.engine, emitters.sources.data(), 8, emitters.receivers.data(), 2,
                                           slots.data())
            == NW_OK);
    const nw_simulation_settings cSettings = quickSettings();
    REQUIRE(nw_engine_set_settings(handle.engine, &cSettings) == NW_OK);
    INFO(lastError());
    REQUIRE(nw_engine_simulate(handle.engine) == NW_OK);

    for (int r = 0; r < 2; ++r)
    {
        double groupEnergy[NW_MAX_SOURCES] = {};
        for (int s = 0; s < 8; ++s)
        {
            const std::vector<float> h = getIr(handle.engine, s, r);
            REQUIRE(h.size() == static_cast<std::size_t>(expected.impulseResponses->length));
            CHECK(std::equal(h.begin(), h.end(), expected.impulseResponses->path(r, s)));
            const double e = energy(h);
            INFO("receiver " << r << ", slot " << s << ": energy " << e);
            if (slots[static_cast<std::size_t>(s)].active == 1)
                CHECK(e > 0.0);
            else
                CHECK(e == 0.0); // inactive: a silent path
            groupEnergy[slots[static_cast<std::size_t>(s)].group] += e;
        }
        // P3-Q2: main input (group 0), sidechain 1 and sidechain 3 each reach the receiver with 1.
        for (const int group : { 0, 1, 3 })
        {
            INFO("receiver " << r << ", group " << group << ": energy " << groupEnergy[group]);
            CHECK(std::abs(groupEnergy[group] - 1.0) <= 1e-3);
        }
        CHECK(groupEnergy[2] == 0.0); // sidechain 2 is off
    }
    CHECK(getStatus(handle.engine).traces == 1);
}

TEST_CASE("nw_engine_set_settings, prepare, process, get_ir, get_status validate their arguments", "[capi]")
{
    EngineHandle handle(cpuConfig(2, 2));
    nw_engine* e = handle.engine;

    nw_simulation_settings settings = quickSettings();
    CHECK_FAILS_WITH(nw_engine_set_settings(nullptr, &settings), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS_WITH(nw_engine_set_settings(e, nullptr), NW_ERROR_INVALID_ARGUMENT);
    const auto withSettings = [&](auto&& mutate)
    {
        nw_simulation_settings bad = quickSettings();
        mutate(bad);
        return nw_engine_set_settings(e, &bad);
    };
    CHECK_FAILS_WITH(withSettings([](nw_simulation_settings& x) { x.struct_size = 4; }), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS_WITH(withSettings([](nw_simulation_settings& x) { x.rays = NW_MIN_RAYS - 1; }), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS_WITH(withSettings([](nw_simulation_settings& x) { x.rays = NW_MAX_RAYS + 1; }), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS_WITH(withSettings([](nw_simulation_settings& x) { x.bounces = -1; }), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS_WITH(withSettings([](nw_simulation_settings& x) { x.bounces = NW_MAX_BOUNCES + 1; }),
                     NW_ERROR_INVALID_ARGUMENT);
    CHECK(nw_engine_set_settings(e, &settings) == NW_OK);

    CHECK_FAILS_WITH(nw_engine_prepare(nullptr, 48000.0, 512), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS_WITH(nw_engine_prepare(e, std::nan(""), 512), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS_WITH(nw_engine_prepare(e, std::numeric_limits<double>::infinity(), 512), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS_WITH(nw_engine_prepare(e, 22050.0, 512), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS_WITH(nw_engine_prepare(e, 48000.0, 0), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS_WITH(nw_engine_prepare(e, 48000.0, NW_MAX_BLOCK_SIZE + 1), NW_ERROR_INVALID_ARGUMENT);
    CHECK(nw_engine_prepare(e, 48000.0, 256) == NW_OK);

    std::vector<float> a(64, 0.0f), b(64, 0.0f), c(64, 0.0f), d(64, 0.0f);
    const float* in[2] = { a.data(), b.data() };
    float* out[2] = { c.data(), d.data() };
    const float* inWithNull[2] = { a.data(), nullptr };
    float* outWithNull[2] = { nullptr, d.data() };
    CHECK_FAILS_WITH(nw_engine_process(nullptr, in, out, 64), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS_WITH(nw_engine_process(e, nullptr, out, 64), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS_WITH(nw_engine_process(e, in, nullptr, 64), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS_WITH(nw_engine_process(e, inWithNull, out, 64), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS_WITH(nw_engine_process(e, in, outWithNull, 64), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS_WITH(nw_engine_process(e, in, out, -1), NW_ERROR_INVALID_ARGUMENT);
    CHECK(nw_engine_process(e, in, out, 64) == NW_OK);
    CHECK(nw_engine_process(e, in, out, 0) == NW_OK);
    CHECK_FAILS_WITH(nw_engine_reset(nullptr), NW_ERROR_INVALID_ARGUMENT);
    double tail = -1.0;
    CHECK_FAILS_WITH(nw_engine_get_tail_seconds(nullptr, &tail), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS_WITH(nw_engine_get_tail_seconds(e, nullptr), NW_ERROR_INVALID_ARGUMENT);
    REQUIRE(nw_engine_get_tail_seconds(e, &tail) == NW_OK);
    CHECK(tail == 0.0);

    // No impulse responses yet.
    std::size_t length = 99;
    float buffer[4] = { 7.0f, 7.0f, 7.0f, 7.0f };
    CHECK_FAILS_WITH(nw_engine_get_ir(e, 0, 0, buffer, 4, &length), NW_ERROR_NO_DATA);
    CHECK(length == 0);
    CHECK(buffer[0] == 7.0f);
    CHECK_FAILS_WITH(nw_engine_get_ir(nullptr, 0, 0, buffer, 4, &length), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS_WITH(nw_engine_get_ir(e, 0, 0, buffer, 4, nullptr), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS_WITH(nw_engine_get_ir(e, -1, 0, buffer, 4, &length), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS_WITH(nw_engine_get_ir(e, 2, 0, buffer, 4, &length), NW_ERROR_INVALID_ARGUMENT); // >= config sources
    CHECK_FAILS_WITH(nw_engine_get_ir(e, 0, -1, buffer, 4, &length), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS_WITH(nw_engine_get_ir(e, 0, 2, buffer, 4, &length), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS_WITH(nw_engine_get_ir(e, 0, NW_MAX_RECEIVERS, buffer, 4, &length), NW_ERROR_INVALID_ARGUMENT);

    nw_engine_status status {};
    status.struct_size = sizeof(status);
    CHECK_FAILS_WITH(nw_engine_get_status(nullptr, &status), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS_WITH(nw_engine_get_status(e, nullptr), NW_ERROR_INVALID_ARGUMENT);
    status.struct_size = sizeof(status) - 4;
    CHECK_FAILS_WITH(nw_engine_get_status(e, &status), NW_ERROR_INVALID_ARGUMENT);
    const nw_engine_status idle = getStatus(e);
    CHECK(idle.status == NW_STATUS_IDLE);
    CHECK(idle.has_active_device == 0);
    CHECK(idle.active_device_kind == -1);
    CHECK(std::string(idle.active_device_id).empty());
    CHECK(idle.traces == 0);

    CHECK_FAILS_WITH(nw_engine_set_callbacks(nullptr, onStatus, onIrReady, onLog, nullptr), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS_WITH(nw_engine_start(nullptr), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS_WITH(nw_engine_stop(nullptr), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS_WITH(nw_engine_simulate(nullptr), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS_WITH(nw_engine_set_device(nullptr, "cpu"), NW_ERROR_INVALID_ARGUMENT);
}

TEST_CASE("Devices: list with the CPU last, info, set_device", "[capi]")
{
    int32_t count = 0;
    REQUIRE(nw_device_count(&count) == NW_OK);
    REQUIRE(count >= 1);
    std::vector<std::string> ids;
    for (int32_t i = 0; i < count; ++i)
    {
        nw_device_properties properties {};
        properties.struct_size = sizeof(properties);
        REQUIRE(nw_device_info(i, &properties) == NW_OK);
        CHECK(properties.kind >= NW_DEVICE_DISCRETE_GPU);
        CHECK(properties.kind <= NW_DEVICE_CPU);
        CHECK(std::strlen(properties.id) < sizeof(properties.id));
        CHECK(std::strlen(properties.name) > 0);
        ids.emplace_back(properties.id);
        if (i == count - 1)
        {
            CHECK(properties.kind == NW_DEVICE_CPU);
            CHECK(std::string(properties.id) == "cpu");
            CHECK(std::string(properties.name) == "CPU");
        }
        else
        {
            CHECK(properties.kind != NW_DEVICE_CPU);
            CHECK(std::string(properties.id).rfind("gpu:", 0) == 0);
        }
    }
    nw_device_properties properties {};
    properties.struct_size = sizeof(properties);
    CHECK_FAILS_WITH(nw_device_info(-1, &properties), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS_WITH(nw_device_info(count, &properties), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS_WITH(nw_device_info(0, nullptr), NW_ERROR_INVALID_ARGUMENT);
    properties.struct_size = 0;
    CHECK_FAILS_WITH(nw_device_info(0, &properties), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS_WITH(nw_device_count(nullptr), NW_ERROR_INVALID_ARGUMENT);

    EngineHandle handle(cpuConfig(1, 1));
    for (const std::string& id : ids)
        CHECK(nw_engine_set_device(handle.engine, id.c_str()) == NW_OK);
    CHECK(nw_engine_set_device(handle.engine, nullptr) == NW_OK);
    CHECK(nw_engine_set_device(handle.engine, "auto") == NW_OK);
    CHECK_FAILS_WITH(nw_engine_set_device(handle.engine, "gpu:zz"), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS_WITH(nw_engine_set_device(handle.engine, "GPU 0"), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FAILS_WITH(nw_engine_set_device(handle.engine, "gpu:0000000000000000000000000000beef"), NW_ERROR_NOT_FOUND);
    CHECK(nw_engine_set_device(handle.engine, "cpu") == NW_OK);
}

TEST_CASE("nw_last_error_message is per thread", "[capi]")
{
    CHECK(nw_engine_create(nullptr, nullptr) == NW_ERROR_INVALID_ARGUMENT);
    const std::string mine = lastError();
    CHECK_FALSE(mine.empty());
    std::string other = "not run";
    std::string otherAfterError;
    std::thread thread(
        [&]
        {
            other = nw_last_error_message();
            nw_engine_load_room_preset(nullptr, "studio");
            otherAfterError = nw_last_error_message();
        });
    thread.join();
    CHECK(other.empty());
    CHECK_FALSE(otherAfterError.empty());
    CHECK(lastError() == mine);
}

// ------------------------------------------------------------------------------- functionality
TEST_CASE("The C API delivers the same impulse responses as nowave::Engine (mesh and preset)", "[capi]")
{
    // Reference: the C++ engine, studio preset, SpeakerBox -> Ears.
    EngineConfig reference;
    reference.numSources = 2;
    reference.numReceivers = 2;
    reference.device = DeviceId::cpu();
    reference.cpuThreads = kTestCpuThreads;
    Engine engine(reference);
    const std::shared_ptr<const RoomMesh> studio = RoomPresets::createMesh(RoomPresetId::Studio);
    engine.setScene(studio);
    const EmitterLayout layout = stereoLayout();
    REQUIRE(engine.setEmitters(layout.sources, layout.receivers));
    SimulationSettings settings;
    settings.rays = 512;
    settings.bounces = 8;
    engine.setSettings(settings);
    const SimulationResult expected = engine.simulate();
    REQUIRE(expected.status == SimulationStatus::Ready);
    const ImpulseResponseSet& irs = *expected.impulseResponses;

    const CEmitters emitters = toC(layout);
    const nw_simulation_settings cSettings = quickSettings();
    for (const bool viaMesh : { true, false })
    {
        INFO((viaMesh ? "nw_engine_set_mesh" : "nw_engine_load_room_preset"));
        EngineHandle handle(cpuConfig(2, 2));
        if (viaMesh)
            REQUIRE(flatten(*studio).apply(handle.engine) == NW_OK);
        else
            REQUIRE(nw_engine_load_room_preset(handle.engine, "studio") == NW_OK);
        REQUIRE(nw_engine_set_emitters(handle.engine, emitters.sources.data(), 2, emitters.receivers.data(), 2) == NW_OK);
        REQUIRE(nw_engine_set_settings(handle.engine, &cSettings) == NW_OK);
        INFO(lastError());
        REQUIRE(nw_engine_simulate(handle.engine) == NW_OK);

        for (int r = 0; r < 2; ++r)
        {
            double receiverEnergy = 0.0;
            for (int s = 0; s < 2; ++s)
            {
                const std::vector<float> h = getIr(handle.engine, s, r);
                REQUIRE(h.size() == static_cast<std::size_t>(irs.length));
                CHECK(std::equal(h.begin(), h.end(), irs.path(r, s)));
                receiverEnergy += energy(h);
            }
            CHECK(std::abs(receiverEnergy - 1.0) < 1e-3); // E1
        }
        // The four paths differ, so swapped indices would be visible.
        CHECK(getIr(handle.engine, 0, 1) != getIr(handle.engine, 1, 0));
        CHECK(getIr(handle.engine, 0, 0) != getIr(handle.engine, 1, 0));

        double tail = 0.0;
        REQUIRE(nw_engine_get_tail_seconds(handle.engine, &tail) == NW_OK);
        CHECK(tail == irs.durationSeconds());
        const nw_engine_status status = getStatus(handle.engine);
        CHECK(status.status == NW_STATUS_READY);
        CHECK(status.has_active_device == 1);
        CHECK(status.active_device_kind == NW_DEVICE_CPU);
        CHECK(std::string(status.active_device_id) == "cpu");
        CHECK(std::string(status.active_device_name) == "CPU");
        CHECK(status.traces == 1);
        CHECK(status.syntheses == 1);
        CHECK(status.fallback_active == 0);
        CHECK(status.ir_truncated == 0);
    }
}

TEST_CASE("get_ir: length query, too small buffer, exact buffer; prepare re-synthesises", "[capi]")
{
    EngineHandle handle(cpuConfig(1, 1));
    setDefaultScene(handle.engine);
    REQUIRE(nw_engine_simulate(handle.engine) == NW_OK);

    std::size_t length = 0;
    REQUIRE(nw_engine_get_ir(handle.engine, 0, 0, nullptr, 0, &length) == NW_OK);
    REQUIRE(length >= 4800); // at least 0.1 s at 48 kHz (E2)
    std::vector<float> small(length - 1, 7.0f);
    std::size_t reported = 0;
    CHECK_FAILS_WITH(nw_engine_get_ir(handle.engine, 0, 0, small.data(), small.size(), &reported),
                     NW_ERROR_BUFFER_TOO_SMALL);
    CHECK(reported == length);
    CHECK(std::all_of(small.begin(), small.end(), [](float v) { return v == 7.0f; }));
    const std::vector<float> h = getIr(handle.engine, 0, 0);
    CHECK(std::abs(energy(h) - 1.0) < 1e-3);
    CHECK_FAILS_WITH(nw_engine_get_ir(handle.engine, 1, 0, nullptr, 0, &reported), NW_ERROR_INVALID_ARGUMENT);

    double tail48 = 0.0;
    REQUIRE(nw_engine_get_tail_seconds(handle.engine, &tail48) == NW_OK);
    REQUIRE(nw_engine_prepare(handle.engine, 96000.0, 512) == NW_OK);
    std::size_t length96 = 0;
    REQUIRE(nw_engine_get_ir(handle.engine, 0, 0, nullptr, 0, &length96) == NW_OK);
    // The length is ceil(seconds * rate) and seconds does not depend on the rate, so doubling the rate gives
    // ceil(2x) in {2 * ceil(x) - 1, 2 * ceil(x)}. Which of the two depends on the room's tail (fraction of x).
    CHECK(length96 + 1 >= 2 * length);
    CHECK(length96 <= 2 * length);
    double tail96 = 0.0;
    REQUIRE(nw_engine_get_tail_seconds(handle.engine, &tail96) == NW_OK);
    CHECK(std::abs(tail96 - tail48) <= 1.0 / 48000.0); // the tail is length / rate, so it is quantised to one sample
    CHECK(getStatus(handle.engine).traces == 1); // no new trace
}

TEST_CASE("Callbacks receive the engine and the user pointer (simulate on the calling thread)", "[capi]")
{
    EngineHandle handle(cpuConfig(1, 1));
    setDefaultScene(handle.engine);
    CallbackLog log;
    log.engine = handle.engine;
    REQUIRE(nw_engine_set_callbacks(handle.engine, onStatus, onIrReady, onLog, &log) == NW_OK);
    REQUIRE(nw_engine_simulate(handle.engine) == NW_OK);

    CHECK(log.statusCalls == 1);
    CHECK(log.irCalls == 1);
    CHECK(log.lastStatus == NW_STATUS_READY);
    CHECK_FALSE(log.wrongEngine);
    CHECK_FALSE(log.wrongStructSize);
    std::size_t length = 0;
    REQUIRE(nw_engine_get_ir(handle.engine, 0, 0, nullptr, 0, &length) == NW_OK);
    CHECK(log.irLength == static_cast<int32_t>(length));
    CHECK(log.irLengthFromGetIr == length);
    {
        const std::lock_guard<std::mutex> lock(log.mutex);
        CHECK(log.irSampleRate == 48000.0);
        CHECK(log.statusThread == std::this_thread::get_id());
        CHECK(log.logCalls > 0); // "Using the CPU raytracer ..."
        CHECK(log.logCalls == static_cast<int>(log.messages.size()));
    }

    // Warnings of calls on this thread arrive through the log callback as well (level 2 = warning).
    REQUIRE(nw_engine_set_device(handle.engine, "gpu:0000000000000000000000000000beef") == NW_ERROR_NOT_FOUND);
    {
        const std::lock_guard<std::mutex> lock(log.mutex);
        CHECK(std::any_of(log.messages.begin(), log.messages.end(),
                          [](const std::string& m) { return m.rfind("2 ", 0) == 0 && m.find("not available") != std::string::npos; }));
    }
    REQUIRE(nw_engine_set_device(handle.engine, "cpu") == NW_OK); // tests compute on the CPU (A13)

    // Callbacks removed: none are called any more.
    REQUIRE(nw_engine_set_callbacks(handle.engine, nullptr, nullptr, nullptr, nullptr) == NW_OK);
    const int before = log.statusCalls + log.irCalls + log.logCalls;
    REQUIRE(nw_engine_simulate(handle.engine) == NW_OK);
    CHECK(log.statusCalls + log.irCalls + log.logCalls == before);
}

TEST_CASE("Simulation thread: callbacks on another thread, simulate refused while it runs", "[capi]")
{
    EngineHandle handle(cpuConfig(1, 1));
    CallbackLog log;
    log.engine = handle.engine;
    REQUIRE(nw_engine_set_callbacks(handle.engine, onStatus, onIrReady, onLog, &log) == NW_OK);
    REQUIRE(nw_engine_start(handle.engine) == NW_OK);
    setDefaultScene(handle.engine);
    REQUIRE(waitFor([&] { return log.lastStatus == NW_STATUS_READY; }, 60.0));
    {
        const std::lock_guard<std::mutex> lock(log.mutex);
        CHECK(log.statusThread != std::this_thread::get_id());
    }
    CHECK_FALSE(log.wrongEngine);
    CHECK(getIr(handle.engine, 0, 0).size() > 0);
    CHECK_FAILS_WITH(nw_engine_simulate(handle.engine), NW_ERROR_INVALID_STATE);
    CHECK(nw_engine_start(handle.engine) == NW_OK); // already running
    REQUIRE(nw_engine_stop(handle.engine) == NW_OK);
    CHECK(nw_engine_stop(handle.engine) == NW_OK); // not running any more
    CHECK(nw_engine_simulate(handle.engine) == NW_OK);
}

namespace
{
/** What a callback that tries to destroy/stop/simulate its own engine got back. */
struct ReentrantProbe
{
    std::atomic<int> calls { 0 };
    std::atomic<nw_result> destroyResult { 1 };
    std::atomic<nw_result> simulateResult { 1 };
    std::atomic<nw_result> stopResult { 1 };
    std::atomic<bool> tryStop { false };
    std::atomic<bool> done { false };
    std::string destroyMessage;
};

void reentrantStatus(nw_engine* engine, const nw_engine_status*, void* user)
{
    auto* probe = static_cast<ReentrantProbe*>(user);
    if (probe->calls++ > 0)
        return;
    probe->destroyResult = nw_engine_destroy(engine);
    probe->destroyMessage = nw_last_error_message();
    probe->simulateResult = nw_engine_simulate(engine);
    if (probe->tryStop)
        probe->stopResult = nw_engine_stop(engine);
    probe->done = true;
}

void destroyingLog(nw_engine* engine, int32_t, const char*, void* user)
{
    auto* probe = static_cast<ReentrantProbe*>(user);
    if (probe->calls++ == 0)
        probe->destroyResult = nw_engine_destroy(engine);
}
} // namespace

TEST_CASE("destroy, simulate and stop from a callback give NW_ERROR_INVALID_STATE; the engine stays valid",
          "[capi]")
{
    SECTION("status callback of simulate() on the calling thread")
    {
        EngineHandle handle(cpuConfig(1, 1));
        setDefaultScene(handle.engine);
        ReentrantProbe probe;
        REQUIRE(nw_engine_set_callbacks(handle.engine, reentrantStatus, nullptr, nullptr, &probe) == NW_OK);
        REQUIRE(nw_engine_simulate(handle.engine) == NW_OK);
        CHECK(probe.done);
        CHECK(probe.destroyResult == NW_ERROR_INVALID_STATE);
        CHECK_FALSE(probe.destroyMessage.empty());
        CHECK(probe.simulateResult == NW_ERROR_INVALID_STATE);
        CHECK(getStatus(handle.engine).status == NW_STATUS_READY); // still alive and usable
        REQUIRE(nw_engine_set_callbacks(handle.engine, nullptr, nullptr, nullptr, nullptr) == NW_OK);
        CHECK(nw_engine_simulate(handle.engine) == NW_OK);
    }
    SECTION("status callback on the simulation thread")
    {
        EngineHandle handle(cpuConfig(1, 1));
        ReentrantProbe probe;
        probe.tryStop = true;
        REQUIRE(nw_engine_set_callbacks(handle.engine, reentrantStatus, nullptr, nullptr, &probe) == NW_OK);
        REQUIRE(nw_engine_start(handle.engine) == NW_OK);
        setDefaultScene(handle.engine);
        REQUIRE(waitFor([&] { return probe.done.load(); }, 60.0));
        CHECK(probe.destroyResult == NW_ERROR_INVALID_STATE);
        CHECK(probe.simulateResult == NW_ERROR_INVALID_STATE);
        CHECK(probe.stopResult == NW_ERROR_INVALID_STATE);
        CHECK(nw_engine_stop(handle.engine) == NW_OK);
        CHECK(getStatus(handle.engine).status == NW_STATUS_READY);
    }
    SECTION("log callback on the calling thread")
    {
        EngineHandle handle(cpuConfig(1, 1));
        ReentrantProbe probe;
        REQUIRE(nw_engine_set_callbacks(handle.engine, nullptr, nullptr, destroyingLog, &probe) == NW_OK);
        // An unknown GPU logs a warning on the calling thread.
        CHECK(nw_engine_set_device(handle.engine, "gpu:0000000000000000000000000000beef") == NW_ERROR_NOT_FOUND);
        CHECK(probe.calls >= 1);
        CHECK(probe.destroyResult == NW_ERROR_INVALID_STATE);
        REQUIRE(nw_engine_set_callbacks(handle.engine, nullptr, nullptr, nullptr, nullptr) == NW_OK);
        CHECK(getStatus(handle.engine).status == NW_STATUS_IDLE);
    }
}

namespace
{
struct Counter
{
    std::atomic<int> calls { 0 };
};
void countStatus(nw_engine*, const nw_engine_status*, void* user) { ++static_cast<Counter*>(user)->calls; }
void countIr(nw_engine*, int32_t, double, void* user) { ++static_cast<Counter*>(user)->calls; }
void countLog(nw_engine*, int32_t, const char*, void* user) { ++static_cast<Counter*>(user)->calls; }
} // namespace

TEST_CASE("destroy with a running simulation thread stops it promptly; no callback afterwards", "[capi]")
{
    nw_engine_config config = cpuConfig(2, 2);
    nw_engine* engine = nullptr;
    REQUIRE(nw_engine_create(&config, &engine) == NW_OK);
    Counter counter;
    REQUIRE(nw_engine_set_callbacks(engine, countStatus, countIr, countLog, &counter) == NW_OK);
    REQUIRE(nw_engine_start(engine) == NW_OK);
    // A long pass: large hall, maximum rays and bounces.
    REQUIRE(nw_engine_load_room_preset(engine, "concert_hall") == NW_OK);
    const CEmitters emitters = toC(stereoLayout());
    REQUIRE(nw_engine_set_emitters(engine, emitters.sources.data(), 2, emitters.receivers.data(), 2) == NW_OK);
    nw_simulation_settings settings = quickSettings();
    settings.rays = NW_MAX_RAYS;
    settings.bounces = NW_MAX_BOUNCES;
    REQUIRE(nw_engine_set_settings(engine, &settings) == NW_OK);
    const bool computing = waitFor(
        [&]
        {
            nw_engine_status status {};
            status.struct_size = sizeof(status);
            return nw_engine_get_status(engine, &status) == NW_OK && status.status == NW_STATUS_COMPUTING;
        },
        10.0);
    REQUIRE(computing); // the thread really works on a pass when destroy() comes

    const auto begin = Clock::now();
    REQUIRE(nw_engine_destroy(engine) == NW_OK);
    const double seconds = std::chrono::duration<double>(Clock::now() - begin).count();
    INFO("destroy took " << seconds << " s");
    CHECK(seconds < 5.0);
    const int after = counter.calls;
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    CHECK(counter.calls == after);
}

TEST_CASE("process() through the C API is allocation-free, also for blocks > max_block_size", "[capi]")
{
    EngineHandle handle(cpuConfig(1, 1));
    setDefaultScene(handle.engine);
    REQUIRE(nw_engine_simulate(handle.engine) == NW_OK);

    constexpr int kLength = 4096; // > max_block_size 512
    std::vector<float> input(kLength), output(kLength, 0.0f);
    for (int n = 0; n < kLength; ++n)
        input[static_cast<std::size_t>(n)] = std::sin(0.01f * static_cast<float>(n));
    const float* in[1] = { input.data() };
    float* out[1] = { output.data() };

    std::size_t allocations = 0;
    std::size_t deallocations = 0;
    nw_result results[6] = {};
    double tail = 0.0;
    {
        test::ScopedAllocationCounter counter;
        results[0] = nw_engine_process(handle.engine, in, out, 64);
        results[1] = nw_engine_process(handle.engine, in, out, 512);
        results[2] = nw_engine_process(handle.engine, in, out, kLength);
        results[3] = nw_engine_get_tail_seconds(handle.engine, &tail);
        results[4] = nw_engine_reset(handle.engine);
        results[5] = nw_engine_process(handle.engine, in, out, 1);
        allocations = counter.allocations();
        deallocations = counter.deallocations();
    }
    for (const nw_result result : results)
        CHECK(result == NW_OK);
    CHECK(allocations == 0);
    CHECK(deallocations == 0);
    CHECK(tail > 0.0);
    // The IR is active: the 4096-sample block carried energy.
    REQUIRE(nw_engine_process(handle.engine, in, out, kLength) == NW_OK);
    CHECK(energy(output) > 0.0);
}

// --------------------------------------------------------------------------- exception boundary
TEST_CASE("No C++ exception crosses the C API: every fallible function maps it to a result code", "[capi]")
{
    EngineHandle handle(cpuConfig(1, 1));
    nw_engine* e = handle.engine;
    const nw_engine_config config = cpuConfig(1, 1);
    nw_simulation_settings settings = quickSettings();
    nw_engine_status status {};
    status.struct_size = sizeof(status);
    nw_device_properties properties {};
    properties.struct_size = sizeof(properties);
    const FlatMesh box = shoebox();
    const CEmitters emitters = toC(makeEmitterLayout(EmitterTypeSetup {}));
    const nw_source_slot oneSlot { 1, 0 };
    int32_t count = 0;
    const char* key = nullptr;
    std::size_t length = 0;
    nw_engine* created = nullptr;
    nw_engine_config initConfig {};
    nw_simulation_settings initSettings {};
    // Material functions (P2-08): a library that must survive every injected exception.
    nw_material_library* library = nullptr;
    REQUIRE(nw_material_library_create(1, &library) == NW_OK);
    nw_material_library* createdLibrary = nullptr;
    nw_material_definition definition {};
    REQUIRE(nw_material_definition_init(&definition) == NW_OK);
    std::snprintf(definition.id, sizeof(definition.id), "injected_material");
    std::snprintf(definition.name, sizeof(definition.name), "Injected");
    nw_material_definition readDefinition {};
    readDefinition.struct_size = sizeof(readDefinition);
    nw_pbr_input pbrInput {};
    REQUIRE(nw_pbr_input_init(&pbrInput) == NW_OK);
    const char* const json = "{}";
    char jsonBuffer[8] = {};
    size_t jsonNeeded = 0;
    int32_t materialIndex = 0;

    const std::vector<std::pair<const char*, std::function<nw_result()>>> calls = {
        { "config_init", [&] { return nw_engine_config_init(&initConfig); } },
        { "settings_init", [&] { return nw_simulation_settings_init(&initSettings); } },
        { "device_count", [&] { return nw_device_count(&count); } },
        { "device_info", [&] { return nw_device_info(0, &properties); } },
        { "room_preset_count", [&] { return nw_room_preset_count(&count); } },
        { "room_preset_key", [&] { return nw_room_preset_key(0, &key); } },
        { "create", [&] { return nw_engine_create(&config, &created); } },
        { "set_mesh", [&] { return box.apply(e); } },
        { "load_room_preset", [&] { return nw_engine_load_room_preset(e, "studio"); } },
        { "set_emitters", [&] { return nw_engine_set_emitters(e, emitters.sources.data(), 1, emitters.receivers.data(), 1); } },
        { "set_emitters_slotted", [&] { return nw_engine_set_emitters_slotted(e, emitters.sources.data(), 1, emitters.receivers.data(), 1, &oneSlot); } },
        { "set_settings", [&] { return nw_engine_set_settings(e, &settings); } },
        { "set_callbacks", [&] { return nw_engine_set_callbacks(e, nullptr, nullptr, nullptr, nullptr); } },
        { "start", [&] { return nw_engine_start(e); } },
        { "stop", [&] { return nw_engine_stop(e); } },
        { "simulate", [&] { return nw_engine_simulate(e); } },
        { "prepare", [&] { return nw_engine_prepare(e, 48000.0, 512); } },
        { "get_ir", [&] { return nw_engine_get_ir(e, 0, 0, nullptr, 0, &length); } },
        { "get_status", [&] { return nw_engine_get_status(e, &status); } },
        { "set_device", [&] { return nw_engine_set_device(e, "cpu"); } },
        { "destroy", [&] { return nw_engine_destroy(e); } }, // the engine survives the injected throw
        { "material_class_count", [&] { return nw_material_class_count(&count); } },
        { "material_class_key", [&] { return nw_material_class_key(0, &key); } },
        { "material_definition_init", [&] { return nw_material_definition_init(&definition); } },
        { "pbr_input_init", [&] { return nw_pbr_input_init(&pbrInput); } },
        { "material_library_create", [&] { return nw_material_library_create(1, &createdLibrary); } },
        { "material_library_count", [&] { return nw_material_library_count(library, &count); } },
        { "material_library_get", [&] { return nw_material_library_get(library, 0, &readDefinition); } },
        { "material_library_find", [&] { return nw_material_library_find(library, "concrete_rough", &materialIndex); } },
        { "material_library_add", [&] { return nw_material_library_add(library, &definition, 0, &materialIndex); } },
        { "material_library_add_json", [&] { return nw_material_library_add_json(library, json, 2, 0, &materialIndex); } },
        { "material_library_to_json", [&] { return nw_material_library_to_json(library, "concrete_rough", jsonBuffer, sizeof(jsonBuffer), &jsonNeeded); } },
        { "material_library_load_directory", [&] { return nw_material_library_load_directory(library, "no_such_folder_nowave", nullptr, nullptr); } },
        { "material_library_save", [&] { return nw_material_library_save(library, "injected_material", "no_such_folder_nowave", 0); } },
        { "material_default_user_directory", [&] { return nw_material_default_user_directory(jsonBuffer, sizeof(jsonBuffer), &jsonNeeded); } },
        { "material_estimate_pbr", [&] { return nw_material_estimate_pbr(library, &pbrInput, "injected_estimate", "Injected", &readDefinition, nullptr); } },
        { "material_library_destroy", [&] { return nw_material_library_destroy(library); } }, // the library survives the injected throw
    };
    const struct
    {
        int kind;
        nw_result expected;
        const char* text;
    } kinds[] = { { 1, NW_ERROR_INTERNAL, "injected" }, { 2, NW_ERROR_OUT_OF_MEMORY, "memory" },
                  { 3, NW_ERROR_INTERNAL, "unknown" } };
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
    CHECK(createdLibrary == nullptr);
    // The library survived every injected exception and still works (nothing was added).
    int32_t libraryCount = 0;
    REQUIRE(nw_material_library_count(library, &libraryCount) == NW_OK);
    CHECK(libraryCount == static_cast<int32_t>(MaterialLibrary::builtIn().size()));
    // The ids used above are real: the lookup finds a built-in id and rejects an unknown one.
    int32_t builtInIndex = -1;
    CHECK(nw_material_library_find(library, "concrete_rough", &builtInIndex) == NW_OK);
    CHECK(builtInIndex >= 0);
    CHECK(nw_material_library_find(library, "concrete", &builtInIndex) == NW_ERROR_NOT_FOUND);
    size_t builtInJsonSize = 0;
    CHECK(nw_material_library_to_json(library, "concrete_rough", nullptr, 0, &builtInJsonSize) == NW_OK);
    CHECK(builtInJsonSize > 1);
    CHECK(nw_material_library_destroy(library) == NW_OK);
    // Without the hook everything works again on the same engine.
    setDefaultScene(e);
    CHECK(nw_engine_simulate(e) == NW_OK);
}
