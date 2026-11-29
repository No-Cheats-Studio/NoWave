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
 *   rejected (paths: NW_MAX_PATH, material ids and names: their array sizes, JSON text:
 *   NW_MAX_JSON_SIZE, all with their own pointer or size arguments).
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
 * - Callbacks run inside a simulation pass, while the engine holds an internal lock that no
 *   function a callback may call takes. Lock inversion: nw_engine_stop() and nw_engine_destroy()
 *   wait for a running callback, so a callback must not take a lock that the caller of
 *   nw_engine_stop() or nw_engine_destroy() holds during the call (both would wait forever).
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
#define NW_MAX_JSON_SIZE (4u * 1024u * 1024u) /* bytes of one JSON document passed in */
#define NW_MAX_PATH 4096                      /* bytes of a path including the terminating NUL */
#define NW_MAX_IMAGE_DIMENSION 8192           /* width and height of a pixel buffer */
#define NW_MATERIAL_ID_SIZE 64                /* material id: 1 .. 63 bytes plus NUL */
#define NW_MATERIAL_NAME_SIZE 128             /* material name: 1 .. 127 bytes plus NUL */
#define NW_MATERIAL_CLASS_COUNT 18
#define NW_FURNITURE_ID_SIZE 64               /* furniture id, item key, style key: 1 .. 63 bytes plus NUL */
#define NW_MAX_SURFACE_SHARES 16              /* material shares per surface */
#define NW_MAX_KEEP_CLEAR_ZONES 32
#define NW_SCENE_NAME_SIZE 128                /* scene name: 1 .. 127 bytes plus NUL */
#define NW_SCENE_DESCRIPTION_SIZE 513         /* scene description: 0 .. 512 bytes plus NUL */
#define NW_DIAGNOSTIC_CODE_SIZE 48
#define NW_DIAGNOSTIC_POINTER_SIZE 160
#define NW_DIAGNOSTIC_TEXT_SIZE 320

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
    /* per receiver and source group: sum over the group's sources of ||h||^2 = 1. Groups come from
     * nw_engine_set_emitters_slotted(); nw_engine_set_emitters() puts every source in group 0, so
     * there the sum over all sources is 1. */
    NW_NORMALIZATION_PER_RECEIVER = 1
};

/* Surfaces a material may be used on (bit mask in nw_material_definition.surfaces). */
enum nw_surface
{
    NW_SURFACE_WALL = 1,
    NW_SURFACE_FLOOR = 2,
    NW_SURFACE_CEILING = 4,
    NW_SURFACE_FURNITURE = 8,
    NW_SURFACE_ALL = 15
};

/* Where the values of a material come from (nw_material_definition.provenance). */
enum nw_provenance
{
    NW_PROVENANCE_LITERATURE = 0,
    NW_PROVENANCE_ESTIMATED = 1,
    NW_PROVENANCE_USER = 2
};

/* Bits of nw_material_definition.estimated_fields: which values are estimates. */
enum nw_estimated_field
{
    NW_ESTIMATED_ABSORPTION = 1,
    NW_ESTIMATED_SCATTERING = 2
};

/* Green channel convention of a normal map (DirectX: green points down). */
enum nw_normal_convention
{
    NW_NORMAL_OPENGL = 0,
    NW_NORMAL_DIRECTX = 1
};

/* Which map a PBR estimate used (nw_pbr_report.source). */
enum nw_pbr_source
{
    NW_PBR_SOURCE_HEIGHT = 0,
    NW_PBR_SOURCE_NORMAL = 1,
    NW_PBR_SOURCE_NONE = 2 /* no map: scattering = lower limit of the class */
};

/* Severity of an nw_diagnostic. */
enum nw_diagnostic_severity
{
    NW_DIAGNOSTIC_WARNING = 0, /* accepted, but something was ignored, clamped or not placed */
    NW_DIAGNOSTIC_ERROR = 1    /* rejected */
};

/* Shape of a keep-clear zone (nw_keep_clear_zone.shape). */
enum nw_keep_clear_shape
{
    NW_KEEP_CLEAR_RECT = 0,
    NW_KEEP_CLEAR_CIRCLE = 1
};

