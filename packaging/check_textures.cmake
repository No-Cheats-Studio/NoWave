# packaging/check_textures.cmake -- run with: cmake -P packaging/check_textures.cmake
# Texture check (phase-4 plan 3.5, ctest packaging/textures, label packaging). Stub of P4-01; P4-03a
# replaces it with the real check (manifest covers every JPG with source, CC0 licence and sha256,
# <= 512 KiB per file, <= 8 MiB together, binary attribute).
# Until then: no JPG in resources/textures -> "no textures yet", exit 0. As soon as a JPG is there
# the stub fails, so textures can never be shipped with this placeholder still in place.
# -DNOWAVE_SOURCE_DIR=<dir> checks another tree (default: the tree of this script).

cmake_minimum_required(VERSION 3.25)

if(NOT DEFINED NOWAVE_SOURCE_DIR)
    get_filename_component(NOWAVE_SOURCE_DIR "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
endif()

file(GLOB _textures "${NOWAVE_SOURCE_DIR}/resources/textures/*.jpg")
if(_textures)
    list(LENGTH _textures _count)
    message(FATAL_ERROR "check_textures: ${_count} JPG file(s) in resources/textures, but the check is "
                        "still the P4-01 stub; P4-03a must replace it before textures are added.")
endif()
message(STATUS "check_textures: no textures yet")
