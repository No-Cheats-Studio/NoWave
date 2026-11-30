# cmake/NoWaveDependencies.cmake
# All third-party dependencies of NoWave, declared in one place.
#   - always:                Vulkan SDK (headers, glslc), tinyobjloader, glm, ufbx, PFFFT, volk,
#                            nlohmann/json
#   - NOWAVE_BUILD_PLUGIN:   JUCE
#   - NOWAVE_BUILD_TESTS:    Catch2 (v3)
# New dependencies are pinned by commit SHA (archive URL + URL_HASH). If a dependency ends up in a
# shipped binary, its license text belongs under packaging/licenses/.

include(FetchContent)

# ---------------------------------------------------------------------------------------------
# Vulkan SDK (headers, loader for the plugin until volk replaces it, glslc for the shader)
find_package(Vulkan REQUIRED)

if(DEFINED ENV{VK_SDK_PATH})
    set(VULKAN_SDK_ROOT "$ENV{VK_SDK_PATH}")
elseif(DEFINED ENV{VULKAN_SDK})
    set(VULKAN_SDK_ROOT "$ENV{VULKAN_SDK}")
endif()

find_program(GLSLC_EXECUTABLE
    NAMES glslc
    HINTS
        "${VULKAN_SDK_ROOT}/Bin"
        "${VULKAN_SDK_ROOT}/bin"
    REQUIRED
)

# ---------------------------------------------------------------------------------------------
# Scene loading and math. Pinned by commit SHA, not by tag (P3-16: a moved tag would load other
# sources unnoticed); the tag is kept as a comment. Check: git ls-remote <repo> refs/tags/<tag>^{}.
FetchContent_Declare(
    tinyobjloader
    GIT_REPOSITORY https://github.com/tinyobjloader/tinyobjloader.git
    GIT_TAG 2945a967c5303b2c8c14174117c45f3302591150  # v2.0.0rc13
    GIT_SHALLOW TRUE
)

FetchContent_Declare(
    glm
    GIT_REPOSITORY https://github.com/g-truc/glm.git
    GIT_TAG 0af55ccecd98d4e5a8d1fad7de25ba429d60e863  # 1.0.1
    GIT_SHALLOW TRUE
)

FetchContent_Declare(
    ufbx
    GIT_REPOSITORY https://github.com/ufbx/ufbx.git
    GIT_TAG fcc5d6ba444cfd3eb80677dba5e37e493941abe5  # v0.23.0 (commit of the annotated tag)
    GIT_SHALLOW TRUE
)

# PFFFT v1.3.1 (BSD-like license, notice required for binary distribution)
FetchContent_Declare(
    pffft
    URL https://github.com/marton78/pffft/archive/fbe9c2b96530ce274f12e008336a8202e15b859b.tar.gz
    URL_HASH SHA256=375098a42668004c4a3c68791a92b9811d8a778ab7e03bca4fd50a9620b09739
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
)

# volk vulkan-sdk-1.4.341.0 (MIT): loads Vulkan at runtime instead of linking vulkan-1
FetchContent_Declare(
    volk
    URL https://github.com/zeux/volk/archive/d979819fd03de3a7606d6e23d6ff4968942599da.tar.gz
    URL_HASH SHA256=ff6facfca90161325a1f817c08c7edb6f892bd3bf4745449b735d7e13585ec4c
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
)

# nlohmann/json v3.12.0 (MIT; json.hpp also carries Apache-2.0 code from Abseil, hence two licence
# texts): material, scene and catalogue JSON. Private to nowave_material and nowave_generator, never
# in a public header; linked as $<BUILD_INTERFACE:...> so an installed package need not export it.
FetchContent_Declare(
    nlohmann_json
    URL https://github.com/nlohmann/json/archive/55f93686c01528224f448c19128836e7df245f72.tar.gz
    URL_HASH SHA256=67f4cdd9ca930c9c1e130af4a437c7fc98fab77a2846fc2d2a14b4943831f8ef
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    SYSTEM
)

