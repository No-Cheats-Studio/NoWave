/*
 * <nowave/nowave.h> alone, compiled as strict C11 (warnings as errors, see CMakeLists.txt).
 * Assigning every API function to a pointer of the documented type checks the C prototypes; the
 * layout list is compared with the one from header_cpp.cpp in CApiTests.cpp.
 */
#include <nowave/nowave.h>

#include <stddef.h>

_Static_assert(NW_MAX_SOURCES == 8 && NW_MAX_RECEIVERS == 8, "8 x 8 paths");
_Static_assert(NW_BAND_COUNT == 6, "six octave bands");
_Static_assert(NW_MATERIAL_ID_SIZE == 64 && NW_MATERIAL_NAME_SIZE == 128 && NW_MATERIAL_CLASS_COUNT == 18, "material limits");
_Static_assert(NW_MAX_JSON_SIZE == 4194304u && NW_MAX_PATH == 4096 && NW_MAX_IMAGE_DIMENSION == 8192, "input limits");
_Static_assert(sizeof(nw_result) == 4, "nw_result is a 32-bit integer");
_Static_assert(NW_OK == 0, "NW_OK is zero");

size_t nw_test_layout_c(size_t* values, size_t capacity);
int nw_test_prototypes_c(void);

#define NW_TEST_PUSH(value)       \
    do                            \
    {                             \
        if (count < capacity)     \
            values[count] = (value); \
        ++count;                  \
    } while (0)