/* ------------------------------------------------------------------------------------ structs */
typedef struct nw_engine nw_engine; /* opaque */
typedef struct nw_material_library nw_material_library; /* opaque */
typedef struct nw_scene nw_scene; /* opaque */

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

/* State of one source slot (nw_engine_set_emitters_slotted). */
typedef struct nw_source_slot
{
    int32_t active; /* 1: traced; 0: not traced, its paths stay silent (its input stays connected) */
    int32_t group;  /* normalisation group 0 .. NW_MAX_SOURCES - 1 (e.g. main input 0, sidechain n: n) */
} nw_source_slot;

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

/*
 * A material of a library. Input (nw_material_library_add) and output (_get, _find, estimate).
 * Placement rules, texture reference, keywords and literature references are not part of the
 * struct: nw_material_library_add() gives a material the placement of its class, and the full
 * description is available as JSON (nw_material_library_to_json / _add_json).
 */
typedef struct nw_material_definition
{
    uint32_t struct_size;                 /* sizeof(nw_material_definition) */
    int32_t material_class;               /* 0 .. NW_MATERIAL_CLASS_COUNT - 1, see nw_material_class_key() */
    int32_t viewport_style;               /* procedural viewport material, 0 (neutral) .. 10 (ceiling tile) */
    int32_t surfaces;                     /* NW_SURFACE_* bits, at least one */
    int32_t provenance;                   /* enum nw_provenance */
    uint32_t estimated_fields;            /* NW_ESTIMATED_* bits */
    int32_t match_priority;               /* 0 .. 1000, highest wins when imported names are matched */
    int32_t is_built_in;                  /* output only (ignored by _add): 1 for a built-in material */
    float absorption[NW_BAND_COUNT];      /* energy absorption per octave band, 0 .. 1 */
    float scattering[NW_BAND_COUNT];      /* energy scattering per octave band, 0 .. 1 */
    char id[NW_MATERIAL_ID_SIZE];         /* [a-z0-9][a-z0-9_-]{0,62}, not a Windows device name */
    char name[NW_MATERIAL_NAME_SIZE];     /* UTF-8, 1 .. 127 bytes */
} nw_material_definition;

/*
 * Read-only view of a pixel buffer (the library does not decode image files): rows from top to
 * bottom, channels interleaved, 8 or 16 bits per channel (16 bit in native byte order). The caller
 * owns the memory; it must stay valid during the call.
 */
typedef struct nw_image
{
    uint32_t struct_size;       /* sizeof(nw_image) */
    uint32_t width;             /* 4 .. NW_MAX_IMAGE_DIMENSION */
    uint32_t height;            /* 4 .. NW_MAX_IMAGE_DIMENSION */
    uint32_t channels;          /* 1 .. 4 (a normal map needs at least 3) */
    uint32_t bits_per_channel;  /* 8 or 16 */
    uint32_t reserved;          /* must be 0 */
    const void* data;           /* row_stride_bytes * height readable bytes */
    size_t row_stride_bytes;    /* >= width * channels * (bits_per_channel / 8), even for 16 bit;
                                   stride * height <= 1 GiB */
} nw_image;

/* Input of nw_material_estimate_pbr(); initialise with nw_pbr_input_init(). */
typedef struct nw_pbr_input
{
    uint32_t struct_size;           /* sizeof(nw_pbr_input) */
    int32_t material_class;         /* 0 .. NW_MATERIAL_CLASS_COUNT - 1; supplies absorption and limits */
    int32_t normal_convention;      /* enum nw_normal_convention (normal maps only) */
    float tile_size_m;              /* edge length of the map in metres, 0.05 .. 20 */
    float displacement_depth_m;     /* height range of a height map, 0 .. 0.5; 0 = value of the class */
    uint32_t reserved;              /* must be 0 */
    const nw_image* height;         /* preferred if not NULL */
    const nw_image* normal;         /* used without a height map; both NULL: no map */
} nw_pbr_input;

/* Output of nw_material_estimate_pbr(); the caller sets struct_size = sizeof(nw_pbr_report). */
typedef struct nw_pbr_report
{
    uint32_t struct_size;             /* sizeof(nw_pbr_report) */
    int32_t source;                   /* enum nw_pbr_source */
    double sigma_height_m;            /* RMS height of the surface in metres */
    double integrability_residual;    /* normal maps: |grad h - (p, q)| / |(p, q)|, otherwise 0 */
} nw_pbr_report;

