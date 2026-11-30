# Install tests (P3-06), CMake scripts (consumer.cmake), registered only with NOWAVE_INSTALL:
#   install/consumer      label install:       installs the SDK of this build tree (component
#                                              NoWave_SDK, the ctest configuration) into a temporary
#                                              prefix, checks the package and builds and runs the
#                                              installed examples cpp and c (static and shared)
#   install/fetchcontent  label install-fetch: builds examples/fetchcontent, i.e. the core as a
#                                              FetchContent subproject (heavy, on request only)
# Both need the build of the ctest configuration to be complete (ALL_BUILD). ctest -L takes a
# regular expression: -L install also selects install-fetch, so use -L "^install$" or exclude
# install-fetch with -LE.

# Lists travel '|' separated: a ';' would split the ctest command argument.
string(REPLACE ";" "|" NOWAVE_INSTALL_TEST_OSX_ARCHS "${CMAKE_OSX_ARCHITECTURES}")
# macOS with the bundled MoltenVK: the SDK carries lib/libMoltenVK.dylib (P3-14b).
if(APPLE AND NOWAVE_BUNDLE_MOLTENVK)
    set(NOWAVE_INSTALL_TEST_MOLTENVK ON)
else()
    set(NOWAVE_INSTALL_TEST_MOLTENVK OFF)
endif()
set(NOWAVE_INSTALL_TEST_ARGS
    "-DNOWAVE_SOURCE_DIR=${NoWave_SOURCE_DIR}"
    "-DNOWAVE_BUILD_DIR=${NoWave_BINARY_DIR}"
    "-DNOWAVE_CONFIGS=$<CONFIG>"
    "-DNOWAVE_GENERATOR=${CMAKE_GENERATOR}"
    "-DNOWAVE_GENERATOR_PLATFORM=${CMAKE_GENERATOR_PLATFORM}"
    "-DNOWAVE_GENERATOR_TOOLSET=${CMAKE_GENERATOR_TOOLSET}"
    "-DNOWAVE_C_COMPILER=${CMAKE_C_COMPILER}"
    "-DNOWAVE_CXX_COMPILER=${CMAKE_CXX_COMPILER}"
    "-DNOWAVE_OSX_ARCHITECTURES=${NOWAVE_INSTALL_TEST_OSX_ARCHS}"
    "-DNOWAVE_OSX_DEPLOYMENT_TARGET=${CMAKE_OSX_DEPLOYMENT_TARGET}"
    "-DNOWAVE_EXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
    "-DNOWAVE_LIBDIR=${CMAKE_INSTALL_LIBDIR}"
    "-DNOWAVE_EXPECT_MOLTENVK=${NOWAVE_INSTALL_TEST_MOLTENVK}"
)

add_test(NAME install/consumer
         COMMAND "${CMAKE_COMMAND}" ${NOWAVE_INSTALL_TEST_ARGS}
                 -DNOWAVE_MODE=consumer
                 "-DNOWAVE_WORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/consumer-$<CONFIG>"
                 -P "${CMAKE_CURRENT_SOURCE_DIR}/consumer.cmake")
set_tests_properties(install/consumer PROPERTIES LABELS install TIMEOUT 1800 RUN_SERIAL TRUE)

# The third-party sources of this tree replace the downloads (FETCHCONTENT_SOURCE_DIR_<NAME>).
set(NOWAVE_INSTALL_TEST_DEPS
    "TINYOBJLOADER=${tinyobjloader_SOURCE_DIR}"
    "GLM=${glm_SOURCE_DIR}"
    "UFBX=${ufbx_SOURCE_DIR}"
    "PFFFT=${pffft_SOURCE_DIR}"
    "VOLK=${volk_SOURCE_DIR}"
    "NLOHMANN_JSON=${nlohmann_json_SOURCE_DIR}"
)
string(REPLACE ";" "|" NOWAVE_INSTALL_TEST_DEPS "${NOWAVE_INSTALL_TEST_DEPS}")

add_test(NAME install/fetchcontent
         COMMAND "${CMAKE_COMMAND}" ${NOWAVE_INSTALL_TEST_ARGS}
                 -DNOWAVE_MODE=fetchcontent
                 "-DNOWAVE_WORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/fetchcontent-$<CONFIG>"
                 "-DNOWAVE_DEP_DIRS=${NOWAVE_INSTALL_TEST_DEPS}"
                 -P "${CMAKE_CURRENT_SOURCE_DIR}/consumer.cmake")
set_tests_properties(install/fetchcontent PROPERTIES LABELS install-fetch TIMEOUT 3600 RUN_SERIAL TRUE)
