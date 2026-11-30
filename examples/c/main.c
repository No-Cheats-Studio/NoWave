/* NoWave C example: the "studio" room preset, one CPU simulation pass, the IR length.
 * Built twice (examples/c/CMakeLists.txt): against NoWave::c (static) and NoWave::c_shared. */
#include <nowave/nowave.h>

#include <stdio.h>

#ifndef NOWAVE_EXAMPLE_VARIANT
#define NOWAVE_EXAMPLE_VARIANT "C"
#endif

static int fail(const char* what, nw_result result)
{
    fprintf(stderr, "%s: %s (%s)\n", what, nw_result_string(result), nw_last_error_message());
    return 1;
}

int main(void)
{
    nw_engine_config config;
    nw_simulation_settings settings;
    nw_engine* engine = NULL;
    nw_result result;
    size_t length = 0;
    double seconds = 0.0;
    int exit_code = 0;

    /* The plugin's default emitters: a vocal source and a cardioid microphone, 4 m apart and
     * facing each other (positions in metres, directions need not be unit length). */
    const nw_emitter source = { { -2.0f, 1.5f, 0.0f }, { 1.0f, 0.0f, 0.0f }, NW_PATTERN_CARDIOID };
    const nw_emitter receiver = { { 2.0f, 1.5f, 0.0f }, { -1.0f, 0.0f, 0.0f }, NW_PATTERN_CARDIOID };

    nw_engine_config_init(&config); /* 1 source, 1 receiver, 48 kHz */
    config.device = "cpu";          /* no GPU needed */
    result = nw_engine_create(&config, &engine);
    if (result != NW_OK)
        return fail("nw_engine_create", result);

    nw_simulation_settings_init(&settings); /* fewer rays than the default: a quick example */
    settings.rays = 512;
    settings.bounces = 8;

    if ((result = nw_engine_load_room_preset(engine, "studio")) != NW_OK)
        exit_code = fail("nw_engine_load_room_preset", result);
    else if ((result = nw_engine_set_emitters(engine, &source, 1, &receiver, 1)) != NW_OK)
        exit_code = fail("nw_engine_set_emitters", result);
    else if ((result = nw_engine_set_settings(engine, &settings)) != NW_OK)
        exit_code = fail("nw_engine_set_settings", result);
    else if ((result = nw_engine_simulate(engine)) != NW_OK) /* on the calling thread */
        exit_code = fail("nw_engine_simulate", result);
    else if ((result = nw_engine_get_ir(engine, 0, 0, NULL, 0, &length)) != NW_OK)
        exit_code = fail("nw_engine_get_ir", result);
    else
    {
        nw_engine_get_tail_seconds(engine, &seconds);
        printf("NoWave %s (%s): ir_length_samples=%lu ir_seconds=%.3f\n", nw_version_string(),
               NOWAVE_EXAMPLE_VARIANT, (unsigned long)length, seconds);
        exit_code = length > 0 ? 0 : 1;
    }

    nw_engine_destroy(engine);
    return exit_code;
}
