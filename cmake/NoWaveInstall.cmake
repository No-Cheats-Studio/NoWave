# cmake/NoWaveInstall.cmake
# Install rules, export set and CMake package of the NoWave SDK (phase-3 plan P3-06, P3-Q9).
# Included from the top level when NOWAVE_INSTALL is ON (default: top level only), after all
# targets are defined.
#
# Layout of the prefix:
#   include/nowave/**                  C++ headers, the generated version.h and the C header nowave.h
#   include/nowave/third_party/glm/**  bundled glm headers (MIT, A-4), used if the consumer has none
#   lib/                               static core modules, their static dependencies, NoWave::c and
#                                      the import library of NoWave::c_shared (Windows); with MSVC
#                                      Debug also the compiler PDBs
#   bin/ (Windows) or lib/             the shared C library
#   lib/libMoltenVK.dylib              macOS with NOWAVE_BUNDLE_MOLTENVK: the pinned MoltenVK (P3-14b)
#   lib/cmake/NoWave/                NoWaveConfig.cmake, NoWaveConfigVersion.cmake,
#                                      NoWaveTargets.cmake, NoWaveTargets-<config>.cmake
#   share/licenses/nowave/             NoWave's licence and the third-party licence texts
#   share/nowave/examples/             examples/{cpp,c,fetchcontent}
#
# Targets for consumers (find_package(NoWave CONFIG)):
#   NoWave::core      C++20, static (INTERFACE aggregate of the modules NoWave::core_<module>)
#   NoWave::c         C API, static (NW_STATIC is set for the consumer)
#   NoWave::c_shared  C API, shared library
# NoWave::headers, NoWave::core_<module> and NoWave::dep_<name> (PFFFT, volk, tinyobjloader, ufbx,
# linked only, no headers) are parts of NoWave::core, not meant to be linked directly.
#
# Windows (P3-Q9): Release and Debug go into the same prefix. Debug libraries carry the postfix "d"
# (MSVC runtime /MDd against /MD), each configuration installs its own NoWaveTargets-<config>.cmake.
#
# Every rule belongs to the component NoWave_SDK: `cmake --install <build> --component NoWave_SDK`
# installs only the SDK, also from a plugin tree whose third-party projects (JUCE) bring install
# rules of their own. In a core-only tree a plain `cmake --install` installs the same files.

include(GNUInstallDirs)
include(CMakePackageConfigHelpers)

set(NOWAVE_SDK_COMPONENT NoWave_SDK)
set(NOWAVE_INSTALL_CMAKEDIR "${CMAKE_INSTALL_LIBDIR}/cmake/NoWave")

# ------------------------------------------------------------------------------- export names
set(NOWAVE_CORE_MODULES material scene generator sim engine convolution synthesis)

set_target_properties(nowave_core PROPERTIES EXPORT_NAME core)
set_target_properties(nowave_headers PROPERTIES EXPORT_NAME headers)

set(NOWAVE_EXPORT_TARGETS nowave_core nowave_headers)
set(NOWAVE_BINARY_TARGETS "")
foreach(module IN LISTS NOWAVE_CORE_MODULES)
    set_target_properties(nowave_${module} PROPERTIES EXPORT_NAME core_${module})
    list(APPEND NOWAVE_BINARY_TARGETS nowave_${module})
endforeach()

# Static third-party libraries the modules link privately: a static library hands them on to its
# consumers ($<LINK_ONLY:...>), so they travel in the same export set (plan step 1).
foreach(dependency IN ITEMS PFFFT volk tinyobjloader ufbx)
    string(TOLOWER "${dependency}" dependency_name)
    set_target_properties(${dependency} PROPERTIES EXPORT_NAME dep_${dependency_name})
    list(APPEND NOWAVE_BINARY_TARGETS ${dependency})
endforeach()

if(TARGET nowave_c)
    set_target_properties(nowave_c PROPERTIES EXPORT_NAME c)
    set_target_properties(nowave_c_shared PROPERTIES EXPORT_NAME c_shared)
    list(APPEND NOWAVE_BINARY_TARGETS nowave_c nowave_c_shared)
