# nowave_engine: simulation thread, audio path and engine API (phase-1 P09). The raytracing worker
# of the plugin was removed in P11; the plugin uses the engine through its adapter.

# std::thread needs the platform thread library (pthread on Linux); a system library, no download.
find_package(Threads REQUIRED)

set(NOWAVE_ENGINE_PUBLIC_DIR "${NoWave_SOURCE_DIR}/core/include/nowave/engine")

add_library(nowave_engine STATIC
    "${NOWAVE_ENGINE_PUBLIC_DIR}/Engine.h"
    "${NOWAVE_ENGINE_PUBLIC_DIR}/EngineConfig.h"
    "${NOWAVE_ENGINE_PUBLIC_DIR}/SimulationSetup.h"
    "${NoWave_SOURCE_DIR}/core/include/nowave/nowave.hpp"
    AudioPath.cpp
    AudioPath.h
    Engine.cpp
    FaultInjection.cpp
    FaultInjection.h
    SimulationLoop.cpp
    SimulationLoop.h
)
set_target_properties(nowave_engine PROPERTIES POSITION_INDEPENDENT_CODE ON)

target_link_libraries(nowave_engine
    PUBLIC
        nowave_sim
        nowave_synthesis
        nowave_convolution
        Threads::Threads
    PRIVATE
        nowave_core_internal
        nowave_compile_options
        nowave_warnings
)

target_link_libraries(nowave_core INTERFACE nowave_engine)
