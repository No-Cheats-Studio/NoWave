# nowave_tests_standalone: the standalone app and host (src/standalone, P3-13). Pattern of
# tests/plugin: links the plugin's shared-code target NoWave, takes its include paths and
# definitions, initialises JUCE in main.cpp and counts heap use (ALLOC_COUNTER, plus the C heap
# counter of tests/plugin) for the realtime tests of the audio callback, matrix and meters.

nowave_add_test(nowave_tests_standalone
    CUSTOM_MAIN
    ALLOC_COUNTER
    SOURCES
        main.cpp
        ../plugin/MallocCounter.cpp
        ../plugin/MallocCounter.h
        ../plugin/MessagePump.h
        ../plugin/PluginTestSupport.h
        LevelMeterTest.cpp
        RoutingMatrixTest.cpp
        StandaloneAppTest.cpp
        StandaloneHostTest.cpp
        StandaloneScreenshotTest.cpp   # [.ui-screenshot], P5-01/P5-14
        StandaloneUiTest.cpp           # P5-13
    LIBS
        NoWave
        nowave_texture_data   # texture seam: the data adapter, like the standalone app (P4-Q1)
        nowave_font_data      # font seam: the data adapter, like the standalone app (P5-01)
)
target_include_directories(nowave_tests_standalone
    PRIVATE "$<TARGET_PROPERTY:NoWave,INCLUDE_DIRECTORIES>")
target_compile_definitions(nowave_tests_standalone
    PRIVATE "$<TARGET_PROPERTY:NoWave,COMPILE_DEFINITIONS>")

# The app itself (P3-13 step 5): --smoke creates the window and the host without an audio device
# and without the settings file, and quits after 2 s with exit code 0 (the exit code decides: a
# GUI program need not have a console for its report line). No Vulkan driver is loaded.
if(TARGET NoWave_Standalone)
    add_test(NAME "standalone/app --smoke" COMMAND NoWave_Standalone --smoke)
    set_tests_properties("standalone/app --smoke" PROPERTIES
        LABELS "standalone;smoke"
        TIMEOUT 10
        ENVIRONMENT "VK_LOADER_DRIVERS_DISABLE=*")
endif()