/*
 * One diagnostic of a scene or of a material library folder (see "Diagnostics" below). Texts longer
 * than their array are shortened at a UTF-8 boundary.
 */
typedef struct nw_diagnostic
{
    uint32_t struct_size;                     /* sizeof(nw_diagnostic) */
    int32_t severity;                         /* enum nw_diagnostic_severity */
    char code[NW_DIAGNOSTIC_CODE_SIZE];       /* stable code, e.g. "furniture_not_placed", "unknown_material" */
    char pointer[NW_DIAGNOSTIC_POINTER_SIZE]; /* JSON pointer of the value, "" = whole document */
    char message[NW_DIAGNOSTIC_TEXT_SIZE];    /* English text; for library files: "<file name>: <text>" */
} nw_diagnostic;

/* Name and description of a scene (output of nw_scene_get_info). */
typedef struct nw_scene_info
{
    uint32_t struct_size;                           /* sizeof(nw_scene_info) */
    char name[NW_SCENE_NAME_SIZE];
    char description[NW_SCENE_DESCRIPTION_SIZE];
} nw_scene_info;

/* Room parameters of a scene; initialise with nw_room_params_init(). Lengths in metres. */
typedef struct nw_room_params
{
    uint32_t struct_size;     /* sizeof(nw_room_params) */
    float width;              /* x, 1 .. 100 */
    float length;             /* z, 1 .. 100 */
    float height;             /* y, 1.8 .. 40 */
    int32_t walls;            /* regular polygon with 3 .. 32 walls (4 = rectangle) */
    float rotation_degrees;   /* floor plan rotation, -360 .. 360 */
    float patch_size_m;       /* grid cell size, 0.25 .. 4 */
    uint32_t seed;            /* room seed (material distribution) */
} nw_room_params;

/* One material share of a surface (nw_scene_set_surface_mix); initialise with nw_surface_share_init(). */
typedef struct nw_surface_share
{
    uint32_t struct_size;                 /* sizeof(nw_surface_share) */
    int32_t fill;                         /* 1: takes all remaining cells (percent is ignored), else 0 */
    float percent;                        /* area share 0 .. 100 */
    char material_id[NW_MATERIAL_ID_SIZE];
} nw_surface_share;

typedef struct nw_keep_clear_zone
{
    uint32_t struct_size;     /* sizeof(nw_keep_clear_zone) */
    int32_t shape;            /* enum nw_keep_clear_shape */
    float center[2];          /* x, z in metres */
    float half_size[2];       /* rect: half extents along x and z, >= 0 */
    float radius;             /* circle: >= 0 */
} nw_keep_clear_zone;

/* Furnishing of a scene; initialise with nw_furnishing_params_init(). */
typedef struct nw_furnishing_params
{
    uint32_t struct_size;                  /* sizeof(nw_furnishing_params) */
    int32_t enabled;                       /* 0 or 1; 0: no furniture at all */
    char style[NW_FURNITURE_ID_SIZE];      /* nw_furniture_style_key(), "none" = no generated furniture */
    float density;                         /* 0 .. 1 */
    uint32_t seed;                         /* furnishing seed */
    const nw_keep_clear_zone* keep_clear;  /* input: keep_clear_count zones; nw_scene_get_furnishing: NULL */
    int32_t keep_clear_count;              /* 0 .. NW_MAX_KEEP_CLEAR_ZONES */
} nw_furnishing_params;

/* Element counts of the mesh of a built scene (the arguments of nw_engine_set_mesh). */
typedef struct nw_mesh_counts
{
    uint32_t struct_size;     /* sizeof(nw_mesh_counts) */
    size_t num_vertices;
    size_t num_indices;       /* 3 per triangle; material_per_triangle has num_indices / 3 entries */
    size_t num_materials;
} nw_mesh_counts;

