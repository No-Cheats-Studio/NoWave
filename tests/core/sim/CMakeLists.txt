# nowave_tests_sim: raytracer validation (RT60 against Sabine/Eyring, GPU). JUCE-free: links only
# the core and its private module headers (white-box access to VulkanRaytracer).

nowave_add_test(nowave_tests_sim
    SOURCES
        ReverbTimeTest.cpp
    LIBS
        NoWave::core
        nowave_core_internal
)
