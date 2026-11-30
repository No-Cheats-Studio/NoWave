# tests/cli/RuntimeChecks.cmake -- nowave-cli as a shipped program (P3-14), ctest cli/<mode>:
#   -DNOWAVE_MODE=no-display    The CLI starts without a display: DISPLAY and WAYLAND_DISPLAY are
#                               removed (the Linux CI runs ctest under xvfb-run). --version,
#                               list-devices and a short render on the CPU must succeed.
#   -DNOWAVE_MODE=gpu-fallback  Phase-3 F8: no Vulkan library can be loaded, as on macOS 11, which
#                               refuses the bundled MoltenVK 1.4.2 (it needs macOS 12). The CLI is
#                               copied into an empty folder beside a corrupt library under the name
#                               it loads first from its own folder (macOS ./libMoltenVK.dylib,
#                               Windows vulkan-1.dll; Linux does not search there), and
#                               VK_LOADER_DRIVERS_DISABLE=* hides every driver from a system loader
#                               found later (e.g. Homebrew's on the macOS runner). list-devices must
#                               offer the CPU only, and a render with --device auto must succeed.
# Inputs: NOWAVE_CLI (nowave-cli), NOWAVE_INPUT (a WAV file), NOWAVE_WORK_DIR (scratch folder).

cmake_minimum_required(VERSION 3.25)

foreach(variable IN ITEMS NOWAVE_MODE NOWAVE_CLI NOWAVE_INPUT NOWAVE_WORK_DIR)
    if(NOT DEFINED ${variable} OR "${${variable}}" STREQUAL "")
        message(FATAL_ERROR "RuntimeChecks: -D${variable}=... is required")
    endif()
endforeach()
if(NOT EXISTS "${NOWAVE_CLI}")
    message(FATAL_ERROR "RuntimeChecks: nowave-cli not found: ${NOWAVE_CLI}")
endif()
file(REMOVE_RECURSE "${NOWAVE_WORK_DIR}")
file(MAKE_DIRECTORY "${NOWAVE_WORK_DIR}")

# Runs <cli> with the environment changes in <environment> (a list for cmake -E env) and ARGN.
function(run_cli cli environment out_rc out_text)
    execute_process(
        COMMAND "${CMAKE_COMMAND}" -E env ${environment} "${cli}" ${ARGN}
        WORKING_DIRECTORY "${NOWAVE_WORK_DIR}"
        RESULT_VARIABLE rc
        OUTPUT_VARIABLE out
        ERROR_VARIABLE err
        TIMEOUT 120)
    string(REPLACE "\r" "" out "${out}")
    list(JOIN ARGN " " shown)
    message(STATUS "nowave-cli ${shown} -> ${rc}")
    set(${out_rc} "${rc}" PARENT_SCOPE)
    set(${out_text} "${out}${err}" PARENT_SCOPE)
endfunction()

function(expect_success what rc text)
    if(NOT rc EQUAL 0)
        message(FATAL_ERROR "${what} failed (${rc}):\n${text}")
    endif()
endfunction()

# A render of NOWAVE_INPUT into <work dir>/<name>; the output must exist and hold more than a header.
function(expect_render cli environment device name)
    set(output "${NOWAVE_WORK_DIR}/${name}")
    run_cli("${cli}" "${environment}" rc text
        render --in "${NOWAVE_INPUT}" --out "${output}" --preset studio --device ${device}
               --tail 0.2 --format wav24)
    expect_success("render --device ${device}" "${rc}" "${text}")
    if(NOT EXISTS "${output}")
        message(FATAL_ERROR "render --device ${device} reported success but wrote no file:\n${text}")
    endif()
    file(SIZE "${output}" size)
    if(size LESS_EQUAL 1024)
        message(FATAL_ERROR "render --device ${device} wrote only ${size} bytes")
    endif()
endfunction()

if(NOWAVE_MODE STREQUAL "no-display")
    set(environment --unset=DISPLAY --unset=WAYLAND_DISPLAY)
    run_cli("${NOWAVE_CLI}" "${environment}" rc text --version)
    expect_success("--version without a display" "${rc}" "${text}")
    if(NOT text MATCHES "[0-9]+\\.[0-9]+\\.[0-9]+")
        message(FATAL_ERROR "--version printed no version:\n${text}")
    endif()
    run_cli("${NOWAVE_CLI}" "${environment}" rc text list-devices)
    expect_success("list-devices without a display" "${rc}" "${text}")
    if(NOT "\n${text}" MATCHES "\ncpu\t")
        message(FATAL_ERROR "list-devices without a display does not list the CPU:\n${text}")
    endif()
    expect_render("${NOWAVE_CLI}" "${environment}" cpu no-display.wav)
    message(STATUS "nowave-cli runs without a display")

elseif(NOWAVE_MODE STREQUAL "gpu-fallback")
    get_filename_component(cli_name "${NOWAVE_CLI}" NAME)
    set(folder "${NOWAVE_WORK_DIR}/app")
    file(MAKE_DIRECTORY "${folder}")
    file(COPY_FILE "${NOWAVE_CLI}" "${folder}/${cli_name}")
    set(cli "${folder}/${cli_name}")
    if(CMAKE_HOST_WIN32)
        set(blocked_library vulkan-1.dll)
    elseif(CMAKE_HOST_APPLE)
        set(blocked_library libMoltenVK.dylib)
    else()
        set(blocked_library "")
    endif()
    if(blocked_library)
        file(WRITE "${folder}/${blocked_library}" "not a library, stands for one that cannot be loaded\n")
    endif()
    set(environment "VK_LOADER_DRIVERS_DISABLE=*")

    run_cli("${cli}" "${environment}" rc text list-devices)
    expect_success("list-devices without a loadable Vulkan library" "${rc}" "${text}")
    if(NOT "\n${text}" MATCHES "\ncpu\t")
        message(FATAL_ERROR "list-devices does not list the CPU:\n${text}")
    endif()
    if("\n${text}" MATCHES "\ngpu:")
        message(FATAL_ERROR "list-devices offers a GPU although no Vulkan library could be loaded "
                            "(${blocked_library} blocked, drivers disabled):\n${text}")
    endif()
    expect_render("${cli}" "${environment}" auto fallback.wav)
    message(STATUS "nowave-cli falls back to the CPU (blocked: ${blocked_library}, drivers disabled)")

else()
    message(FATAL_ERROR "RuntimeChecks: unknown NOWAVE_MODE '${NOWAVE_MODE}'")
endif()
