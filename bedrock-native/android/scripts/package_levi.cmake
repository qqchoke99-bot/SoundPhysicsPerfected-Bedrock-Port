# Packages the staged mod directory into a LeviLauncher .levipack (a zip of
# the mod folder). Invoked from the levi_package custom target via:
#   cmake -DLEVI_OUT=<path.levipack> -DLEVI_MOD_DIR=<staged mod dir> -P package_levi.cmake
# Uses file(ARCHIVE_CREATE) so it works on CMake >= 3.18 (the --format=zip
# flag on `cmake -E tar` only arrived in 3.23).
cmake_minimum_required(VERSION 3.18)

if(NOT DEFINED LEVI_OUT OR NOT DEFINED LEVI_MOD_DIR)
    message(FATAL_ERROR "LEVI_OUT and LEVI_MOD_DIR must be defined")
endif()

file(REMOVE "${LEVI_OUT}")
file(ARCHIVE_CREATE OUTPUT "${LEVI_OUT}" PATHS "${LEVI_MOD_DIR}" FORMAT ZIP)
message(STATUS "Wrote ${LEVI_OUT}")
