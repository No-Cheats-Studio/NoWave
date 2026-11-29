# cmake/NoWavePlugin.cmake
# The JUCE plugin (VST3 + Standalone). Pulled in with include() from the top-level CMakeLists.txt,
# so CMAKE_CURRENT_BINARY_DIR is the top-level build directory and the artefact paths stay
# build/<preset>/NoWave_artefacts/Release/{VST3,Standalone} (release.yml relies on them).

# JUCE configuration shared by every target that compiles JUCE code (plugin and JUCE-based tests).
# JUCE_USE_CURL=0 matters on Linux: without it juce_core includes <curl/curl.h>.
add_library(nowave_juce_defaults INTERFACE)
target_compile_definitions(nowave_juce_defaults
    INTERFACE
        JUCE_WEB_BROWSER=0
        JUCE_USE_CURL=0
        JUCE_VST3_CAN_REPLACE_VST2=0
)

juce_add_plugin(NoWave
    COMPANY_NAME "NoWave"
    IS_SYNTH FALSE
    NEEDS_MIDI_INPUT FALSE
    NEEDS_MIDI_OUTPUT FALSE
    IS_MIDI_EFFECT FALSE
    EDITOR_WANTS_KEYBOARD_FOCUS FALSE
    COPY_PLUGIN_AFTER_BUILD FALSE
    PLUGIN_MANUFACTURER_CODE Nwve
    PLUGIN_CODE Nwv1
    FORMATS VST3 Standalone
    PRODUCT_NAME "NoWave"
    # The plugin version follows the only version source, project(NoWave VERSION ...) (P11 test
    # "Plugin version equals the core version").
    VERSION "${NoWave_VERSION}"
)

target_sources(NoWave
    PRIVATE
        src/PluginProcessor.cpp
        src/PluginProcessor.h
        src/PluginEditor.cpp
        src/PluginEditor.h
        src/parameters/ParameterLayout.cpp
        src/parameters/ParameterLayout.h
        src/ui/SoundView.h
        src/ui/StartScreenComponent.cpp
        src/ui/StartScreenComponent.h
        src/ui/Viewport3DComponent.cpp
        src/ui/Viewport3DComponent.h
        src/ui/LevelLegendComponent.cpp
        src/ui/LevelLegendComponent.h
        src/ui/BottomControlBar.cpp
        src/ui/BottomControlBar.h
        src/audio/ChannelEQ.cpp
        src/audio/ChannelEQ.h
        src/audio/ReverbEngine.cpp
        src/audio/ReverbEngine.h
)

target_include_directories(NoWave
    PRIVATE
        "${NoWave_SOURCE_DIR}/src"
)

# From P11 on the plugin reaches the JUCE-free core only through the JUCE adapter NoWave::juce
# (engine, parameter bridge, device menu; it brings NoWave::core, juce_audio_utils, juce_dsp and
# nowave_juce_defaults). PRIVATE like the JUCE modules, so its INTERFACE sources compile here only;
# the plugin tests get the core link transitively and the include paths and definitions through
# $<TARGET_PROPERTY:NoWave,...> (tests/plugin/CMakeLists.txt). nowave_juce_defaults stays PUBLIC:
# the format wrappers (VST3, Standalone) compile JUCE code with the same configuration.
target_link_libraries(NoWave
    PRIVATE
        NoWave::juce
        juce::juce_opengl
        glm::glm
    PUBLIC
        nowave_juce_defaults
        juce::juce_recommended_config_flags
        juce::juce_recommended_lto_flags
        juce::juce_recommended_warning_flags
)
