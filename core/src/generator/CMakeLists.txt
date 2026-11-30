# nowave_generator: room generator (floor plan, surface grid, material distribution, room shell),
# furnishing (catalogue, styles, placement, geometry), scene format JSON v1, buildScene and the
# room presets as scenes. Depends on nowave_material and nowave_scene; sim and engine do not
# depend on it. nlohmann/json stays private (BUILD_INTERFACE only).

set(NOWAVE_GENERATOR_PUBLIC_DIR "${NoWave_SOURCE_DIR}/core/include/nowave/generator")
set(NOWAVE_RESOURCE_DIR "${NoWave_SOURCE_DIR}/core/resources")

add_library(nowave_generator STATIC
    "${NOWAVE_GENERATOR_PUBLIC_DIR}/FurnitureCatalog.h"
    "${NOWAVE_GENERATOR_PUBLIC_DIR}/GeneratorLimits.h"
    "${NOWAVE_GENERATOR_PUBLIC_DIR}/RoomPresets.h"
    "${NOWAVE_GENERATOR_PUBLIC_DIR}/SceneBuilder.h"
    "${NOWAVE_GENERATOR_PUBLIC_DIR}/SceneDocument.h"
    "${NOWAVE_GENERATOR_PUBLIC_DIR}/SceneEdit.h"
    "${NOWAVE_GENERATOR_PUBLIC_DIR}/SceneJson.h"
    "${NoWave_SOURCE_DIR}/core/include/nowave/scene/RoomPresets.h"
    Collision2D.cpp
    Collision2D.h
    Distribution.cpp
    Distribution.h
    FloorPlan.cpp
    FloorPlan.h
    Furnishing.cpp
    Furnishing.h
    FurnitureCatalog.cpp
    FurnitureGeometry.cpp
    FurnitureGeometry.h
    GeneratorTypes.h
    PlacementRules.cpp
    PlacementRules.h
    Random.h
    RoomPresets.cpp
    RoomShell.cpp
    RoomShell.h
    SceneBuilder.cpp
    SceneEdit.cpp
    SceneJson.cpp
    SurfaceGrid.cpp
    SurfaceGrid.h
)
set_target_properties(nowave_generator PROPERTIES POSITION_INDEPENDENT_CODE ON)

target_link_libraries(nowave_generator
    PUBLIC
        nowave_material
        nowave_scene
    PRIVATE
        $<BUILD_INTERFACE:nowave_core_internal>
        $<BUILD_INTERFACE:nowave_compile_options>
        $<BUILD_INTERFACE:nowave_warnings>
        $<BUILD_INTERFACE:nlohmann_json::nlohmann_json>
)

# Built-in data, embedded at build time (cmake/NoWaveEmbed.cmake); globs re-evaluated per build.
#   furniture_data: furniture/catalog.json, furniture/styles.json (names "catalog.json", ...)
#   builtin_scenes: core/resources/scenes/<key>.json, names "<key>.json"
file(GLOB NOWAVE_BUILTIN_SCENE_FILES CONFIGURE_DEPENDS "${NOWAVE_RESOURCE_DIR}/scenes/*.json")
nowave_embed_resources(TARGET nowave_generator NAME furniture_data
    FILES
        "${NOWAVE_RESOURCE_DIR}/furniture/catalog.json"
        "${NOWAVE_RESOURCE_DIR}/furniture/styles.json"
)
nowave_embed_resources(TARGET nowave_generator NAME builtin_scenes
    FILES ${NOWAVE_BUILTIN_SCENE_FILES})

target_link_libraries(nowave_core INTERFACE nowave_generator)

# Generated headers of the embedded data for white-box tests (tests/core/generator).
add_library(nowave_generator_embedded INTERFACE)
target_include_directories(nowave_generator_embedded INTERFACE "${CMAKE_CURRENT_BINARY_DIR}/generated")
