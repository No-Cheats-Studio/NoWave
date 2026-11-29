// C API nw_ over nowave::Engine (phase-1 P10). Contract and threading rules: <nowave/nowave.h>.
//
// Boundary rules (security review, plan section 11): every argument from the caller is checked
// before anything is read through it or handed to the engine; counts are checked against fixed
// limits before memory is touched, so no size computation can overflow. Every fallible function
// runs inside guarded(): no C++ exception leaves this file (bad_alloc -> NW_ERROR_OUT_OF_MEMORY,
// anything else -> NW_ERROR_INTERNAL), and the functions are noexcept for C++ callers on top.
// The real-time functions (process, reset, get_tail_seconds) contain no throwing code and neither
// allocate nor lock; on their error paths they only write the thread-local message buffer.
//
// Callbacks: the engine calls small forwarders that read the C function pointers under a mutex
// and call them without holding it. Each forwarder marks the current thread as "inside a callback
// of this engine" (CallbackScope), so nw_engine_destroy() and nw_engine_simulate() can refuse to
// run from a callback of their own engine (the engine would be freed under its own feet).

#include <nowave/nowave.h>

#include "CApiCommon.h"

#include <nowave/engine/Engine.h>
#include <nowave/scene/RoomPresets.h>
#include <nowave/version.h>

#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <exception>
#include <initializer_list>
#include <limits>
#include <memory>
#include <mutex>
#include <new>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// The C limits and enum values mirror the core.
static_assert(NW_MAX_SOURCES == nowave::kMaxSources && NW_MAX_RECEIVERS == nowave::kMaxReceivers);
static_assert(NW_BAND_COUNT == nowave::kBandCount);
static_assert(NW_MIN_SAMPLE_RATE == nowave::kMinSampleRate && NW_MAX_SAMPLE_RATE == nowave::kMaxSampleRate);
static_assert(NW_MIN_BLOCK_SIZE == nowave::kMinBlockSize && NW_MAX_BLOCK_SIZE == nowave::kMaxBlockSize);
static_assert(NW_MAX_IR_SECONDS == nowave::kMaxIrSeconds);
static_assert(NW_MIN_RAYS == nowave::kMinRayCount && NW_DEFAULT_RAYS == nowave::kDefaultRayCount
              && NW_MAX_RAYS == nowave::kMaxRayCount);
static_assert(NW_DEFAULT_BOUNCES == nowave::kDefaultRayBounces && NW_MAX_BOUNCES == nowave::kMaxRayBounces);
static_assert(NW_PATTERN_OMNIDIRECTIONAL == static_cast<int>(nowave::MicrophonePattern::Omnidirectional)
              && NW_PATTERN_CARDIOID == static_cast<int>(nowave::MicrophonePattern::Cardioid)
              && NW_PATTERN_SUPERCARDIOID == static_cast<int>(nowave::MicrophonePattern::Supercardioid)
              && NW_PATTERN_FIGURE_EIGHT == static_cast<int>(nowave::MicrophonePattern::FigureEight));
static_assert(NW_STATUS_IDLE == static_cast<int>(nowave::SimulationStatus::Idle)
              && NW_STATUS_NO_ROOM == static_cast<int>(nowave::SimulationStatus::NoRoom)
              && NW_STATUS_NO_DEVICE == static_cast<int>(nowave::SimulationStatus::NoDevice)
              && NW_STATUS_COMPUTING == static_cast<int>(nowave::SimulationStatus::Computing)
              && NW_STATUS_READY == static_cast<int>(nowave::SimulationStatus::Ready)
              && NW_STATUS_FAILED == static_cast<int>(nowave::SimulationStatus::Failed));
static_assert(NW_LOG_DEBUG == static_cast<int>(nowave::LogLevel::Debug)
              && NW_LOG_INFO == static_cast<int>(nowave::LogLevel::Info)
              && NW_LOG_WARNING == static_cast<int>(nowave::LogLevel::Warning)
              && NW_LOG_ERROR == static_cast<int>(nowave::LogLevel::Error));
static_assert(NW_DEVICE_DISCRETE_GPU == static_cast<int>(nowave::DeviceKind::DiscreteGpu)
              && NW_DEVICE_INTEGRATED_GPU == static_cast<int>(nowave::DeviceKind::IntegratedGpu)
              && NW_DEVICE_SOFTWARE_GPU == static_cast<int>(nowave::DeviceKind::SoftwareGpu)
              && NW_DEVICE_CPU == static_cast<int>(nowave::DeviceKind::Cpu));
static_assert(NW_MAX_VERTICES <= std::numeric_limits<std::uint32_t>::max(), "indices are 32 bit");
static_assert(NW_MAX_TRIANGLES <= std::numeric_limits<std::size_t>::max() / 3);

/** The opaque engine handle: the C callbacks and the engine they belong to. */
struct nw_engine
{
    struct Callbacks
    {
        nw_status_fn status = nullptr;
        nw_ir_ready_fn irReady = nullptr;
        nw_log_fn log = nullptr;
        void* user = nullptr;
    };

