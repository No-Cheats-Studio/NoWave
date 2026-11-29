/*
 * C API round trip in plain C11 against the shared library NoWave::c_shared (phase-1 P10):
 * create -> mesh -> simulate -> get_ir -> process -> destroy, with callbacks and a user pointer.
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

    if (failures != 0)
    {
        fprintf(stderr, "%d check(s) failed\n", failures);
        return 1;
    }
    printf("C API round trip against %s passed\n", "NoWave::c_shared");
    return 0;
}
