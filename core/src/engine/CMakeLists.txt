# nowave_engine: simulation thread, audio path and engine API. Until phase-1 P11 it holds the
# raytracing worker (proto-engine: raytrace -> IR synthesis -> normalisation); the Engine itself
# follows in P09.

# std::thread needs the platform thread library (pthread on Linux); a system library, no download.
find_package(Threads REQUIRED)

set(NOWAVE_ENGINE_PUBLIC_DIR "${NoWave_SOURCE_DIR}/core/include/nowave/engine")

add_library(nowave_engine STATIC
    "${NOWAVE_ENGINE_PUBLIC_DIR}/RaytracingWorker.h"
    "${NOWAVE_ENGINE_PUBLIC_DIR}/SimulationSetup.h"
    RaytracingWorker.cpp
)
set_target_properties(nowave_engine PROPERTIES POSITION_INDEPENDENT_CODE ON)

target_link_libraries(nowave_engine
    PUBLIC
        nowave_sim
        Threads::Threads
    PRIVATE
        nowave_synthesis
        nowave_core_internal
        nowave_compile_options
)

target_link_libraries(nowave_core INTERFACE nowave_engine)