    nw_engine() = default;
    nw_engine(const nw_engine&) = delete;
    nw_engine& operator=(const nw_engine&) = delete;
    /**
     * Stops and joins the simulation thread before the members go: a callback still running on it
     * may use this handle (callbacks, `engine`) until the join returns.
     */
    ~nw_engine() { delete engine; }

    Callbacks currentCallbacks()
    {
        const std::lock_guard<std::mutex> lock(callbackMutex);
        return callbacks;
    }

    std::mutex callbackMutex;
    Callbacks callbacks;
    int32_t numSources = 1;
    int32_t numReceivers = 1;
    std::atomic<bool> threadRunning { false };
    nowave::Engine* engine = nullptr; // owned
};

namespace
{
using namespace nowave;
using namespace nowave::capi;

// ---------------------------------------------------------------------------------- callbacks
struct CallbackFrame
{
    const nw_engine* engine;
    const CallbackFrame* previous;
};
thread_local const CallbackFrame* tlsCallbackFrames = nullptr;

/** Marks the current thread as running a callback of `engine` (nestable). */
class CallbackScope
{
public:
    explicit CallbackScope(const nw_engine* engine) noexcept : frame { engine, tlsCallbackFrames }
    {
        tlsCallbackFrames = &frame;
    }
    ~CallbackScope() { tlsCallbackFrames = frame.previous; }
    CallbackScope(const CallbackScope&) = delete;
    CallbackScope& operator=(const CallbackScope&) = delete;

private:
    CallbackFrame frame;
};

bool insideCallbackOf(const nw_engine* engine) noexcept
{
    for (const CallbackFrame* frame = tlsCallbackFrames; frame != nullptr; frame = frame->previous)
        if (frame->engine == engine)
            return true;
    return false;
}

void fillStatus(const EngineStatus& in, nw_engine_status& out) noexcept
{
    std::memset(&out, 0, sizeof(out));
    out.struct_size = sizeof(nw_engine_status);
    out.status = static_cast<int32_t>(in.status);
    out.fallback_active = in.fallbackActive ? 1 : 0;
    out.ir_truncated = in.irTruncated ? 1 : 0;
    out.active_device_kind = -1;
    if (in.activeDevice)
    {
        out.has_active_device = 1;
        out.active_device_kind = static_cast<int32_t>(in.activeDevice->kind);
        copyText(out.active_device_id, sizeof(out.active_device_id), in.activeDevice->id.str());
        copyText(out.active_device_name, sizeof(out.active_device_name), in.activeDevice->name);
    }
    out.traces = in.traces;
    out.syntheses = in.syntheses;
}

// ----------------------------------------------------------------------------------- arguments
/** Length of an input string, or kNoTerminator without a NUL within NW_MAX_INPUT_STRING bytes. */
std::size_t boundedLength(const char* text) noexcept
{
    return capi::boundedLength(text, NW_MAX_INPUT_STRING);
}

/** Finite and within +-NW_MAX_COORDINATE (false for NaN and Inf). */
bool validCoordinate(float value) noexcept
{
    return std::fabs(value) <= NW_MAX_COORDINATE;
}

/** Within [0, 1] (false for NaN). */
bool validFraction(float value) noexcept
{
    return value >= 0.0f && value <= 1.0f;
}

bool validRate(double rate) noexcept
{
    return std::isfinite(rate) && rate >= NW_MIN_SAMPLE_RATE && rate <= NW_MAX_SAMPLE_RATE;
}

bool validBlockSize(int32_t size) noexcept
{
    return size >= NW_MIN_BLOCK_SIZE && size <= NW_MAX_BLOCK_SIZE;
}

/** Parses a device string (NULL or "" = "auto"); false if it is not a valid DeviceId form. */
bool parseDevice(const char* text, DeviceId& device, std::string_view& error)
{
    device = DeviceId::automatic();
    if (text == nullptr)
        return true;
    const std::size_t length = boundedLength(text);
    if (length == kNoTerminator)
    {
        error = "the device string is not terminated within NW_MAX_INPUT_STRING bytes";
        return false;
    }
    if (length == 0)
        return true;
    const std::optional<DeviceId> parsed = DeviceId::parse(std::string_view(text, length));
    if (!parsed)
    {
        error = "the device must be \"auto\", \"cpu\" or \"gpu:<32 hex digits>\"";
        return false;
    }
    device = *parsed;
    return true;
}

bool toEmitter(const nw_emitter& in, Emitter& out) noexcept
{
    for (int i = 0; i < 3; ++i)
        if (!validCoordinate(in.position[i]) || !validCoordinate(in.direction[i]))
            return false;
    if (in.pattern < NW_PATTERN_OMNIDIRECTIONAL || in.pattern > NW_PATTERN_FIGURE_EIGHT)
        return false;
    out.position = { in.position[0], in.position[1], in.position[2] };
    out.direction = { in.direction[0], in.direction[1], in.direction[2] };
    out.pattern = static_cast<MicrophonePattern>(in.pattern);
    return true;
}

// -------------------------------------------------------------------------------- device list
struct DeviceCache
{
    std::mutex mutex;
    std::vector<DeviceInfo> devices;
    bool valid = false;
};

DeviceCache& deviceCache()
{
    static DeviceCache cache;
    return cache;
}
} // namespace

