# nowave_tests_scene: room presets, material matching, six-band rule A2 and BVH invariants; the path
# policy for foreign paths and the OBJ material libraries behind it (P3-11b/P3-11c); the limits of
# the room loaders (P4-02, label limits; hidden [.limits-bench] for time and peak memory).

nowave_add_test(nowave_tests_scene
    SOURCES
        SceneTests.cpp
        PathPolicyTests.cpp
        ObjMaterialLibraryTests.cpp
        SceneLimitTests.cpp
        PathTestSupport.h
    LIBS
        NoWave::core
        nowave_core_internal
)
