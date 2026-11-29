# nowave_tests_plugin: smoke tests of the real plugin processor (the JUCE shared-code target NoWave).
# Linking NoWave brings in the compiled plugin and JUCE code; the test sources additionally need
# the same include paths and JUCE/plugin definitions, taken transitively from the NoWave target.

nowave_add_test(nowave_tests_plugin
    CUSTOM_MAIN
    SOURCES
        main.cpp
        PluginRoomTest.cpp
        PluginSmokeTest.cpp
    LIBS
        NoWave
)
target_include_directories(nowave_tests_plugin PRIVATE "$<TARGET_PROPERTY:NoWave,INCLUDE_DIRECTORIES>")
target_compile_definitions(nowave_tests_plugin PRIVATE "$<TARGET_PROPERTY:NoWave,COMPILE_DEFINITIONS>")