size_t nw_test_layout_c(size_t* values, size_t capacity)
{
    size_t count = 0;
    NW_TEST_PUSH(sizeof(nw_engine_config));
    NW_TEST_PUSH(offsetof(nw_engine_config, struct_size));
    NW_TEST_PUSH(offsetof(nw_engine_config, num_sources));
    NW_TEST_PUSH(offsetof(nw_engine_config, num_receivers));
    NW_TEST_PUSH(offsetof(nw_engine_config, max_block_size));
    NW_TEST_PUSH(offsetof(nw_engine_config, sample_rate));
    NW_TEST_PUSH(offsetof(nw_engine_config, max_ir_seconds));
    NW_TEST_PUSH(offsetof(nw_engine_config, memory_budget_bytes));
    NW_TEST_PUSH(offsetof(nw_engine_config, normalization));
    NW_TEST_PUSH(offsetof(nw_engine_config, cpu_threads));
    NW_TEST_PUSH(offsetof(nw_engine_config, device));
    NW_TEST_PUSH(sizeof(nw_simulation_settings));
    NW_TEST_PUSH(offsetof(nw_simulation_settings, struct_size));
    NW_TEST_PUSH(offsetof(nw_simulation_settings, rays));
    NW_TEST_PUSH(offsetof(nw_simulation_settings, bounces));
    NW_TEST_PUSH(sizeof(nw_material));
    NW_TEST_PUSH(offsetof(nw_material, absorption));
    NW_TEST_PUSH(offsetof(nw_material, scattering));
    NW_TEST_PUSH(sizeof(nw_emitter));
    NW_TEST_PUSH(offsetof(nw_emitter, position));
    NW_TEST_PUSH(offsetof(nw_emitter, direction));
    NW_TEST_PUSH(offsetof(nw_emitter, pattern));
    NW_TEST_PUSH(sizeof(nw_engine_status));
    NW_TEST_PUSH(offsetof(nw_engine_status, struct_size));
    NW_TEST_PUSH(offsetof(nw_engine_status, status));
    NW_TEST_PUSH(offsetof(nw_engine_status, fallback_active));
    NW_TEST_PUSH(offsetof(nw_engine_status, ir_truncated));
    NW_TEST_PUSH(offsetof(nw_engine_status, has_active_device));
    NW_TEST_PUSH(offsetof(nw_engine_status, active_device_kind));
    NW_TEST_PUSH(offsetof(nw_engine_status, active_device_id));
    NW_TEST_PUSH(offsetof(nw_engine_status, active_device_name));
    NW_TEST_PUSH(offsetof(nw_engine_status, traces));
    NW_TEST_PUSH(offsetof(nw_engine_status, syntheses));
    NW_TEST_PUSH(sizeof(nw_device_properties));
    NW_TEST_PUSH(offsetof(nw_device_properties, struct_size));
    NW_TEST_PUSH(offsetof(nw_device_properties, kind));
    NW_TEST_PUSH(offsetof(nw_device_properties, id));
    NW_TEST_PUSH(offsetof(nw_device_properties, name));
    NW_TEST_PUSH(sizeof(nw_material_definition));
    NW_TEST_PUSH(offsetof(nw_material_definition, struct_size));
    NW_TEST_PUSH(offsetof(nw_material_definition, material_class));
    NW_TEST_PUSH(offsetof(nw_material_definition, viewport_style));
    NW_TEST_PUSH(offsetof(nw_material_definition, surfaces));
    NW_TEST_PUSH(offsetof(nw_material_definition, provenance));
    NW_TEST_PUSH(offsetof(nw_material_definition, estimated_fields));
    NW_TEST_PUSH(offsetof(nw_material_definition, match_priority));
    NW_TEST_PUSH(offsetof(nw_material_definition, is_built_in));
    NW_TEST_PUSH(offsetof(nw_material_definition, absorption));
    NW_TEST_PUSH(offsetof(nw_material_definition, scattering));
    NW_TEST_PUSH(offsetof(nw_material_definition, id));
    NW_TEST_PUSH(offsetof(nw_material_definition, name));
    NW_TEST_PUSH(sizeof(nw_image));
    NW_TEST_PUSH(offsetof(nw_image, struct_size));
    NW_TEST_PUSH(offsetof(nw_image, width));
    NW_TEST_PUSH(offsetof(nw_image, height));
    NW_TEST_PUSH(offsetof(nw_image, channels));
    NW_TEST_PUSH(offsetof(nw_image, bits_per_channel));
    NW_TEST_PUSH(offsetof(nw_image, reserved));
    NW_TEST_PUSH(offsetof(nw_image, data));
    NW_TEST_PUSH(offsetof(nw_image, row_stride_bytes));
    NW_TEST_PUSH(sizeof(nw_pbr_input));
    NW_TEST_PUSH(offsetof(nw_pbr_input, struct_size));
    NW_TEST_PUSH(offsetof(nw_pbr_input, material_class));
    NW_TEST_PUSH(offsetof(nw_pbr_input, normal_convention));
    NW_TEST_PUSH(offsetof(nw_pbr_input, tile_size_m));
    NW_TEST_PUSH(offsetof(nw_pbr_input, displacement_depth_m));
    NW_TEST_PUSH(offsetof(nw_pbr_input, reserved));
    NW_TEST_PUSH(offsetof(nw_pbr_input, height));
    NW_TEST_PUSH(offsetof(nw_pbr_input, normal));
    NW_TEST_PUSH(sizeof(nw_pbr_report));
    NW_TEST_PUSH(offsetof(nw_pbr_report, struct_size));
    NW_TEST_PUSH(offsetof(nw_pbr_report, source));
    NW_TEST_PUSH(offsetof(nw_pbr_report, sigma_height_m));
    NW_TEST_PUSH(offsetof(nw_pbr_report, integrability_residual));
    return count;
}

