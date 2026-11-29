/*
 * NoWave C API (prefix nw_): room simulation and zero-latency convolution behind a plain C11
 * interface over nowave::Engine (phase-1 plan P10).
 *
 * No ABI or API stability before NoWave 2.0 (decision P1-Q7): structs carry struct_size, which
 * must equal sizeof() of the struct in this header, so a header/library mismatch is reported as
 * NW_ERROR_INVALID_ARGUMENT instead of silently misreading memory.
 *
 * Conventions
 * - Every function returning nw_result checks all arguments (null pointers, struct_size, counts,
 *   indices, NaN/Inf, ranges) and changes nothing if one is invalid.
 * - No C++ exception crosses this interface: out of memory gives NW_ERROR_OUT_OF_MEMORY, any other
 *   exception NW_ERROR_INTERNAL.
 * - On an error, nw_last_error_message() describes it. The message is per thread and is only
 *   meaningful directly after a call that returned an error (successful calls leave it as it is).
 * - Strings are UTF-8 and NUL-terminated. Input strings longer than NW_MAX_INPUT_STRING bytes are
 *   rejected.
 *
 * Threads
 * - nw_engine_process(), nw_engine_reset() and nw_engine_get_tail_seconds() are real-time safe:
 *   they never allocate, lock or wait. They belong to the audio thread.
 * - nw_engine_prepare() must not run concurrently with nw_engine_process() or nw_engine_reset().
 * - nw_engine_start(), nw_engine_stop(), nw_engine_simulate() and nw_engine_prepare() are called
 *   from one control thread at a time. All other engine functions may be called from any
 *   non-real-time thread.
 * - Callbacks run on the engine's simulation thread (after nw_engine_start()); during
 *   nw_engine_simulate() and nw_engine_prepare() without a running thread they run on the calling
 *   thread. A callback may call any function of its engine except nw_engine_destroy() and
 *   nw_engine_simulate() (both NW_ERROR_INVALID_STATE, the engine stays valid); nw_engine_stop()
 *   from a callback on the simulation thread gives NW_ERROR_INVALID_STATE as well. To be sure that
 *   no callback runs any more, call nw_engine_stop() (or nw_engine_destroy()).
 */
#ifndef NOWAVE_NOWAVE_H
#define NOWAVE_NOWAVE_H

#include <stddef.h>
#include <stdint.h>

/* NW_API: NW_STATIC for the static library (NoWave::c), NW_BUILDING_SHARED while building the
 * shared library (NoWave::c_shared); consumers of the shared library define neither. */
#if defined(NW_STATIC)
#define NW_API
#elif defined(_WIN32) || defined(__CYGWIN__)
#if defined(NW_BUILDING_SHARED)
#define NW_API __declspec(dllexport)
#else
#define NW_API __declspec(dllimport)
#endif
#elif defined(__GNUC__) || defined(__clang__)
#define NW_API __attribute__((visibility("default")))
#else
#define NW_API
#endif

/* NW_NOEXCEPT: in C++ every nw_ function is noexcept (no exception crosses the interface). */
#if defined(__cplusplus)
#define NW_NOEXCEPT noexcept
#else
#define NW_NOEXCEPT
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* ------------------------------------------------------------------------------------ limits */
#define NW_MAX_SOURCES 8
#define NW_MAX_RECEIVERS 8
#define NW_BAND_COUNT 6 /* octave bands 125, 250, 500, 1000, 2000, 4000 Hz */
#define NW_MIN_SAMPLE_RATE 44100.0
#define NW_MAX_SAMPLE_RATE 192000.0
#define NW_MIN_BLOCK_SIZE 1
#define NW_MAX_BLOCK_SIZE 8192
#define NW_MAX_IR_SECONDS 10.0
#define NW_MIN_RAYS 128
#define NW_DEFAULT_RAYS 1024
#define NW_MAX_RAYS 8192
#define NW_DEFAULT_BOUNCES 10
#define NW_MAX_BOUNCES 16
#define NW_MAX_CPU_THREADS 64
#define NW_MAX_TRIANGLES 5000000u
#define NW_MAX_VERTICES 15000000u
#define NW_MAX_MATERIALS 65536u
#define NW_MAX_COORDINATE 1.0e6f            /* metres; positions and directions per axis */
#define NW_MIN_MEMORY_BUDGET (1024u * 1024u) /* bytes; 0 selects the default of 1 GiB */
#define NW_MAX_INPUT_STRING 256              /* bytes including the terminating NUL */
#define NW_DEVICE_ID_SIZE 48                 /* "auto", "cpu" or "gpu:" + 32 hex digits, NUL */
#define NW_DEVICE_NAME_SIZE 256

