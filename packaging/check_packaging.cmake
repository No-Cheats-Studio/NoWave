# packaging/check_packaging.cmake -- run with: cmake -P packaging/check_packaging.cmake
# Packaging consistency (phase-3 plan 8.8, ctest packaging/consistency):
#   - every file in packaging/licenses/ is listed in release.yml (Windows zip, Linux tarball, .deb,
#     macOS zip, SDK packages) and in packaging/windows/NoWave.iss
#   - every entry of THIRD_PARTY.txt has its file
#   - the version in CMakeLists.txt matches packaging/linux/control (if it carries one)
# Exit 0 = consistent; any finding ends with message(FATAL_ERROR) (exit 1).
#
# Stub (P3-01): checks nothing yet and exits with 0; P3-14 fills it in.

cmake_minimum_required(VERSION 3.25)
message(STATUS "packaging consistency: not implemented yet (P3-14)")
