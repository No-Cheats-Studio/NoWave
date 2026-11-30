# core/CMakeLists.txt
# NoWave::core: the plugin-framework-free library (materials, scene, room generator, raytracer,
# synthesis, convolution, engine).
# nowave_core is an INTERFACE aggregate; every module links its target into it once it exists.

configure_file(include/nowave/version.h.in
               "${CMAKE_CURRENT_BINARY_DIR}/include/nowave/version.h"
               @ONLY)

# Public headers <nowave/...> (source tree and generated version.h), shared by all modules. In the
# installed SDK they live under <prefix>/include (cmake/NoWaveInstall.cmake).
add_library(nowave_headers INTERFACE)
target_include_directories(nowave_headers
    INTERFACE
        "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
        "$<BUILD_INTERFACE:${CMAKE_CURRENT_BINARY_DIR}/include>"
        "$<INSTALL_INTERFACE:include>"
)
target_compile_features(nowave_headers INTERFACE cxx_std_20)

# Private module headers ("scene/...", "sim/..."): only for module sources and white-box tests,
# never for the plugin, the C API or the plugin adapter. The sim headers include <volk.h>: Vulkan
# is loaded at runtime (volk), so only the Vulkan headers are used and nothing links vulkan-1.
# Build-only: the modules link it as $<BUILD_INTERFACE:nowave_core_internal> (like the compile
# options and warnings), so the installed package never references it; nowave_sim links the volk
# library itself.
add_library(nowave_core_internal INTERFACE)
target_include_directories(nowave_core_internal INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_compile_definitions(nowave_core_internal INTERFACE VK_NO_PROTOTYPES)
target_link_libraries(nowave_core_internal INTERFACE Vulkan::Headers volk::volk)

add_library(nowave_core INTERFACE)
add_library(NoWave::core ALIAS nowave_core)
target_link_libraries(nowave_core INTERFACE nowave_headers)

# Built-in data (JSON under core/resources) is embedded into the modules at build time.
include("${NoWave_SOURCE_DIR}/cmake/NoWaveEmbed.cmake")

# Modules (nowave_<module>, STATIC, position-independent so they can go into shared libraries).
# Module targets link nowave_compile_options PRIVATE (MSVC /MP, so CL_MPCount takes effect) and
# nowave_warnings (/W4 or -Wall -Wextra, see the top level), both as $<BUILD_INTERFACE:...>: a static
# library passes its PRIVATE links on as $<LINK_ONLY:...>, and these must not reach the SDK.
# Direction (phase 2): material <- scene <- generator, scene <- sim <- engine; sim and engine do
# not depend on the generator.
add_subdirectory(src/material)
add_subdirectory(src/scene)
add_subdirectory(src/generator)
add_subdirectory(src/sim)
add_subdirectory(src/engine)
add_subdirectory(src/convolution)
add_subdirectory(src/synthesis)

# Aggregate: material, scene, generator, sim, engine and synthesis link themselves in;
# the convolution has no aggregate line of its own (P03), so it is added here.
target_link_libraries(nowave_core INTERFACE nowave_convolution)
