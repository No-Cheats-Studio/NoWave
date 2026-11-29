# nowave_tests_sim: raytracer validation (RT60 against Sabine/Eyring, GPU).
# Until the core extraction (phase-1 P02) the raytracer still lives in src/ and its IR buffer
# uses juce::AudioBuffer, so this program compiles those sources and needs JUCE; P02 switches it
# to NoWave::core only.

if(NOT NOWAVE_BUILD_PLUGIN)
    message(STATUS "nowave_tests_sim needs JUCE until the core extraction; not built")
    return()
endif()

nowave_add_test(nowave_tests_sim
    SOURCES
        ReverbTimeTest.cpp
        "${NoWave_SOURCE_DIR}/src/scene/RoomMesh.cpp"
        "${NoWave_SOURCE_DIR}/src/raytracing/BVHBuilder.cpp"
        "${NoWave_SOURCE_DIR}/src/raytracing/VulkanContext.cpp"
        "${NoWave_SOURCE_DIR}/src/raytracing/VulkanRaytracer.cpp"
    LIBS
        juce::juce_audio_basics
        juce::juce_recommended_config_flags
        nowave_juce_defaults
        glm::glm
        Vulkan::Vulkan
)
add_dependencies(nowave_tests_sim NoWaveRaytracerShader)
target_include_directories(nowave_tests_sim
    PRIVATE
        "${NoWave_SOURCE_DIR}/src"
        "${RAYTRACER_GENERATED_DIR}"
)