/* ------------------------------------------------------------------------------ result codes */
typedef int32_t nw_result;
enum nw_result_code
{
    NW_OK = 0,
    NW_ERROR_INVALID_ARGUMENT = -1, /* null pointer, wrong struct_size, value out of range */
    NW_ERROR_INVALID_STATE = -2,    /* not possible now (e.g. destroy from its own callback) */
    NW_ERROR_OUT_OF_MEMORY = -3,
    NW_ERROR_BUFFER_TOO_SMALL = -4, /* the required size is reported, nothing is copied */
    NW_ERROR_NOT_FOUND = -5,        /* unknown room preset, device not available */
    NW_ERROR_NO_DATA = -6,          /* no impulse response yet */
    NW_ERROR_SIMULATION_FAILED = -7, /* see nw_engine_get_status() and nw_last_error_message() */
    NW_ERROR_INTERNAL = -8          /* unexpected internal error (an exception was caught) */
};

/* ------------------------------------------------------------------------------------- enums */
enum nw_pattern
{
    NW_PATTERN_OMNIDIRECTIONAL = 0,
    NW_PATTERN_CARDIOID = 1,
    NW_PATTERN_SUPERCARDIOID = 2,
    NW_PATTERN_FIGURE_EIGHT = 3
};

enum nw_simulation_status
{
    NW_STATUS_IDLE = 0,      /* not simulated yet */
    NW_STATUS_NO_ROOM = 1,   /* no valid room (nw_engine_set_mesh / nw_engine_load_room_preset) */
    NW_STATUS_NO_DEVICE = 2, /* no compute device */
    NW_STATUS_COMPUTING = 3,
    NW_STATUS_READY = 4,     /* the last pass produced impulse responses */
    NW_STATUS_FAILED = 5
};

enum nw_log_level
{
    NW_LOG_DEBUG = 0,
    NW_LOG_INFO = 1,
    NW_LOG_WARNING = 2,
    NW_LOG_ERROR = 3
};

enum nw_device_kind
{
    NW_DEVICE_DISCRETE_GPU = 0,
    NW_DEVICE_INTEGRATED_GPU = 1,
    NW_DEVICE_SOFTWARE_GPU = 2, /* Vulkan on the CPU (lavapipe, SwiftShader) */
    NW_DEVICE_CPU = 3           /* NoWave's own CPU raytracer, always available */
};

enum nw_normalization
{
    NW_NORMALIZATION_NONE = 0,         /* energy as simulated */
    NW_NORMALIZATION_PER_RECEIVER = 1  /* per receiver: sum over sources of ||h||^2 = 1 */
};

/* ------------------------------------------------------------------------------------ structs */
typedef struct nw_engine nw_engine; /* opaque */

typedef struct nw_engine_config
{
    uint32_t struct_size;         /* sizeof(nw_engine_config) */
    int32_t num_sources;          /* audio inputs, 1 .. NW_MAX_SOURCES */
    int32_t num_receivers;        /* audio outputs, 1 .. NW_MAX_RECEIVERS */
    int32_t max_block_size;       /* NW_MIN_BLOCK_SIZE .. NW_MAX_BLOCK_SIZE */
    double sample_rate;           /* NW_MIN_SAMPLE_RATE .. NW_MAX_SAMPLE_RATE */
    double max_ir_seconds;        /* (0, NW_MAX_IR_SECONDS] */
    uint64_t memory_budget_bytes; /* 0 = 1 GiB, otherwise >= NW_MIN_MEMORY_BUDGET */
    int32_t normalization;        /* enum nw_normalization */
    int32_t cpu_threads;          /* CPU raytracer threads, 0 = default, .. NW_MAX_CPU_THREADS */
    const char* device;           /* NULL or "" = "auto", "cpu", "gpu:<32 hex digits>" */
} nw_engine_config;

typedef struct nw_simulation_settings
{
    uint32_t struct_size; /* sizeof(nw_simulation_settings) */
    int32_t rays;         /* rays per source, NW_MIN_RAYS .. NW_MAX_RAYS */
    int32_t bounces;      /* reflections per ray, 0 .. NW_MAX_BOUNCES */
} nw_simulation_settings;

typedef struct nw_material
{
    float absorption[NW_BAND_COUNT]; /* energy absorption per octave band, 0 .. 1 */
    float scattering;                /* diffusely scattered share of the reflection, 0 .. 1 */
} nw_material;

typedef struct nw_emitter
{
    float position[3];  /* metres */
    float direction[3]; /* main axis of the pattern, need not be unit length (zero = -Z) */
    int32_t pattern;    /* enum nw_pattern */
} nw_emitter;

