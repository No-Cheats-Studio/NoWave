# nowave_tests_sim: raytracer validation (energy estimators, RT60 against Eyring per band, ray-count
# independence, chunking, GPU), std430 layouts against the compiled shader, chunk plan and emitter
# layout (CPU). JUCE-free: links only the core and its private module headers (white-box access to
# VulkanRaytracer).

nowave_add_test(nowave_tests_sim
    SOURCES
        ChunkPlanTests.cpp
        EmitterLayoutTests.cpp
        EstimatorTests.cpp
        LayoutTests.cpp
        ReverbTimeTest.cpp
        SimTestScenes.h
    LIBS
        NoWave::core
        nowave_core_internal
        nowave_sim_spirv
)
