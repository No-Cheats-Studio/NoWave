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

// No exception can leave the C interface: C++ callers see every function as noexcept.
static_assert(noexcept(nw_version_string()));
static_assert(noexcept(nw_engine_create(nullptr, nullptr)));
static_assert(noexcept(nw_engine_destroy(nullptr)));
static_assert(noexcept(nw_engine_simulate(nullptr)));
static_assert(noexcept(nw_engine_process(nullptr, nullptr, nullptr, 0)));
static_assert(noexcept(nw_engine_get_ir(nullptr, 0, 0, nullptr, 0, nullptr)));
static_assert(noexcept(nw_engine_set_mesh(nullptr, nullptr, 0, nullptr, 0, nullptr, nullptr, 0)));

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
    return count;
}