int nw_test_prototypes_c(void)
{
    const char* (*version)(void) = nw_version_string;
    const char* (*result_string)(nw_result) = nw_result_string;
    const char* (*last_error)(void) = nw_last_error_message;
    nw_result (*config_init)(nw_engine_config*) = nw_engine_config_init;
    nw_result (*settings_init)(nw_simulation_settings*) = nw_simulation_settings_init;
    nw_result (*device_count)(int32_t*) = nw_device_count;
    nw_result (*device_info)(int32_t, nw_device_properties*) = nw_device_info;
    nw_result (*preset_count)(int32_t*) = nw_room_preset_count;
    nw_result (*preset_key)(int32_t, const char**) = nw_room_preset_key;
    nw_result (*create)(const nw_engine_config*, nw_engine**) = nw_engine_create;
    nw_result (*destroy)(nw_engine*) = nw_engine_destroy;
    nw_result (*set_mesh)(nw_engine*, const float*, size_t, const uint32_t*, size_t, const uint32_t*,
                          const nw_material*, size_t) = nw_engine_set_mesh;
    nw_result (*load_preset)(nw_engine*, const char*) = nw_engine_load_room_preset;
    nw_result (*set_emitters)(nw_engine*, const nw_emitter*, int32_t, const nw_emitter*, int32_t) =
        nw_engine_set_emitters;
    nw_result (*set_settings)(nw_engine*, const nw_simulation_settings*) = nw_engine_set_settings;
    nw_result (*set_callbacks)(nw_engine*, nw_status_fn, nw_ir_ready_fn, nw_log_fn, void*) =
        nw_engine_set_callbacks;
    nw_result (*start)(nw_engine*) = nw_engine_start;
    nw_result (*stop)(nw_engine*) = nw_engine_stop;
    nw_result (*simulate)(nw_engine*) = nw_engine_simulate;
    nw_result (*prepare)(nw_engine*, double, int32_t) = nw_engine_prepare;
    nw_result (*process)(nw_engine*, const float* const*, float* const*, int32_t) = nw_engine_process;
    nw_result (*reset)(nw_engine*) = nw_engine_reset;
    nw_result (*tail)(const nw_engine*, double*) = nw_engine_get_tail_seconds;
    nw_result (*get_ir)(const nw_engine*, int32_t, int32_t, float*, size_t, size_t*) = nw_engine_get_ir;
    nw_result (*get_status)(const nw_engine*, nw_engine_status*) = nw_engine_get_status;
    nw_result (*set_device)(nw_engine*, const char*) = nw_engine_set_device;
    nw_result (*class_count)(int32_t*) = nw_material_class_count;
    nw_result (*class_key)(int32_t, const char**) = nw_material_class_key;
    nw_result (*definition_init)(nw_material_definition*) = nw_material_definition_init;
    nw_result (*pbr_input_init)(nw_pbr_input*) = nw_pbr_input_init;
    nw_result (*library_create)(int32_t, nw_material_library**) = nw_material_library_create;
    nw_result (*library_destroy)(nw_material_library*) = nw_material_library_destroy;
    nw_result (*library_count)(const nw_material_library*, int32_t*) = nw_material_library_count;
    nw_result (*library_get)(const nw_material_library*, int32_t, nw_material_definition*) = nw_material_library_get;
    nw_result (*library_find)(const nw_material_library*, const char*, int32_t*) = nw_material_library_find;
    nw_result (*library_add)(nw_material_library*, const nw_material_definition*, int32_t, int32_t*) =
        nw_material_library_add;
    nw_result (*library_add_json)(nw_material_library*, const char*, size_t, int32_t, int32_t*) =
        nw_material_library_add_json;
    nw_result (*library_to_json)(const nw_material_library*, const char*, char*, size_t, size_t*) =
        nw_material_library_to_json;
    nw_result (*library_load)(nw_material_library*, const char*, int32_t*, int32_t*) =
        nw_material_library_load_directory;
    nw_result (*library_save)(const nw_material_library*, const char*, const char*, int32_t) =
        nw_material_library_save;
    nw_result (*default_directory)(char*, size_t, size_t*) = nw_material_default_user_directory;
    nw_result (*estimate_pbr)(const nw_material_library*, const nw_pbr_input*, const char*, const char*,
                              nw_material_definition*, nw_pbr_report*) = nw_material_estimate_pbr;

    /* Count the non-null pointers: all 42 functions must exist. */
    int present = 0;
    present += version != NULL;
    present += result_string != NULL;
    present += last_error != NULL;
    present += config_init != NULL;
    present += settings_init != NULL;
    present += device_count != NULL;
    present += device_info != NULL;
    present += preset_count != NULL;
    present += preset_key != NULL;
    present += create != NULL;
    present += destroy != NULL;
    present += set_mesh != NULL;
    present += load_preset != NULL;
    present += set_emitters != NULL;
    present += set_settings != NULL;
    present += set_callbacks != NULL;
    present += start != NULL;
    present += stop != NULL;
    present += simulate != NULL;
    present += prepare != NULL;
    present += process != NULL;
    present += reset != NULL;
    present += tail != NULL;
    present += get_ir != NULL;
    present += get_status != NULL;
    present += set_device != NULL;
    present += class_count != NULL;
    present += class_key != NULL;
    present += definition_init != NULL;
    present += pbr_input_init != NULL;
    present += library_create != NULL;
    present += library_destroy != NULL;
    present += library_count != NULL;
    present += library_get != NULL;
    present += library_find != NULL;
    present += library_add != NULL;
    present += library_add_json != NULL;
    present += library_to_json != NULL;
    present += library_load != NULL;
    present += library_save != NULL;
    present += default_directory != NULL;
    present += estimate_pbr != NULL;
    return present;
}
