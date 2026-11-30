# nowave_tests_cli: tests of nowave-cli (P3-10). Pattern of tests/plugin: the program links the
# plugin's shared-code target NoWave and takes its include paths and definitions. The CLI itself is
# started as a child process from NOWAVE_TEST_CLI_PATH; building the tests builds the CLI first.

nowave_add_test(nowave_tests_cli
    SOURCES
        CliTest.cpp
    LIBS
        NoWave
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
