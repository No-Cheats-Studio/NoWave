# cmake/NoWavePlugin.cmake
# The JUCE plugin (VST3 + Standalone, AU on macOS). Pulled in with include() from the top-level
# CMakeLists.txt, so CMAKE_CURRENT_BINARY_DIR is the top-level build directory and the artefact
# paths stay build/<preset>/NoWave_artefacts/Release/{VST3,Standalone} (release.yml relies on them).

# JUCE configuration shared by every target that compiles JUCE code (plugin and JUCE-based tests).
# JUCE_USE_CURL=0 matters on Linux: without it juce_core includes <curl/curl.h>.
# JUCE_USE_FLAC=0, JUCE_USE_OGGVORBIS=0, JUCE_USE_WINDOWS_MEDIA_FORMAT=0: only WAV and AIFF are read
# and written (phase-3 P3-Q7). libFLAC and Ogg/Vorbis are not compiled in (no license text), and on
# Windows AudioFormatManager::registerBasicFormats() no longer adds the Windows Media reader (JUCE
# default 1). macOS still adds CoreAudioFormat there; it has no switch.
# Custom standalone app flag (last line): the standalone app is NoWave's own
# (src/standalone/StandaloneApp.cpp), not JUCE's StandaloneFilterApp. Removing that one line brings
# back JUCE's app; StandaloneApp.cpp then compiles to nothing (and
# tests/standalone/StandaloneAppTest.cpp, which checks the custom app, goes with it).
add_library(nowave_juce_defaults INTERFACE)
target_compile_definitions(nowave_juce_defaults
    INTERFACE
        JUCE_WEB_BROWSER=0
        JUCE_USE_CURL=0
        JUCE_VST3_CAN_REPLACE_VST2=0
        JUCE_USE_FLAC=0
        JUCE_USE_OGGVORBIS=0
        JUCE_USE_WINDOWS_MEDIA_FORMAT=0
        JUCE_USE_CUSTOM_PLUGIN_STANDALONE_APP=1
)

set(_nowave_plugin_formats VST3 Standalone)
if(APPLE)
    # AU type aufx (JUCE default), subtype Nwv1, manufacturer Nwve (phase-3 A-15)
    list(APPEND _nowave_plugin_formats AU)
endif()

juce_add_plugin(NoWave
    # Vendor identity from 1.0 on (phase-3 P3-Q3). The codes Nwve/Nwv1 stay, so the VST3 class ID
    # and the AU identity do not change and existing DAW projects keep loading the plugin.
    COMPANY_NAME "No Cheats"
    BUNDLE_ID "de.no-cheats.nowave"
    IS_SYNTH FALSE
    NEEDS_MIDI_INPUT FALSE
    NEEDS_MIDI_OUTPUT FALSE
    IS_MIDI_EFFECT FALSE
    EDITOR_WANTS_KEYBOARD_FOCUS FALSE
    COPY_PLUGIN_AFTER_BUILD FALSE
    PLUGIN_MANUFACTURER_CODE Nwve
    PLUGIN_CODE Nwv1
    FORMATS ${_nowave_plugin_formats}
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
        src/ui/ViewportToolbar.cpp
        src/ui/ViewportToolbar.h
        src/ui/TextureLibrary.cpp
        src/ui/TextureLibrary.h
        # Only the declaration: the definition comes from one of the two adapters below.
        src/ui/TextureData.h
        src/ui/LevelLegendComponent.cpp
        src/ui/LevelLegendComponent.h
        src/ui/BottomControlBar.cpp
        src/ui/BottomControlBar.h
        src/ui/SourcesPanel.cpp
        src/ui/SourcesPanel.h
        # Phase 5 (P5-01): design system, layout, dock and panels; stubs first, the packages of
        # plan 10.2 fill them. Only the declaration of the font seam, like TextureData.h.
        src/ui/FontData.h
        src/ui/Typography.cpp
        src/ui/Typography.h
        src/ui/NoCheatsLookAndFeel.cpp
        src/ui/NoCheatsLookAndFeel.h
        src/ui/EditorLayout.cpp
        src/ui/EditorLayout.h
        src/ui/SidePanelHost.cpp
        src/ui/SidePanelHost.h
        src/ui/GeneratorPanel.cpp
        src/ui/GeneratorPanel.h
        src/ui/MaterialCatalog.cpp
        src/ui/MaterialCatalog.h
        src/ui/MaterialEditorPanel.cpp
        src/ui/MaterialEditorPanel.h
        src/ui/FurniturePicker.cpp
        src/ui/FurniturePicker.h
        src/audio/ChannelEQ.cpp
        src/audio/ChannelEQ.h
        src/audio/ReverbEngine.cpp
        src/audio/ReverbEngine.h
        src/state/StateFormat.cpp
        src/state/StateFormat.h
        src/offline/OfflineRenderer.cpp
        src/offline/OfflineRenderer.h
        # Standalone app and host (P3-13). Compiled into the shared code like all plugin sources;
        # only the Standalone wrapper (and tests/standalone) reference juce_CreateApplication(), so
        # the VST3/AU binaries and the CLI do not link these objects.
        src/standalone/StandaloneApp.cpp
        src/standalone/StandaloneHost.cpp
        src/standalone/StandaloneHost.h
        src/standalone/RoutingMatrix.cpp
        src/standalone/RoutingMatrix.h
        src/standalone/LevelMeter.cpp
        src/standalone/LevelMeter.h
        src/standalone/StandaloneWindow.cpp
        src/standalone/StandaloneWindow.h
        src/standalone/RoutingPanel.cpp
        src/standalone/RoutingPanel.h
        src/standalone/InputMutedBanner.cpp
        src/standalone/InputMutedBanner.h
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
        nowave_viewport
    PUBLIC
        nowave_juce_defaults
        juce::juce_recommended_config_flags
        juce::juce_recommended_lto_flags
        juce::juce_recommended_warning_flags
)

