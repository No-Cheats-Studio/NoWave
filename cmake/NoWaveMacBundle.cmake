# cmake/NoWaveMacBundle.cmake
# macOS only: ships MoltenVK with NoWave (phase-3 decision P3-Q5 a). Pulled in with include() from
# the top-level CMakeLists.txt under APPLE, after the plugin and the CLI, so their targets exist.
#   - NOWAVE_BUNDLE_MOLTENVK (default OFF; ON in the presets macos-package and ci-macos).
#   - Downloads the pinned Khronos release archive (version + SHA256 of the archive and of the
#     dylib); nothing unpinned is fetched (phase-3 plan, invariant 10).
#   - Copies the universal libMoltenVK.dylib into Contents/Frameworks of NoWave_AU, NoWave_VST3 and
#     NoWave_Standalone and next to nowave-cli (NoWaveCli), and signs ad hoc again: the copy runs
#     after JUCE's _juce_adhoc_sign and would otherwise leave the bundle signature invalid.
#   - Sets NOWAVE_MOLTENVK_DYLIB; cmake/NoWaveInstall.cmake installs it into lib/ of the SDK.
#   - core/src/sim/VulkanContext.cpp loads it first (../Frameworks/libMoltenVK.dylib, then
#     ./libMoltenVK.dylib relative to its own image), then the system loader, Homebrew, the CPU.
# The dylib of MoltenVK 1.4.2 needs macOS 12 (LC_BUILD_VERSION minos 12.0 in both slices). On
# macOS 11 dlopen() refuses it and NoWave falls back to the next candidates, in the end the CPU.

option(NOWAVE_BUNDLE_MOLTENVK "Ship libMoltenVK.dylib in the macOS bundles and next to the CLI" OFF)

if(NOT APPLE OR NOT NOWAVE_BUNDLE_MOLTENVK)
    return()
endif()

set(_nowave_moltenvk_targets "")
foreach(_nowave_target IN ITEMS NoWave_AU NoWave_VST3 NoWave_Standalone NoWaveCli)
    if(TARGET ${_nowave_target})
        list(APPEND _nowave_moltenvk_targets ${_nowave_target})
    endif()
endforeach()
# The SDK (cmake/NoWaveInstall.cmake, P3-14b) installs the dylib too, also from a core-only tree.
if(NOT _nowave_moltenvk_targets AND NOT NOWAVE_INSTALL)
    message(STATUS "NOWAVE_BUNDLE_MOLTENVK: no plugin, CLI or SDK install, nothing to bundle")
    return()
endif()

find_program(NOWAVE_CODESIGN_EXECUTABLE codesign REQUIRED)

# MoltenVK 1.4.2 (Apache-2.0), asset MoltenVK-macos.tar of the GitHub release. The archive hash
# equals the digest GitHub publishes for the asset; the dylib hash pins the extracted file.
set(NOWAVE_MOLTENVK_VERSION "1.4.2")
set(_nowave_moltenvk_url
    "https://github.com/KhronosGroup/MoltenVK/releases/download/v${NOWAVE_MOLTENVK_VERSION}/MoltenVK-macos.tar")
set(_nowave_moltenvk_archive_sha256 "f95765a6229cb7b915990a2890ce12ebe36a730b021545d3d52ae69ce4c4024e")
set(_nowave_moltenvk_dylib_sha256 "aef00b13bcc808adf15b85bef9ae67393d92be7ed5dfe41cad16fa809e4a4c5f")
set(_nowave_moltenvk_member "MoltenVK/MoltenVK/dynamic/dylib/macOS/libMoltenVK.dylib")

set(_nowave_moltenvk_dir "${CMAKE_BINARY_DIR}/_deps/moltenvk-${NOWAVE_MOLTENVK_VERSION}")
set(NOWAVE_MOLTENVK_DYLIB "${_nowave_moltenvk_dir}/${_nowave_moltenvk_member}")

if(EXISTS "${NOWAVE_MOLTENVK_DYLIB}")
    file(SHA256 "${NOWAVE_MOLTENVK_DYLIB}" _nowave_moltenvk_hash)
else()
    set(_nowave_moltenvk_hash "")
