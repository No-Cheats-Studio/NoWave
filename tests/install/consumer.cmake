# tests/install/consumer.cmake: consumer tests of the NoWave SDK (P3-06), run as a CMake script.
#
# NOWAVE_MODE=consumer (ctest install/consumer, label install):
#   1. installs the component NoWave_SDK of NOWAVE_BUILD_DIR into a fresh prefix, once per
#      configuration in NOWAVE_CONFIGS (Windows: Release and Debug may share the prefix, P3-Q9);
#   2. checks the package files, the layout and that no build-machine path reached the package;
#   3. configures, builds and runs the installed examples (share/nowave/examples/{cpp,c}) per
#      configuration with find_package(NoWave CONFIG) from that prefix; every program must report
#      an IR length > 0.
# NOWAVE_MODE=fetchcontent (ctest install/fetchcontent, label install-fetch, heavy):
#   builds examples/fetchcontent, i.e. the whole core as a FetchContent subproject, and runs it.
#   The third-party sources come from the calling build tree (NOWAVE_DEP_DIRS), and
#   FETCHCONTENT_FULLY_DISCONNECTED forbids any download.
#
# Inputs (-D): NOWAVE_MODE, NOWAVE_SOURCE_DIR, NOWAVE_BUILD_DIR, NOWAVE_WORK_DIR, NOWAVE_CONFIGS
# (list, ';' or '|' separated; may be empty for a single-config tree without CMAKE_BUILD_TYPE),
# NOWAVE_GENERATOR, NOWAVE_GENERATOR_PLATFORM, NOWAVE_GENERATOR_TOOLSET, NOWAVE_C_COMPILER,
# NOWAVE_CXX_COMPILER, NOWAVE_OSX_ARCHITECTURES, NOWAVE_OSX_DEPLOYMENT_TARGET, NOWAVE_EXE_SUFFIX,
# NOWAVE_LIBDIR, NOWAVE_DEP_DIRS (fetchcontent: NAME=dir entries separated by '|'),
# NOWAVE_EXPECT_MOLTENVK (ON: lib/libMoltenVK.dylib must be installed, macOS, P3-14b).
#
# Builds use --parallel $ENV{CMAKE_BUILD_PARALLEL_LEVEL} (default 1); with Visual Studio the
# compiler processes per project are capped at 3 (CL_MPCount), as for every local NoWave build.

cmake_minimum_required(VERSION 3.25)

foreach(required IN ITEMS NOWAVE_MODE NOWAVE_SOURCE_DIR NOWAVE_WORK_DIR NOWAVE_GENERATOR)
    if(NOT DEFINED ${required} OR "${${required}}" STREQUAL "")
        message(FATAL_ERROR "consumer.cmake: ${required} is required")
    endif()
endforeach()
if(NOT DEFINED NOWAVE_LIBDIR OR NOWAVE_LIBDIR STREQUAL "")
    set(NOWAVE_LIBDIR lib)
endif()
string(REPLACE "|" ";" NOWAVE_CONFIGS "${NOWAVE_CONFIGS}")
if(NOWAVE_CONFIGS STREQUAL "")
    set(NOWAVE_CONFIGS "-")   # "-": one pass without --config (single-config, no build type)
endif()

file(REMOVE_RECURSE "${NOWAVE_WORK_DIR}")
file(MAKE_DIRECTORY "${NOWAVE_WORK_DIR}")

set(multi_config FALSE)
if(NOWAVE_GENERATOR MATCHES "^Visual Studio|^Xcode$|Multi-Config$")
    set(multi_config TRUE)
endif()

# ------------------------------------------------------------------------------------ helpers
# Runs a command; on failure prints the end of its output and stops.
function(nowave_run step)
    execute_process(COMMAND ${ARGN}
        RESULT_VARIABLE result
        OUTPUT_VARIABLE output
        ERROR_VARIABLE output
        TIMEOUT 3000
    )
    if(NOT result EQUAL 0)
        string(LENGTH "${output}" length)
        if(length GREATER 6000)
            math(EXPR start "${length} - 6000")
            string(SUBSTRING "${output}" ${start} -1 output)
        endif()
        message(FATAL_ERROR "${step} failed (${result}):\n${output}")
    endif()
    set(nowave_run_output "${output}" PARENT_SCOPE)
endfunction()

set(generator_args -G "${NOWAVE_GENERATOR}")
if(NOWAVE_GENERATOR_PLATFORM)
    list(APPEND generator_args -A "${NOWAVE_GENERATOR_PLATFORM}")
