# nowave_tests_standalone: the standalone app and host (src/standalone, P3-13). Pattern of
# tests/plugin: links the plugin's shared-code target NoWave, takes its include paths and
# definitions, initialises JUCE in main.cpp and counts heap use (ALLOC_COUNTER) for the realtime
# tests of the audio callback.

nowave_add_test(nowave_tests_standalone
    CUSTOM_MAIN
    ALLOC_COUNTER
    SOURCES
        main.cpp
        StandaloneAppTest.cpp
    LIBS
        NoWave
)
target_include_directories(nowave_tests_standalone
    PRIVATE "$<TARGET_PROPERTY:NoWave,INCLUDE_DIRECTORIES>")
target_compile_definitions(nowave_tests_standalone
    PRIVATE "$<TARGET_PROPERTY:NoWave,COMPILE_DEFINITIONS>")