/* A piece of furniture of a built scene (output of nw_scene_furniture_info). */
typedef struct nw_furniture_info
{
    uint32_t struct_size;                 /* sizeof(nw_furniture_info) */
    int32_t manual;                       /* 1: added by hand (a moved generated piece is 0) */
    float position[3];                    /* centre of the footprint on the floor (x, y, z) */
    float yaw_degrees;
    float footprint_half_size[2];         /* before the yaw (x, z) */
    float height;
    uint32_t first_triangle;              /* its triangles in the mesh: first_triangle .. + triangle_count */
    uint32_t triangle_count;
    char id[NW_FURNITURE_ID_SIZE];        /* "<item>-<n>" or the id of an added piece */
    char item[NW_FURNITURE_ID_SIZE];      /* nw_furniture_item_key() */
} nw_furniture_info;

/* Target and achieved area share of one material on one surface (output of nw_scene_share_get). */
typedef struct nw_surface_share_report
{
    uint32_t struct_size;                 /* sizeof(nw_surface_share_report) */
    int32_t surface;                      /* NW_SURFACE_WALL, _FLOOR or _CEILING */
    float target_percent;
    float achieved_percent;
    char material_id[NW_MATERIAL_ID_SIZE];
} nw_surface_share_report;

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
 * other call on this engine may run concurrently or follow. Waits for a running callback (see
 * lock inversion under Threads above). */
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
/*
 * As nw_engine_set_emitters() with one slot per source: slots has num_sources entries, each with
 * active 0 or 1 and group 0 .. NW_MAX_SOURCES - 1; at least one slot must be active. Source i
 * always feeds input i. Only active sources are traced (moving an inactive one causes no new
 * simulation); the paths of inactive sources stay silent. With NW_NORMALIZATION_PER_RECEIVER every
 * group reaches each receiver with the energy 1 on its own, so a sidechain group does not change
 * the level of the main group. Inactive emitters are validated like active ones.
 */
NW_API nw_result nw_engine_set_emitters_slotted(nw_engine* engine, const nw_emitter* sources, int32_t num_sources,
                                                const nw_emitter* receivers, int32_t num_receivers,
                                                const nw_source_slot* slots) NW_NOEXCEPT;
NW_API nw_result nw_engine_set_settings(nw_engine* engine, const nw_simulation_settings* settings) NW_NOEXCEPT;
/* Replaces all callbacks (NULL = none). A callback already running may still finish with the old
 * values; after nw_engine_stop() returns, only nw_engine_simulate()/nw_engine_prepare() call them. */
NW_API nw_result nw_engine_set_callbacks(nw_engine* engine, nw_status_fn status_fn,
                                         nw_ir_ready_fn ir_ready_fn, nw_log_fn log_fn, void* user) NW_NOEXCEPT;

/* Starts the simulation thread: after every significant change (40 ms debounce) it simulates
 * again. Idle it sleeps without a timer. NW_ERROR_INVALID_STATE during nw_engine_simulate(). */
NW_API nw_result nw_engine_start(nw_engine* engine) NW_NOEXCEPT;
/* Stops and joins the simulation thread (NW_OK if it was not running); waits for a running
 * callback (see lock inversion under Threads above). The impulse responses stay; after
 * nw_engine_start() with unchanged inputs the engine does not simulate again. */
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

/* ------------------------------------------------------------------------------------ materials
 * Material library (phase 2): the built-in materials, materials added at run time or loaded from
 * the user folder, JSON import and export, and the PBR estimate.
 *
 * - An nw_material_library is not thread-safe: functions that change it (_add, _add_json,
 *   _load_directory) need exclusive access; read functions may run concurrently with each other.
 *   Pointers returned by nw_material_class_key() live as long as the library (the process).
 * - Ids of built-in materials are reserved: they cannot be added, overwritten or saved (also not to
 *   an empty library). Only user materials can be overwritten (overwrite_user = 1).
 * - Flag arguments are exactly 0 or 1. Output pointers marked optional may be NULL. Outputs are
 *   only written on NW_OK (except where a function says otherwise); an input that is invalid
 *   changes nothing.
 * - Text output (JSON, paths): buffer == NULL (with buffer_size 0) only reports *needed. *needed is
 *   the size including the terminating NUL. NW_ERROR_BUFFER_TOO_SMALL sets *needed and copies
 *   nothing; NW_OK copies exactly *needed bytes.
 * - Paths are UTF-8, NUL-terminated within NW_MAX_PATH bytes. The folder of a NULL path is the user
 *   folder: <NOWAVE_USER_DATA_DIR>/materials if that variable is set, else the app data folder of
 *   the operating system (%APPDATA%\NoWave\materials on Windows). It is only created by _save.
 * - JSON text is passed as pointer and size (no NUL needed), at most NW_MAX_JSON_SIZE bytes; the
 *   material format limits one document to 256 KiB. Documents with errors are rejected with
 *   NW_ERROR_INVALID_ARGUMENT; nw_last_error_message() names the first error (code, JSON pointer,
 *   text). Warnings (e.g. unknown keys) do not fail the call.
 */

