# capi/CMakeLists.txt
# C API (prefix nw_, header <nowave/nowave.h>, phase-1 P10) over nowave::Engine:
#   nowave_c         (NoWave::c)         static library; consumers get NW_STATIC
#   nowave_c_shared  (NoWave::c_shared)  shared library; exports exactly the nw_ functions (NW_API)
# Both compile the same source. NoWave::core is linked PRIVATE: consumers see only the C header
# (no C++20 requirement); for the static library CMake still passes the core libraries to the link.

set(NOWAVE_C_SOURCES
    "${CMAKE_CURRENT_SOURCE_DIR}/include/nowave/nowave.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/nowave_c.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/nowave_c_material.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/nowave_c_scene.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/CApiCommon.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/CApiCommon.cpp"
)

add_library(nowave_c STATIC ${NOWAVE_C_SOURCES})
add_library(NoWave::c ALIAS nowave_c)
target_include_directories(nowave_c PUBLIC "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
                                           "$<INSTALL_INTERFACE:include>")
target_compile_definitions(nowave_c PUBLIC NW_STATIC)
target_link_libraries(nowave_c PRIVATE NoWave::core $<BUILD_INTERFACE:nowave_compile_options> $<BUILD_INTERFACE:nowave_warnings>)
set_target_properties(nowave_c PROPERTIES POSITION_INDEPENDENT_CODE ON)

add_library(nowave_c_shared SHARED ${NOWAVE_C_SOURCES})
add_library(NoWave::c_shared ALIAS nowave_c_shared)
target_include_directories(nowave_c_shared PUBLIC "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
                                                  "$<INSTALL_INTERFACE:include>")
target_compile_definitions(nowave_c_shared PRIVATE NW_BUILDING_SHARED)
target_link_libraries(nowave_c_shared PRIVATE NoWave::core $<BUILD_INTERFACE:nowave_compile_options> $<BUILD_INTERFACE:nowave_warnings>)
# Only the NW_API functions are visible: hidden by default for the own source, and on Linux the
# symbols of the linked static core libraries are not re-exported either.
set_target_properties(nowave_c_shared PROPERTIES
    C_VISIBILITY_PRESET hidden
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON
)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    target_link_options(nowave_c_shared PRIVATE "LINKER:--exclude-libs,ALL")
endif()
