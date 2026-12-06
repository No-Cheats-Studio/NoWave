# packaging/check_packaging.cmake -- run with: cmake -P packaging/check_packaging.cmake
# Packaging consistency (phase-3 plan 8.8, P3-14). Runs as ctest packaging/consistency (label
# packaging, every build tree) and in the CI job "packaging". Checks:
#   1. Licence texts: the list "licenses" of every packaging step of .github/workflows/release.yml
#      (binary packages and SDK packages of Windows, Linux and macOS) and the [Files] section of
#      packaging/windows/NoWave.iss name exactly the files of packaging/licenses/: a missing text is
#      reported with its name, so is a name without a file.
#   2. Every binary package also carries NoWave's own licence (LICENSE) and THIRD_PARTY.txt, the
#      macOS zip INSTALL-macOS.txt; the SDK gets them through cmake/NoWaveInstall.cmake.
#   3. packaging/THIRD_PARTY.txt: every entry has Component, Version, License, File and Used in,
#      and the files of the entries are exactly the files of packaging/licenses/.
#   4. Version and vendor: a literal version in packaging/linux/control equals
#      project(NoWave VERSION ...); the vendor (COMPANY_NAME in cmake/NoWavePlugin.cmake, P3-Q3)
#      equals AppPublisher in NoWave.iss and the Maintainer name in control; the Maintainer address
#      is a real e-mail address, no reserved placeholder domain (F14a, e.g. example.invalid).
#   5. Workflows: every action in release.yml and ci.yml is pinned by a full commit SHA; release.yml
#      reads with contents: read at the top and grants contents: write exactly once
#      (publish-release).
#   6. macOS SDK (P3-14b): NoWaveInstall.cmake installs the pinned libMoltenVK.dylib, the step
#      "Package macOS SDK" requires lib/libMoltenVK.dylib and runs packaging/macos/check_sdk.sh
#      (ci.yml too), the script keeps its Mach-O checks, THIRD_PARTY.txt names the SDK for MoltenVK.
#   7. MoltenVK sub-components (P3-16): cereal, SPIRV-Cross, SPIRV-Tools and SPIRV-Headers, compiled
#      into libMoltenVK.dylib, each have a text MoltenVK-<name>-LICENSE.txt and a THIRD_PARTY entry.
#   8. Textures (P4-10): CC0-1.0.txt is the real legal code, THIRD_PARTY.txt has the texture entry
#      (File: CC0-1.0.txt, used in the standalone), and check_textures.cmake passes on the tree.
#   9. README (P4-10): the C++ and C code blocks of 'Use the library' equal examples/cpp/main.cpp and
#      examples/c/main.c word for word.
#  10. Fonts (P5-03): the OFL texts of Space Grotesk and JetBrains Mono are the real licence (version 1.1),
#      THIRD_PARTY.txt has an entry for each (File: <name>-OFL.txt, used in the standalone), and
#      check_fonts.cmake passes on the tree.
# -DNOWAVE_SOURCE_DIR=<dir> checks another tree (default: the tree of this script); the self-test
# packaging/check_packaging_selftest.cmake runs it on broken copies.
# Exit 0 = consistent; otherwise message(FATAL_ERROR) lists every finding with its file (exit 1).

cmake_minimum_required(VERSION 3.25)

