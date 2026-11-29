cmake_minimum_required(VERSION 3.25)

# Single source of the version: core/ generates <nowave/version.h> from it and the plugin reads it.
project(NoWave VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(NOWAVE_BUILD_PLUGIN "Build the JUCE plugin (VST3 + Standalone)" ${PROJECT_IS_TOP_LEVEL})
option(NOWAVE_BUILD_TESTS "Build the Catch2 test programs and register them with CTest" ${PROJECT_IS_TOP_LEVEL})
option(NOWAVE_BUILD_C_API "Build the C API (nw_)" ON)

# Compile options shared by every NoWave-owned target (not by third-party code).
# /MP lets MSBuild honour CL_MPCount; JUCE already sets it on its own targets.
add_library(nowave_compile_options INTERFACE)
target_compile_features(nowave_compile_options INTERFACE cxx_std_20)
target_compile_options(nowave_compile_options INTERFACE $<$<CXX_COMPILER_ID:MSVC>:/MP>)

include(cmake/NoWaveDependencies.cmake)

add_subdirectory(core)

if(NOWAVE_BUILD_C_API)
    add_subdirectory(capi)
endif()

if(NOWAVE_BUILD_PLUGIN)
    add_subdirectory(adapters/juce)
    # include() instead of add_subdirectory(): the plugin target stays in the top-level binary
    # directory, so build/<preset>/NoWave_artefacts/... (used by release.yml) does not move.
    include(cmake/NoWavePlugin.cmake)
endif()

if(NOWAVE_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()
