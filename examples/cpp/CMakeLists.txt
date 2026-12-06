# NoWave C++ example against the installed SDK:
#   cmake -S . -B build -DCMAKE_PREFIX_PATH=<NoWave prefix>
#   cmake --build build --config Release
# NoWave::core is static C++20; the target gets C++20 from it. On Windows use the configuration
# that matches the installed libraries (Release, or Debug with the "d" libraries).
cmake_minimum_required(VERSION 3.25)
project(nowave_example_cpp LANGUAGES CXX)

find_package(NoWave CONFIG REQUIRED)
message(STATUS "NoWave ${NoWave_VERSION} from ${NoWave_DIR}")

add_executable(nowave_example_cpp main.cpp)
target_link_libraries(nowave_example_cpp PRIVATE NoWave::core)
# Warning level of the example (the SDK's nowave_warnings is not part of the installed package).
target_compile_options(nowave_example_cpp PRIVATE
    "$<$<COMPILE_LANG_AND_ID:C,MSVC>:/W4>" "$<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/W4>"
    "$<$<COMPILE_LANG_AND_ID:C,GNU,Clang,AppleClang>:-Wall;-Wextra>"
    "$<$<COMPILE_LANG_AND_ID:CXX,GNU,Clang,AppleClang>:-Wall;-Wextra>")
