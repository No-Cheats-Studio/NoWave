# core/CMakeLists.txt
# NoWave::core: the JUCE-free library (scene, raytracer, synthesis, convolution, engine).
# nowave_core is an INTERFACE aggregate; the modules below are linked into it as they are filled.

configure_file(include/nowave/version.h.in
               "${CMAKE_CURRENT_BINARY_DIR}/include/nowave/version.h"
               @ONLY)

add_library(nowave_core INTERFACE)
add_library(NoWave::core ALIAS nowave_core)

target_include_directories(nowave_core
    INTERFACE
        "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
        "$<BUILD_INTERFACE:${CMAKE_CURRENT_BINARY_DIR}/include>"
)
target_compile_features(nowave_core INTERFACE cxx_std_20)

# Modules (nowave_<module>); each links its target into nowave_core once it exists. Module targets
# link nowave_compile_options PRIVATE (MSVC /MP, so CL_MPCount takes effect).
add_subdirectory(src/scene)
add_subdirectory(src/sim)
add_subdirectory(src/engine)
add_subdirectory(src/convolution)
add_subdirectory(src/synthesis)