/* Number of material classes (NW_MATERIAL_CLASS_COUNT). */
NW_API nw_result nw_material_class_count(int32_t* count) NW_NOEXCEPT;
/* Key of class `index` ("concrete", "wood_solid", ...), the class name used in JSON. */
NW_API nw_result nw_material_class_key(int32_t index, const char** key) NW_NOEXCEPT;

/* Fills *definition with the defaults: empty id and name (to be set before _add), generic class,
 * neutral viewport style, all surfaces, absorption and scattering 0.1 in every band, priority 0,
 * user provenance. */
NW_API nw_result nw_material_definition_init(nw_material_definition* definition) NW_NOEXCEPT;
/* Fills *input with the defaults (generic class, OpenGL, 1 m tile, no maps). */
NW_API nw_result nw_pbr_input_init(nw_pbr_input* input) NW_NOEXCEPT;

/* *library is set to NULL first and to the new library on NW_OK. with_built_ins 1: a copy of the
 * built-in library (sorted by id); 0: an empty library. */
NW_API nw_result nw_material_library_create(int32_t with_built_ins, nw_material_library** library) NW_NOEXCEPT;
/* NULL is accepted. */
NW_API nw_result nw_material_library_destroy(nw_material_library* library) NW_NOEXCEPT;
NW_API nw_result nw_material_library_count(const nw_material_library* library, int32_t* count) NW_NOEXCEPT;
/* Material `index` (0 .. count - 1); definition->struct_size must be set. */
NW_API nw_result nw_material_library_get(const nw_material_library* library, int32_t index,
                                         nw_material_definition* definition) NW_NOEXCEPT;
/* Index of the material with this id; NW_ERROR_NOT_FOUND if there is none. */
NW_API nw_result nw_material_library_find(const nw_material_library* library, const char* id,
                                          int32_t* index) NW_NOEXCEPT;
/* Validates and adds *definition (placement of its class); index (optional) receives its index. */
NW_API nw_result nw_material_library_add(nw_material_library* library, const nw_material_definition* definition,
                                         int32_t overwrite_user, int32_t* index) NW_NOEXCEPT;
/* Parses one material document (format "nowave-material" v1) and adds it; index is optional. */
NW_API nw_result nw_material_library_add_json(nw_material_library* library, const char* json, size_t json_size,
                                              int32_t overwrite_user, int32_t* index) NW_NOEXCEPT;
/* Canonical JSON of the material `id` (the format of the user folder), see the rules above. */
NW_API nw_result nw_material_library_to_json(const nw_material_library* library, const char* id, char* buffer,
                                             size_t buffer_size, size_t* needed) NW_NOEXCEPT;
/* Loads the user materials of a folder (NULL = user folder; not recursive, regular .json files only,
 * at most 1024 files of 256 KiB). A missing folder is not an error (nothing loaded). Files that
 * cannot be used (invalid, built-in id, id taken) are counted in *rejected. loaded and rejected are
 * optional. NW_ERROR_NOT_FOUND if the path is not a folder or the folder cannot be read, or if the
 * user folder cannot be determined. */
NW_API nw_result nw_material_library_load_directory(nw_material_library* library, const char* path,
                                                    int32_t* loaded, int32_t* rejected) NW_NOEXCEPT;
/* Writes the user material `id` as <directory>/<id>.json (NULL = user folder; the folder is created
 * here). NW_ERROR_NOT_FOUND for an unknown id, NW_ERROR_INVALID_ARGUMENT for a built-in id,
 * NW_ERROR_INVALID_STATE if the file exists and overwrite is 0 or the file system fails. */
