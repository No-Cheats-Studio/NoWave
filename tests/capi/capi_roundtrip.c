/*
 * C API round trip in plain C11 against the shared library NoWave::c_shared (phase-1 P10):
 * create -> mesh -> simulate -> get_ir -> process -> destroy, with callbacks and a user pointer;
 * then the material functions (phase-2 P2-08, check_materials()) and the scene round trip
 * (phase-2 P2-09, check_scene(): preset -> seed -> build -> engine -> simulate -> get_ir).
 * Independent expectations: the version from CMake, the normalisation rule E1 (per receiver the
 * IR energy is 1), and convolution of a unit impulse returns the impulse response itself.
 * Exit code 0 = passed; every failed check is printed with its line.
 */
#include <nowave/nowave.h>

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures = 0;

#define CHECK(condition)                                                                       \
    do                                                                                         \
    {                                                                                          \
        if (!(condition))                                                                      \
        {                                                                                      \
            ++failures;                                                                        \
            fprintf(stderr, "%s:%d: CHECK failed: %s (last error: %s)\n", __FILE__, __LINE__, \
                    #condition, nw_last_error_message());                                      \
        }                                                                                      \
    } while (0)

#define REQUIRE(condition)                                                                     \
    do                                                                                         \
    {                                                                                          \
        if (!(condition))                                                                      \
        {                                                                                      \
            fprintf(stderr, "%s:%d: REQUIRE failed: %s (last error: %s)\n", __FILE__, __LINE__, \
                    #condition, nw_last_error_message());                                      \
            return 1;                                                                          \
        }                                                                                      \
    } while (0)

typedef struct callback_record
{
    nw_engine* engine;
    int status_calls;
    int ir_calls;
    int log_calls;
    int last_status;
    int32_t ir_length;
    double ir_sample_rate;
    int wrong_engine;
} callback_record;

static void on_status(nw_engine* engine, const nw_engine_status* status, void* user)
{
    callback_record* record = (callback_record*)user;
    record->wrong_engine |= engine != record->engine;
    record->last_status = status != NULL ? status->status : -1;
    ++record->status_calls;
}

static void on_ir_ready(nw_engine* engine, int32_t length, double sample_rate, void* user)
{
    callback_record* record = (callback_record*)user;
    record->wrong_engine |= engine != record->engine;
    record->ir_length = length;
    record->ir_sample_rate = sample_rate;
    ++record->ir_calls;
}

static void on_log(nw_engine* engine, int32_t level, const char* message, void* user)
{
    callback_record* record = (callback_record*)user;
    record->wrong_engine |= engine != record->engine;
    (void)level;
    (void)message;
    ++record->log_calls;
}

static double energy(const float* h, size_t length)
{
    double sum = 0.0;
    size_t n;
    for (n = 0; n < length; ++n)
        sum += (double)h[n] * (double)h[n];
    return sum;
}

/*
 * Materials (phase-2 P2-08), plain C against the shared library: create a library -> read a built-in
 * material as JSON -> add it as a user material under another id -> estimate a material from a
 * synthetic height map -> add it -> write both as JSON -> destroy. Independent expectations: the
 * exported text of the copy equals the text of the original except for the id, scattering of a
 * rough map is above that of a flat one, and the C API refuses what the format forbids.
 */
static int check_materials(void)
{
    enum { kMap = 32 };
    nw_material_library* library = NULL;
    nw_material_definition definition;
    nw_material_definition flat;
    nw_material_definition rough;
    nw_pbr_input input;
    nw_pbr_report report;
    nw_image image;
    unsigned char pixels[kMap * kMap];
    int32_t count = 0;
    int32_t index = -1;
    size_t needed = 0;
    size_t original_length = 0;
    char* original = NULL;
    char* copy = NULL;
    char* estimated = NULL;
    char copy_id[NW_MATERIAL_ID_SIZE];
    char* at;
    int x, y;

    REQUIRE(nw_material_library_create(1, &library) == NW_OK);
    REQUIRE(library != NULL);
    REQUIRE(nw_material_library_count(library, &count) == NW_OK);
    CHECK(count > 0);
    memset(&definition, 0, sizeof(definition));
    REQUIRE(nw_material_library_get(library, 0, &definition) == NW_ERROR_INVALID_ARGUMENT); /* struct_size not set */
    REQUIRE(nw_material_definition_init(&definition) == NW_OK);
    REQUIRE(nw_material_library_get(library, 0, &definition) == NW_OK);
    CHECK(definition.is_built_in == 1);

    /* The built-in material as JSON (size query first, then the text). */
    REQUIRE(nw_material_library_to_json(library, definition.id, NULL, 0, &needed) == NW_OK);
    original = (char*)malloc(needed);
    copy = (char*)malloc(needed);
    REQUIRE(original != NULL && copy != NULL);
    CHECK(nw_material_library_to_json(library, definition.id, original, needed - 1, &needed) == NW_ERROR_BUFFER_TOO_SMALL);
    REQUIRE(nw_material_library_to_json(library, definition.id, original, needed, &needed) == NW_OK);
    original_length = strlen(original);
    CHECK(original_length + 1 == needed);

    /* Another id: the same text with the last character of the id replaced by '_'. */
    memcpy(copy_id, definition.id, strlen(definition.id) + 1);
    copy_id[strlen(copy_id) - 1] = '_';
    memcpy(copy, original, original_length + 1);
    at = strstr(copy, definition.id);
    REQUIRE(at != NULL);
    at[strlen(definition.id) - 1] = '_';
    /* The original carries a built-in id: reserved (E6). */
    CHECK(nw_material_library_add_json(library, original, original_length, 0, &index) == NW_ERROR_INVALID_ARGUMENT);
    REQUIRE(nw_material_library_add_json(library, copy, original_length, 0, &index) == NW_OK);
    CHECK(index == count);
    REQUIRE(nw_material_library_find(library, copy_id, &index) == NW_OK);
    CHECK(index == count);
    {
        char* again = (char*)malloc(needed);
        REQUIRE(again != NULL);
        REQUIRE(nw_material_library_to_json(library, copy_id, again, needed, &needed) == NW_OK);
        CHECK(strcmp(again, copy) == 0); /* canonical text: add_json then to_json is byte for byte */
        free(again);
    }

    /* PBR: a flat map and a rough one (8 bit height maps, 32 x 32). */
    memset(pixels, 128, sizeof(pixels));
    memset(&image, 0, sizeof(image));
    image.struct_size = (uint32_t)sizeof(image);
    image.width = kMap;
    image.height = kMap;
    image.channels = 1;
    image.bits_per_channel = 8;
    image.data = pixels;
    image.row_stride_bytes = kMap;
    REQUIRE(nw_pbr_input_init(&input) == NW_OK);
    input.material_class = 0; /* concrete */
    input.height = &image;
    input.displacement_depth_m = 0.01f;
    memset(&report, 0, sizeof(report));
    report.struct_size = (uint32_t)sizeof(report);
    REQUIRE(nw_material_estimate_pbr(library, &input, "rt_flat", "Flat", &flat, &report) == NW_OK);
    CHECK(report.source == NW_PBR_SOURCE_HEIGHT);
    CHECK(report.sigma_height_m == 0.0);
    for (y = 0; y < kMap; ++y)
        for (x = 0; x < kMap; ++x)
            pixels[y * kMap + x] = (unsigned char)(((x * 7 + y * 13) % 5) * 60);
    REQUIRE(nw_material_estimate_pbr(library, &input, "rt_rough", "Rough", &rough, &report) == NW_OK);
    CHECK(report.sigma_height_m > 0.0);
    CHECK(rough.scattering[5] > flat.scattering[5]); /* 4 kHz sees the roughness */
    CHECK(rough.provenance == NW_PROVENANCE_ESTIMATED);
    CHECK(rough.estimated_fields == (NW_ESTIMATED_ABSORPTION | NW_ESTIMATED_SCATTERING));
    REQUIRE(nw_material_library_add(library, &rough, 0, &index) == NW_OK);
    CHECK(nw_material_library_add(library, &rough, 0, &index) == NW_ERROR_INVALID_STATE); /* id taken */
    REQUIRE(nw_material_library_to_json(library, "rt_rough", NULL, 0, &needed) == NW_OK);
    estimated = (char*)malloc(needed);
    REQUIRE(estimated != NULL);
    REQUIRE(nw_material_library_to_json(library, "rt_rough", estimated, needed, &needed) == NW_OK);
    CHECK(strstr(estimated, "rt_rough") != NULL);
    CHECK(strstr(estimated, "estimated") != NULL);

    /* The format refuses what it forbids: a built-in id, an unknown map size. */
    memcpy(flat.id, definition.id, strlen(definition.id) + 1);
    CHECK(nw_material_library_add(library, &flat, 0, &index) == NW_ERROR_INVALID_ARGUMENT);
    image.width = NW_MAX_IMAGE_DIMENSION + 1;
    CHECK(nw_material_estimate_pbr(library, &input, "rt_big", "Big", &flat, &report) == NW_ERROR_INVALID_ARGUMENT);
    CHECK(strlen(nw_last_error_message()) > 0);

    CHECK(nw_material_library_destroy(library) == NW_OK);
    free(original);
    free(copy);
    free(estimated);
    return 0;
}

static int check_scene(void)
{
    nw_scene* scene = NULL;
    nw_room_params room;
    nw_mesh_counts counts;
    nw_engine_config config;
    nw_simulation_settings settings;
    nw_emitter source;
    nw_emitter receiver;
    nw_engine* engine = NULL;
    nw_diagnostic diagnostic;
    float* ir = NULL;
    size_t length = 0;
    size_t json_size = 0;
    int32_t count = -1;
    double energy = 0.0;
    size_t i;

    REQUIRE(nw_scene_create(&scene) == NW_OK);
    REQUIRE(scene != NULL);
    REQUIRE(nw_scene_load_preset(scene, "living_room") == NW_OK);
    CHECK(nw_scene_load_preset(scene, "no_such_preset") == NW_ERROR_NOT_FOUND);

    /* Change the seed, then build. */
    memset(&room, 0, sizeof(room));
    CHECK(nw_scene_get_room(scene, &room) == NW_ERROR_INVALID_ARGUMENT); /* struct_size not set */
    REQUIRE(nw_room_params_init(&room) == NW_OK);
    REQUIRE(nw_scene_get_room(scene, &room) == NW_OK);
    CHECK(room.width > 0.0f);
    room.seed += 7u;
    REQUIRE(nw_scene_set_room(scene, &room) == NW_OK);

    /* The engine refuses a scene without a current build. */
    memset(&config, 0, sizeof(config));
    REQUIRE(nw_engine_config_init(&config) == NW_OK);
    config.device = "cpu";
    config.cpu_threads = 3;
    REQUIRE(nw_engine_create(&config, &engine) == NW_OK);
    CHECK(nw_engine_set_scene(engine, scene) == NW_ERROR_INVALID_STATE);

    REQUIRE(nw_scene_build(scene, NULL) == NW_OK);
    memset(&counts, 0, sizeof(counts));
    counts.struct_size = (uint32_t)sizeof(counts);
    REQUIRE(nw_scene_mesh_counts(scene, &counts) == NW_OK);
    CHECK(counts.num_vertices > 0 && counts.num_indices >= 3 && counts.num_indices % 3 == 0);
    CHECK(counts.num_materials > 0);
    memset(&diagnostic, 0, sizeof(diagnostic));
    diagnostic.struct_size = (uint32_t)sizeof(diagnostic);
    REQUIRE(nw_scene_diagnostic_count(scene, &count) == NW_OK);
    CHECK(count >= 0);
    if (count > 0)
        CHECK(nw_scene_diagnostic_get(scene, 0, &diagnostic) == NW_OK);

    /* JSON: the length query, then the text; it loads again. */
    REQUIRE(nw_scene_to_json(scene, NULL, NULL, 0, &json_size) == NW_OK);
    CHECK(json_size > 100);
    {
        char* json = (char*)malloc(json_size);
        nw_scene* copy = NULL;
        REQUIRE(json != NULL);
        REQUIRE(nw_scene_to_json(scene, NULL, json, json_size, &json_size) == NW_OK);
        CHECK(strstr(json, "nowave-scene") != NULL);
        REQUIRE(nw_scene_create(&copy) == NW_OK);
        CHECK(nw_scene_load_json(copy, json, json_size - 1) == NW_OK);
        CHECK(nw_scene_destroy(copy) == NW_OK);
        free(json);
    }

    /* To the engine, simulate, read the IR. */
    REQUIRE(nw_engine_set_scene(engine, scene) == NW_OK);
    memset(&source, 0, sizeof(source));
    memset(&receiver, 0, sizeof(receiver));
    source.position[0] = -1.0f;
    source.position[1] = 1.2f;
    source.direction[2] = -1.0f;
    receiver.position[0] = 1.0f;
    receiver.position[1] = 1.2f;
    receiver.position[2] = 0.5f;
    receiver.direction[2] = -1.0f;
    REQUIRE(nw_engine_set_emitters(engine, &source, 1, &receiver, 1) == NW_OK);
    REQUIRE(nw_simulation_settings_init(&settings) == NW_OK);
    settings.rays = 512;
    settings.bounces = 8;
    REQUIRE(nw_engine_set_settings(engine, &settings) == NW_OK);
    REQUIRE(nw_engine_simulate(engine) == NW_OK);
    REQUIRE(nw_engine_get_ir(engine, 0, 0, NULL, 0, &length) == NW_OK);
    CHECK(length >= 4800);
    ir = (float*)malloc(length * sizeof(float));
    REQUIRE(ir != NULL);
    REQUIRE(nw_engine_get_ir(engine, 0, 0, ir, length, &length) == NW_OK);
    for (i = 0; i < length; ++i)
        energy += (double)ir[i] * (double)ir[i];
    printf("scene: %zu vertices, IR of %zu samples, energy %.4f\n", counts.num_vertices, length, energy);
    CHECK(fabs(energy - 1.0) < 1e-3); /* rule E1 */

    free(ir);
    CHECK(nw_engine_destroy(engine) == NW_OK);
    CHECK(nw_scene_destroy(scene) == NW_OK);
    return 0;
}

int main(void)
{
    /* A 6 x 3 x 5 m box: 8 vertices, 12 triangles; walls/ceiling material 0, floor material 1. */
    static const float vertices[] = { 0, 0, 0, 6, 0, 0, 6, 0, 5, 0, 0, 5, 0, 3, 0, 6, 3, 0, 6, 3, 5, 0, 3, 5 };
    static const uint32_t indices[] = { 0, 2, 1, 0, 3, 2, 4, 5, 6, 4, 6, 7, 0, 1, 5, 0, 5, 4,
                                        3, 7, 6, 3, 6, 2, 0, 4, 7, 0, 7, 3, 1, 2, 6, 1, 6, 5 };
    static const uint32_t material_per_triangle[] = { 1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
    nw_material materials[2];
    nw_emitter source;
    nw_emitter receivers[2];
    nw_engine_config config;
    nw_simulation_settings settings;
    nw_engine_status status;
    callback_record record;
    nw_engine* engine = NULL;
    float* irs[2] = { NULL, NULL };
    size_t lengths[2] = { 0, 0 };
    int r;

    /* Version: the library reports the CMake project version. */
    REQUIRE(nw_version_string() != NULL);
    CHECK(strcmp(nw_version_string(), NOWAVE_TEST_PROJECT_VERSION) == 0);

    /* Validation reaches C callers as well. */
    CHECK(nw_engine_create(NULL, &engine) == NW_ERROR_INVALID_ARGUMENT);
    CHECK(engine == NULL);
    CHECK(strlen(nw_last_error_message()) > 0);
    CHECK(nw_engine_destroy(NULL) == NW_OK);

    REQUIRE(nw_engine_config_init(&config) == NW_OK);
    config.num_sources = 1;
    config.num_receivers = 2;
    config.device = "cpu";
    config.cpu_threads = 3;
    config.struct_size = 0;
    CHECK(nw_engine_create(&config, &engine) == NW_ERROR_INVALID_ARGUMENT);
    config.struct_size = (uint32_t)sizeof(config);
    REQUIRE(nw_engine_create(&config, &engine) == NW_OK);
    REQUIRE(engine != NULL);

    memset(&record, 0, sizeof(record));
    record.engine = engine;
    record.last_status = -1;
    REQUIRE(nw_engine_set_callbacks(engine, on_status, on_ir_ready, on_log, &record) == NW_OK);

    for (r = 0; r < NW_BAND_COUNT; ++r)
    {
        materials[0].absorption[r] = 0.15f;
        materials[1].absorption[r] = 0.40f;
    }
    materials[0].scattering = 0.2f;
    materials[1].scattering = 0.3f;
    CHECK(nw_engine_set_mesh(engine, vertices, 8, indices, 36, material_per_triangle, materials, 1) ==
          NW_ERROR_INVALID_ARGUMENT); /* material index 1 >= 1 material */
    REQUIRE(nw_engine_set_mesh(engine, vertices, 8, indices, 36, material_per_triangle, materials, 2) == NW_OK);

    memset(&source, 0, sizeof(source));
    source.position[0] = 1.5f;
    source.position[1] = 1.5f;
    source.position[2] = 2.5f;
    source.direction[0] = 1.0f;
    source.pattern = NW_PATTERN_CARDIOID;
    memset(receivers, 0, sizeof(receivers));
    receivers[0].position[0] = 4.5f;
    receivers[0].position[1] = 1.5f;
    receivers[0].position[2] = 2.0f;
    receivers[0].direction[0] = -1.0f;
    receivers[0].pattern = NW_PATTERN_OMNIDIRECTIONAL;
    receivers[1] = receivers[0];
    receivers[1].position[2] = 3.0f;
    receivers[1].pattern = NW_PATTERN_SUPERCARDIOID;
    REQUIRE(nw_engine_set_emitters(engine, &source, 1, receivers, 2) == NW_OK);

    REQUIRE(nw_simulation_settings_init(&settings) == NW_OK);
    settings.rays = 512;
    settings.bounces = 8;
    REQUIRE(nw_engine_set_settings(engine, &settings) == NW_OK);

    REQUIRE(nw_engine_simulate(engine) == NW_OK);
    CHECK(record.status_calls == 1);
    CHECK(record.ir_calls == 1);
    CHECK(record.log_calls > 0);
    CHECK(record.last_status == NW_STATUS_READY);
    CHECK(record.wrong_engine == 0);
    CHECK(record.ir_sample_rate == 48000.0);

    memset(&status, 0, sizeof(status));
    status.struct_size = (uint32_t)sizeof(status);
    REQUIRE(nw_engine_get_status(engine, &status) == NW_OK);
    CHECK(status.status == NW_STATUS_READY);
    CHECK(status.active_device_kind == NW_DEVICE_CPU);
    CHECK(status.traces == 1);

    /* Impulse responses: E1 gives energy 1 per receiver (one source). */
    for (r = 0; r < 2; ++r)
    {
        size_t copied = 0;
        REQUIRE(nw_engine_get_ir(engine, 0, r, NULL, 0, &lengths[r]) == NW_OK);
        REQUIRE(lengths[r] >= 4800); /* at least 0.1 s */
        CHECK(lengths[r] == (size_t)record.ir_length);
        irs[r] = (float*)malloc(lengths[r] * sizeof(float));
        REQUIRE(irs[r] != NULL);
        CHECK(nw_engine_get_ir(engine, 0, r, irs[r], lengths[r] - 1, &copied) == NW_ERROR_BUFFER_TOO_SMALL);
        REQUIRE(nw_engine_get_ir(engine, 0, r, irs[r], lengths[r], &copied) == NW_OK);
        CHECK(copied == lengths[r]);
        CHECK(fabs(energy(irs[r], lengths[r]) - 1.0) < 1e-3);
    }
    CHECK(lengths[0] == lengths[1]);
    CHECK(memcmp(irs[0], irs[1], lengths[0] * sizeof(float)) != 0); /* different receivers */

    /* process: after 50 ms of silence (crossfade from silence to the IR done) a unit impulse
     * returns the impulse response on every receiver. */
    {
        const int32_t block = 256;
        const size_t length = lengths[0];
        const size_t silence = 2400;
        const size_t total = silence + length;
        float* input = (float*)calloc(total, sizeof(float));
        float* outputs[2];
        double max_error = 0.0;
        size_t done = 0;
        size_t n;
        outputs[0] = (float*)calloc(total, sizeof(float));
        outputs[1] = (float*)calloc(total, sizeof(float));
        REQUIRE(input != NULL && outputs[0] != NULL && outputs[1] != NULL);
        input[silence] = 1.0f;
        CHECK(nw_engine_process(engine, NULL, outputs, block) == NW_ERROR_INVALID_ARGUMENT);
        while (done < total)
        {
            const int32_t count = (int32_t)((total - done) < (size_t)block ? (total - done) : (size_t)block);
            const float* in[1];
            float* out[2];
            in[0] = input + done;
            out[0] = outputs[0] + done;
            out[1] = outputs[1] + done;
            REQUIRE(nw_engine_process(engine, in, out, count) == NW_OK);
            done += (size_t)count;
        }
        for (r = 0; r < 2; ++r)
        {
            for (n = 0; n < silence; ++n)
                max_error = fmax(max_error, fabs(outputs[r][n]));
            for (n = 0; n < length; ++n)
                max_error = fmax(max_error, fabs(outputs[r][silence + n] - irs[r][n]));
        }
        printf("process: impulse -> IR, max deviation %.3g over %zu samples x 2 receivers\n", max_error, length);
        CHECK(max_error < 1e-4);
        free(input);
        free(outputs[0]);
        free(outputs[1]);
    }

    CHECK(nw_engine_destroy(engine) == NW_OK);
    free(irs[0]);
    free(irs[1]);

    REQUIRE(check_materials() == 0);
    REQUIRE(check_scene() == 0);

    if (failures != 0)
    {
        fprintf(stderr, "%d check(s) failed\n", failures);
        return 1;
    }
    printf("C API round trip against %s passed\n", "NoWave::c_shared");
    return 0;
}
