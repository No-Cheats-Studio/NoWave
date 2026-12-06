# nowave_tests_cli: tests of nowave-cli (P3-10). Pattern of tests/plugin: the program links the
# plugin's shared-code target NoWave and takes its include paths and definitions. The CLI itself is
# started as a child process from NOWAVE_TEST_CLI_PATH; building the tests builds the CLI first.

nowave_add_test(nowave_tests_cli
    SOURCES
        CliTest.cpp
    LIBS
        NoWave
        nowave_texture_stub   # texture seam: the stub, like nowave-cli (P4-Q1)
        nowave_font_stub      # font seam: the stub, like nowave-cli (P5-01)
)
target_include_directories(nowave_tests_cli PRIVATE "$<TARGET_PROPERTY:NoWave,INCLUDE_DIRECTORIES>")
target_compile_definitions(nowave_tests_cli
    PRIVATE
        "$<TARGET_PROPERTY:NoWave,COMPILE_DEFINITIONS>"
        "NOWAVE_TEST_CLI_PATH=\"$<TARGET_FILE:NoWaveCli>\""
        "NOWAVE_TEST_PROJECT_VERSION=\"${NoWave_VERSION}\""
        "NOWAVE_TEST_GOLDEN_DIR=\"${CMAKE_CURRENT_SOURCE_DIR}/golden\""
)
add_dependencies(nowave_tests_cli NoWaveCli)

# The CLI as a shipped program (P3-14, tests/cli/RuntimeChecks.cmake): cli/no-display starts it
# without DISPLAY/WAYLAND_DISPLAY; cli/gpu-fallback (phase-3 F8) runs it with no loadable Vulkan
# library and expects the CPU only and a successful render with --device auto.
foreach(mode IN ITEMS no-display gpu-fallback)
    add_test(NAME cli/${mode}
             COMMAND "${CMAKE_COMMAND}" -DNOWAVE_MODE=${mode}
                     "-DNOWAVE_CLI=$<TARGET_FILE:NoWaveCli>"
                     "-DNOWAVE_INPUT=${CMAKE_CURRENT_SOURCE_DIR}/golden/studio_main.wav"
                     "-DNOWAVE_WORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/runtime-${mode}-$<CONFIG>"
                     -P "${CMAKE_CURRENT_SOURCE_DIR}/RuntimeChecks.cmake")
    set_tests_properties(cli/${mode} PROPERTIES LABELS cli TIMEOUT 300)
endforeach()