endif()
if(NOT _nowave_moltenvk_hash STREQUAL _nowave_moltenvk_dylib_sha256)
    set(_nowave_moltenvk_archive "${_nowave_moltenvk_dir}/MoltenVK-macos.tar")
    message(STATUS "Downloading MoltenVK ${NOWAVE_MOLTENVK_VERSION} (${_nowave_moltenvk_url})")
    # A hash mismatch is reported by file(DOWNLOAD) and in the status; nothing unverified is kept.
    file(DOWNLOAD "${_nowave_moltenvk_url}" "${_nowave_moltenvk_archive}"
        EXPECTED_HASH SHA256=${_nowave_moltenvk_archive_sha256}
        TLS_VERIFY ON
        STATUS _nowave_moltenvk_status)
    list(GET _nowave_moltenvk_status 0 _nowave_moltenvk_code)
    if(NOT _nowave_moltenvk_code EQUAL 0)
        file(REMOVE "${_nowave_moltenvk_archive}")
        message(FATAL_ERROR "MoltenVK download failed: ${_nowave_moltenvk_status}")
    endif()
    file(REMOVE_RECURSE "${_nowave_moltenvk_dir}/MoltenVK")
    file(ARCHIVE_EXTRACT INPUT "${_nowave_moltenvk_archive}" DESTINATION "${_nowave_moltenvk_dir}"
        PATTERNS "${_nowave_moltenvk_member}")
    file(REMOVE "${_nowave_moltenvk_archive}")
    if(NOT EXISTS "${NOWAVE_MOLTENVK_DYLIB}")
        message(FATAL_ERROR "MoltenVK ${NOWAVE_MOLTENVK_VERSION}: ${_nowave_moltenvk_member} "
                            "is missing from the archive")
    endif()
    file(SHA256 "${NOWAVE_MOLTENVK_DYLIB}" _nowave_moltenvk_hash)
    if(NOT _nowave_moltenvk_hash STREQUAL _nowave_moltenvk_dylib_sha256)
        file(REMOVE_RECURSE "${_nowave_moltenvk_dir}/MoltenVK")
        message(FATAL_ERROR "MoltenVK ${NOWAVE_MOLTENVK_VERSION}: unexpected libMoltenVK.dylib "
                            "(SHA256 ${_nowave_moltenvk_hash}, expected ${_nowave_moltenvk_dylib_sha256})")
    endif()
endif()

# Bundles get the dylib in Contents/Frameworks; the nested code is signed first, then the bundle
# (codesign rejects a bundle whose nested code is unsigned). Plain executables get it next to them.
foreach(_nowave_target IN LISTS _nowave_moltenvk_targets)
    get_target_property(_nowave_is_bundle ${_nowave_target} BUNDLE)
    get_target_property(_nowave_is_app ${_nowave_target} MACOSX_BUNDLE)
    if(_nowave_is_bundle OR _nowave_is_app)
        set(_nowave_bundle "$<TARGET_BUNDLE_DIR:${_nowave_target}>")
        set(_nowave_frameworks "${_nowave_bundle}/Contents/Frameworks")
        add_custom_command(TARGET ${_nowave_target} POST_BUILD
            COMMAND "${CMAKE_COMMAND}" -E make_directory "${_nowave_frameworks}"
            COMMAND "${CMAKE_COMMAND}" -E copy "${NOWAVE_MOLTENVK_DYLIB}"
                    "${_nowave_frameworks}/libMoltenVK.dylib"
            COMMAND "${NOWAVE_CODESIGN_EXECUTABLE}" --force --sign - --timestamp=none
                    "${_nowave_frameworks}/libMoltenVK.dylib"
            COMMAND "${NOWAVE_CODESIGN_EXECUTABLE}" --force --sign - --timestamp=none "${_nowave_bundle}"
            COMMENT "Bundling MoltenVK ${NOWAVE_MOLTENVK_VERSION} into ${_nowave_target}, ad-hoc signature"
            VERBATIM)
    else()
        set(_nowave_dir "$<TARGET_FILE_DIR:${_nowave_target}>")
        add_custom_command(TARGET ${_nowave_target} POST_BUILD
            COMMAND "${CMAKE_COMMAND}" -E copy "${NOWAVE_MOLTENVK_DYLIB}" "${_nowave_dir}/libMoltenVK.dylib"
            COMMAND "${NOWAVE_CODESIGN_EXECUTABLE}" --force --sign - --timestamp=none
                    "${_nowave_dir}/libMoltenVK.dylib"
            COMMENT "Copying MoltenVK ${NOWAVE_MOLTENVK_VERSION} next to ${_nowave_target}, ad-hoc signature"
            VERBATIM)
    endif()
endforeach()
