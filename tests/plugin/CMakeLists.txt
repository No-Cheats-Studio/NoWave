# nowave_tests_plugin: smoke tests of the real plugin processor (the JUCE shared-code target NoWave).
# Linking NoWave brings in the compiled plugin and JUCE code; the test sources additionally need
# the same include paths and JUCE/plugin definitions, taken transitively from the NoWave target.

nowave_add_test(nowave_tests_plugin
    CUSTOM_MAIN
    ALLOC_COUNTER
    SOURCES
        main.cpp
        MallocCounter.cpp
        MallocCounter.h
        PluginAdapterTest.cpp
        PluginBusTest.cpp
        PluginDeviceTest.cpp
        PluginEditorTest.cpp
        PluginEngineTest.cpp
        PluginFurnitureTest.cpp
        PluginLevelTest.cpp
        PluginOfflineTest.cpp
        PluginPathPolicyTest.cpp
        PluginRealtimeTest.cpp
        PluginRoomTest.cpp
        PluginScreenshotTest.cpp
        PluginSmokeTest.cpp
        PluginStateTest.cpp
        PluginTestSupport.h
        PluginViewportTest.cpp
        MessagePump.h
    LIBS
        NoWave
        nowave_texture_data   # texture seam: the data adapter, like the plugin formats (P4-Q1)
)
target_include_directories(nowave_tests_plugin PRIVATE "$<TARGET_PROPERTY:NoWave,INCLUDE_DIRECTORIES>")
target_compile_definitions(nowave_tests_plugin PRIVATE "$<TARGET_PROPERTY:NoWave,COMPILE_DEFINITIONS>")
# The engine's fault hook (core/src/engine/FaultInjection.h, defined in nowave_engine) pauses the
# resynthesis after a sample-rate change (review R2-W2). Only the header path, no Vulkan headers.
target_include_directories(nowave_tests_plugin PRIVATE "${NoWave_SOURCE_DIR}/core/src")

# The plugin with the real Vulkan loader but no drivers (P06): the hidden Catch2 test [.no-vulkan]
# must reach Ready on the CPU; it fails if started without the variable.
set(_nowave_plugin_no_vulkan_test "Plugin without Vulkan drivers computes the room on the CPU")
add_test(NAME "plugin/devices: ${_nowave_plugin_no_vulkan_test} (VK_LOADER_DRIVERS_DISABLE=*)"
         COMMAND nowave_tests_plugin "${_nowave_plugin_no_vulkan_test}")
set_tests_properties("plugin/devices: ${_nowave_plugin_no_vulkan_test} (VK_LOADER_DRIVERS_DISABLE=*)"
                     PROPERTIES ENVIRONMENT "VK_LOADER_DRIVERS_DISABLE=*" LABELS "plugin;devices")