extern "C" {

// ------------------------------------------------------------------------------------- general
const char* nw_version_string(void) NW_NOEXCEPT
{
    return NOWAVE_VERSION_STRING;
}

const char* nw_result_string(nw_result result) NW_NOEXCEPT
{
    switch (result)
    {
        case NW_OK: return "ok";
        case NW_ERROR_INVALID_ARGUMENT: return "invalid argument";
        case NW_ERROR_INVALID_STATE: return "invalid state";
        case NW_ERROR_OUT_OF_MEMORY: return "out of memory";
        case NW_ERROR_BUFFER_TOO_SMALL: return "buffer too small";
        case NW_ERROR_NOT_FOUND: return "not found";
        case NW_ERROR_NO_DATA: return "no data";
        case NW_ERROR_SIMULATION_FAILED: return "simulation failed";
        case NW_ERROR_INTERNAL: return "internal error";
        default: return "unknown result code";
    }
}

const char* nw_last_error_message(void) NW_NOEXCEPT
{
    return lastErrorMessage();
}

nw_result nw_engine_config_init(nw_engine_config* config) NW_NOEXCEPT
{
    static constexpr const char* fn = "nw_engine_config_init";
    return guarded(fn, [&]() -> nw_result
    {
        if (config == nullptr)
            return invalid(fn, "config is NULL");
        const EngineConfig defaults;
        std::memset(config, 0, sizeof(*config));
        config->struct_size = sizeof(nw_engine_config);
        config->num_sources = defaults.numSources;
        config->num_receivers = defaults.numReceivers;
        config->max_block_size = defaults.maxBlockSize;
        config->sample_rate = defaults.sampleRate;
        config->max_ir_seconds = defaults.maxIrSeconds;
        config->memory_budget_bytes = 0; // the engine default (EngineConfig::memoryBudgetBytes)
        config->normalization = defaults.normalization == NormalizationMode::PerReceiver
                                    ? NW_NORMALIZATION_PER_RECEIVER
                                    : NW_NORMALIZATION_NONE;
        config->cpu_threads = defaults.cpuThreads;
        config->device = nullptr;
        return NW_OK;
    });
}

nw_result nw_simulation_settings_init(nw_simulation_settings* settings) NW_NOEXCEPT
{
    static constexpr const char* fn = "nw_simulation_settings_init";
    return guarded(fn, [&]() -> nw_result
    {
        if (settings == nullptr)
            return invalid(fn, "settings is NULL");
        const SimulationSettings defaults;
        std::memset(settings, 0, sizeof(*settings));
        settings->struct_size = sizeof(nw_simulation_settings);
        settings->rays = defaults.rays;
        settings->bounces = defaults.bounces;
        return NW_OK;
    });
}

// ------------------------------------------------------------------------------------- devices
nw_result nw_device_count(int32_t* count) NW_NOEXCEPT
{
    static constexpr const char* fn = "nw_device_count";
    return guarded(fn, [&]() -> nw_result
    {
        if (count == nullptr)
            return invalid(fn, "count is NULL");
        std::vector<DeviceInfo> devices = Engine::listDevices();
        DeviceCache& cache = deviceCache();
        const std::lock_guard<std::mutex> lock(cache.mutex);
        cache.devices = std::move(devices);
        cache.valid = true;
        *count = static_cast<int32_t>(cache.devices.size());
        return NW_OK;
    });
}

nw_result nw_device_info(int32_t index, nw_device_properties* properties) NW_NOEXCEPT
{
    static constexpr const char* fn = "nw_device_info";
    return guarded(fn, [&]() -> nw_result
    {
        if (properties == nullptr)
            return invalid(fn, "properties is NULL");
        if (properties->struct_size != sizeof(nw_device_properties))
            return invalid(fn, "properties->struct_size is not sizeof(nw_device_properties)");
        if (index < 0)
            return invalid(fn, "index is negative");
        DeviceCache& cache = deviceCache();
        const std::lock_guard<std::mutex> lock(cache.mutex);
        if (!cache.valid)
        {
            cache.devices = Engine::listDevices();
            cache.valid = true;
        }
        if (static_cast<std::size_t>(index) >= cache.devices.size())
            return invalid(fn, "index is not below the device count");
        const DeviceInfo& device = cache.devices[static_cast<std::size_t>(index)];
        std::memset(properties, 0, sizeof(*properties));
        properties->struct_size = sizeof(nw_device_properties);
        properties->kind = static_cast<int32_t>(device.kind);
        copyText(properties->id, sizeof(properties->id), device.id.str());
        copyText(properties->name, sizeof(properties->name), device.name);
        return NW_OK;
    });
}

// -------------------------------------------------------------------------------- room presets
nw_result nw_room_preset_count(int32_t* count) NW_NOEXCEPT
{
    static constexpr const char* fn = "nw_room_preset_count";
    return guarded(fn, [&]() -> nw_result
    {
        if (count == nullptr)
            return invalid(fn, "count is NULL");
        *count = static_cast<int32_t>(RoomPresets::getAll().size());
        return NW_OK;
    });
}

nw_result nw_room_preset_key(int32_t index, const char** key) NW_NOEXCEPT
{
    static constexpr const char* fn = "nw_room_preset_key";
    return guarded(fn, [&]() -> nw_result
    {
        if (key == nullptr)
            return invalid(fn, "key is NULL");
        const auto& presets = RoomPresets::getAll();
        if (index < 0 || static_cast<std::size_t>(index) >= presets.size())
            return invalid(fn, "index is not below the preset count");
        *key = presets[static_cast<std::size_t>(index)].key;
        return NW_OK;
    });
}

// -------------------------------------------------------------------------------------- engine
nw_result nw_engine_create(const nw_engine_config* config, nw_engine** engine) NW_NOEXCEPT
{
    static constexpr const char* fn = "nw_engine_create";
    if (engine != nullptr)
        *engine = nullptr;
    return guarded(fn, [&]() -> nw_result
    {
        if (engine == nullptr)
            return invalid(fn, "engine is NULL");
        if (config == nullptr)
            return invalid(fn, "config is NULL");
        if (config->struct_size != sizeof(nw_engine_config))
            return invalid(fn, "config->struct_size is not sizeof(nw_engine_config)");
        if (config->num_sources < 1 || config->num_sources > NW_MAX_SOURCES)
            return invalid(fn, "config->num_sources must be 1 .. NW_MAX_SOURCES");
        if (config->num_receivers < 1 || config->num_receivers > NW_MAX_RECEIVERS)
            return invalid(fn, "config->num_receivers must be 1 .. NW_MAX_RECEIVERS");
        if (!validBlockSize(config->max_block_size))
            return invalid(fn, "config->max_block_size must be NW_MIN_BLOCK_SIZE .. NW_MAX_BLOCK_SIZE");
        if (!validRate(config->sample_rate))
            return invalid(fn, "config->sample_rate must be finite, NW_MIN_SAMPLE_RATE .. NW_MAX_SAMPLE_RATE");
        if (!(config->max_ir_seconds > 0.0 && config->max_ir_seconds <= NW_MAX_IR_SECONDS))
            return invalid(fn, "config->max_ir_seconds must be in (0, NW_MAX_IR_SECONDS]");
        if (config->memory_budget_bytes != 0
            && (config->memory_budget_bytes < NW_MIN_MEMORY_BUDGET
                || config->memory_budget_bytes > std::numeric_limits<std::size_t>::max()))
            return invalid(fn, "config->memory_budget_bytes must be 0 or at least NW_MIN_MEMORY_BUDGET");
        if (config->normalization != NW_NORMALIZATION_NONE && config->normalization != NW_NORMALIZATION_PER_RECEIVER)
            return invalid(fn, "config->normalization is not an nw_normalization value");
        if (config->cpu_threads < 0 || config->cpu_threads > NW_MAX_CPU_THREADS)
            return invalid(fn, "config->cpu_threads must be 0 .. NW_MAX_CPU_THREADS");
        DeviceId device;
        std::string_view deviceError;
        if (!parseDevice(config->device, device, deviceError))
            return invalid(fn, deviceError);

        auto handle = std::make_unique<nw_engine>();
        nw_engine* const raw = handle.get();
        handle->numSources = config->num_sources;
        handle->numReceivers = config->num_receivers;

        EngineConfig engineConfig;
        engineConfig.sampleRate = config->sample_rate;
        engineConfig.maxBlockSize = config->max_block_size;
        engineConfig.numSources = config->num_sources;
        engineConfig.numReceivers = config->num_receivers;
        engineConfig.maxIrSeconds = config->max_ir_seconds;
        if (config->memory_budget_bytes != 0)
            engineConfig.memoryBudgetBytes = static_cast<std::size_t>(config->memory_budget_bytes);
        engineConfig.normalization = config->normalization == NW_NORMALIZATION_NONE ? NormalizationMode::None
                                                                                    : NormalizationMode::PerReceiver;
        engineConfig.device = device;
        engineConfig.cpuThreads = config->cpu_threads;
        // The handle outlives the engine (~nw_engine deletes it first), so `raw` stays valid.
        engineConfig.log = [raw](LogLevel level, std::string_view message)
        {
            const nw_engine::Callbacks callbacks = raw->currentCallbacks();
            if (callbacks.log == nullptr)
                return;
            const std::string text(message); // NUL-terminated
            const CallbackScope scope(raw);
            callbacks.log(raw, static_cast<int32_t>(level), text.c_str(), callbacks.user);
        };
        try
        {
            handle->engine = new Engine(std::move(engineConfig));
        }
        catch (const std::invalid_argument& exception)
        {
            return fail(NW_ERROR_INVALID_ARGUMENT, { fn, ": ", exception.what() });
        }
        handle->engine->setCallbacks(
            [raw](const EngineStatus& status)
            {
                const nw_engine::Callbacks callbacks = raw->currentCallbacks();
                if (callbacks.status == nullptr)
                    return;
                nw_engine_status out;
                fillStatus(status, out);
                const CallbackScope scope(raw);
                callbacks.status(raw, &out, callbacks.user);
            },
            [raw](std::shared_ptr<const ImpulseResponseSet> irs)
            {
                const nw_engine::Callbacks callbacks = raw->currentCallbacks();
                if (callbacks.irReady == nullptr || irs == nullptr)
                    return;
                const CallbackScope scope(raw);
                callbacks.irReady(raw, irs->length, irs->sampleRate, callbacks.user);
            });
        *engine = handle.release();
        return NW_OK;
    });
}

nw_result nw_engine_destroy(nw_engine* engine) NW_NOEXCEPT
{
    static constexpr const char* fn = "nw_engine_destroy";
    return guarded(fn, [&]() -> nw_result
    {
        if (engine == nullptr)
            return NW_OK;
        if (insideCallbackOf(engine))
            return invalidState(fn, "not possible from a callback of this engine (it is still running)");
        delete engine; // stops and joins the simulation thread first (~nw_engine)
        return NW_OK;
    });
}

nw_result nw_engine_set_mesh(nw_engine* engine, const float* vertices, size_t num_vertices, const uint32_t* indices,
                             size_t num_indices, const uint32_t* material_per_triangle, const nw_material* materials,
                             size_t num_materials) NW_NOEXCEPT
{
    static constexpr const char* fn = "nw_engine_set_mesh";
    return guarded(fn, [&]() -> nw_result
    {
        if (engine == nullptr)
            return invalid(fn, "engine is NULL");
        if (vertices == nullptr)
            return invalid(fn, "vertices is NULL");
        if (indices == nullptr)
            return invalid(fn, "indices is NULL");
        // Counts first: nothing is read through a pointer before its count is known to be sane.
        if (num_vertices == 0 || num_vertices > NW_MAX_VERTICES)
            return invalid(fn, "num_vertices must be 1 .. NW_MAX_VERTICES");
        if (num_indices == 0 || num_indices % 3 != 0)
            return invalid(fn, "num_indices must be a positive multiple of 3");
        const std::size_t numTriangles = num_indices / 3;
        if (numTriangles > NW_MAX_TRIANGLES)
            return invalid(fn, "more than NW_MAX_TRIANGLES triangles");
        if (num_materials > NW_MAX_MATERIALS)
            return invalid(fn, "num_materials is above NW_MAX_MATERIALS");
        if (num_materials > 0 && materials == nullptr)
            return invalid(fn, "materials is NULL but num_materials is not 0");

        for (std::size_t i = 0; i < num_vertices * 3; ++i)
            if (!validCoordinate(vertices[i]))
                return invalid(fn, "vertex " + std::to_string(i / 3)
                                       + " is not finite or outside +-NW_MAX_COORDINATE");
        for (std::size_t i = 0; i < num_indices; ++i)
            if (indices[i] >= num_vertices)
                return invalid(fn, "index " + std::to_string(i) + " is not below num_vertices");
        if (material_per_triangle != nullptr)
            for (std::size_t t = 0; t < numTriangles; ++t)
                if (material_per_triangle[t] >= num_materials)
                    return invalid(fn, "material of triangle " + std::to_string(t) + " is not below num_materials");
        for (std::size_t m = 0; m < num_materials; ++m)
        {
            bool valid = validFraction(materials[m].scattering);
            for (int band = 0; band < NW_BAND_COUNT; ++band)
                valid = valid && validFraction(materials[m].absorption[band]);
            if (!valid)
                return invalid(fn, "material " + std::to_string(m)
                                       + " has an absorption or scattering outside 0 .. 1 (or NaN)");
        }

        auto mesh = std::make_shared<RoomMesh>();
        mesh->name = "C API mesh";
        mesh->vertices.resize(num_vertices);
        for (std::size_t v = 0; v < num_vertices; ++v)
            mesh->vertices[v].position = { vertices[3 * v], vertices[3 * v + 1], vertices[3 * v + 2] };
        mesh->triangles.resize(numTriangles);
        for (std::size_t t = 0; t < numTriangles; ++t)
            mesh->triangles[t] = Triangle { indices[3 * t], indices[3 * t + 1], indices[3 * t + 2],
                                            material_per_triangle != nullptr ? material_per_triangle[t] : 0u };
        mesh->materials.resize(num_materials);
        for (std::size_t m = 0; m < num_materials; ++m)
        {
            AcousticMaterial& material = mesh->materials[m];
            material.name = "Material " + std::to_string(m);
            for (int band = 0; band < NW_BAND_COUNT; ++band)
                material.absorption[static_cast<std::size_t>(band)] = materials[m].absorption[band];
            material.scattering = materials[m].scattering;
        }
        mesh->recomputeBounds();
        mesh->recomputeNormals();
        engine->engine->setScene(std::move(mesh));
        return NW_OK;
    });
}

nw_result nw_engine_set_scene(nw_engine* engine, const nw_scene* scene) NW_NOEXCEPT
{
    static constexpr const char* fn = "nw_engine_set_scene";
    return guarded(fn, [&]() -> nw_result
    {
        if (engine == nullptr)
            return invalid(fn, "engine is NULL");
        if (scene == nullptr)
            return invalid(fn, "scene is NULL");
        if (!scene->built || scene->built->mesh == nullptr)
            return invalidState(fn, "the scene has no current build (call nw_scene_build() after the last change)");
        // The built mesh is immutable and shared: later changes or builds of the scene replace the
        // scene's pointer and never touch the engine's mesh.
        engine->engine->setScene(scene->built->mesh);
        return NW_OK;
    });
}

nw_result nw_engine_load_room_preset(nw_engine* engine, const char* key) NW_NOEXCEPT
{
    static constexpr const char* fn = "nw_engine_load_room_preset";
    return guarded(fn, [&]() -> nw_result
    {
        if (engine == nullptr)
            return invalid(fn, "engine is NULL");
        if (key == nullptr)
            return invalid(fn, "key is NULL");
        const std::size_t length = boundedLength(key);
        if (length == kNoTerminator)
            return invalid(fn, "key is not terminated within NW_MAX_INPUT_STRING bytes");
        const std::string_view name(key, length);
        const std::optional<RoomPresetId> id = RoomPresets::fromKey(name);
        if (!id)
            return fail(NW_ERROR_NOT_FOUND, { fn, ": unknown room preset \"", name, "\"" });
        std::shared_ptr<RoomMesh> mesh = RoomPresets::createMesh(*id);
        if (mesh == nullptr || !mesh->isValid())
            return fail(NW_ERROR_INTERNAL, { fn, ": the preset \"", name, "\" has no mesh" });
        engine->engine->setScene(std::move(mesh));
        return NW_OK;
    });
}

nw_result nw_engine_set_emitters(nw_engine* engine, const nw_emitter* sources, int32_t num_sources,
                                 const nw_emitter* receivers, int32_t num_receivers) NW_NOEXCEPT
{
    static constexpr const char* fn = "nw_engine_set_emitters";
    return guarded(fn, [&]() -> nw_result
    {
        if (engine == nullptr)
            return invalid(fn, "engine is NULL");
        if (sources == nullptr || receivers == nullptr)
            return invalid(fn, "sources or receivers is NULL");
        if (num_sources < 1 || num_sources > engine->numSources)
            return invalid(fn, "num_sources must be 1 .. config.num_sources");
        if (num_receivers < 1 || num_receivers > engine->numReceivers)
            return invalid(fn, "num_receivers must be 1 .. config.num_receivers");
        std::array<Emitter, NW_MAX_SOURCES> sourceList {};
        std::array<Emitter, NW_MAX_RECEIVERS> receiverList {};
        for (int32_t i = 0; i < num_sources; ++i)
            if (!toEmitter(sources[i], sourceList[static_cast<std::size_t>(i)]))
                return invalid(fn, "source " + std::to_string(i)
                                       + " has a non-finite or too large coordinate or an unknown pattern");
        for (int32_t i = 0; i < num_receivers; ++i)
            if (!toEmitter(receivers[i], receiverList[static_cast<std::size_t>(i)]))
                return invalid(fn, "receiver " + std::to_string(i)
                                       + " has a non-finite or too large coordinate or an unknown pattern");
        if (!engine->engine->setEmitters(std::span<const Emitter>(sourceList.data(), static_cast<std::size_t>(num_sources)),
                                         std::span<const Emitter>(receiverList.data(), static_cast<std::size_t>(num_receivers))))
            return fail(NW_ERROR_INTERNAL, { fn, ": the engine rejected the emitters" });
        return NW_OK;
    });
}

nw_result nw_engine_set_emitters_slotted(nw_engine* engine, const nw_emitter* sources, int32_t num_sources,
                                         const nw_emitter* receivers, int32_t num_receivers,
                                         const nw_source_slot* slots) NW_NOEXCEPT
{
    static constexpr const char* fn = "nw_engine_set_emitters_slotted";
    return guarded(fn, [&]() -> nw_result
    {
        if (engine == nullptr)
            return invalid(fn, "engine is NULL");
        if (sources == nullptr || receivers == nullptr || slots == nullptr)
            return invalid(fn, "sources, receivers or slots is NULL");
        if (num_sources < 1 || num_sources > engine->numSources)
            return invalid(fn, "num_sources must be 1 .. config.num_sources");
        if (num_receivers < 1 || num_receivers > engine->numReceivers)
            return invalid(fn, "num_receivers must be 1 .. config.num_receivers");
        std::array<Emitter, NW_MAX_SOURCES> sourceList {};
        std::array<Emitter, NW_MAX_RECEIVERS> receiverList {};
        std::array<SourceSlot, NW_MAX_SOURCES> slotList {};
        bool anyActive = false;
        for (int32_t i = 0; i < num_sources; ++i)
        {
            if (!toEmitter(sources[i], sourceList[static_cast<std::size_t>(i)]))
                return invalid(fn, "source " + std::to_string(i)
                                       + " has a non-finite or too large coordinate or an unknown pattern");
            const nw_source_slot& slot = slots[i];
            if (slot.active != 0 && slot.active != 1)
                return invalid(fn, "slot " + std::to_string(i) + ": active must be 0 or 1");
            if (slot.group < 0 || slot.group >= NW_MAX_SOURCES)
                return invalid(fn, "slot " + std::to_string(i) + ": group must be 0 .. NW_MAX_SOURCES - 1");
            slotList[static_cast<std::size_t>(i)] = SourceSlot { slot.active == 1, static_cast<std::uint8_t>(slot.group) };
            anyActive = anyActive || slot.active == 1;
        }
        if (!anyActive)
            return invalid(fn, "at least one slot must be active");
        for (int32_t i = 0; i < num_receivers; ++i)
            if (!toEmitter(receivers[i], receiverList[static_cast<std::size_t>(i)]))
                return invalid(fn, "receiver " + std::to_string(i)
                                       + " has a non-finite or too large coordinate or an unknown pattern");
        const auto count = static_cast<std::size_t>(num_sources);
        if (!engine->engine->setEmitters(std::span<const Emitter>(sourceList.data(), count),
                                         std::span<const Emitter>(receiverList.data(), static_cast<std::size_t>(num_receivers)),
                                         std::span<const SourceSlot>(slotList.data(), count)))
            return fail(NW_ERROR_INTERNAL, { fn, ": the engine rejected the emitters" });
        return NW_OK;
    });
}

nw_result nw_engine_set_settings(nw_engine* engine, const nw_simulation_settings* settings) NW_NOEXCEPT
{
    static constexpr const char* fn = "nw_engine_set_settings";
    return guarded(fn, [&]() -> nw_result
    {
        if (engine == nullptr)
            return invalid(fn, "engine is NULL");
        if (settings == nullptr)
            return invalid(fn, "settings is NULL");
        if (settings->struct_size != sizeof(nw_simulation_settings))
            return invalid(fn, "settings->struct_size is not sizeof(nw_simulation_settings)");
        if (settings->rays < NW_MIN_RAYS || settings->rays > NW_MAX_RAYS)
            return invalid(fn, "settings->rays must be NW_MIN_RAYS .. NW_MAX_RAYS");
        if (settings->bounces < 0 || settings->bounces > NW_MAX_BOUNCES)
            return invalid(fn, "settings->bounces must be 0 .. NW_MAX_BOUNCES");
        SimulationSettings converted;
        converted.rays = settings->rays;
        converted.bounces = settings->bounces;
        converted.recordRayPaths = false; // ray paths are not part of the C API
        engine->engine->setSettings(converted);
        return NW_OK;
    });
}

nw_result nw_engine_set_callbacks(nw_engine* engine, nw_status_fn status_fn, nw_ir_ready_fn ir_ready_fn,
                                  nw_log_fn log_fn, void* user) NW_NOEXCEPT
{
    static constexpr const char* fn = "nw_engine_set_callbacks";
    return guarded(fn, [&]() -> nw_result
    {
        if (engine == nullptr)
            return invalid(fn, "engine is NULL");
        const std::lock_guard<std::mutex> lock(engine->callbackMutex);
        engine->callbacks = { status_fn, ir_ready_fn, log_fn, user };
        return NW_OK;
    });
}

nw_result nw_engine_start(nw_engine* engine) NW_NOEXCEPT
{
    static constexpr const char* fn = "nw_engine_start";
    return guarded(fn, [&]() -> nw_result
    {
        if (engine == nullptr)
            return invalid(fn, "engine is NULL");
        if (!engine->engine->start())
            return invalidState(fn, "the simulation thread could not start (nw_engine_simulate() is running?)");
        engine->threadRunning.store(true, std::memory_order_release);
        return NW_OK;
    });
}

nw_result nw_engine_stop(nw_engine* engine) NW_NOEXCEPT
{
    static constexpr const char* fn = "nw_engine_stop";
    return guarded(fn, [&]() -> nw_result
    {
        if (engine == nullptr)
            return invalid(fn, "engine is NULL");
        if (!engine->engine->stop())
            return invalidState(fn, "not possible from a callback on the simulation thread (it would wait for itself)");
        engine->threadRunning.store(false, std::memory_order_release);
        return NW_OK;
    });
}

nw_result nw_engine_simulate(nw_engine* engine) NW_NOEXCEPT
{
    static constexpr const char* fn = "nw_engine_simulate";
    return guarded(fn, [&]() -> nw_result
    {
        if (engine == nullptr)
            return invalid(fn, "engine is NULL");
        if (insideCallbackOf(engine))
            return invalidState(fn, "not possible from a callback of this engine");
        if (engine->threadRunning.load(std::memory_order_acquire))
            return invalidState(fn, "not possible while the simulation thread runs (nw_engine_stop() first)");
        const SimulationResult result = engine->engine->simulate();
        if (result.status == SimulationStatus::Ready)
            return NW_OK;
        return fail(NW_ERROR_SIMULATION_FAILED, { fn, ": ", result.error });
    });
}

nw_result nw_engine_prepare(nw_engine* engine, double sample_rate, int32_t max_block_size) NW_NOEXCEPT
{
    static constexpr const char* fn = "nw_engine_prepare";
    return guarded(fn, [&]() -> nw_result
    {
        if (engine == nullptr)
            return invalid(fn, "engine is NULL");
        if (!validRate(sample_rate))
            return invalid(fn, "sample_rate must be finite, NW_MIN_SAMPLE_RATE .. NW_MAX_SAMPLE_RATE");
        if (!validBlockSize(max_block_size))
            return invalid(fn, "max_block_size must be NW_MIN_BLOCK_SIZE .. NW_MAX_BLOCK_SIZE");
        if (!engine->engine->prepare(sample_rate, max_block_size))
            return fail(NW_ERROR_INTERNAL, { fn, ": the convolver could not be prepared" });
        return NW_OK;
    });
}

// Real-time: no allocation, no lock, no exception (Engine::process/reset are noexcept).
nw_result nw_engine_process(nw_engine* engine, const float* const* inputs, float* const* outputs,
                            int32_t num_samples) NW_NOEXCEPT
{
    static constexpr const char* fn = "nw_engine_process";
    if (engine == nullptr)
        return invalid(fn, "engine is NULL");
    if (inputs == nullptr || outputs == nullptr)
        return invalid(fn, "inputs or outputs is NULL");
    if (num_samples < 0)
        return invalid(fn, "num_samples is negative");
    for (int32_t s = 0; s < engine->numSources; ++s)
        if (inputs[s] == nullptr)
            return invalid(fn, "an input channel pointer is NULL");
    for (int32_t r = 0; r < engine->numReceivers; ++r)
        if (outputs[r] == nullptr)
            return invalid(fn, "an output channel pointer is NULL");
    engine->engine->process(inputs, outputs, num_samples);
    return NW_OK;
}

nw_result nw_engine_reset(nw_engine* engine) NW_NOEXCEPT
{
    if (engine == nullptr)
        return invalid("nw_engine_reset", "engine is NULL");
    engine->engine->reset();
    return NW_OK;
}

nw_result nw_engine_get_tail_seconds(const nw_engine* engine, double* seconds) NW_NOEXCEPT
{
    static constexpr const char* fn = "nw_engine_get_tail_seconds";
    if (engine == nullptr)
        return invalid(fn, "engine is NULL");
    if (seconds == nullptr)
        return invalid(fn, "seconds is NULL");
    *seconds = engine->engine->tailSeconds();
    return NW_OK;
}

nw_result nw_engine_get_ir(const nw_engine* engine, int32_t source, int32_t receiver, float* destination,
                           size_t capacity, size_t* length) NW_NOEXCEPT
{
    static constexpr const char* fn = "nw_engine_get_ir";
    return guarded(fn, [&]() -> nw_result
    {
        if (engine == nullptr)
            return invalid(fn, "engine is NULL");
        if (length == nullptr)
            return invalid(fn, "length is NULL");
        if (source < 0 || source >= engine->numSources)
            return invalid(fn, "source must be 0 .. config.num_sources - 1");
        if (receiver < 0 || receiver >= engine->numReceivers)
            return invalid(fn, "receiver must be 0 .. config.num_receivers - 1");
        const std::shared_ptr<const ImpulseResponseSet> irs = engine->engine->impulseResponses();
        if (irs == nullptr || irs->empty())
        {
            *length = 0;
            return fail(NW_ERROR_NO_DATA, { fn, ": no impulse responses yet (nw_engine_simulate() or nw_engine_start())" });
        }
        if (source >= irs->numSources || receiver >= irs->numReceivers)
            return fail(NW_ERROR_INTERNAL, { fn, ": the impulse responses do not match the configuration" });
        const auto samples = static_cast<std::size_t>(irs->length);
        *length = samples;
        if (destination == nullptr)
            return NW_OK;
        if (capacity < samples)
            return fail(NW_ERROR_BUFFER_TOO_SMALL, { fn, ": capacity is below the impulse response length" });
        std::memcpy(destination, irs->path(receiver, source), samples * sizeof(float));
        return NW_OK;
    });
}

nw_result nw_engine_get_status(const nw_engine* engine, nw_engine_status* status) NW_NOEXCEPT
{
    static constexpr const char* fn = "nw_engine_get_status";
    return guarded(fn, [&]() -> nw_result
    {
        if (engine == nullptr)
            return invalid(fn, "engine is NULL");
        if (status == nullptr)
            return invalid(fn, "status is NULL");
        if (status->struct_size != sizeof(nw_engine_status))
            return invalid(fn, "status->struct_size is not sizeof(nw_engine_status)");
        fillStatus(engine->engine->status(), *status);
        return NW_OK;
    });
}

nw_result nw_engine_set_device(nw_engine* engine, const char* device_id) NW_NOEXCEPT
{
    static constexpr const char* fn = "nw_engine_set_device";
    return guarded(fn, [&]() -> nw_result
    {
        if (engine == nullptr)
            return invalid(fn, "engine is NULL");
        DeviceId device;
        std::string_view error;
        if (!parseDevice(device_id, device, error))
            return invalid(fn, error);
        if (!engine->engine->setDevice(device))
            return fail(NW_ERROR_NOT_FOUND,
                        { fn, ": device ", device.str(), " is not available; the automatic choice is used meanwhile" });
        return NW_OK;
    });
}

} // extern "C"