NW_API nw_result nw_material_library_save(const nw_material_library* library, const char* id,
                                          const char* directory, int32_t overwrite) NW_NOEXCEPT;

/* The user folder for materials (see above), written to buffer with the text rules above.
 * NW_ERROR_NOT_FOUND if it cannot be determined or is longer than NW_MAX_PATH - 1 bytes. */
NW_API nw_result nw_material_default_user_directory(char* buffer, size_t buffer_size, size_t* needed) NW_NOEXCEPT;

/*
 * PBR estimate: scattering per band from the roughness of a CC0 height or normal map, absorption
 * from the material class. *definition becomes an ordinary material (provenance estimated) that
 * can be edited and added with nw_material_library_add(). `library` (optional) supplies the class
 * defaults, NULL = the built-in library. id and name must be valid as for a material. report is
 * optional (its struct_size must be set if given). Nothing is written on an error.
 * Note: taking the estimate over as a struct (nw_material_library_add) loses the reference
 * "nowave-estimate" and the texture reference of the full material description; this is
 * intentional until a user interface needs them.
 */
NW_API nw_result nw_material_estimate_pbr(const nw_material_library* library, const nw_pbr_input* input,
                                          const char* id, const char* name, nw_material_definition* definition,
                                          nw_pbr_report* report) NW_NOEXCEPT;

/* Diagnostics of the last nw_material_library_load_directory() or nw_material_library_add_json()
 * call on this library (replaced by each of them, also by a failing one; empty for a new library):
 * problems with the folder itself and, for every rejected or partly accepted file, its reasons and
 * warnings with the JSON pointer inside the file. Same struct as the scene diagnostics. */
NW_API nw_result nw_material_library_diagnostic_count(const nw_material_library* library, int32_t* count) NW_NOEXCEPT;
/* Diagnostic `index` (0 .. count - 1); diagnostic->struct_size must be set. */
NW_API nw_result nw_material_library_diagnostic_get(const nw_material_library* library, int32_t index,
                                                    nw_diagnostic* diagnostic) NW_NOEXCEPT;

/* ------------------------------------------------------------------------------------ scenes
 * Scene (phase 2): parameters of a generated room (floor plan, surface materials, furnishing,
 * manual furniture changes, embedded foreign materials), the generator that builds its triangle
 * mesh, and the hand-over to the engine. Scene format "nowave-scene" v1 (JSON).
 *
 * - An nw_scene is not thread-safe (exclusive access for functions that change it, concurrent
 *   reads are fine). The rules for materials apply: struct_size, flags exactly 0 or 1, text
 *   output with *needed including the NUL, outputs only written on NW_OK, an invalid input
 *   changes nothing.
 * - A new scene (nw_scene_create) is a buildable default: 6 x 5 x 3 m rectangle, plaster walls and
 *   ceiling, parquet floor, no furnishing. nw_scene_load_preset() loads one of the room presets
 *   (nw_room_preset_key(), also the legacy keys "small_room" and "cathedral").
 * - Every change of the scene (load, set_*, move, remove, add) makes an existing build stale.
 *   nw_scene_build() creates the mesh; the mesh, furniture and share queries and
 *   nw_engine_set_scene() need a current build and give NW_ERROR_INVALID_STATE otherwise.
 *   A failed build leaves a previous current build as it is.
 * - Furniture ids: generated pieces are "<item>-<n>" (known after a build); a manual change to an
 *   id that does not exist only produces a warning at the next build.
 *
 * Diagnostics: every nw_scene_load_json(), nw_scene_load_preset() and nw_scene_build() call replaces
 * the scene's diagnostic list, also when the call fails because of the document (then the list
 * holds the errors, with their JSON pointers, and the scene is unchanged). Argument errors (NULL,
 * struct_size, ...) leave the list as it is. Warnings do not fail a call.
 */

