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

# Raytracer compute shader -> SPIR-V -> C header (moves to core/src/sim with the core extraction)
set(RAYTRACER_SHADER "${NoWave_SOURCE_DIR}/src/raytracing/shaders/raytracer.comp")
set(RAYTRACER_GENERATED_DIR "${CMAKE_CURRENT_BINARY_DIR}/generated")
set(RAYTRACER_SPV "${RAYTRACER_GENERATED_DIR}/raytracer.spv")
set(RAYTRACER_SHADER_HEADER "${RAYTRACER_GENERATED_DIR}/raytracer_spv.h")

add_custom_command(
    OUTPUT "${RAYTRACER_SPV}" "${RAYTRACER_SHADER_HEADER}"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${RAYTRACER_GENERATED_DIR}"
    COMMAND "${GLSLC_EXECUTABLE}" --target-env=vulkan1.1 -O
            "${RAYTRACER_SHADER}" -o "${RAYTRACER_SPV}"
    COMMAND "${CMAKE_COMMAND}"
            "-DSPV_FILE=${RAYTRACER_SPV}"
            "-DHEADER_FILE=${RAYTRACER_SHADER_HEADER}"
            -P "${NoWave_SOURCE_DIR}/cmake/spv_to_header.cmake"
    DEPENDS
        "${RAYTRACER_SHADER}"
        "${NoWave_SOURCE_DIR}/cmake/spv_to_header.cmake"
    VERBATIM
)

add_custom_target(NoWaveRaytracerShader
    DEPENDS "${RAYTRACER_SPV}" "${RAYTRACER_SHADER_HEADER}"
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
)

target_sources(NoWave
    PRIVATE
        src/PluginProcessor.cpp
        src/PluginProcessor.h
        src/PluginEditor.cpp
        src/PluginEditor.h
        src/parameters/ParameterLayout.cpp
        src/parameters/ParameterLayout.h
        src/scene/AcousticMaterial.h
        src/scene/RoomMesh.cpp
        src/scene/RoomMesh.h
        src/scene/ObjSceneLoader.cpp
        src/scene/ObjSceneLoader.h
        src/scene/FbxSceneLoader.cpp
        src/scene/FbxSceneLoader.h
        src/scene/SceneFileLoader.cpp
        src/scene/SceneFileLoader.h
        src/scene/MaterialLibrary.cpp
        src/scene/MaterialLibrary.h
        src/scene/RoomPresets.cpp
        src/scene/RoomPresets.h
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
        src/audio/IRBuffer.h
        src/audio/IRUpdateQueue.h
        src/audio/CrossfadeConvolver.cpp
        src/audio/CrossfadeConvolver.h
        src/audio/ReverbEngine.cpp
        src/audio/ReverbEngine.h
        src/raytracing/BVHBuilder.cpp
        src/raytracing/BVHBuilder.h
        src/raytracing/BVHNode.h
        src/raytracing/AcousticSimulation.h
        src/raytracing/RaytracingWorker.cpp
        src/raytracing/RaytracingWorker.h
        src/raytracing/VulkanContext.cpp
        src/raytracing/VulkanContext.h
        src/raytracing/VulkanRaytracer.cpp
        src/raytracing/VulkanRaytracer.h
        "${RAYTRACER_SHADER_HEADER}"
)

add_dependencies(NoWave NoWaveRaytracerShader)

target_include_directories(NoWave
    PRIVATE
        "${NoWave_SOURCE_DIR}/src"
        "${RAYTRACER_GENERATED_DIR}"
)

target_link_libraries(NoWave
    PRIVATE
        juce::juce_audio_utils
        juce::juce_dsp
        juce::juce_opengl
        tinyobjloader
        ufbx
        glm::glm
        Vulkan::Vulkan
    PUBLIC
        nowave_juce_defaults
        juce::juce_recommended_config_flags
        juce::juce_recommended_lto_flags
        juce::juce_recommended_warning_flags
)
