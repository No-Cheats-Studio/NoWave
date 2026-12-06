# NoWave C example against the installed SDK, once per C library:
#   nowave_example_c_static  NoWave::c         (static; NW_STATIC comes with the target)
#   nowave_example_c_shared  NoWave::c_shared  (shared; the library is copied beside the program)
#   cmake -S . -B build -DCMAKE_PREFIX_PATH=<NoWave prefix>
#   cmake --build build --config Release
# The source is C. CXX is enabled because the static library contains the C++ core: linking it
# needs the C++ linker and runtime (on Windows the MSVC linker is the same for both).
cmake_minimum_required(VERSION 3.25)
project(nowave_example_c LANGUAGES C CXX)

find_package(NoWave CONFIG REQUIRED)
message(STATUS "NoWave ${NoWave_VERSION} from ${NoWave_DIR}")

add_executable(nowave_example_c_static main.c)
target_link_libraries(nowave_example_c_static PRIVATE NoWave::c)
target_compile_definitions(nowave_example_c_static PRIVATE NOWAVE_EXAMPLE_VARIANT="C static")
# Warning level of the example (the SDK's nowave_warnings is not part of the installed package).
target_compile_options(nowave_example_c_static PRIVATE
    "$<$<COMPILE_LANG_AND_ID:C,MSVC>:/W4>" "$<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/W4>"
    "$<$<COMPILE_LANG_AND_ID:C,GNU,Clang,AppleClang>:-Wall;-Wextra>"
    "$<$<COMPILE_LANG_AND_ID:CXX,GNU,Clang,AppleClang>:-Wall;-Wextra>")

add_executable(nowave_example_c_shared main.c)
target_link_libraries(nowave_example_c_shared PRIVATE NoWave::c_shared)
target_compile_definitions(nowave_example_c_shared PRIVATE NOWAVE_EXAMPLE_VARIANT="C shared")
# Warning level of the example (the SDK's nowave_warnings is not part of the installed package).
target_compile_options(nowave_example_c_shared PRIVATE
    "$<$<COMPILE_LANG_AND_ID:C,MSVC>:/W4>" "$<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/W4>"
    "$<$<COMPILE_LANG_AND_ID:C,GNU,Clang,AppleClang>:-Wall;-Wextra>"
    "$<$<COMPILE_LANG_AND_ID:CXX,GNU,Clang,AppleClang>:-Wall;-Wextra>")

# Windows has no RPATH: copy the DLL next to the program. Elsewhere CMake writes the library
# directory into the program's RPATH.
if(WIN32)
    add_custom_command(TARGET nowave_example_c_shared POST_BUILD
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                "$<TARGET_RUNTIME_DLLS:nowave_example_c_shared>"
                "$<TARGET_FILE_DIR:nowave_example_c_shared>"
        COMMAND_EXPAND_LISTS
    )
endif()
