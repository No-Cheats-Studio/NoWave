# nowave_sim: BVH, GPU layouts, compute shader with the energy estimators, chunked Vulkan
# raytracer (Vulkan loaded at runtime through volk), CPU raytracer (1:1 port of the shader),
# device list (GPUs + CPU) and emitter layout.

# Compute shader -> SPIR-V -> C header (raytracer_spv.h, private to this module).
set(NOWAVE_SHADER_SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/shaders/raytracer.comp")
set(NOWAVE_SHADER_DIR "${CMAKE_CURRENT_BINARY_DIR}/generated")
set(NOWAVE_SHADER_SPV "${NOWAVE_SHADER_DIR}/raytracer.spv")
set(NOWAVE_SHADER_HEADER "${NOWAVE_SHADER_DIR}/raytracer_spv.h")

add_custom_command(
    OUTPUT "${NOWAVE_SHADER_SPV}" "${NOWAVE_SHADER_HEADER}"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${NOWAVE_SHADER_DIR}"
    COMMAND "${GLSLC_EXECUTABLE}" --target-env=vulkan1.1 -O
            "${NOWAVE_SHADER_SOURCE}" -o "${NOWAVE_SHADER_SPV}"
    COMMAND "${CMAKE_COMMAND}"
            "-DSPV_FILE=${NOWAVE_SHADER_SPV}"
            "-DHEADER_FILE=${NOWAVE_SHADER_HEADER}"
            -P "${NoWave_SOURCE_DIR}/cmake/spv_to_header.cmake"
    DEPENDS
        "${NOWAVE_SHADER_SOURCE}"
        "${NoWave_SOURCE_DIR}/cmake/spv_to_header.cmake"
    COMMENT "Compiling raytracer.comp to SPIR-V"
    VERBATIM
)

set(NOWAVE_SIM_PUBLIC_DIR "${NoWave_SOURCE_DIR}/core/include/nowave/sim")

add_library(nowave_sim STATIC
    "${NOWAVE_SIM_PUBLIC_DIR}/Devices.h"
    "${NOWAVE_SIM_PUBLIC_DIR}/EmitterLayout.h"
    "${NOWAVE_SIM_PUBLIC_DIR}/RaySegment.h"
    BVHBuilder.cpp
    BVHBuilder.h
    ChunkPlan.cpp
    ChunkPlan.h
    CpuRaytracer.cpp
    CpuRaytracer.h
    Devices.cpp
    EmitterLayout.cpp
    GpuLayout.h
    RaytraceBackend.cpp
    RaytraceBackend.h
    RaytraceParameters.h
    ShaderMath.h
    VulkanContext.cpp
    VulkanContext.h
    VulkanRaytracer.cpp
    VulkanRaytracer.h
    shaders/raytracer.comp
    "${NOWAVE_SHADER_HEADER}"
)
set_source_files_properties(shaders/raytracer.comp PROPERTIES HEADER_FILE_ONLY TRUE)
set_target_properties(nowave_sim PROPERTIES POSITION_INDEPENDENT_CODE ON)

target_include_directories(nowave_sim PRIVATE "${NOWAVE_SHADER_DIR}")
# Vulkan headers and volk come with nowave_core_internal (core/CMakeLists.txt); std::thread for the
# CPU raytracer needs the platform thread library. volk is linked here once more on its own: the
# internal target is build-only, and the static library must still pass the volk library on to
# installed consumers (NoWave::dep_volk).
find_package(Threads REQUIRED)
target_link_libraries(nowave_sim
    PUBLIC
        nowave_scene
        Threads::Threads
    PRIVATE
        $<BUILD_INTERFACE:nowave_core_internal>
        $<BUILD_INTERFACE:nowave_compile_options>
        $<BUILD_INTERFACE:nowave_warnings>
        volk
)

# volk goes into the plugin (a shared library on Linux) and later into NoWave::c_shared.
set_target_properties(volk PROPERTIES POSITION_INDEPENDENT_CODE ON)

target_link_libraries(nowave_core INTERFACE nowave_sim)

# Generated SPIR-V header for white-box tests (tests/core/sim/LayoutTests.cpp compares the shader's
# std430 offsets with the CPU mirrors). Build order: the header is a custom command of nowave_sim,
# which every consumer of NoWave::core depends on.
add_library(nowave_sim_spirv INTERFACE)
target_include_directories(nowave_sim_spirv INTERFACE "${NOWAVE_SHADER_DIR}")
