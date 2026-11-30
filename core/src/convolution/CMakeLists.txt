# nowave_convolution: zero-latency, non-uniformly partitioned convolution (PFFFT) with a linear
# crossfade and a lock-free kernel handover. Not yet part of NoWave::core: the engine links it
# from phase-1 P09 on (until then no other target compiles these sources).

set(NOWAVE_CONVOLUTION_PUBLIC_DIR "${NoWave_SOURCE_DIR}/core/include/nowave/convolution")

add_library(nowave_convolution STATIC
    "${NOWAVE_CONVOLUTION_PUBLIC_DIR}/Convolver.h"
    "${NOWAVE_CONVOLUTION_PUBLIC_DIR}/KernelSet.h"
    Convolver.cpp
    FftStage.cpp
    FftStage.h
    FirHead.cpp
    FirHead.h
    PartitionPlan.cpp
    PartitionPlan.h
    RetireQueue.h
)
set_target_properties(nowave_convolution PROPERTIES POSITION_INDEPENDENT_CODE ON)

# PFFFT goes into shared libraries too (VST3 on Linux, NoWave::c_shared): build it with -fPIC.
set_target_properties(PFFFT PROPERTIES POSITION_INDEPENDENT_CODE ON)

# Private module headers ("convolution/...") come from core/src; no Vulkan needed here.
target_include_directories(nowave_convolution PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/..")
target_link_libraries(nowave_convolution
    PUBLIC
        nowave_headers
    PRIVATE
        PFFFT
        $<BUILD_INTERFACE:nowave_compile_options>
        $<BUILD_INTERFACE:nowave_warnings>
)
