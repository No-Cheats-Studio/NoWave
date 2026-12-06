# tests/CMakeLists.txt
# Catch2 v3 test programs, registered with CTest. Every Catch2 tag becomes a ctest label, so
#   ctest --test-dir build/<preset> -C Release -L "sim|plugin" -LE bench
# runs exactly the tagged tests. GPU tests are tagged [gpu] and call SKIP() without a device;
# Catch2 then exits with 4 and ctest reports "Skipped" instead of "Failed".
#
# nowave_add_test(<target> SOURCES <files...> [LIBS <targets...>] [ALLOC_COUNTER] [CUSTOM_MAIN])
#   ALLOC_COUNTER  compile tests/support/AllocationCounter.cpp into the program (replaces the
#                  global operator new/delete to count heap use per thread)
#   CUSTOM_MAIN    the program defines main() itself (Catch2::Catch2 instead of Catch2WithMain)
# Test names are prefixed with the module, e.g. "sim/..." for nowave_tests_sim.

include(Catch)

# JUCE-free helpers shared by all test programs: include as "support/<File>.h".
add_library(nowave_test_support STATIC
    support/Schroeder.cpp
    support/Schroeder.h
    support/Shoebox.cpp
    support/Shoebox.h
    support/AllocationCounter.h
    support/ProcessMemory.cpp
    support/ProcessMemory.h
)
target_include_directories(nowave_test_support PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(nowave_test_support PRIVATE nowave_compile_options nowave_warnings)
target_compile_features(nowave_test_support PUBLIC cxx_std_20)

function(nowave_add_test target)
    cmake_parse_arguments(PARSE_ARGV 1 ARG "ALLOC_COUNTER;CUSTOM_MAIN" "" "SOURCES;LIBS")
    if(NOT ARG_SOURCES)
        message(FATAL_ERROR "nowave_add_test(${target}): SOURCES is required")
    endif()
    if(ARG_UNPARSED_ARGUMENTS)
        message(FATAL_ERROR "nowave_add_test(${target}): unknown arguments ${ARG_UNPARSED_ARGUMENTS}")
    endif()

    add_executable(${target} ${ARG_SOURCES})
    if(ARG_ALLOC_COUNTER)
        target_sources(${target} PRIVATE "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/support/AllocationCounter.cpp")
    endif()
    if(ARG_CUSTOM_MAIN)
        set(catch_target Catch2::Catch2)
    else()
        set(catch_target Catch2::Catch2WithMain)
    endif()
    target_link_libraries(${target} PRIVATE ${catch_target} nowave_test_support nowave_compile_options nowave_warnings ${ARG_LIBS})

    string(REGEX REPLACE "^nowave_tests_" "" module "${target}")
    # PRE_TEST: tests are listed when ctest runs, not as a post-build step, so building never
    # needs to start the program (missing runtime DLLs on build machines cannot break the build).
    catch_discover_tests(${target}
        TEST_PREFIX "${module}/"
        ADD_TAGS_AS_LABELS
        DISCOVERY_MODE PRE_TEST
        DISCOVERY_TIMEOUT 60
    )
endfunction()

# Self-test of the helpers above (allocation counter, Schroeder fit, shoebox formulas).
nowave_add_test(nowave_tests_support ALLOC_COUNTER SOURCES support/SupportSelfTest.cpp)

# Frozen core interfaces: version source, limits, data layouts.
nowave_add_test(nowave_tests_types SOURCES core/TypesTest.cpp LIBS NoWave::core)
target_compile_definitions(nowave_tests_types PRIVATE "NOWAVE_TEST_PROJECT_VERSION=\"${NoWave_VERSION}\"")

add_subdirectory(core/material)
add_subdirectory(core/scene)
add_subdirectory(core/generator)
add_subdirectory(core/sim)
add_subdirectory(core/convolution)
add_subdirectory(core/synthesis)
add_subdirectory(core/engine)
add_subdirectory(viewport)         # nowave_viewport (phase 4), JUCE-free, every tree

if(NOWAVE_BUILD_C_API)
    add_subdirectory(capi)
endif()

if(NOWAVE_BUILD_PLUGIN)
    add_subdirectory(plugin)
    add_subdirectory(offline)      # OfflineRenderer (P3-09)
    add_subdirectory(standalone)   # standalone app and host (P3-13)
endif()

if(NOWAVE_BUILD_CLI)
    add_subdirectory(cli)          # nowave-cli (P3-10)
endif()

if(NOWAVE_INSTALL)
    add_subdirectory(install)      # install tree and CMake package (P3-06)
endif()

# Packaging consistency (phase-3 plan 8.8): license files <-> release.yml <-> NoWave.iss <->
# THIRD_PARTY.txt. A script test, no build needed; it runs in every tree (core-only too).
add_test(NAME packaging/consistency
         COMMAND "${CMAKE_COMMAND}" -P "${NoWave_SOURCE_DIR}/packaging/check_packaging.cmake")
set_tests_properties(packaging/consistency PROPERTIES LABELS packaging)
# Self-test of that check: broken copies of the packaging files must be rejected (P3-14).
add_test(NAME packaging/consistency-selftest
         COMMAND "${CMAKE_COMMAND}" "-DNOWAVE_WORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/packaging-selftest"
                 -P "${NoWave_SOURCE_DIR}/packaging/check_packaging_selftest.cmake")
set_tests_properties(packaging/consistency-selftest PROPERTIES LABELS packaging)
# Texture check (phase-4 plan 3.5): manifest, licence, hashes and sizes of resources/textures.
# A script test like packaging/consistency (P4-01 registers the stub, P4-03a fills it).
add_test(NAME packaging/textures
         COMMAND "${CMAKE_COMMAND}" -P "${NoWave_SOURCE_DIR}/packaging/check_textures.cmake")
set_tests_properties(packaging/textures PROPERTIES LABELS packaging)
# Font check (phase-5 plan P5-03): manifest, pins, sizes, OFL texts and binary attribute of
# resources/fonts. A script test like packaging/textures (P5-01 registers it).
add_test(NAME packaging/fonts
         COMMAND "${CMAKE_COMMAND}" -P "${NoWave_SOURCE_DIR}/packaging/check_fonts.cmake")
set_tests_properties(packaging/fonts PROPERTIES LABELS packaging)
