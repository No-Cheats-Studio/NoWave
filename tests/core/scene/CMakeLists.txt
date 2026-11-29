# nowave_tests_scene: room presets, material matching, BVH invariants and the GPU struct layouts.

nowave_add_test(nowave_tests_scene
    SOURCES
        SceneTests.cpp
    LIBS
        NoWave::core
        nowave_core_internal
)