# Texture data seam (phase-4 plan 3.5, P4-Q1; src/ui/TextureData.h). The colour maps in
# resources/textures/*.jpg go into the standalone app, VST3 and AU only, never into nowave-cli.
# NoWave (shared code, also linked by the CLI) only declares findEmbeddedTexture(); every program
# that links NoWave links exactly one adapter, as an object library so its object is always part of
# the program (no static-library order issue; a second adapter is a duplicate symbol, a missing one
# an unresolved symbol of TextureLibrary):
#   nowave_texture_data  - plugin formats (below), tests/plugin, tests/standalone
#   nowave_texture_stub  - nowave-cli (cmake/NoWaveCli.cmake), tests/cli
# juce_add_binary_data needs at least one file; while there is no JPG yet, NoWaveTextureData is an
# empty interface target and the data adapter is built from the stub source.
file(GLOB _nowave_texture_files CONFIGURE_DEPENDS "${NoWave_SOURCE_DIR}/resources/textures/*.jpg")
list(SORT _nowave_texture_files)
if(_nowave_texture_files)
    juce_add_binary_data(NoWaveTextureData
        NAMESPACE NoWaveTextureData
        HEADER_NAME NoWaveTextureData.h
        SOURCES ${_nowave_texture_files})
    set_target_properties(NoWaveTextureData PROPERTIES POSITION_INDEPENDENT_CODE ON)
    target_link_libraries(NoWaveTextureData PRIVATE $<BUILD_INTERFACE:nowave_warnings>)
    set(_nowave_texture_data_source src/ui/TextureData.cpp)
else()
    add_library(NoWaveTextureData INTERFACE)
    set(_nowave_texture_data_source src/ui/TextureDataStub.cpp)
endif()

add_library(nowave_texture_data OBJECT ${_nowave_texture_data_source} src/ui/TextureData.h)
target_link_libraries(nowave_texture_data PUBLIC NoWaveTextureData PRIVATE nowave_compile_options $<BUILD_INTERFACE:nowave_warnings>)
add_library(nowave_texture_stub OBJECT src/ui/TextureDataStub.cpp src/ui/TextureData.h)
target_link_libraries(nowave_texture_stub PRIVATE nowave_compile_options $<BUILD_INTERFACE:nowave_warnings>)
foreach(_nowave_texture_adapter IN ITEMS nowave_texture_data nowave_texture_stub)
    target_include_directories(${_nowave_texture_adapter} PRIVATE "${NoWave_SOURCE_DIR}/src")
    target_compile_features(${_nowave_texture_adapter} PRIVATE cxx_std_20)
    set_target_properties(${_nowave_texture_adapter} PROPERTIES POSITION_INDEPENDENT_CODE ON)
endforeach()

foreach(_nowave_format IN LISTS _nowave_plugin_formats)
    target_link_libraries(NoWave_${_nowave_format} PRIVATE nowave_texture_data)
endforeach()

# Font data seam (phase-5 plan 3.1, P5-01; src/ui/FontData.h): the texture seam above, mirrored.
# The bundled TTF files in resources/fonts/*.ttf (P5-03) go into the standalone app, VST3 and AU
# only, never into nowave-cli (plan 8.4 greps the CLI for them). Every program that links NoWave
# links exactly one adapter object library:
#   nowave_font_data  - plugin formats (below), tests/plugin, tests/standalone
#   nowave_font_stub  - nowave-cli (cmake/NoWaveCli.cmake), tests/cli
# While there is no TTF, NoWaveFontData is an empty interface target and the data adapter is built
# from the stub source (the UI then uses the system font, P5-Q1). The adapters are NoWave's own
# code and get nowave_warnings; the generated NoWaveFontData does not.
file(GLOB _nowave_font_files CONFIGURE_DEPENDS "${NoWave_SOURCE_DIR}/resources/fonts/*.ttf")
list(SORT _nowave_font_files)
if(_nowave_font_files)
    juce_add_binary_data(NoWaveFontData
        NAMESPACE NoWaveFontData
        HEADER_NAME NoWaveFontData.h
        SOURCES ${_nowave_font_files})
    set_target_properties(NoWaveFontData PROPERTIES POSITION_INDEPENDENT_CODE ON)
    set(_nowave_font_data_source src/ui/FontData.cpp)
else()
    add_library(NoWaveFontData INTERFACE)
    set(_nowave_font_data_source src/ui/FontDataStub.cpp)
endif()

add_library(nowave_font_data OBJECT ${_nowave_font_data_source} src/ui/FontData.h)
target_link_libraries(nowave_font_data PUBLIC NoWaveFontData PRIVATE nowave_compile_options $<BUILD_INTERFACE:nowave_warnings>)
add_library(nowave_font_stub OBJECT src/ui/FontDataStub.cpp src/ui/FontData.h)
target_link_libraries(nowave_font_stub PRIVATE nowave_compile_options $<BUILD_INTERFACE:nowave_warnings>)
foreach(_nowave_font_adapter IN ITEMS nowave_font_data nowave_font_stub)
    target_include_directories(${_nowave_font_adapter} PRIVATE "${NoWave_SOURCE_DIR}/src")
    target_compile_features(${_nowave_font_adapter} PRIVATE cxx_std_20)
    set_target_properties(${_nowave_font_adapter} PROPERTIES POSITION_INDEPENDENT_CODE ON)
endforeach()

foreach(_nowave_format IN LISTS _nowave_plugin_formats)
    target_link_libraries(NoWave_${_nowave_format} PRIVATE nowave_font_data)
endforeach()