endif()
if(NOWAVE_GENERATOR_TOOLSET)
    list(APPEND generator_args -T "${NOWAVE_GENERATOR_TOOLSET}")
endif()
if(NOT NOWAVE_GENERATOR MATCHES "^Visual Studio|^Xcode$")
    if(NOWAVE_C_COMPILER)
        list(APPEND generator_args "-DCMAKE_C_COMPILER=${NOWAVE_C_COMPILER}")
    endif()
    if(NOWAVE_CXX_COMPILER)
        list(APPEND generator_args "-DCMAKE_CXX_COMPILER=${NOWAVE_CXX_COMPILER}")
    endif()
endif()
# macOS: the architectures are a list ('|' separated on the command line), so they go through
# an initial-cache file instead of -D.
if(NOWAVE_OSX_ARCHITECTURES OR NOWAVE_OSX_DEPLOYMENT_TARGET)
    string(REPLACE "|" ";" osx_architectures "${NOWAVE_OSX_ARCHITECTURES}")
    set(osx_cache "${NOWAVE_WORK_DIR}/osx-initial-cache.cmake")
    file(WRITE "${osx_cache}"
        "set(CMAKE_OSX_ARCHITECTURES \"${osx_architectures}\" CACHE STRING \"\")\n"
        "set(CMAKE_OSX_DEPLOYMENT_TARGET \"${NOWAVE_OSX_DEPLOYMENT_TARGET}\" CACHE STRING \"\")\n")
    list(APPEND generator_args -C "${osx_cache}")
endif()

set(parallel 1)
if(DEFINED ENV{CMAKE_BUILD_PARALLEL_LEVEL} AND "$ENV{CMAKE_BUILD_PARALLEL_LEVEL}" MATCHES "^[1-9][0-9]*$")
    set(parallel "$ENV{CMAKE_BUILD_PARALLEL_LEVEL}")
endif()
set(native_build_args "")
if(NOWAVE_GENERATOR MATCHES "^Visual Studio")
    set(native_build_args -- -p:CL_MPCount=3)
endif()

# Configures and builds the example in <source> into <binary> for <config>; extra -D arguments
# follow. Sets nowave_configure_output in the caller's scope.
function(nowave_build_example name source binary config)
    set(config_args "")
    if(NOT multi_config AND NOT config STREQUAL "")
        set(config_args "-DCMAKE_BUILD_TYPE=${config}")
    endif()
    nowave_run("configure ${name} (${config})" "${CMAKE_COMMAND}" -S "${source}" -B "${binary}"
        ${generator_args} ${config_args}
        -DCMAKE_FIND_USE_PACKAGE_REGISTRY=OFF
        -DCMAKE_FIND_USE_SYSTEM_PACKAGE_REGISTRY=OFF
        ${ARGN})
    set(nowave_configure_output "${nowave_run_output}" PARENT_SCOPE)
    set(build_config "")
    if(NOT config STREQUAL "")
        set(build_config --config "${config}")
    endif()
    nowave_run("build ${name} (${config})" "${CMAKE_COMMAND}" --build "${binary}" ${build_config}
        --parallel ${parallel} ${native_build_args})
    message(STATUS "built ${name} (${config})")
endfunction()

# Runs the program <name> of the example build <binary> and checks "ir_length_samples=N", N > 0.
function(nowave_run_example binary name config)
    set(candidates "${binary}/${config}/${name}${NOWAVE_EXE_SUFFIX}" "${binary}/${name}${NOWAVE_EXE_SUFFIX}")
    set(program "")
    foreach(candidate IN LISTS candidates)
        if(EXISTS "${candidate}" AND NOT IS_DIRECTORY "${candidate}")
            set(program "${candidate}")
            break()
        endif()
    endforeach()
    if(program STREQUAL "")
        message(FATAL_ERROR "program ${name} not found in ${binary}")
    endif()
    execute_process(COMMAND "${program}"
        RESULT_VARIABLE result
        OUTPUT_VARIABLE output
        ERROR_VARIABLE errors
        TIMEOUT 600
    )
    string(STRIP "${output}" output)
    if(NOT result EQUAL 0)
        message(FATAL_ERROR "${name} (${config}) exited with ${result}:\n${output}\n${errors}")
    endif()
    set(length 0)
    if(output MATCHES "ir_length_samples=([0-9]+)")
        set(length "${CMAKE_MATCH_1}")
    endif()
    if(NOT length GREATER 0)
        message(FATAL_ERROR "${name} (${config}) reported no IR length > 0:\n${output}")
    endif()
    message(STATUS "${name} (${config}): ${output}")
