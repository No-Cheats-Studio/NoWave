# Install tests (P3-06): install the SDK into a temporary prefix and build the examples against it
# with find_package(NoWave) (label install); the FetchContent consumer runs only on request (label
# install-fetch). Registered only with NOWAVE_INSTALL.
#
# Stub (P3-01): one placeholder script test so the label exists; P3-06 replaces it.

add_test(NAME install/placeholder
         COMMAND "${CMAKE_COMMAND}" -P "${CMAKE_CURRENT_SOURCE_DIR}/placeholder.cmake")
set_tests_properties(install/placeholder PROPERTIES LABELS install)
