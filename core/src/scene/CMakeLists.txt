# nowave_scene: room meshes and OBJ/FBX loading. Materials live in nowave_material, the room
# presets in nowave_generator (phase 2). Imported material names are matched against the built-in
# material library (ImportedMaterial.h).

set(NOWAVE_SCENE_PUBLIC_DIR "${NoWave_SOURCE_DIR}/core/include/nowave/scene")

add_library(nowave_scene STATIC
    "${NOWAVE_SCENE_PUBLIC_DIR}/AcousticMaterial.h"
    "${NOWAVE_SCENE_PUBLIC_DIR}/RoomMesh.h"
    "${NOWAVE_SCENE_PUBLIC_DIR}/SceneFileLoader.h"
    FbxSceneLoader.cpp
    FbxSceneLoader.h
    ImportedMaterial.h
    ObjSceneLoader.cpp
    ObjSceneLoader.h
    RoomMesh.cpp
    SceneFileLoader.cpp
)
set_target_properties(nowave_scene PROPERTIES POSITION_INDEPENDENT_CODE ON)

target_link_libraries(nowave_scene
    PUBLIC
        nowave_headers
        nowave_material
        glm::glm
    PRIVATE
        nowave_core_internal
        nowave_compile_options
        nowave_warnings
        tinyobjloader
        ufbx
)

target_link_libraries(nowave_core INTERFACE nowave_scene)