endif()

list(APPEND NOWAVE_EXPORT_TARGETS ${NOWAVE_BINARY_TARGETS})
set_target_properties(${NOWAVE_BINARY_TARGETS} PROPERTIES DEBUG_POSTFIX d)

# ---------------------------------------------------------------------------------- targets
install(TARGETS ${NOWAVE_EXPORT_TARGETS}
    EXPORT NoWaveTargets
    ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}" COMPONENT ${NOWAVE_SDK_COMPONENT}
    LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}" COMPONENT ${NOWAVE_SDK_COMPONENT}
    RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}" COMPONENT ${NOWAVE_SDK_COMPONENT}
)

# Debug symbols (MSVC writes none for Release by default): the linker PDB of the shared C library
# and the compiler PDBs of the static libraries, which the Visual Studio generator writes beside
# each library as <name>d.pdb. Without them a Debug consumer on another machine gets LNK4099
# warnings and cannot step into NoWave.
if(MSVC)
    if(TARGET nowave_c_shared)
        install(FILES "$<TARGET_PDB_FILE:nowave_c_shared>"
            DESTINATION "${CMAKE_INSTALL_BINDIR}"
            CONFIGURATIONS Debug RelWithDebInfo
            COMPONENT ${NOWAVE_SDK_COMPONENT}
            OPTIONAL
        )
    endif()
    foreach(target IN LISTS NOWAVE_BINARY_TARGETS)
        get_target_property(target_type ${target} TYPE)
        if(target_type STREQUAL "STATIC_LIBRARY")
            install(FILES "$<TARGET_FILE_DIR:${target}>/$<TARGET_FILE_BASE_NAME:${target}>.pdb"
                DESTINATION "${CMAKE_INSTALL_LIBDIR}"
                CONFIGURATIONS Debug RelWithDebInfo
                COMPONENT ${NOWAVE_SDK_COMPONENT}
                OPTIONAL
            )
        endif()
    endforeach()
endif()

