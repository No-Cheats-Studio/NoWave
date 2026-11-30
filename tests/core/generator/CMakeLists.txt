# nowave_tests_generator (phase 2): random numbers and embedding ([generator][random],
# [generator][embed], P2-01), floor plan and distribution ([generator][floorplan],
# [generator][distribution], P2-05), furnishing ([generator][furnishing], P2-06), scene format,
# presets and acoustic plausibility ([generator][scene], [generator][presets],
# [generator][acoustic], P2-07).
# White-box access: nowave_core_internal (core/src, e.g. "generator/Random.h") and the generated
# headers of the embedded data.
#   NOWAVE_RESOURCE_DIR  core/resources (compare embedded bytes with the files)

nowave_add_test(nowave_tests_generator
    SOURCES
        AcousticPlausibilityTests.cpp
        DistributionTests.cpp
        FloorPlanTests.cpp
        FurnishingTests.cpp
        PresetSceneTests.cpp
        SceneEditTests.cpp
        RandomTests.cpp
        SceneDocumentTests.cpp
    LIBS
        NoWave::core
        nowave_core_internal
        nowave_generator_embedded
)
target_compile_definitions(nowave_tests_generator PRIVATE
    "NOWAVE_RESOURCE_DIR=\"${NoWave_SOURCE_DIR}/core/resources\""
)
