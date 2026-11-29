# nowave_tests_scene: room presets, material matching, six-band rule A2 and BVH invariants.

nowave_add_test(nowave_tests_scene
    SOURCES
        SceneTests.cpp
    LIBS
        NoWave::core
        nowave_core_internal
)
