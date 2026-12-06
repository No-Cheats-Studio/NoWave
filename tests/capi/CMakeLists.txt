# tests/capi (phase-1 P10), label capi:
# - nowave_tests_capi: Catch2 tests of the C API against the static library NoWave::c (validation
#   per rule, callbacks with user pointer, threads, destroy, exceptions at the boundary, allocation-
#   free process, the same IR as nowave::Engine). header_c.c and header_cpp.cpp include only
#   <nowave/nowave.h> and compile it as strict C11 and as C++ (warnings as errors); the tests
#   compare the struct layouts of both. CApiMaterialTests.cpp (phase-2 P2-08) tests the material
#   functions (library, JSON, user folder, PBR estimate) with tags [capi][material];
#   CApiSceneTests.cpp (phase-2 P2-09) the scene functions (document, generator, furniture,
#   diagnostics, hand-over to the engine) with tags [capi][scene].
# - nowave_capi_roundtrip: plain C11 program against the shared library NoWave::c_shared
#   (create -> mesh -> simulate -> get_ir -> process -> destroy); exit code 0 = passed.

nowave_add_test(nowave_tests_capi ALLOC_COUNTER
    SOURCES
        CApiTests.cpp
        CApiMaterialTests.cpp
        CApiSceneTests.cpp
        header_c.c
        header_cpp.cpp
    LIBS
        NoWave::c
        NoWave::core
)
set_target_properties(nowave_tests_capi PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED ON C_EXTENSIONS OFF)

set(_nowave_capi_strict
    "$<$<C_COMPILER_ID:MSVC>:/W4;/WX>"
    "$<$<NOT:$<C_COMPILER_ID:MSVC>>:-Wall;-Wextra;-Wpedantic;-Werror>"
)
set(_nowave_capi_strict_cxx
    "$<$<CXX_COMPILER_ID:MSVC>:/W4;/WX>"
    "$<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-Wall;-Wextra;-Wpedantic;-Werror>"
)
set_source_files_properties(header_c.c PROPERTIES COMPILE_OPTIONS "${_nowave_capi_strict}")
set_source_files_properties(header_cpp.cpp PROPERTIES COMPILE_OPTIONS "${_nowave_capi_strict_cxx}")

add_executable(nowave_capi_roundtrip capi_roundtrip.c)
target_link_libraries(nowave_capi_roundtrip PRIVATE NoWave::c_shared)
# The program itself calls fabs/fmax (<math.h>); glibc keeps them in libm, which the shared library
# does not pass on (it links the core PRIVATE). Windows and macOS have them in the C runtime.
if(NOT WIN32 AND NOT APPLE)
    target_link_libraries(nowave_capi_roundtrip PRIVATE m)
endif()
set_target_properties(nowave_capi_roundtrip PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED ON C_EXTENSIONS OFF)
target_compile_options(nowave_capi_roundtrip PRIVATE ${_nowave_capi_strict})
target_compile_definitions(nowave_capi_roundtrip PRIVATE "NOWAVE_TEST_PROJECT_VERSION=\"${NoWave_VERSION}\"")

add_test(NAME "capi/C11 round trip against the shared library" COMMAND nowave_capi_roundtrip)
# The DLL lies next to the library target, not next to the test program (Windows has no rpath).
set_tests_properties("capi/C11 round trip against the shared library" PROPERTIES
    LABELS capi
    TIMEOUT 300
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:nowave_c_shared>"
)