typedef struct nw_engine_status
{
    uint32_t struct_size;                          /* sizeof(nw_engine_status) */
    int32_t status;                                /* enum nw_simulation_status */
    int32_t fallback_active;                       /* 1: the CPU runs although another device was wanted */
    int32_t ir_truncated;                          /* 1: the current IR was shortened (length cap, budget) */
    int32_t has_active_device;                     /* 0 before the first pass */
    int32_t active_device_kind;                    /* enum nw_device_kind; -1 before the first pass */
    char active_device_id[NW_DEVICE_ID_SIZE];      /* "" before the first pass */
    char active_device_name[NW_DEVICE_NAME_SIZE];  /* "" before the first pass */
    uint64_t traces;                               /* completed raytraces */
    uint64_t syntheses;                            /* completed IR syntheses */
} nw_engine_status;

typedef struct nw_device_properties
{
    uint32_t struct_size;            /* sizeof(nw_device_properties) */
    int32_t kind;                    /* enum nw_device_kind */
    char id[NW_DEVICE_ID_SIZE];      /* for nw_engine_config.device and nw_engine_set_device() */
    char name[NW_DEVICE_NAME_SIZE];  /* display name */
} nw_device_properties;

/* ---------------------------------------------------------------------------------- callbacks */
/* Final status of every simulation pass (Ready, Failed, ...). */
typedef void (*nw_status_fn)(nw_engine* engine, const nw_engine_status* status, void* user);
/* New impulse responses are active; nw_engine_get_ir() returns them from inside the callback. */
typedef void (*nw_ir_ready_fn)(nw_engine* engine, int32_t length, double sample_rate, void* user);
/* A log message (enum nw_log_level); may come from any non-real-time thread. */
typedef void (*nw_log_fn)(nw_engine* engine, int32_t level, const char* message, void* user);

/* ------------------------------------------------------------------------------------ general */
/* "MAJOR.MINOR.PATCH" of the library (NOWAVE_VERSION_STRING). Never NULL. */
NW_API const char* nw_version_string(void) NW_NOEXCEPT;
/* Short English description of a result code. Never NULL. */
NW_API const char* nw_result_string(nw_result result) NW_NOEXCEPT;
/* Description of the last error on the calling thread. Never NULL. */
NW_API const char* nw_last_error_message(void) NW_NOEXCEPT;

/* Fills *config with the defaults (48 kHz, 512, 1 x 1, 10 s, 1 GiB, per receiver, "auto"). */
NW_API nw_result nw_engine_config_init(nw_engine_config* config) NW_NOEXCEPT;
/* Fills *settings with the defaults (NW_DEFAULT_RAYS, NW_DEFAULT_BOUNCES). */
NW_API nw_result nw_simulation_settings_init(nw_simulation_settings* settings) NW_NOEXCEPT;

/* ------------------------------------------------------------------------------------ devices */
/* Enumerates the compute devices (best first, the CPU last) and keeps the list for
 * nw_device_info(). Creates a temporary Vulkan instance: slow, not for the audio thread. */
NW_API nw_result nw_device_count(int32_t* count) NW_NOEXCEPT;
/* Device `index` (0 .. count - 1) of the list from the last nw_device_count() call; enumerates
 * once if nw_device_count() was never called. properties->struct_size must be set. */
NW_API nw_result nw_device_info(int32_t index, nw_device_properties* properties) NW_NOEXCEPT;

/* ------------------------------------------------------------------------------- room presets */
NW_API nw_result nw_room_preset_count(int32_t* count) NW_NOEXCEPT;
/* Key of preset `index` for nw_engine_load_room_preset(); the string lives as long as the library. */
NW_API nw_result nw_room_preset_key(int32_t index, const char** key) NW_NOEXCEPT;

/* ------------------------------------------------------------------------------------- engine */
/* *engine is set to NULL first and to the new engine on NW_OK. */
NW_API nw_result nw_engine_create(const nw_engine_config* config, nw_engine** engine) NW_NOEXCEPT;
/* Stops the simulation thread (a running CPU trace is cancelled) and frees the engine. NULL is
 * accepted. From a callback of this engine: NW_ERROR_INVALID_STATE, the engine stays valid. No
 * other call on this engine may run concurrently or follow. */
NW_API nw_result nw_engine_destroy(nw_engine* engine) NW_NOEXCEPT;

/*
 * Room from a triangle mesh (copied):
 * - vertices: num_vertices x 3 floats (x, y, z in metres), 1 .. NW_MAX_VERTICES vertices;
 * - indices: num_indices uint32 (3 per triangle, each < num_vertices), 1 .. NW_MAX_TRIANGLES
 *   triangles;
 * - material_per_triangle: num_indices / 3 entries (each < num_materials), or NULL for material 0;
 * - materials: num_materials entries (0 .. NW_MAX_MATERIALS); with none the default material is used.
 */
