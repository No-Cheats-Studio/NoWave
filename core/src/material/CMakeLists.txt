# nowave_material: material format (JSON v1), material classes, the material library with the
# built-in materials and the user folder, and the PBR estimate (height/normal map -> scattering).
# The lowest core module: it depends on nothing else of NoWave. nlohmann/json stays private
# (BUILD_INTERFACE only, never in a public header).

set(NOWAVE_MATERIAL_PUBLIC_DIR "${NoWave_SOURCE_DIR}/core/include/nowave/material")
set(NOWAVE_RESOURCE_DIR "${NoWave_SOURCE_DIR}/core/resources")

add_library(nowave_material STATIC
    "${NOWAVE_MATERIAL_PUBLIC_DIR}/AcousticMaterial.h"
    "${NOWAVE_MATERIAL_PUBLIC_DIR}/Diagnostics.h"
    "${NOWAVE_MATERIAL_PUBLIC_DIR}/MaterialClass.h"
    "${NOWAVE_MATERIAL_PUBLIC_DIR}/MaterialDefinition.h"
    "${NOWAVE_MATERIAL_PUBLIC_DIR}/MaterialJson.h"
    "${NOWAVE_MATERIAL_PUBLIC_DIR}/MaterialLibrary.h"
    "${NOWAVE_MATERIAL_PUBLIC_DIR}/PbrEstimator.h"
    ImageSampling.cpp
    ImageSampling.h
    JsonGuard.cpp
    JsonGuard.h
    MaterialClass.cpp
    MaterialDefinition.cpp
    MaterialJson.cpp
    MaterialLibrary.cpp
    NormalIntegration.cpp
    NormalIntegration.h
    PbrEstimator.cpp
    UserDirectory.cpp
    UserDirectory.h
)
set_target_properties(nowave_material PROPERTIES POSITION_INDEPENDENT_CODE ON)

target_link_libraries(nowave_material
    PUBLIC
        nowave_headers
    PRIVATE
        $<BUILD_INTERFACE:nowave_core_internal>
        $<BUILD_INTERFACE:nowave_compile_options>
        $<BUILD_INTERFACE:nowave_warnings>
        $<BUILD_INTERFACE:nlohmann_json::nlohmann_json>
        PFFFT
)
if(WIN32)
    # SHGetKnownFolderPath (shell32) and CoTaskMemFree (ole32) for the user material folder.
    target_link_libraries(nowave_material PRIVATE shell32 ole32)
endif()

# Built-in data, embedded at build time (cmake/NoWaveEmbed.cmake). The globs are re-evaluated at
# every build, so new files under core/resources/materials need no CMake change.
#   builtin_materials: core/resources/materials/<id>.json, names "<id>.json"
#   material_tables:   material-classes.json, material-references.json
file(GLOB NOWAVE_BUILTIN_MATERIAL_FILES CONFIGURE_DEPENDS "${NOWAVE_RESOURCE_DIR}/materials/*.json")
nowave_embed_resources(TARGET nowave_material NAME builtin_materials
    FILES ${NOWAVE_BUILTIN_MATERIAL_FILES})
nowave_embed_resources(TARGET nowave_material NAME material_tables
    FILES
        "${NOWAVE_RESOURCE_DIR}/material-classes.json"
        "${NOWAVE_RESOURCE_DIR}/material-references.json"
)

target_link_libraries(nowave_core INTERFACE nowave_material)

# Generated headers of the embedded data for white-box tests (tests/core/material).
add_library(nowave_material_embedded INTERFACE)
target_include_directories(nowave_material_embedded INTERFACE "${CMAKE_CURRENT_BINARY_DIR}/generated")
