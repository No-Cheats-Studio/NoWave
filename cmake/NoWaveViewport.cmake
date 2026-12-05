# cmake/NoWaveViewport.cmake
# nowave_viewport (phase-4 plan 3.1): the JUCE-free and GL-free part of the plugin viewport -
# camera, room draw data, texture assignment, models, emitter placements and picking. Input is core
# data, output plain data (src/viewport/ViewportTypes.h); src/ui/Viewport3DComponent is the GL
# adapter. Testable without a window in build/core-only (tests/viewport, label viewport).
# Built when the plugin or the tests are built; not installed (not part of the SDK).
# Explicit source list (no GLOB): a new module file is added here.

add_library(nowave_viewport STATIC
    "${NoWave_SOURCE_DIR}/src/viewport/ViewportTypes.h"
    "${NoWave_SOURCE_DIR}/src/viewport/Camera.cpp"
    "${NoWave_SOURCE_DIR}/src/viewport/Camera.h"
    "${NoWave_SOURCE_DIR}/src/viewport/TextureAssignment.cpp"
    "${NoWave_SOURCE_DIR}/src/viewport/TextureAssignment.h"
    "${NoWave_SOURCE_DIR}/src/viewport/RoomDrawData.cpp"
    "${NoWave_SOURCE_DIR}/src/viewport/RoomDrawData.h"
    "${NoWave_SOURCE_DIR}/src/viewport/ModelKit.cpp"
    "${NoWave_SOURCE_DIR}/src/viewport/ModelKit.h"
    "${NoWave_SOURCE_DIR}/src/viewport/ModelCatalog.cpp"
    "${NoWave_SOURCE_DIR}/src/viewport/ModelCatalog.h"
    "${NoWave_SOURCE_DIR}/src/viewport/EmitterModels.cpp"
    "${NoWave_SOURCE_DIR}/src/viewport/EmitterModels.h"
    "${NoWave_SOURCE_DIR}/src/viewport/Picking.cpp"
    "${NoWave_SOURCE_DIR}/src/viewport/Picking.h"
)
# Headers are included as "viewport/<File>.h" (the src directory is the root, like in the plugin).
target_include_directories(nowave_viewport PUBLIC "${NoWave_SOURCE_DIR}/src")
target_link_libraries(nowave_viewport
    PUBLIC
        NoWave::core
        glm::glm
    PRIVATE
        nowave_compile_options
        nowave_warnings
)
# Linked into the plugin's shared code, which goes into shared modules (VST3 on Linux).
set_target_properties(nowave_viewport PROPERTIES POSITION_INDEPENDENT_CODE ON)