if(NOT DEFINED NOWAVE_SOURCE_DIR)
    get_filename_component(NOWAVE_SOURCE_DIR "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
endif()
set(root "${NOWAVE_SOURCE_DIR}")

set(findings "")
# Findings are kept in a list; their text must not contain ';'.
function(finding text)
    string(REPLACE ";" "," text "${text}")
    set(findings ${findings} "${text}" PARENT_SCOPE)
endfunction()

# Reads a text file without carriage returns (the Windows checkout converts line ends).
function(read_text path out)
    if(NOT EXISTS "${path}")
        set(${out} "" PARENT_SCOPE)
        set(${out}_MISSING TRUE PARENT_SCOPE)
        return()
    endif()
    file(READ "${path}" text)
    string(REPLACE "\r" "" text "${text}")
    set(${out} "${text}" PARENT_SCOPE)
    set(${out}_MISSING FALSE PARENT_SCOPE)
endfunction()

# The step "- name: <step>" of a workflow text, up to the next step or job (empty if missing).
function(workflow_step text step out)
    set(${out} "" PARENT_SCOPE)
    string(FIND "${text}" "\n      - name: ${step}\n" start)
    if(start EQUAL -1)
        return()
    endif()
    math(EXPR start "${start} + 1")
    string(SUBSTRING "${text}" ${start} -1 rest)
    string(LENGTH "${rest}" end)
    string(FIND "${rest}" "\n      - name: " next_step)
    if(NOT next_step EQUAL -1 AND next_step LESS end)
        set(end ${next_step})
    endif()
    string(REGEX MATCH "\n  [A-Za-z0-9_-]+:\n" next_job_line "${rest}")
    if(next_job_line)
        string(FIND "${rest}" "${next_job_line}" next_job)
        if(next_job LESS end)
            set(end ${next_job})
        endif()
    endif()
    string(SUBSTRING "${rest}" 0 ${end} block)
    set(${out} "${block}" PARENT_SCOPE)
endfunction()

# Reports the difference between the expected licence files and the names found at <where>.
function(compare_names where expected found)
    foreach(name IN LISTS expected)
        if(NOT name IN_LIST found)
            finding("${where}: licence text ${name} (packaging/licenses) is not listed")
        endif()
    endforeach()
    set(seen "")
    foreach(name IN LISTS found)
        if(NOT name IN_LIST expected)
            finding("${where}: ${name} is listed but packaging/licenses has no such file")
        endif()
        if(name IN_LIST seen)
            finding("${where}: ${name} is listed twice")
        endif()
        list(APPEND seen "${name}")
    endforeach()
    set(findings ${findings} PARENT_SCOPE)
endfunction()

# ------------------------------------------------------------------------------ licence texts
file(GLOB license_paths LIST_DIRECTORIES false "${root}/packaging/licenses/*")
set(licenses "")
foreach(path IN LISTS license_paths)
    get_filename_component(name "${path}" NAME)
    list(APPEND licenses "${name}")
endforeach()
list(SORT licenses)
list(LENGTH licenses license_count)
if(license_count EQUAL 0)
    finding("packaging/licenses: no licence text found")
endif()

# ------------------------------------------------------------------------- release.yml steps
read_text("${root}/.github/workflows/release.yml" release)
set(binary_steps
    "Package Windows artifacts"
    "Package Linux artifacts"
    "Build Linux installer"
    "Package macOS artifacts")
set(sdk_steps
    "Package Windows SDK"
    "Package Linux SDK"
    "Package macOS SDK")
if(release_MISSING)
    finding(".github/workflows/release.yml: file not found")
else()
    foreach(step IN LISTS binary_steps sdk_steps)
        set(where "release.yml, step '${step}'")
        workflow_step("${release}" "${step}" block)
        if(block STREQUAL "")
            finding("${where}: step not found")
            continue()
        endif()
        # pwsh: $licenses = @( 'a' 'b' ); bash: licenses=( a b )
        set(list_text "")
        if(block MATCHES "\\$licenses = @\\(([^)]*)\\)")
            set(list_text "${CMAKE_MATCH_1}")
        elseif(block MATCHES "\n *licenses=\\(([^)]*)\\)")
            set(list_text "${CMAKE_MATCH_1}")
        else()
            finding("${where}: no list 'licenses' of licence texts")
            continue()
        endif()
        string(REGEX MATCHALL "[A-Za-z0-9_.+-]+" names "${list_text}")
        compare_names("${where}" "${licenses}" "${names}")

        string(FIND "${block}" "THIRD_PARTY.txt" position)
        if(position EQUAL -1)
            finding("${where}: THIRD_PARTY.txt is not packaged")
        endif()
        if(step IN_LIST sdk_steps)
            string(FIND "${block}" "NoWave-LICENSE.txt" position)
            if(position EQUAL -1)
                finding("${where}: NoWave-LICENSE.txt (NoWave's licence) is not checked")
            endif()
        elseif(NOT block MATCHES "[/\\\\\"]LICENSE\"")
            finding("${where}: NoWave's licence (LICENSE) is not packaged")
        endif()
    endforeach()

    workflow_step("${release}" "Package macOS artifacts" block)
    string(FIND "${block}" "packaging/macos/INSTALL-macOS.txt" position)
    if(NOT block STREQUAL "" AND position EQUAL -1)
        finding("release.yml, step 'Package macOS artifacts': packaging/macos/INSTALL-macOS.txt is not packaged")
    endif()
    if(NOT EXISTS "${root}/packaging/macos/INSTALL-macOS.txt")
        finding("packaging/macos/INSTALL-macOS.txt: file not found")
    endif()

    if(NOT release MATCHES "\npermissions:\n  contents: read\n")
        finding("release.yml: the top-level permissions must be 'contents: read'")
    endif()
    string(REGEX MATCHALL "contents: write" writes "${release}")
    list(LENGTH writes write_count)
    # The job publish-release, up to the next job.
    set(publish_job "")
    string(FIND "${release}" "\n  publish-release:\n" start)
    if(NOT start EQUAL -1)
        math(EXPR start "${start} + 1")
        string(SUBSTRING "${release}" ${start} -1 publish_job)
        string(REGEX MATCH "\n  [A-Za-z0-9_-]+:\n" next_job_line "${publish_job}")
        if(next_job_line)
            string(FIND "${publish_job}" "${next_job_line}" end)
            string(SUBSTRING "${publish_job}" 0 ${end} publish_job)
        endif()
    endif()
    string(FIND "${publish_job}" "\n    permissions:\n      contents: write\n" position)
    if(NOT write_count EQUAL 1 OR position EQUAL -1)
        finding("release.yml: 'contents: write' must appear exactly once, as the permissions of the job publish-release (found ${write_count})")
    endif()
endif()

# ------------------------------------------------------------------------------- NoWave.iss
read_text("${root}/packaging/windows/NoWave.iss" iss)
if(iss_MISSING)
    finding("packaging/windows/NoWave.iss: file not found")
else()
    string(REGEX MATCHALL "BundledLicenseDir}\\\\[^\"]+" matches "${iss}")
    set(names "")
    foreach(match IN LISTS matches)
        string(REGEX REPLACE "^BundledLicenseDir}\\\\" "" name "${match}")
        list(APPEND names "${name}")
    endforeach()
    compare_names("packaging/windows/NoWave.iss" "${licenses}" "${names}")
    foreach(needle IN ITEMS "SourceRoot}\\LICENSE\"" "PackagingDir}\\THIRD_PARTY.txt\"" "nowave-cli.exe\"")
        string(FIND "${iss}" "${needle}" position)
        if(position EQUAL -1)
            finding("packaging/windows/NoWave.iss: ${needle} is not installed")
        endif()
    endforeach()
endif()

# ---------------------------------------------------------------------------- THIRD_PARTY.txt
read_text("${root}/packaging/THIRD_PARTY.txt" third_party)
if(third_party_MISSING)
    finding("packaging/THIRD_PARTY.txt: file not found")
else()
    string(REPLACE ";" "," third_party "${third_party}")
    string(REGEX MATCHALL "Component:[^\n]*(\n[A-Za-z][A-Za-z ]*:[^\n]*)*" entries "${third_party}")
    set(files "")
    foreach(entry IN LISTS entries)
        string(REGEX MATCH "^Component: *([^\n]*)" unused "${entry}")
        set(component "${CMAKE_MATCH_1}")
        if(component STREQUAL "")
            finding("packaging/THIRD_PARTY.txt: an entry has an empty 'Component'")
        endif()
        foreach(field IN ITEMS Version License File "Used in")
            if(NOT entry MATCHES "\n${field}: *[^ \n][^\n]*")
                finding("packaging/THIRD_PARTY.txt, entry '${component}': field '${field}' is missing or empty")
            endif()
        endforeach()
        if(entry MATCHES "\nFile: *([^\n]*[^ \n])")
            list(APPEND files "${CMAKE_MATCH_1}")
        endif()
    endforeach()
    list(LENGTH entries entry_count)
    if(entry_count EQUAL 0)
        finding("packaging/THIRD_PARTY.txt: no entry 'Component: ...' found")
    endif()
    compare_names("packaging/THIRD_PARTY.txt" "${licenses}" "${files}")
endif()

# ---------------------------------------------------------------------- SDK (install rules)
read_text("${root}/cmake/NoWaveInstall.cmake" install_rules)
if(install_rules_MISSING)
    finding("cmake/NoWaveInstall.cmake: file not found")
else()
    foreach(needle IN ITEMS "/packaging/licenses/\"" "/packaging/THIRD_PARTY.txt\"" "/LICENSE\"")
        string(FIND "${install_rules}" "${needle}" position)
        if(position EQUAL -1)
            finding("cmake/NoWaveInstall.cmake: the SDK does not install ${needle}")
        endif()
    endforeach()
endif()

# ----------------------------------------------------------- macOS SDK: MoltenVK (P3-14b, F14b)
if(NOT install_rules_MISSING)
    string(FIND "${install_rules}" "install(FILES \"\${NOWAVE_MOLTENVK_DYLIB}\"" position)
    if(position EQUAL -1)
        finding("cmake/NoWaveInstall.cmake: the macOS SDK does not install libMoltenVK.dylib (install(FILES \"\${NOWAVE_MOLTENVK_DYLIB}\" ...))")
    endif()
endif()
if(NOT release_MISSING)
    workflow_step("${release}" "Package macOS SDK" block)
    if(NOT block STREQUAL "")
        set(required_names "")
        if(block MATCHES "\n *required=\\(([^)]*)\\)")
            string(REGEX MATCHALL "[A-Za-z0-9_./+-]+" required_names "${CMAKE_MATCH_1}")
        endif()
        if(NOT "lib/libMoltenVK.dylib" IN_LIST required_names)
            finding("release.yml, step 'Package macOS SDK': lib/libMoltenVK.dylib is not in the list 'required'")
        endif()
        string(FIND "${block}" "packaging/macos/check_sdk.sh" position)
        if(position EQUAL -1)
            finding("release.yml, step 'Package macOS SDK': packaging/macos/check_sdk.sh is not run")
        endif()
    endif()
endif()
read_text("${root}/.github/workflows/ci.yml" ci_workflow)
string(FIND "${ci_workflow}" "packaging/macos/check_sdk.sh" position)
if(NOT ci_workflow_MISSING AND position EQUAL -1)
    finding("ci.yml: packaging/macos/check_sdk.sh is not run (job macos)")
endif()
# The Mach-O checks of the script: architectures, install name, dependencies, LC_RPATH, signature.
read_text("${root}/packaging/macos/check_sdk.sh" sdk_check)
if(sdk_check_MISSING)
    finding("packaging/macos/check_sdk.sh: file not found")
else()
    foreach(needle IN ITEMS "/libMoltenVK.dylib\"" "lipo -archs" "\"@rpath/libMoltenVK.dylib\""
                            "otool -L" "LC_RPATH" "codesign --verify")
        string(FIND "${sdk_check}" "${needle}" position)
        if(position EQUAL -1)
            finding("packaging/macos/check_sdk.sh: the check '${needle}' is missing")
        endif()
    endforeach()
endif()
if(NOT third_party_MISSING)
    string(REGEX MATCH "\nFile: *MoltenVK-LICENSE.txt\nUsed in:[^\n]*" moltenvk_entry "\n${third_party}")
    if(NOT moltenvk_entry MATCHES "SDK")
        finding("packaging/THIRD_PARTY.txt, entry MoltenVK: 'Used in' does not name the macOS SDK")
    endif()
endif()
# Components compiled into libMoltenVK.dylib 1.4.2 (P3-16, M2): their notices ship with every package
# (cereal is BSD-3: the copyright text must go along with a binary). One text and one entry each.
foreach(component IN ITEMS cereal SPIRV-Cross SPIRV-Tools SPIRV-Headers)
    set(text_name "MoltenVK-${component}-LICENSE.txt")
    set(text_path "${root}/packaging/licenses/${text_name}")
    if(NOT EXISTS "${text_path}")
        finding("packaging/licenses: MoltenVK sub-component ${component} is missing (${text_name}), libMoltenVK.dylib contains it")
    else()
        file(SIZE "${text_path}" text_size)
        if(text_size LESS 500)
            finding("packaging/licenses/${text_name}: the text of MoltenVK sub-component ${component} is empty or a stub")
        endif()
    endif()
    if(NOT third_party_MISSING AND NOT "
${third_party}" MATCHES "
File: *${text_name}
Used in:[^
]*macOS")
        finding("packaging/THIRD_PARTY.txt: MoltenVK sub-component ${component} has no entry with File: ${text_name} and 'Used in' macOS")
    endif()
endforeach()

# ------------------------------------------------------------- textures: CC0 (phase-4 plan P4-10)
# The 20 colour maps in resources/textures are embedded in the plugin formats and the standalone
# application (CC0 1.0, ambientCG). The licence text goes into every package through the list
# check above (it is a file of packaging/licenses); here: it is the real text, THIRD_PARTY.txt names
# it for the textures, and check_textures.cmake (manifest, hashes, licence field, sizes) is green.
set(cc0_text_path "${root}/packaging/licenses/CC0-1.0.txt")
if(NOT EXISTS "${cc0_text_path}")
    finding("packaging/licenses: CC0-1.0.txt is missing, the textures in resources/textures are CC0 1.0 (P4-10)")
else()
    read_text("${cc0_text_path}" cc0_text)
    string(LENGTH "${cc0_text}" cc0_length)
    if(cc0_length LESS 6000 OR NOT cc0_text MATCHES "CC0 1\\.0 Universal" OR NOT cc0_text MATCHES "Statement of Purpose")
        finding("packaging/licenses/CC0-1.0.txt: not the legal code of CC0 1.0 Universal (stub or wrong text)")
    endif()
endif()
if(NOT third_party_MISSING)
    if(NOT "
${third_party}" MATCHES "
File: *CC0-1\\.0\\.txt
Used in:[^
]*standalone")
        finding("packaging/THIRD_PARTY.txt: the textures have no entry with File: CC0-1.0.txt and 'Used in' naming the standalone application (P4-10)")
    endif()
endif()
if(EXISTS "${CMAKE_CURRENT_LIST_DIR}/check_textures.cmake")
    execute_process(
        COMMAND "${CMAKE_COMMAND}" "-DNOWAVE_SOURCE_DIR=${root}" -P "${CMAKE_CURRENT_LIST_DIR}/check_textures.cmake"
        RESULT_VARIABLE textures_rc
        OUTPUT_VARIABLE textures_out
        ERROR_VARIABLE textures_err)
    if(NOT textures_rc EQUAL 0)
        finding("resources/textures: check_textures.cmake failed (manifest, licence, hashes or sizes): ${textures_out}${textures_err}")
    endif()
else()
    finding("packaging/check_textures.cmake: file not found")
endif()

# -------------------------------------------------------------------- fonts: OFL (phase-5 plan P5-03)
# Space Grotesk (Medium, Bold) and JetBrains Mono (Regular, Medium) in resources/fonts are embedded in
# the plugin formats and the standalone application (SIL OFL 1.1, bundled unmodified). Every package
# carries both texts through the list check above (they are files of packaging/licenses); here: they
# are the real licence, THIRD_PARTY.txt names them for the standalone, and check_fonts.cmake
# (manifest, hashes, licence field, sizes, binary attribute) is green.
foreach(ofl_name SpaceGrotesk-OFL.txt JetBrainsMono-OFL.txt)
    set(ofl_path "${root}/packaging/licenses/${ofl_name}")
    if(NOT EXISTS "${ofl_path}")
        finding("packaging/licenses: ${ofl_name} is missing, the fonts in resources/fonts are OFL 1.1 (P5-03)")
    else()
        read_text("${ofl_path}" ofl_text)
        string(LENGTH "${ofl_text}" ofl_length)
        if(ofl_length LESS 3000 OR NOT ofl_text MATCHES "SIL OPEN FONT LICENSE Version 1\.1" OR NOT ofl_text MATCHES "PERMISSION & CONDITIONS")
            finding("packaging/licenses/${ofl_name}: not the SIL Open Font License 1.1 (stub or wrong text)")
        endif()
    endif()
    if(NOT third_party_MISSING)
        string(REPLACE "." "\." ofl_regex "${ofl_name}")
        if(NOT "
${third_party}" MATCHES "
File: *${ofl_regex}
Used in:[^
]*standalone")
            finding("packaging/THIRD_PARTY.txt: the font licence ${ofl_name} has no entry with 'Used in' naming the standalone application (P5-03)")
        endif()
    endif()
endforeach()
if(EXISTS "${CMAKE_CURRENT_LIST_DIR}/check_fonts.cmake")
    execute_process(
        COMMAND "${CMAKE_COMMAND}" "-DNOWAVE_SOURCE_DIR=${root}" -P "${CMAKE_CURRENT_LIST_DIR}/check_fonts.cmake"
        RESULT_VARIABLE fonts_rc
        OUTPUT_VARIABLE fonts_out
        ERROR_VARIABLE fonts_err)
    if(NOT fonts_rc EQUAL 0)
        finding("resources/fonts: check_fonts.cmake failed (manifest, licence, hashes or sizes): ${fonts_out}${fonts_err}")
    endif()
else()
    finding("packaging/check_fonts.cmake: file not found")
endif()

# ------------------------------------------------------------------- README code = examples/
# The two programs of the section "Use the library" (C++ and C) are the files examples/cpp/main.cpp
# and examples/c/main.c, word for word (a README that shows code that does not build is a defect).
read_text("${root}/README.md" readme)
if(readme_MISSING)
    finding("README.md: file not found")
else()
    foreach(example IN ITEMS "cpp|examples/cpp/main.cpp" "c|examples/c/main.c")
        string(REPLACE "|" ";" example "${example}")
        list(GET example 0 fence)
        list(GET example 1 example_file)
        read_text("${root}/${example_file}" example_text)
        if(example_text_MISSING)
            finding("${example_file}: file not found")
            continue()
        endif()
        string(FIND "${readme}" "```${fence}
${example_text}```
" position)
        if(position EQUAL -1)
            finding("README.md: the ${fence} code block of 'Use the library' differs from ${example_file}")
        endif()
    endforeach()
endif()

# ------------------------------------------------------------------------ version and vendor
read_text("${root}/CMakeLists.txt" top_level)
read_text("${root}/packaging/linux/control" control)
read_text("${root}/cmake/NoWavePlugin.cmake" plugin)
set(project_version "")
if(top_level MATCHES "project\\(NoWave VERSION ([0-9]+(\\.[0-9]+)*)")
    set(project_version "${CMAKE_MATCH_1}")
else()
    finding("CMakeLists.txt: project(NoWave VERSION ...) not found")
endif()
if(control_MISSING)
    finding("packaging/linux/control: file not found")
else()
    if("\n${control}" MATCHES "\nVersion: *([^\n]*[^ \n])")
        set(control_version "${CMAKE_MATCH_1}")
        if(NOT control_version STREQUAL "@VERSION@" AND NOT control_version STREQUAL project_version)
            finding("packaging/linux/control: Version ${control_version} differs from project(NoWave VERSION ${project_version})")
        endif()
    else()
        finding("packaging/linux/control: no Version field")
    endif()
endif()

set(vendor "")
if(plugin MATCHES "COMPANY_NAME \"([^\"]*)\"")
    set(vendor "${CMAKE_MATCH_1}")
else()
    finding("cmake/NoWavePlugin.cmake: COMPANY_NAME not found")
endif()
if(NOT iss_MISSING)
    if(iss MATCHES "#define AppPublisher \"([^\"]*)\"")
        if(NOT CMAKE_MATCH_1 STREQUAL vendor)
            finding("packaging/windows/NoWave.iss: AppPublisher '${CMAKE_MATCH_1}' differs from COMPANY_NAME '${vendor}'")
        endif()
    else()
        finding("packaging/windows/NoWave.iss: #define AppPublisher \"...\" not found")
    endif()
endif()
if(NOT control_MISSING)
    if("\n${control}" MATCHES "\nMaintainer: *([^<\n]*[^ <\n]) *<([^>\n]*)>")
        set(maintainer_name "${CMAKE_MATCH_1}")
        set(maintainer_address "${CMAKE_MATCH_2}")
        if(NOT maintainer_name STREQUAL vendor)
            finding("packaging/linux/control: Maintainer '${maintainer_name}' differs from COMPANY_NAME '${vendor}'")
        endif()
        # F14a: a real contact address; reserved test domains (RFC 2606/6761) such as the old
        # placeholder noreply@example.invalid are rejected.
        string(TOLOWER "${maintainer_address}" address_lower)
        if(NOT address_lower MATCHES "^[a-z0-9._%+-]+@([a-z0-9-]+\\.)+[a-z]+$")
            finding("packaging/linux/control: Maintainer address '${maintainer_address}' is not an e-mail address")
        elseif(address_lower MATCHES "\\.(invalid|example|test|localhost|local)$"
               OR address_lower MATCHES "@(.*\\.)?example\\.(com|net|org)$")
            finding("packaging/linux/control: Maintainer address '${maintainer_address}' is a reserved placeholder domain (F14a: real contact address)")
        endif()
    else()
        finding("packaging/linux/control: no Maintainer 'Name <address>'")
    endif()
endif()

# --------------------------------------------------------------------- pinned workflow actions
foreach(workflow IN ITEMS release ci)
    read_text("${root}/.github/workflows/${workflow}.yml" text)
    if(text_MISSING)
        finding(".github/workflows/${workflow}.yml: file not found")
        continue()
    endif()
    string(REGEX MATCHALL "uses: *[^ \n]+" uses "${text}")
    foreach(use IN LISTS uses)
        string(REGEX REPLACE "^uses: *" "" action "${use}")
        set(ref "")
        if(action MATCHES "@([^@]*)$")
            set(ref "${CMAKE_MATCH_1}")
        endif()
        string(LENGTH "${ref}" ref_length)
        if(NOT ref MATCHES "^[0-9a-f]+$" OR NOT ref_length EQUAL 40)
            finding("${workflow}.yml: action ${action} is not pinned by a full commit SHA")
        endif()
    endforeach()
endforeach()

# ------------------------------------------------------------------------------------ result
list(LENGTH findings finding_count)
if(finding_count GREATER 0)
    list(JOIN findings "\n  - " text)
    message(FATAL_ERROR "packaging consistency: ${finding_count} finding(s)\n  - ${text}")
endif()
message(STATUS "packaging consistency: OK (${license_count} licence texts, release.yml, NoWave.iss, "
               "THIRD_PARTY.txt, control, install rules, macOS SDK MoltenVK, textures CC0, README code, pinned actions)")