NW_API nw_result nw_engine_set_mesh(nw_engine* engine, const float* vertices, size_t num_vertices,
                                    const uint32_t* indices, size_t num_indices,
                                    const uint32_t* material_per_triangle,
                                    const nw_material* materials, size_t num_materials) NW_NOEXCEPT;
/* Room from a built-in preset (see nw_room_preset_key()); NW_ERROR_NOT_FOUND for unknown keys. */
NW_API nw_result nw_engine_load_room_preset(nw_engine* engine, const char* key) NW_NOEXCEPT;
/* 1 .. config.num_sources sources and 1 .. config.num_receivers receivers (copied). Fewer emitters
 * than channels leave the missing paths silent. */
NW_API nw_result nw_engine_set_emitters(nw_engine* engine, const nw_emitter* sources, int32_t num_sources,
                                        const nw_emitter* receivers, int32_t num_receivers) NW_NOEXCEPT;
NW_API nw_result nw_engine_set_settings(nw_engine* engine, const nw_simulation_settings* settings) NW_NOEXCEPT;
/* Replaces all callbacks (NULL = none). A callback already running may still finish with the old
 * values; after nw_engine_stop() returns, only nw_engine_simulate()/nw_engine_prepare() call them. */
NW_API nw_result nw_engine_set_callbacks(nw_engine* engine, nw_status_fn status_fn,
                                         nw_ir_ready_fn ir_ready_fn, nw_log_fn log_fn, void* user) NW_NOEXCEPT;

/* Starts the simulation thread: after every significant change (40 ms debounce) it simulates
 * again. NW_ERROR_INVALID_STATE during nw_engine_simulate(). */
NW_API nw_result nw_engine_start(nw_engine* engine) NW_NOEXCEPT;
/* Stops and joins the simulation thread (NW_OK if it was not running). */
NW_API nw_result nw_engine_stop(nw_engine* engine) NW_NOEXCEPT;
/* One simulation pass on the calling thread; NW_OK if impulse responses are ready.
 * NW_ERROR_INVALID_STATE while the simulation thread runs or from a callback. */
NW_API nw_result nw_engine_simulate(nw_engine* engine) NW_NOEXCEPT;

/* Not real-time. A new sample rate re-synthesises the IR from the cached simulation (no new trace);
 * until it is ready the engine has no IR (tail 0, NW_ERROR_NO_DATA) and READY reads COMPUTING. */
NW_API nw_result nw_engine_prepare(nw_engine* engine, double sample_rate, int32_t max_block_size) NW_NOEXCEPT;
/*
 * Real-time: inputs[config.num_sources] -> outputs[config.num_receivers], num_samples >= 0 (longer
 * blocks than max_block_size are split). Outputs are silent without an IR and may alias inputs.
 * NaN or Inf in the inputs silences the affected block and clears the input history.
 */
NW_API nw_result nw_engine_process(nw_engine* engine, const float* const* inputs, float* const* outputs,
                                   int32_t num_samples) NW_NOEXCEPT;
/* Real-time: forgets the input history. */
NW_API nw_result nw_engine_reset(nw_engine* engine) NW_NOEXCEPT;
/* Real-time: length of the current IR in seconds (0 without one). */
NW_API nw_result nw_engine_get_tail_seconds(const nw_engine* engine, double* seconds) NW_NOEXCEPT;

/*
 * Copies the impulse response from `source` to `receiver` (both below the configured counts) at
 * the prepared sample rate. *length receives the number of samples. With destination == NULL only
 * the length is reported; with capacity < length NW_ERROR_BUFFER_TOO_SMALL (nothing copied).
 * NW_ERROR_NO_DATA (*length = 0) without impulse responses.
 */
NW_API nw_result nw_engine_get_ir(const nw_engine* engine, int32_t source, int32_t receiver,
                                  float* destination, size_t capacity, size_t* length) NW_NOEXCEPT;
/* status->struct_size must be set. */
NW_API nw_result nw_engine_get_status(const nw_engine* engine, nw_engine_status* status) NW_NOEXCEPT;

/* Wanted compute device ("auto", "cpu", "gpu:<32 hex digits>"; NULL = "auto") for the following
 * passes. NW_ERROR_NOT_FOUND if that GPU is not present: the wish is kept and the automatic choice
 * is used meanwhile. */
NW_API nw_result nw_engine_set_device(nw_engine* engine, const char* device_id) NW_NOEXCEPT;

#ifdef __cplusplus
} /* extern "C" */
#endif

#endif /* NOWAVE_NOWAVE_H */
