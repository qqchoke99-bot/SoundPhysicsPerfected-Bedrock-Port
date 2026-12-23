# Host build for the SPZR port (added by SPP). Builds the SPZR host test suite.
# Mirrors the vendoring and option setup of SPZR's own top-level CMakeLists.txt.
# The Android mod target is built by SPP's own CMake (bedrock-native/android).
cmake_minimum_required(VERSION 3.20)
project(SPZR_PORT_HOST LANGUAGES C CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

set(ALSOFT_LIBTYPE STATIC CACHE STRING "" FORCE)
set(LIBTYPE STATIC CACHE STRING "" FORCE)
set(ALSOFT_ENABLE_MODULES OFF CACHE BOOL "" FORCE)
set(ALSOFT_EXAMPLES OFF CACHE BOOL "" FORCE)
set(ALSOFT_UTILS OFF CACHE BOOL "" FORCE)
set(ALSOFT_TESTS OFF CACHE BOOL "" FORCE)
set(ALSOFT_INSTALL OFF CACHE BOOL "" FORCE)
set(ALSOFT_BACKEND_OBOE OFF CACHE BOOL "" FORCE)
set(ALSOFT_BACKEND_OPENSL OFF CACHE BOOL "" FORCE)
set(FMT_IMPORT_STD OFF CACHE BOOL "" FORCE)
set(CMAKE_CXX_MODULE_STD OFF CACHE BOOL "" FORCE)
add_subdirectory(vendor/openal-soft-full EXCLUDE_FROM_ALL)

function(spzr_disable_module_scanning _dir)
  get_property(_targets DIRECTORY "${_dir}" PROPERTY BUILDSYSTEM_TARGETS)
  foreach(_t IN LISTS _targets)
    set_target_properties(${_t}
      PROPERTIES CXX_SCAN_FOR_MODULES OFF CXX_MODULE_STD OFF)
  endforeach()
  get_property(_subdirs DIRECTORY "${_dir}" PROPERTY SUBDIRECTORIES)
  foreach(_d IN LISTS _subdirs)
    spzr_disable_module_scanning("${_d}")
  endforeach()
endfunction()
spzr_disable_module_scanning("${CMAKE_CURRENT_SOURCE_DIR}/vendor/openal-soft-full")

enable_testing()
add_subdirectory(tests)