set(PFFFT_USE_TYPE_DOUBLE OFF CACHE BOOL "" FORCE)
set(PFFFT_USE_FFTPACK OFF CACHE BOOL "" FORCE)
set(PFFFT_USE_BENCH_FFTW OFF CACHE BOOL "" FORCE)
set(PFFFT_USE_BENCH_GREEN OFF CACHE BOOL "" FORCE)
set(PFFFT_USE_BENCH_KISS OFF CACHE BOOL "" FORCE)
set(PFFFT_USE_BENCH_POCKET OFF CACHE BOOL "" FORCE)
set(PFFFT_USE_BENCH_MKL OFF CACHE BOOL "" FORCE)
set(PFFFT_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(PFFFT_BUILD_BENCHMARKS OFF CACHE BOOL "" FORCE)
set(PFFFT_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(INSTALL_PFFFT OFF CACHE BOOL "" FORCE)
set(VOLK_INSTALL OFF CACHE BOOL "" FORCE)
# volk would otherwise put the absolute Vulkan SDK include path into its PUBLIC include directories
# (VOLK_INCLUDES), and from there into the installed CMake package (P3-06). The Vulkan headers are
# added PRIVATE below; NoWave's own sources get them from nowave_core_internal.
set(VOLK_PULL_IN_VULKAN OFF CACHE BOOL "" FORCE)
set(JSON_ImplicitConversions OFF CACHE BOOL "" FORCE)
set(JSON_GlobalUDLs OFF CACHE BOOL "" FORCE)
set(JSON_Install OFF CACHE BOOL "" FORCE)
set(JSON_BuildTests OFF CACHE BOOL "" FORCE)
set(JSON_MultipleHeaders OFF CACHE BOOL "" FORCE)

FetchContent_MakeAvailable(tinyobjloader glm ufbx pffft volk nlohmann_json)

# PFFFT, volk and tinyobjloader are only built once a NoWave target links them (convolution, sim,
# scene). A directory excluded from ALL also contributes no install rules: tinyobjloader would
# otherwise install its own library, header and CMake package into the NoWave SDK prefix.
set_property(DIRECTORY "${pffft_SOURCE_DIR}" PROPERTY EXCLUDE_FROM_ALL TRUE)
set_property(DIRECTORY "${volk_SOURCE_DIR}" PROPERTY EXCLUDE_FROM_ALL TRUE)
set_property(DIRECTORY "${tinyobjloader_SOURCE_DIR}" PROPERTY EXCLUDE_FROM_ALL TRUE)

# The static NoWave modules link these privately, so the SDK ships them as NoWave::dep_<name>
# (cmake/NoWaveInstall.cmake). Their headers are build-only: no source or build path may reach the
# installed package.
target_link_libraries(volk PRIVATE $<BUILD_INTERFACE:Vulkan::Headers>)

set_target_properties(tinyobjloader PROPERTIES
    POSITION_INDEPENDENT_CODE ON
    # The SDK does not ship tiny_obj_loader.h (only nowave_scene includes it, privately).
    INTERFACE_INCLUDE_DIRECTORIES "$<BUILD_INTERFACE:${tinyobjloader_SOURCE_DIR}>"
)

add_library(ufbx STATIC "${ufbx_SOURCE_DIR}/ufbx.c")
target_include_directories(ufbx PUBLIC "$<BUILD_INTERFACE:${ufbx_SOURCE_DIR}>")
set_target_properties(ufbx PROPERTIES
    C_STANDARD 99
    C_STANDARD_REQUIRED ON
    POSITION_INDEPENDENT_CODE ON
)

# ---------------------------------------------------------------------------------------------
# JUCE (plugin, JUCE adapter and plugin tests only; the core never sees it)
if(NOWAVE_BUILD_PLUGIN)
    FetchContent_Declare(
        JUCE
        GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
        GIT_TAG 51a8a6d7aeae7326956d747737ccf1575e61e209  # 8.0.6
        GIT_SHALLOW TRUE
    )
    FetchContent_MakeAvailable(JUCE)
endif()

# ---------------------------------------------------------------------------------------------
# Catch2 v3.16.1 (tests only)
if(NOWAVE_BUILD_TESTS)
    FetchContent_Declare(
        Catch2
        URL https://github.com/catchorg/Catch2/archive/08092139210881f01a34e60c5f2fd6afa0ea4024.tar.gz
        URL_HASH SHA256=c66daf9f31712f673ebdffb074c90b5d7e61ea50adc6a1d2db95e798af027940
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    )
    FetchContent_MakeAvailable(Catch2)
    list(APPEND CMAKE_MODULE_PATH "${catch2_SOURCE_DIR}/extras")
endif()