# --------------------------------------------------------------------- MoltenVK (macOS, P3-14b)
# F14b: the pinned MoltenVK of cmake/NoWaveMacBundle.cmake (version and SHA256 checked at every
# configure, the same file the bundles and nowave-cli get) goes into lib/ next to
# libnowave_c_shared.dylib. core/src/sim/VulkanContext.cpp loads ./libMoltenVK.dylib relative to the
# image NoWave is linked into, so the shared C library reaches the GPU without Homebrew Vulkan; a
# program that links the core statically puts the dylib next to itself or into Contents/Frameworks.
# No ICD JSON: the SDK has no Vulkan loader, NoWave loads MoltenVK directly. Like every bundled copy
# the installed one is signed ad hoc again; packaging/macos/check_sdk.sh checks it.
if(APPLE AND NOWAVE_BUNDLE_MOLTENVK AND DEFINED NOWAVE_MOLTENVK_DYLIB)
    install(FILES "${NOWAVE_MOLTENVK_DYLIB}"
        DESTINATION "${CMAKE_INSTALL_LIBDIR}"
        COMPONENT ${NOWAVE_SDK_COMPONENT}
    )
    install(CODE "
        set(nowave_moltenvk \"\$ENV{DESTDIR}\${CMAKE_INSTALL_PREFIX}/${CMAKE_INSTALL_LIBDIR}/libMoltenVK.dylib\")
        execute_process(
            COMMAND \"${NOWAVE_CODESIGN_EXECUTABLE}\" --force --sign - --timestamp=none \"\${nowave_moltenvk}\"
            RESULT_VARIABLE nowave_codesign_result)
        if(NOT nowave_codesign_result EQUAL 0)
            message(FATAL_ERROR \"codesign failed for \${nowave_moltenvk} (\${nowave_codesign_result})\")
        endif()"
        COMPONENT ${NOWAVE_SDK_COMPONENT}
    )
endif()

# ---------------------------------------------------------------------------------- headers
install(DIRECTORY "${NoWave_SOURCE_DIR}/core/include/nowave"
    DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}"
    COMPONENT ${NOWAVE_SDK_COMPONENT}
    FILES_MATCHING
        PATTERN "*.h"
        PATTERN "*.hpp"
)
install(FILES "${NoWave_BINARY_DIR}/core/include/nowave/version.h"
    DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/nowave"
    COMPONENT ${NOWAVE_SDK_COMPONENT}
)
if(TARGET nowave_c)
    install(FILES "${NoWave_SOURCE_DIR}/capi/include/nowave/nowave.h"
        DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/nowave"
        COMPONENT ${NOWAVE_SDK_COMPONENT}
    )
endif()
# glm (A-4): only the headers, under a NoWave-owned directory so they never shadow a glm of the
# consumer's own include path.
install(DIRECTORY "${glm_SOURCE_DIR}/glm"
    DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/nowave/third_party"
    COMPONENT ${NOWAVE_SDK_COMPONENT}
    FILES_MATCHING
        PATTERN "*.h"
        PATTERN "*.hpp"
        PATTERN "*.inl"
)

# --------------------------------------------------------------------- licences and examples
set(NOWAVE_INSTALL_LICENSEDIR "${CMAKE_INSTALL_DATAROOTDIR}/licenses/nowave")
install(FILES "${NoWave_SOURCE_DIR}/LICENSE"
    DESTINATION "${NOWAVE_INSTALL_LICENSEDIR}"
    RENAME NoWave-LICENSE.txt
    COMPONENT ${NOWAVE_SDK_COMPONENT}
)
# Every third-party licence text (ufbx included since P3-14) and the overview THIRD_PARTY.txt;
# packaging/check_packaging.cmake checks both against release.yml and NoWave.iss.
install(DIRECTORY "${NoWave_SOURCE_DIR}/packaging/licenses/"
    DESTINATION "${NOWAVE_INSTALL_LICENSEDIR}"
    COMPONENT ${NOWAVE_SDK_COMPONENT}
)
install(FILES "${NoWave_SOURCE_DIR}/packaging/THIRD_PARTY.txt"
    DESTINATION "${NOWAVE_INSTALL_LICENSEDIR}"
    COMPONENT ${NOWAVE_SDK_COMPONENT}
)
install(DIRECTORY "${NoWave_SOURCE_DIR}/examples/"
    DESTINATION "${CMAKE_INSTALL_DATAROOTDIR}/nowave/examples"
    COMPONENT ${NOWAVE_SDK_COMPONENT}
)

# ---------------------------------------------------------------------------- CMake package
install(EXPORT NoWaveTargets
    NAMESPACE NoWave::
    FILE NoWaveTargets.cmake
    DESTINATION "${NOWAVE_INSTALL_CMAKEDIR}"
    COMPONENT ${NOWAVE_SDK_COMPONENT}
)

# Imported targets of the package (NoWaveConfig.cmake maps RelWithDebInfo/MinSizeRel onto Release).
set(NOWAVE_PACKAGE_TARGETS "")
foreach(target IN LISTS NOWAVE_EXPORT_TARGETS)
    get_target_property(export_name ${target} EXPORT_NAME)
    list(APPEND NOWAVE_PACKAGE_TARGETS "NoWave::${export_name}")
endforeach()

configure_package_config_file("${NoWave_SOURCE_DIR}/cmake/NoWaveConfig.cmake.in"
    "${NoWave_BINARY_DIR}/NoWaveConfig.cmake"
    INSTALL_DESTINATION "${NOWAVE_INSTALL_CMAKEDIR}"
)
# Before 1.0 a minor version may break the interface (SameMinorVersion, plan step 3).
write_basic_package_version_file("${NoWave_BINARY_DIR}/NoWaveConfigVersion.cmake"
    VERSION "${PROJECT_VERSION}"
    COMPATIBILITY SameMinorVersion
)
install(FILES
        "${NoWave_BINARY_DIR}/NoWaveConfig.cmake"
        "${NoWave_BINARY_DIR}/NoWaveConfigVersion.cmake"
    DESTINATION "${NOWAVE_INSTALL_CMAKEDIR}"
    COMPONENT ${NOWAVE_SDK_COMPONENT}
)