/* *scene is set to NULL first and to the new scene on NW_OK. */
NW_API nw_result nw_scene_create(nw_scene** scene) NW_NOEXCEPT;
/* NULL is accepted. */
NW_API nw_result nw_scene_destroy(nw_scene* scene) NW_NOEXCEPT;
/* Replaces the scene by a parsed scene document (1 .. NW_MAX_JSON_SIZE bytes, no NUL needed). */
NW_API nw_result nw_scene_load_json(nw_scene* scene, const char* json, size_t json_size) NW_NOEXCEPT;
/* Replaces the scene by a room preset; NW_ERROR_NOT_FOUND for an unknown key. */
NW_API nw_result nw_scene_load_preset(nw_scene* scene, const char* key) NW_NOEXCEPT;
/* Canonical JSON of the scene (what nowave::writeSceneJson returns). Every used material that is
 * not built in is embedded from `library` (optional, NULL = built-in only) or from the scene. */
NW_API nw_result nw_scene_to_json(const nw_scene* scene, const nw_material_library* library, char* buffer,
                                  size_t buffer_size, size_t* needed) NW_NOEXCEPT;
/* name: 1 .. 127 bytes; description: NULL or 0 .. 512 bytes (UTF-8). */
NW_API nw_result nw_scene_set_info(nw_scene* scene, const char* name, const char* description) NW_NOEXCEPT;
NW_API nw_result nw_scene_get_info(const nw_scene* scene, nw_scene_info* info) NW_NOEXCEPT;

/* Fills *params with the defaults of a new scene (6 x 5 x 3 m, 4 walls, 0.5 m patches, seed 1). */
NW_API nw_result nw_room_params_init(nw_room_params* params) NW_NOEXCEPT;
/* Floor plan and size; the material shares stay as they are. */
NW_API nw_result nw_scene_set_room(nw_scene* scene, const nw_room_params* params) NW_NOEXCEPT;
NW_API nw_result nw_scene_get_room(const nw_scene* scene, nw_room_params* params) NW_NOEXCEPT;
/* Fills *share with an empty id, percent 0, fill 0. */
NW_API nw_result nw_surface_share_init(nw_surface_share* share) NW_NOEXCEPT;
/* Replaces the shares of one surface (NW_SURFACE_WALL, _FLOOR or _CEILING; walls count as one
 * surface): 0 .. NW_MAX_SURFACE_SHARES entries in distribution order, the sum of the percentages
 * at most 100 (each rounded to four decimals as the JSON keeps it, 0.001 tolerance), at most one
 * fill. Ids are resolved at build time. A share carries no placement
 * rule: the rule of its material applies (placement overrides of a loaded JSON are dropped). */
NW_API nw_result nw_scene_set_surface_mix(nw_scene* scene, int32_t surface, const nw_surface_share* shares,
                                          int32_t count) NW_NOEXCEPT;
/* Shares of one surface: *count receives their number; with shares == NULL (capacity 0) only the
 * count is reported, otherwise capacity must be >= *count (else NW_ERROR_BUFFER_TOO_SMALL, nothing
 * copied). Every element's struct_size must be set. */
NW_API nw_result nw_scene_get_surface_mix(const nw_scene* scene, int32_t surface, nw_surface_share* shares,
                                          int32_t capacity, int32_t* count) NW_NOEXCEPT;

/* Fills *params with the defaults (enabled, style "none", density 0.5, seed 1, no zones). */
NW_API nw_result nw_furnishing_params_init(nw_furnishing_params* params) NW_NOEXCEPT;
/* Fills *zone with a rect zone of size 0 at the origin. */
NW_API nw_result nw_keep_clear_zone_init(nw_keep_clear_zone* zone) NW_NOEXCEPT;
/* Replaces the furnishing (style must be a nw_furniture_style_key(); the zones are copied). */
NW_API nw_result nw_scene_set_furnishing(nw_scene* scene, const nw_furnishing_params* params) NW_NOEXCEPT;
/* *params gets keep_clear = NULL and keep_clear_count = number of zones (see _get_keep_clear). */
NW_API nw_result nw_scene_get_furnishing(const nw_scene* scene, nw_furnishing_params* params) NW_NOEXCEPT;
NW_API nw_result nw_scene_get_keep_clear(const nw_scene* scene, int32_t index, nw_keep_clear_zone* zone) NW_NOEXCEPT;
/* Furniture styles ("living", ..., "none") and items ("armchair", ...), sorted; the key strings
 * live as long as the library. */
