# NoWave as a FetchContent subproject (no installed SDK): builds the core from source.
#   cmake -S . -B build -DNOWAVE_SOURCE_DIR=<NoWave source tree>
#   cmake --build build --config Release
# Needs what a NoWave build needs: the Vulkan SDK (headers and glslc, A-9) and the downloads of
# cmake/NoWaveDependencies.cmake (pinned by hash). As a subproject NoWave builds neither the plugin
# nor its tests and installs nothing; NoWave::core, NoWave::c and NoWave::c_shared are available.
# A release archive works the same way: FetchContent_Declare(NoWave URL <archive> URL_HASH SHA256=<hash>).
cmake_minimum_required(VERSION 3.25)
project(nowave_example_fetchcontent LANGUAGES C CXX)

set(NOWAVE_SOURCE_DIR "" CACHE PATH "NoWave source tree")
if(NOT IS_DIRECTORY "${NOWAVE_SOURCE_DIR}")
    message(FATAL_ERROR "Set NOWAVE_SOURCE_DIR to the NoWave source tree (got '${NOWAVE_SOURCE_DIR}')")
endif()

include(FetchContent)
FetchContent_Declare(NoWave SOURCE_DIR "${NOWAVE_SOURCE_DIR}")
FetchContent_MakeAvailable(NoWave)

# The same program as examples/cpp.
add_executable(nowave_example_fetchcontent ../cpp/main.cpp)
target_link_libraries(nowave_example_fetchcontent PRIVATE NoWave::core)
# Warning level of the example (the SDK's nowave_warnings is not part of the installed package).
target_compile_options(nowave_example_fetchcontent PRIVATE
    "$<$<COMPILE_LANG_AND_ID:C,MSVC>:/W4>" "$<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/W4>"
    "$<$<COMPILE_LANG_AND_ID:C,GNU,Clang,AppleClang>:-Wall;-Wextra>"
    "$<$<COMPILE_LANG_AND_ID:CXX,GNU,Clang,AppleClang>:-Wall;-Wextra>")
