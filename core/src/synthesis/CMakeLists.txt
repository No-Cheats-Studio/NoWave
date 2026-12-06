# nowave_synthesis: IR synthesis from octave-band energy, normalisation, IR length.

set(NOWAVE_SYNTHESIS_PUBLIC_DIR "${NoWave_SOURCE_DIR}/core/include/nowave/synthesis")

add_library(nowave_synthesis STATIC
    "${NOWAVE_SYNTHESIS_PUBLIC_DIR}/IrLength.h"
    "${NOWAVE_SYNTHESIS_PUBLIC_DIR}/IrSynthesizer.h"
    "${NOWAVE_SYNTHESIS_PUBLIC_DIR}/LevelNormalizer.h"
    IrLength.cpp
    IrSynthesizer.cpp
    LevelNormalizer.cpp
    OctaveFilterBank.cpp
    OctaveFilterBank.h
    ReceiverDecorrelation.cpp
    ReceiverDecorrelation.h
)
set_target_properties(nowave_synthesis PROPERTIES POSITION_INDEPENDENT_CODE ON)

# Private module headers ("synthesis/...") come from core/src; no Vulkan needed here.
target_include_directories(nowave_synthesis PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/..")
target_link_libraries(nowave_synthesis
    PUBLIC
        nowave_headers
    PRIVATE
        $<BUILD_INTERFACE:nowave_compile_options>
        $<BUILD_INTERFACE:nowave_warnings>
)

target_link_libraries(nowave_core INTERFACE nowave_synthesis)