NW_API nw_result nw_furniture_style_count(int32_t* count) NW_NOEXCEPT;
NW_API nw_result nw_furniture_style_key(int32_t index, const char** key) NW_NOEXCEPT;
NW_API nw_result nw_furniture_item_count(int32_t* count) NW_NOEXCEPT;
NW_API nw_result nw_furniture_item_key(int32_t index, const char** key) NW_NOEXCEPT;

/* Builds the mesh. `library` (optional, NULL = built-in) resolves material ids that the scene does
 * not embed. NW_ERROR_INVALID_ARGUMENT for invalid parameters, unknown material ids or too many
 * triangles (the first error is in nw_last_error_message(), all in the diagnostics). */
NW_API nw_result nw_scene_build(nw_scene* scene, const nw_material_library* library) NW_NOEXCEPT;
/* Sizes of the mesh of the current build (counts->struct_size must be set). */
NW_API nw_result nw_scene_mesh_counts(const nw_scene* scene, nw_mesh_counts* counts) NW_NOEXCEPT;
/* Copies the mesh of the current build in the format of nw_engine_set_mesh(): vertices (3 floats
 * each), indices, material_per_triangle (index_capacity / 3 entries are written, one per triangle)
 * and materials (absorption per band and the scattering the simulation uses). *needed receives the
 * counts (struct_size must be set) also with NW_ERROR_BUFFER_TOO_SMALL, which copies nothing. An
 * array may be NULL only if its capacity is 0. */
NW_API nw_result nw_scene_get_mesh(const nw_scene* scene, float* vertices, size_t vertex_capacity,
                                   uint32_t* indices, size_t index_capacity, uint32_t* material_per_triangle,
                                   nw_material* materials, size_t material_capacity,
                                   nw_mesh_counts* needed) NW_NOEXCEPT;

/* Furniture of the current build (generated and manual pieces, in mesh order). */
NW_API nw_result nw_scene_furniture_count(const nw_scene* scene, int32_t* count) NW_NOEXCEPT;
NW_API nw_result nw_scene_furniture_info(const nw_scene* scene, int32_t index, nw_furniture_info* info) NW_NOEXCEPT;
/* Moves a piece (stored as a manual override, or the position of an added piece). position is
 * x, y, z in metres (y >= 0). Makes the build stale. The id is not checked against the build. */
NW_API nw_result nw_scene_move_furniture(nw_scene* scene, const char* id, const float* position,
                                         float yaw_degrees) NW_NOEXCEPT;
/* Removes a generated piece (override) or an added one (deleted). Makes the build stale. */
NW_API nw_result nw_scene_remove_furniture(nw_scene* scene, const char* id) NW_NOEXCEPT;
/* Adds a piece of the catalogue (nw_furniture_item_key()), at most 200 per scene. id_out (optional,
 * NW_FURNITURE_ID_SIZE bytes) receives its id ("<item>-added-<n>"). Makes the build stale. */
NW_API nw_result nw_scene_add_furniture(nw_scene* scene, const char* item, const float* position,
                                        float yaw_degrees, char* id_out) NW_NOEXCEPT;

/* Target and achieved shares of the current build, per surface and material. */
NW_API nw_result nw_scene_share_count(const nw_scene* scene, int32_t* count) NW_NOEXCEPT;
NW_API nw_result nw_scene_share_get(const nw_scene* scene, int32_t index, nw_surface_share_report* report) NW_NOEXCEPT;
/* Diagnostics of the last load or build (see above): warnings, and errors of a failed call. */
NW_API nw_result nw_scene_diagnostic_count(const nw_scene* scene, int32_t* count) NW_NOEXCEPT;
NW_API nw_result nw_scene_diagnostic_get(const nw_scene* scene, int32_t index, nw_diagnostic* diagnostic) NW_NOEXCEPT;

/* Gives the engine the mesh of the current build of `scene` (shared, not copied; later changes of
 * the scene do not touch it). NW_ERROR_INVALID_STATE without a current build. */
NW_API nw_result nw_engine_set_scene(nw_engine* engine, const nw_scene* scene) NW_NOEXCEPT;

#ifdef __cplusplus
} /* extern "C" */
#endif

#endif /* NOWAVE_NOWAVE_H */
