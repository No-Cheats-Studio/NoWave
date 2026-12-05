# nowave_tests_material (phase 2): JSON guard and embedding ([material][jsonguard], [material][embed],
# P2-01), material format ([material][json]) and library ([material][library], P2-02), built-in
# material data ([material][data], P2-03), the PBR estimate ([material][pbr], P2-04) and the hidden
# Q10 report ([material][.q10], P4-08; needs NOWAVE_Q10_DIR from tools/textures/export_height.py).
# White-box access: nowave_core_internal (core/src, e.g. "material/JsonGuard.h"), nlohmann/json
# (JsonGuard.h includes it) and the generated headers of the embedded data.
#   NOWAVE_MATERIAL_TEST_DATA  tests/core/material/data (test files of P2-02 and P2-04)
#   NOWAVE_RESOURCE_DIR        core/resources (compare embedded bytes with the files)

nowave_add_test(nowave_tests_material
    SOURCES
        JsonGuardTests.cpp
        MaterialDataTests.cpp
        MaterialJsonTests.cpp
        MaterialLibraryTests.cpp
        PbrEstimatorTests.cpp
        Q10ReportTest.cpp
    LIBS
        NoWave::core
        nowave_core_internal
        nowave_material_embedded
        nlohmann_json::nlohmann_json
)
target_compile_definitions(nowave_tests_material PRIVATE
    "NOWAVE_MATERIAL_TEST_DATA=\"${CMAKE_CURRENT_SOURCE_DIR}/data\""
    "NOWAVE_RESOURCE_DIR=\"${NoWave_SOURCE_DIR}/core/resources\""
)