endfunction()

# ------------------------------------------------------------------------------- fetchcontent
if(NOWAVE_MODE STREQUAL "fetchcontent")
    set(fetch_args "-DNOWAVE_SOURCE_DIR=${NOWAVE_SOURCE_DIR}" -DFETCHCONTENT_FULLY_DISCONNECTED=ON)
    string(REPLACE "|" ";" dep_dirs "${NOWAVE_DEP_DIRS}")
    foreach(entry IN LISTS dep_dirs)
        if(NOT entry MATCHES "^([A-Z0-9_]+)=(.+)$")
            message(FATAL_ERROR "NOWAVE_DEP_DIRS: invalid entry '${entry}'")
        endif()
        set(dep_name "${CMAKE_MATCH_1}")
        set(dep_dir "${CMAKE_MATCH_2}")
        if(NOT IS_DIRECTORY "${dep_dir}")
            message(FATAL_ERROR "NOWAVE_DEP_DIRS: '${dep_dir}' (${dep_name}) is no directory")
        endif()
        list(APPEND fetch_args "-DFETCHCONTENT_SOURCE_DIR_${dep_name}=${dep_dir}")
    endforeach()
    list(GET NOWAVE_CONFIGS 0 config)
    if(config STREQUAL "-")
        set(config "")
    endif()
    nowave_build_example(fetchcontent "${NOWAVE_SOURCE_DIR}/examples/fetchcontent"
        "${NOWAVE_WORK_DIR}/fetchcontent" "${config}" ${fetch_args})
    nowave_run_example("${NOWAVE_WORK_DIR}/fetchcontent" nowave_example_fetchcontent "${config}")
    message(STATUS "install/fetchcontent: OK")
    return()
endif()

if(NOT NOWAVE_MODE STREQUAL "consumer")
    message(FATAL_ERROR "consumer.cmake: unknown NOWAVE_MODE '${NOWAVE_MODE}'")
endif()
if(NOT IS_DIRECTORY "${NOWAVE_BUILD_DIR}")
    message(FATAL_ERROR "consumer.cmake: NOWAVE_BUILD_DIR '${NOWAVE_BUILD_DIR}' is no directory")
endif()

# ----------------------------------------------------------------------------------- install
set(prefix "${NOWAVE_WORK_DIR}/prefix")
foreach(config IN LISTS NOWAVE_CONFIGS)
    set(install_config "")
    if(NOT config STREQUAL "-")
        set(install_config --config "${config}")
    endif()
    nowave_run("install (${config}); are all targets of this configuration built?"
        "${CMAKE_COMMAND}" --install "${NOWAVE_BUILD_DIR}" ${install_config}
        --component NoWave_SDK --prefix "${prefix}")
    message(STATUS "installed NoWave_SDK (${config}) into ${prefix}")
endforeach()

# ------------------------------------------------------------------------------ package files
set(package_dir "${prefix}/${NOWAVE_LIBDIR}/cmake/NoWave")
set(expected
    "${package_dir}/NoWaveConfig.cmake"
    "${package_dir}/NoWaveConfigVersion.cmake"
    "${package_dir}/NoWaveTargets.cmake"
    "${prefix}/include/nowave/nowave.hpp"
    "${prefix}/include/nowave/version.h"
    "${prefix}/include/nowave/nowave.h"
    "${prefix}/include/nowave/engine/Engine.h"
    "${prefix}/include/nowave/third_party/glm/glm.hpp"
    "${prefix}/share/licenses/nowave/NoWave-LICENSE.txt"
    "${prefix}/share/licenses/nowave/ufbx-LICENSE.txt"
    "${prefix}/share/licenses/nowave/glm-LICENSE.txt"
    "${prefix}/share/licenses/nowave/THIRD_PARTY.txt"
    "${prefix}/share/nowave/examples/cpp/CMakeLists.txt"
    "${prefix}/share/nowave/examples/c/CMakeLists.txt"
    "${prefix}/share/nowave/examples/fetchcontent/CMakeLists.txt"
)
foreach(config IN LISTS NOWAVE_CONFIGS)
    if(config STREQUAL "-")
        list(APPEND expected "${package_dir}/NoWaveTargets-noconfig.cmake")
    else()
        string(TOLOWER "${config}" config_lower)
        list(APPEND expected "${package_dir}/NoWaveTargets-${config_lower}.cmake")
    endif()
