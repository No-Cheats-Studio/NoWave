// <nowave/nowave.h> alone, compiled as C++ (warnings as errors, see CMakeLists.txt). The layout
// list must equal the one of header_c.c (CApiTests.cpp); every function must be noexcept in C++.
#include <nowave/nowave.h>

#include <cstddef>
#include <cstdint>
#include <type_traits>
#include <utility>

static_assert(NW_MAX_SOURCES == 8 && NW_MAX_RECEIVERS == 8, "8 x 8 paths");
static_assert(std::is_same_v<nw_result, std::int32_t>, "nw_result is a 32-bit integer");
static_assert(std::is_standard_layout_v<nw_engine_config> && std::is_trivially_copyable_v<nw_engine_config>);
static_assert(std::is_standard_layout_v<nw_engine_status> && std::is_trivially_copyable_v<nw_engine_status>);
static_assert(std::is_standard_layout_v<nw_material_definition> && std::is_trivially_copyable_v<nw_material_definition>);
static_assert(std::is_standard_layout_v<nw_image> && std::is_trivially_copyable_v<nw_image>);
static_assert(std::is_standard_layout_v<nw_pbr_input> && std::is_trivially_copyable_v<nw_pbr_input>);
static_assert(std::is_standard_layout_v<nw_pbr_report> && std::is_trivially_copyable_v<nw_pbr_report>);

// No exception can leave the C interface: C++ callers see every function as noexcept.
static_assert(noexcept(nw_version_string()));
static_assert(noexcept(nw_engine_create(nullptr, nullptr)));
static_assert(noexcept(nw_engine_destroy(nullptr)));
static_assert(noexcept(nw_engine_simulate(nullptr)));
static_assert(noexcept(nw_engine_process(nullptr, nullptr, nullptr, 0)));
static_assert(noexcept(nw_engine_get_ir(nullptr, 0, 0, nullptr, 0, nullptr)));
static_assert(noexcept(nw_engine_set_mesh(nullptr, nullptr, 0, nullptr, 0, nullptr, nullptr, 0)));
static_assert(noexcept(nw_material_class_key(0, nullptr)));
static_assert(noexcept(nw_material_library_create(0, nullptr)));
static_assert(noexcept(nw_material_library_destroy(nullptr)));
static_assert(noexcept(nw_material_library_add_json(nullptr, nullptr, 0, 0, nullptr)));
static_assert(noexcept(nw_material_library_to_json(nullptr, nullptr, nullptr, 0, nullptr)));
static_assert(noexcept(nw_material_library_load_directory(nullptr, nullptr, nullptr, nullptr)));
static_assert(noexcept(nw_material_estimate_pbr(nullptr, nullptr, nullptr, nullptr, nullptr, nullptr)));

std::size_t nw_test_layout_cpp(std::size_t* values, std::size_t capacity);

std::size_t nw_test_layout_cpp(std::size_t* values, std::size_t capacity)
{
    std::size_t count = 0;
    const auto push = [&](std::size_t value)
    {
        if (count < capacity)
            values[count] = value;
        ++count;
    };
    push(sizeof(nw_engine_config));
    push(offsetof(nw_engine_config, struct_size));
    push(offsetof(nw_engine_config, num_sources));
    push(offsetof(nw_engine_config, num_receivers));
    push(offsetof(nw_engine_config, max_block_size));
    push(offsetof(nw_engine_config, sample_rate));
    push(offsetof(nw_engine_config, max_ir_seconds));
    push(offsetof(nw_engine_config, memory_budget_bytes));
    push(offsetof(nw_engine_config, normalization));
    push(offsetof(nw_engine_config, cpu_threads));
    push(offsetof(nw_engine_config, device));
    push(sizeof(nw_simulation_settings));
    push(offsetof(nw_simulation_settings, struct_size));
    push(offsetof(nw_simulation_settings, rays));
    push(offsetof(nw_simulation_settings, bounces));
    push(sizeof(nw_material));
    push(offsetof(nw_material, absorption));
    push(offsetof(nw_material, scattering));
    push(sizeof(nw_emitter));
    push(offsetof(nw_emitter, position));
    push(offsetof(nw_emitter, direction));
    push(offsetof(nw_emitter, pattern));
    push(sizeof(nw_engine_status));
    push(offsetof(nw_engine_status, struct_size));
    push(offsetof(nw_engine_status, status));
    push(offsetof(nw_engine_status, fallback_active));
    push(offsetof(nw_engine_status, ir_truncated));
    push(offsetof(nw_engine_status, has_active_device));
    push(offsetof(nw_engine_status, active_device_kind));
    push(offsetof(nw_engine_status, active_device_id));
    push(offsetof(nw_engine_status, active_device_name));
    push(offsetof(nw_engine_status, traces));
    push(offsetof(nw_engine_status, syntheses));
    push(sizeof(nw_device_properties));
    push(offsetof(nw_device_properties, struct_size));
    push(offsetof(nw_device_properties, kind));
    push(offsetof(nw_device_properties, id));
    push(offsetof(nw_device_properties, name));
    push(sizeof(nw_material_definition));
    push(offsetof(nw_material_definition, struct_size));
    push(offsetof(nw_material_definition, material_class));
    push(offsetof(nw_material_definition, viewport_style));
    push(offsetof(nw_material_definition, surfaces));
    push(offsetof(nw_material_definition, provenance));
    push(offsetof(nw_material_definition, estimated_fields));
    push(offsetof(nw_material_definition, match_priority));
    push(offsetof(nw_material_definition, is_built_in));
    push(offsetof(nw_material_definition, absorption));
    push(offsetof(nw_material_definition, scattering));
    push(offsetof(nw_material_definition, id));
    push(offsetof(nw_material_definition, name));
    push(sizeof(nw_image));
    push(offsetof(nw_image, struct_size));
    push(offsetof(nw_image, width));
    push(offsetof(nw_image, height));
    push(offsetof(nw_image, channels));
    push(offsetof(nw_image, bits_per_channel));
    push(offsetof(nw_image, reserved));
    push(offsetof(nw_image, data));
    push(offsetof(nw_image, row_stride_bytes));
    push(sizeof(nw_pbr_input));
    push(offsetof(nw_pbr_input, struct_size));
    push(offsetof(nw_pbr_input, material_class));
    push(offsetof(nw_pbr_input, normal_convention));
    push(offsetof(nw_pbr_input, tile_size_m));
    push(offsetof(nw_pbr_input, displacement_depth_m));
    push(offsetof(nw_pbr_input, reserved));
    push(offsetof(nw_pbr_input, height));
    push(offsetof(nw_pbr_input, normal));
    push(sizeof(nw_pbr_report));
    push(offsetof(nw_pbr_report, struct_size));
    push(offsetof(nw_pbr_report, source));
    push(offsetof(nw_pbr_report, sigma_height_m));
    push(offsetof(nw_pbr_report, integrability_residual));
    return count;
}
