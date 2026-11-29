# nowave_tests_offline: the OfflineRenderer (src/offline, P3-09) with its own test processor. The
# renderer is generic over juce::AudioProcessor, so the program compiles it directly with the two
# JUCE modules it needs instead of linking the plugin (no NoWave processor, no GUI initialisation).
# nowave_juce_defaults keeps the JUCE configuration of the plugin (WAV/AIFF only, no curl).

nowave_add_test(nowave_tests_offline
    SOURCES
        OfflineRendererTest.cpp
        "${NoWave_SOURCE_DIR}/src/offline/OfflineRenderer.cpp"
        "${NoWave_SOURCE_DIR}/src/offline/OfflineRenderer.h"
    LIBS
        juce::juce_audio_formats
        juce::juce_audio_processors
        nowave_juce_defaults
        juce::juce_recommended_config_flags
        juce::juce_recommended_warning_flags
)
target_include_directories(nowave_tests_offline
    PRIVATE
        "${NoWave_SOURCE_DIR}/core/include"
        "${NoWave_SOURCE_DIR}/src"
)
