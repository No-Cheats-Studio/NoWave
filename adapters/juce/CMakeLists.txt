# JUCE adapter: NoWave::juce (phase-1 P11). An INTERFACE target: its sources compile in the
# consumer (the plugin), with the consumer's JUCE configuration, so the JUCE modules are compiled
# exactly once (phase-1 plan 5, "Adapter"). Namespace nowave::juce_adapter (nowave::juce would hide
# ::juce in every file inside namespace nowave).
#
# Consumers link it PRIVATE (like the JUCE modules): a PRIVATE link does not pass INTERFACE_SOURCES
# on, so programs linking the plugin's shared-code target do not compile the adapter a second time.

set(NOWAVE_JUCE_ADAPTER_DIR "${CMAKE_CURRENT_SOURCE_DIR}")

add_library(nowave_juce INTERFACE)
add_library(NoWave::juce ALIAS nowave_juce)

target_sources(nowave_juce
    INTERFACE
        "${NOWAVE_JUCE_ADAPTER_DIR}/include/nowave/juce/DeviceMenu.h"
        "${NOWAVE_JUCE_ADAPTER_DIR}/include/nowave/juce/EngineAudioBridge.h"
        "${NOWAVE_JUCE_ADAPTER_DIR}/include/nowave/juce/ParameterBridge.h"
        "${NOWAVE_JUCE_ADAPTER_DIR}/src/DeviceMenu.cpp"
        "${NOWAVE_JUCE_ADAPTER_DIR}/src/EngineAudioBridge.cpp"
        "${NOWAVE_JUCE_ADAPTER_DIR}/src/ParameterBridge.cpp"
)
target_include_directories(nowave_juce INTERFACE "${NOWAVE_JUCE_ADAPTER_DIR}/include")

# nowave_juce_defaults (JUCE_USE_CURL=0, ...) is defined in cmake/NoWavePlugin.cmake, which the
# top level includes after this directory; target names resolve at generation time.
target_link_libraries(nowave_juce
    INTERFACE
        NoWave::core
        juce::juce_audio_utils
        juce::juce_dsp
        nowave_juce_defaults
)