endforeach()
# macOS with NOWAVE_BUNDLE_MOLTENVK (P3-14b): the pinned MoltenVK next to the shared C library.
if(NOWAVE_EXPECT_MOLTENVK)
    list(APPEND expected "${prefix}/${NOWAVE_LIBDIR}/libMoltenVK.dylib")
endif()
foreach(file IN LISTS expected)
    if(NOT EXISTS "${file}")
        message(FATAL_ERROR "missing in the SDK: ${file}")
    endif()
endforeach()

# Only the SDK: nothing of a third-party project's own install rules, no private headers.
file(GLOB top_level RELATIVE "${prefix}" "${prefix}/*")
foreach(entry IN LISTS top_level)
    if(NOT entry MATCHES "^(include|bin|share|${NOWAVE_LIBDIR})$")
        message(FATAL_ERROR "unexpected entry in the SDK prefix: ${entry}")
    endif()
endforeach()
file(GLOB packages RELATIVE "${prefix}/${NOWAVE_LIBDIR}/cmake" "${prefix}/${NOWAVE_LIBDIR}/cmake/*")
if(NOT packages STREQUAL "NoWave")
    message(FATAL_ERROR "unexpected CMake packages in the SDK: ${packages}")
endif()
file(GLOB include_entries RELATIVE "${prefix}/include" "${prefix}/include/*")
if(NOT include_entries STREQUAL "nowave")
    message(FATAL_ERROR "unexpected headers outside include/nowave: ${include_entries}")
endif()

# No path of the build machine in the package (source tree, build tree, FetchContent, Vulkan SDK,
# any absolute Windows path); the files must only use the relocatable prefix.
set(forbidden "_deps" "${NOWAVE_SOURCE_DIR}" "${NOWAVE_BUILD_DIR}")
foreach(variable IN ITEMS VULKAN_SDK VK_SDK_PATH)
    if(DEFINED ENV{${variable}} AND NOT "$ENV{${variable}}" STREQUAL "")
        file(TO_CMAKE_PATH "$ENV{${variable}}" vulkan_path)
        list(APPEND forbidden "${vulkan_path}" "$ENV{${variable}}")
    endif()
endforeach()
file(GLOB package_files "${package_dir}/*.cmake")
foreach(file IN LISTS package_files)
    file(READ "${file}" content)
    string(TOLOWER "${content}" content_lower)
    foreach(text IN LISTS forbidden)
        string(TOLOWER "${text}" text_lower)
        string(FIND "${content_lower}" "${text_lower}" position)
        if(NOT position EQUAL -1)
            message(FATAL_ERROR "build path '${text}' in the installed package: ${file}")
        endif()
    endforeach()
    if(content MATCHES "(^|[^A-Za-z])[A-Za-z]:[/\\\\]")
        message(FATAL_ERROR "absolute path '${CMAKE_MATCH_0}' in the installed package: ${file}")
    endif()
endforeach()
list(LENGTH package_files package_file_count)
message(STATUS "package: ${package_file_count} files in ${package_dir}, no build paths")

# --------------------------------------------------------------------------------- consumers
foreach(config IN LISTS NOWAVE_CONFIGS)
    set(tag "${config}")
    if(config STREQUAL "-")
        set(config "")
        set(tag noconfig)
    endif()
    foreach(example IN ITEMS cpp c)
        set(binary "${NOWAVE_WORK_DIR}/${example}-${tag}")
        nowave_build_example(${example} "${prefix}/share/nowave/examples/${example}" "${binary}"
            "${config}" "-DCMAKE_PREFIX_PATH=${prefix}")
        # The package must come from this prefix, not from a system or registry location.
        string(TOLOWER "${nowave_configure_output}" output_lower)
        string(TOLOWER "from ${package_dir}" found_lower)
        string(FIND "${output_lower}" "${found_lower}" position)
        if(position EQUAL -1)
            message(FATAL_ERROR "${example}: NoWave was not found in ${package_dir}:\n${nowave_configure_output}")
        endif()
    endforeach()
    nowave_run_example("${NOWAVE_WORK_DIR}/cpp-${tag}" nowave_example_cpp "${config}")
    nowave_run_example("${NOWAVE_WORK_DIR}/c-${tag}" nowave_example_c_static "${config}")
    nowave_run_example("${NOWAVE_WORK_DIR}/c-${tag}" nowave_example_c_shared "${config}")
endforeach()
message(STATUS "install/consumer: OK")
