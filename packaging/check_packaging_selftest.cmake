# packaging/check_packaging_selftest.cmake -- self-test of packaging/check_packaging.cmake (P3-14).
# Run with: cmake -DNOWAVE_WORK_DIR=<empty scratch dir> -P packaging/check_packaging_selftest.cmake
# ctest packaging/consistency-selftest (label packaging) and the CI job "packaging" run it.
#
# Copies the files the check reads into <work dir>/<case>, breaks one thing per case and expects
# the check to fail with a message that names the broken file and the affected licence text, step
# or field. The unbroken copy must pass first, so a case can only fail for its own change. Every
# change must alter its file; a change that no longer applies stops the self-test.

cmake_minimum_required(VERSION 3.25)

if(NOT NOWAVE_WORK_DIR)
    message(FATAL_ERROR "check_packaging_selftest: -DNOWAVE_WORK_DIR=<scratch dir> is required")
endif()
get_filename_component(source_dir "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
set(checker "${CMAKE_CURRENT_LIST_DIR}/check_packaging.cmake")
file(REMOVE_RECURSE "${NOWAVE_WORK_DIR}")

set(copied_files
    CMakeLists.txt
    LICENSE
    cmake/NoWavePlugin.cmake
    cmake/NoWaveInstall.cmake
    .github/workflows/release.yml
    .github/workflows/ci.yml
    packaging/THIRD_PARTY.txt
    packaging/windows/NoWave.iss
    packaging/linux/control
    packaging/macos/INSTALL-macOS.txt
    packaging/macos/check_sdk.sh
    README.md
    examples/cpp/main.cpp
    examples/c/main.c)

function(make_copy case out)
    set(copy "${NOWAVE_WORK_DIR}/${case}")
    foreach(file IN LISTS copied_files)
        get_filename_component(directory "${copy}/${file}" DIRECTORY)
        file(COPY "${source_dir}/${file}" DESTINATION "${directory}")
    endforeach()
    file(COPY "${source_dir}/packaging/licenses" DESTINATION "${copy}/packaging")
    # P4-10: check_packaging also runs check_textures on the copy. The manifest and the materials
    # are copied; the 4 MB of JPG are hard links (a copy where links are not possible).
    file(COPY "${source_dir}/core/resources/materials" DESTINATION "${copy}/core/resources")
    file(COPY "${source_dir}/resources/textures/manifest.json" DESTINATION "${copy}/resources/textures")
    file(GLOB texture_files "${source_dir}/resources/textures/*.jpg")
    foreach(texture IN LISTS texture_files)
        get_filename_component(texture_name "${texture}" NAME)
        file(CREATE_LINK "${texture}" "${copy}/resources/textures/${texture_name}" COPY_ON_ERROR)
    endforeach()
    # P5-03: check_packaging also runs check_fonts on the copy: the manifest is copied, the 0.8 MB of
    # TTF are hard links (a copy where links are not possible).
    file(COPY "${source_dir}/resources/fonts/manifest.json" DESTINATION "${copy}/resources/fonts")
    file(GLOB font_files "${source_dir}/resources/fonts/*.ttf")
    foreach(font IN LISTS font_files)
        get_filename_component(font_name "${font}" NAME)
        file(CREATE_LINK "${font}" "${copy}/resources/fonts/${font_name}" COPY_ON_ERROR)
    endforeach()
    set(${out} "${copy}" PARENT_SCOPE)
endfunction()

# Replaces the first <old> after the first <anchor> in <copy>/<file> by <new>.
function(change_file copy file anchor old new)
    file(READ "${copy}/${file}" text)
    string(REPLACE "\r" "" text "${text}")
    string(FIND "${text}" "${anchor}" start)
    if(start EQUAL -1)
        message(FATAL_ERROR "self-test: anchor '${anchor}' not found in ${file}")
    endif()
    string(SUBSTRING "${text}" 0 ${start} head)
    string(SUBSTRING "${text}" ${start} -1 tail)
    string(FIND "${tail}" "${old}" position)
    if(position EQUAL -1)
        message(FATAL_ERROR "self-test: '${old}' not found after '${anchor}' in ${file}, the change no longer applies")
    endif()
    string(LENGTH "${old}" old_length)
    string(SUBSTRING "${tail}" 0 ${position} before)
    math(EXPR after_start "${position} + ${old_length}")
    string(SUBSTRING "${tail}" ${after_start} -1 after)
    file(WRITE "${copy}/${file}" "${head}${before}${new}${after}")
endfunction()

# Replaces the first line of <copy>/<file> that starts with <prefix> by <line>.
function(change_line copy file prefix line)
    file(READ "${copy}/${file}" text)
    string(REPLACE "\r" "" text "${text}")
    string(FIND "\n${text}" "\n${prefix}" start)
    if(start EQUAL -1)
        message(FATAL_ERROR "self-test: no line '${prefix}...' in ${file}, the change no longer applies")
    endif()
    string(SUBSTRING "${text}" 0 ${start} head)
    string(SUBSTRING "${text}" ${start} -1 tail)
    string(FIND "${tail}" "\n" end_of_line)
    set(after "")
    if(NOT end_of_line EQUAL -1)
        string(SUBSTRING "${tail}" ${end_of_line} -1 after)
    endif()
    file(WRITE "${copy}/${file}" "${head}${line}${after}")
endfunction()

function(run_check copy result output)
    execute_process(
        COMMAND "${CMAKE_COMMAND}" "-DNOWAVE_SOURCE_DIR=${copy}" -P "${checker}"
        RESULT_VARIABLE rc
        OUTPUT_VARIABLE out
        ERROR_VARIABLE err)
    set(${result} "${rc}" PARENT_SCOPE)
    set(${output} "${out}${err}" PARENT_SCOPE)
endfunction()

set(failures "")
set(case_count 0)

# The check must reject <copy> and name every string of ARGN.
function(expect_rejected case copy)
    run_check("${copy}" rc output)
    math(EXPR count "${case_count} + 1")
    set(case_count ${count} PARENT_SCOPE)
    if(rc EQUAL 0)
        set(failures ${failures} "${case}: the check passed" PARENT_SCOPE)
        message(STATUS "FAIL ${case}: the check passed a broken copy")
        return()
    endif()
    foreach(expected IN LISTS ARGN)
        string(FIND "${output}" "${expected}" position)
        if(position EQUAL -1)
            set(failures ${failures} "${case}: '${expected}' not reported" PARENT_SCOPE)
            message(STATUS "FAIL ${case}: rejected, but '${expected}' is not in the message:\n${output}")
            return()
        endif()
    endforeach()
    message(STATUS "ok   ${case}: rejected (exit ${rc})")
endfunction()

# 0. The unbroken copy passes (otherwise every case below would fail for the wrong reason).
make_copy(baseline copy)
run_check("${copy}" rc output)
if(NOT rc EQUAL 0)
    message(FATAL_ERROR "self-test: the unbroken copy does not pass:\n${output}")
endif()
message(STATUS "ok   baseline: the unbroken copy passes")

# 1. A licence text missing from the Windows zip (the counter-check of plan P3-14).
make_copy(windows-zip copy)
change_file("${copy}" .github/workflows/release.yml "- name: Package Windows artifacts"
    "            'volk-LICENSE.md'\n" "")
expect_rejected(windows-zip "${copy}" "Package Windows artifacts" "volk-LICENSE.md")

# 2. A licence text missing from the .deb.
make_copy(deb copy)
change_file("${copy}" .github/workflows/release.yml "- name: Build Linux installer"
    "            ufbx-LICENSE.txt\n" "")
expect_rejected(deb "${copy}" "Build Linux installer" "ufbx-LICENSE.txt")

# 3. A licence text missing from the macOS SDK.
make_copy(macos-sdk copy)
change_file("${copy}" .github/workflows/release.yml "- name: Package macOS SDK"
    "            MoltenVK-LICENSE.txt\n" "")
expect_rejected(macos-sdk "${copy}" "Package macOS SDK" "MoltenVK-LICENSE.txt")

# 4. A licence text missing from the installer script.
make_copy(iss copy)
change_file("${copy}" packaging/windows/NoWave.iss "[Files]"
    "Source: \"{#BundledLicenseDir}\\JUCE-LICENSE.md\"; DestDir: \"{app}\\THIRD_PARTY_LICENSES\"; Flags: ignoreversion\n" "")
expect_rejected(iss "${copy}" "NoWave.iss" "JUCE-LICENSE.md")

# 5. A new licence text that no package names.
make_copy(new-text copy)
file(WRITE "${copy}/packaging/licenses/extra-LICENSE.txt" "text\n")
expect_rejected(new-text "${copy}" "extra-LICENSE.txt" "Package Linux SDK" "NoWave.iss" "THIRD_PARTY.txt")

# 6. THIRD_PARTY.txt names a file that does not exist (and misses the real one).
make_copy(third-party-file copy)
change_file("${copy}" packaging/THIRD_PARTY.txt "Component: zlib"
    "File:      zlib-README.txt" "File:      zlib-LICENSE.txt")
expect_rejected(third-party-file "${copy}" "THIRD_PARTY.txt" "zlib-README.txt" "zlib-LICENSE.txt")

# 7. A THIRD_PARTY.txt entry without a version.
make_copy(third-party-version copy)
change_file("${copy}" packaging/THIRD_PARTY.txt "Component: HarfBuzz" "Version:   10.1.0\n" "")
expect_rejected(third-party-version "${copy}" "THIRD_PARTY.txt" "HarfBuzz" "Version")

# 8. A literal version in control that differs from CMakeLists.txt.
make_copy(control-version copy)
change_line("${copy}" packaging/linux/control "Version:" "Version: 9.9.9")
expect_rejected(control-version "${copy}" "packaging/linux/control" "9.9.9")

# 9. Another vendor in the installer.
make_copy(publisher copy)
change_file("${copy}" packaging/windows/NoWave.iss "#define AppPublisher" "\"No Cheats\"" "\"NoWave\"")
expect_rejected(publisher "${copy}" "NoWave.iss" "AppPublisher")

# 10. An action pinned by a tag instead of a commit SHA.
make_copy(unpinned copy)
change_file("${copy}" .github/workflows/ci.yml "uses: actions/checkout@"
    "3d3c42e5aac5ba805825da76410c181273ba90b1 # v7.0.1" "v7")
expect_rejected(unpinned "${copy}" "ci.yml" "actions/checkout@v7" "not pinned")

# 11. Write access for every job.
make_copy(permissions copy)
change_file("${copy}" .github/workflows/release.yml "\npermissions:" "contents: read" "contents: write")
expect_rejected(permissions "${copy}" "release.yml" "permissions")

# 12. NoWave's own licence left out of the Linux tarball.
make_copy(own-licence copy)
change_file("${copy}" .github/workflows/release.yml "- name: Package Linux artifacts"
    "nowave_license=\"$GITHUB_WORKSPACE/LICENSE\"" "nowave_license=\"$GITHUB_WORKSPACE/COPYING\"")
expect_rejected(own-licence "${copy}" "Package Linux artifacts" "LICENSE")

# 13. The macOS package step renamed (not found any more).
make_copy(macos-step copy)
change_file("${copy}" .github/workflows/release.yml "- name: Package macOS artifacts"
    "Package macOS artifacts" "Package macOS files")
expect_rejected(macos-step "${copy}" "Package macOS artifacts" "step not found")

# 14. The SDK no longer installs THIRD_PARTY.txt.
make_copy(sdk-third-party copy)
change_file("${copy}" cmake/NoWaveInstall.cmake "install(FILES"
    "\"\${NoWave_SOURCE_DIR}/packaging/THIRD_PARTY.txt\"" "\"\${NoWave_SOURCE_DIR}/packaging/OTHER.txt\"")
expect_rejected(sdk-third-party "${copy}" "NoWaveInstall.cmake" "THIRD_PARTY.txt")

# 15. The macOS SDK step no longer requires MoltenVK (P3-14b).
make_copy(macos-sdk-moltenvk copy)
change_file("${copy}" .github/workflows/release.yml "- name: Package macOS SDK"
    "            lib/libMoltenVK.dylib\n" "")
expect_rejected(macos-sdk-moltenvk "${copy}" "Package macOS SDK" "lib/libMoltenVK.dylib")

# 16. The SDK no longer installs MoltenVK.
make_copy(sdk-moltenvk-install copy)
change_file("${copy}" cmake/NoWaveInstall.cmake "MoltenVK (macOS, P3-14b)"
    "install(FILES \"\${NOWAVE_MOLTENVK_DYLIB}\"" "install(FILES \"\${NOWAVE_OTHER_DYLIB}\"")
expect_rejected(sdk-moltenvk-install "${copy}" "NoWaveInstall.cmake" "libMoltenVK.dylib")

# 17. The macOS SDK step skips its Mach-O check.
make_copy(macos-sdk-check copy)
change_file("${copy}" .github/workflows/release.yml "- name: Package macOS SDK"
    "bash packaging/macos/check_sdk.sh \"$sdk\"" "true")
expect_rejected(macos-sdk-check "${copy}" "Package macOS SDK" "check_sdk.sh")

# 18. The check script no longer checks the install name of MoltenVK.
make_copy(sdk-check-install-name copy)
change_file("${copy}" packaging/macos/check_sdk.sh "check_install_name \"$moltenvk\""
    "\"@rpath/libMoltenVK.dylib\"" "\"@rpath/libOther.dylib\"")
expect_rejected(sdk-check-install-name "${copy}" "check_sdk.sh" "@rpath/libMoltenVK.dylib")

# 19. THIRD_PARTY.txt no longer names the SDK for MoltenVK.
make_copy(third-party-moltenvk copy)
change_file("${copy}" packaging/THIRD_PARTY.txt "Component: MoltenVK"
    " and in lib/ of the macOS SDK" "")
expect_rejected(third-party-moltenvk "${copy}" "THIRD_PARTY.txt" "MoltenVK")

# 20. The old placeholder address as Maintainer (F14a).
make_copy(maintainer-placeholder copy)
change_line("${copy}" packaging/linux/control "Maintainer:" "Maintainer: No Cheats <noreply@example.invalid>")
expect_rejected(maintainer-placeholder "${copy}" "packaging/linux/control" "example.invalid")

# 21. No e-mail address as Maintainer.
make_copy(maintainer-address copy)
change_line("${copy}" packaging/linux/control "Maintainer:" "Maintainer: No Cheats <no-cheats>")
expect_rejected(maintainer-address "${copy}" "packaging/linux/control" "not an e-mail address")

# 22. A sub-component of libMoltenVK.dylib has no licence text any more (P3-16, M2: cereal is BSD-3).
make_copy(moltenvk-subcomponent-text copy)
file(REMOVE "${copy}/packaging/licenses/MoltenVK-cereal-LICENSE.txt")
expect_rejected(moltenvk-subcomponent-text "${copy}" "MoltenVK sub-component cereal is missing" "MoltenVK-cereal-LICENSE.txt")

# 23. A sub-component of libMoltenVK.dylib has no THIRD_PARTY entry any more.
make_copy(moltenvk-subcomponent-entry copy)
change_file("${copy}" packaging/THIRD_PARTY.txt "Component: SPIRV-Cross"
    "MoltenVK-SPIRV-Cross-LICENSE.txt" "MoltenVK-LICENSE.txt")
expect_rejected(moltenvk-subcomponent-entry "${copy}" "MoltenVK sub-component SPIRV-Cross has no entry" "MoltenVK-SPIRV-Cross-LICENSE.txt")

# 24. The CC0 text is missing from the licence folder (P4-10): named, and named as missing.
make_copy(cc0-missing copy)
file(REMOVE "${copy}/packaging/licenses/CC0-1.0.txt")
expect_rejected(cc0-missing "${copy}" "CC0-1.0.txt is missing" "CC0-1.0.txt")

# 25. The CC0 text is a stub, not the legal code.
make_copy(cc0-stub copy)
file(WRITE "${copy}/packaging/licenses/CC0-1.0.txt" "CC0
")
expect_rejected(cc0-stub "${copy}" "CC0-1.0.txt" "not the legal code")

# 26. The CC0 text is missing from the Windows zip (the texture licence must be in every package).
make_copy(cc0-windows-zip copy)
change_file("${copy}" .github/workflows/release.yml "- name: Package Windows artifacts"
    "            'CC0-1.0.txt'
" "")
expect_rejected(cc0-windows-zip "${copy}" "Package Windows artifacts" "CC0-1.0.txt")

# 27. A hash of the manifest is wrong (the texture file does not match its manifest entry).
make_copy(manifest-hash copy)
file(READ "${copy}/resources/textures/manifest.json" manifest)
string(REPLACE "\"sha256\": \"" "\"sha256\": \"0" manifest "${manifest}")
file(WRITE "${copy}/resources/textures/manifest.json" "${manifest}")
expect_rejected(manifest-hash "${copy}" "check_textures.cmake failed" "differs from the manifest")

# 28. THIRD_PARTY.txt no longer names the standalone for the textures.
make_copy(third-party-textures copy)
change_file("${copy}" packaging/THIRD_PARTY.txt "Component: Textures"
    "Used in:   VST3 plugin, Audio Unit plugin, standalone application" "Used in:   VST3 plugin, Audio Unit plugin")
expect_rejected(third-party-textures "${copy}" "THIRD_PARTY.txt" "CC0-1.0.txt")

# 29. The C++ code block of the README no longer equals examples/cpp/main.cpp.
make_copy(readme-cpp copy)
change_file("${copy}" README.md "```cpp" "nowave::Engine engine(config);" "nowave::Engine engine(config, 1);")
expect_rejected(readme-cpp "${copy}" "README.md" "examples/cpp/main.cpp")

# 30. The C code block of the README no longer equals examples/c/main.c.
make_copy(readme-c copy)
change_file("${copy}" README.md "```c
" "nw_engine_create(&config, &engine)" "nw_engine_create(&engine, &config)")
expect_rejected(readme-c "${copy}" "README.md" "examples/c/main.c")

# 31. An OFL text is missing from the licence folder (P5-03): named, and named as missing.
make_copy(ofl-missing copy)
file(REMOVE "${copy}/packaging/licenses/SpaceGrotesk-OFL.txt")
expect_rejected(ofl-missing "${copy}" "SpaceGrotesk-OFL.txt is missing" "SpaceGrotesk-OFL.txt")

# 32. An OFL text is a stub, not the licence.
make_copy(ofl-stub copy)
file(WRITE "${copy}/packaging/licenses/JetBrainsMono-OFL.txt" "OFL
")
expect_rejected(ofl-stub "${copy}" "JetBrainsMono-OFL.txt" "not the SIL Open Font License")

# 33. An OFL text is missing from the Windows zip (the font licence must be in every package).
make_copy(ofl-windows-zip copy)
change_file("${copy}" .github/workflows/release.yml "- name: Package Windows artifacts"
    "            'SpaceGrotesk-OFL.txt'
" "")
expect_rejected(ofl-windows-zip "${copy}" "Package Windows artifacts" "SpaceGrotesk-OFL.txt")

# 34. An OFL text is missing from the installer script.
make_copy(ofl-iss copy)
change_file("${copy}" packaging/windows/NoWave.iss "[Files]" "JetBrainsMono-OFL.txt" "JetBrainsMono-OFL.bak")
expect_rejected(ofl-iss "${copy}" "NoWave.iss" "JetBrainsMono-OFL.txt")

# 35. A hash of the font manifest is wrong (the font file does not match its manifest entry).
make_copy(font-manifest-hash copy)
file(READ "${copy}/resources/fonts/manifest.json" manifest)
string(REPLACE "\"sha256\": \"" "\"sha256\": \"0" manifest "${manifest}")
file(WRITE "${copy}/resources/fonts/manifest.json" "${manifest}")
expect_rejected(font-manifest-hash "${copy}" "check_fonts.cmake failed" "differs from the manifest")

# 36. A font file outside the manifest (and over the 1 MiB budget together with the others).
make_copy(font-unlisted copy)
file(WRITE "${copy}/resources/fonts/Extra.ttf" "x")
expect_rejected(font-unlisted "${copy}" "check_fonts.cmake failed" "Extra.ttf is not covered by the manifest")

# 37. THIRD_PARTY.txt no longer names the standalone for a font.
make_copy(third-party-fonts copy)
change_file("${copy}" packaging/THIRD_PARTY.txt "Component: Space Grotesk"
    "Used in:   VST3 plugin, Audio Unit plugin, standalone application" "Used in:   VST3 plugin, Audio Unit plugin")
expect_rejected(third-party-fonts "${copy}" "THIRD_PARTY.txt" "SpaceGrotesk-OFL.txt")

list(LENGTH failures failure_count)
if(failure_count GREATER 0)
    list(JOIN failures "\n  - " text)
    message(FATAL_ERROR "packaging self-test: ${failure_count} of ${case_count} cases failed\n  - ${text}")
endif()
message(STATUS "packaging self-test: OK (baseline passes, ${case_count} broken copies rejected)")
