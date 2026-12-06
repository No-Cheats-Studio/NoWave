# nowave_scene: room meshes and OBJ/FBX loading. Materials live in nowave_material, the room
# presets in nowave_generator (phase 2). Imported material names are matched against the built-in
# material library (ImportedMaterial.h). PathPolicy decides which paths from foreign data may be
# opened (plugin states, OBJ mtllib); the loaders open a path as it is (Windows: wide APIs).
# RoomStatistics (private, P5-07b): volume, surface, mean absorption and Eyring time of a mesh.

set(NOWAVE_SCENE_PUBLIC_DIR "${NoWave_SOURCE_DIR}/core/include/nowave/scene")

add_library(nowave_scene STATIC
    "${NOWAVE_SCENE_PUBLIC_DIR}/AcousticMaterial.h"
    "${NOWAVE_SCENE_PUBLIC_DIR}/PathPolicy.h"
    "${NOWAVE_SCENE_PUBLIC_DIR}/RoomMesh.h"
    "${NOWAVE_SCENE_PUBLIC_DIR}/SceneFileLoader.h"
    FbxSceneLoader.cpp
    FbxSceneLoader.h
    ImportedMaterial.h
    ObjSceneLoader.cpp
    ObjSceneLoader.h
    PathPolicy.cpp
    RoomMesh.cpp
    RoomStatistics.cpp
    RoomStatistics.h
    SceneFileLoader.cpp
    SceneLoadSupport.h
)
set_target_properties(nowave_scene PROPERTIES POSITION_INDEPENDENT_CODE ON)

# glm is public (glm::vec3 in RoomMesh.h, EmitterLayout.h). The installed package links the
# placeholder NoWave::glm instead: NoWaveConfig.cmake points it at the consumer's glm::glm if that
# target exists, otherwise at the headers bundled under include/nowave/third_party (A-4).
target_link_libraries(nowave_scene
    PUBLIC
        nowave_headers
        nowave_material
        $<BUILD_INTERFACE:glm::glm>
        $<INSTALL_INTERFACE:NoWave::glm>
    PRIVATE
        $<BUILD_INTERFACE:nowave_core_internal>
        $<BUILD_INTERFACE:nowave_compile_options>
        $<BUILD_INTERFACE:nowave_warnings>
        tinyobjloader
        ufbx
)

target_link_libraries(nowave_core INTERFACE nowave_scene)
