cmake_minimum_required(VERSION 3.22)

project(spp_bedrock_android LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

# --- Mod identity (keep in sync with manifest.json.in) ---
set(MOD_ID "spp_bedrock" CACHE STRING "LeviLauncher mod package directory name")
set(MOD_NAME "Sound Physics Perfected — Bedrock" CACHE STRING "LeviLauncher mod display name")
set(MOD_AUTHOR "Sound Physics Perfected Bedrock Port contributors" CACHE STRING "LeviLauncher mod author")
set(MOD_VERSION "0.1.0" CACHE STRING "LeviLauncher mod version")
set(MOD_LIBRARY_NAME "spp_bedrock" CACHE STRING "Native library name without lib prefix or .so suffix")
set(MOD_MINECRAFT_VERSIONS "[\"1.26.*\"]" CACHE STRING "Raw JSON array for manifest minecraft_versions")
set(MOD_ICON "" CACHE STRING "Optional package-relative icon path, such as icon.png")

if(NOT CMAKE_ANDROID_ARCH_ABI STREQUAL "arm64-v8a")
    message(FATAL_ERROR "SPP Bedrock targets arm64-v8a only (got ${CMAKE_ANDROID_ARCH_ABI}).")
endif()

include(FetchContent)

# Pinned preloader SDK. Must be the exact commit LeviLauncher 1.7.3 ships
# (its app/src/main/cpp/preloader submodule pin, cc08b40 = "0.2.3-15").
# Do NOT use the 0.2.2 tag: its pl::modmenu::ModuleInfo lacks the onKeybind
# member that the shipped preloader expects, so registerModule() read past our
# struct and crashed (SIGSEGV in pl::modmenu::registerModule, tombstone of
# 1.7.3). Mod Menu V2 schema is only present in this newer commit.
FetchContent_Declare(
    preloader_android
    GIT_REPOSITORY https://github.com/LiteLDev/preloader-android.git
    GIT_TAG cc08b40a31471d3e2dedb267f5f17b28da2b0604
)
FetchContent_MakeAvailable(preloader_android)

FetchContent_GetProperties(preloader_android)
set(LEVI_PRELOADER_INCLUDE_DIR "${preloader_android_SOURCE_DIR}/include")

# SPP algorithm core (host-tested, platform independent).
set(SPP_BUILD_TESTS OFF CACHE BOOL "" FORCE)
add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/../spp-core" "${CMAKE_CURRENT_BINARY_DIR}/spp-core")

# SPP-owned OpenAL Soft EFX adapter (implements SPP core's ExternalAudioBridgeV1).
# OFF by default. It is host-tested against OpenAL Soft in CI, but the FMOD-to-
# OpenAL PCM transport is not verified on device, so the shipped mod does not
# open a second audio device. When ON, OpenAL Soft is built as a shared library
# (libopenal.so) from the pinned release. The shared build keeps its LGPL-2.0
# terms simple, unlike a static link into the mod. The adapter is a separate
# compilation unit, and SPP core never includes it. The mod library does not link
# it yet, so the mod's load path does not depend on libopenal.
option(SPP_ENABLE_OPENAL_EFX "Build the OpenAL Soft EFX adapter into the mod" OFF)
if(SPP_ENABLE_OPENAL_EFX)
    set(ALSOFT_UTILS OFF CACHE BOOL "" FORCE)
    set(ALSOFT_EXAMPLES OFF CACHE BOOL "" FORCE)
    set(ALSOFT_TESTS OFF CACHE BOOL "" FORCE)
    set(ALSOFT_INSTALL OFF CACHE BOOL "" FORCE)
    set(LIBTYPE SHARED CACHE STRING "" FORCE)
    # OpenAL Soft builds C++20 modules when the compiler supports them. On the NDK,
    # Ninja's module scanner then reads the host's libstdc++ headers and fails
    # ('stdbit.h' not found). The adapter needs no modules, so turn them off.
    set(ALSOFT_ENABLE_MODULES OFF CACHE BOOL "" FORCE)
    # CMake's own "import std" support also adds a std module synth target, which
    # hits the same host-header scan. Disable it and the source scanner as well.
    set(CMAKE_CXX_MODULE_STD OFF)
    set(CMAKE_CXX_SCAN_FOR_MODULES OFF)
    FetchContent_Declare(
        openal_soft
        GIT_REPOSITORY https://github.com/kcat/openal-soft.git
        GIT_TAG 1.25.2
    )
    FetchContent_MakeAvailable(openal_soft)

    add_library(spp_efx_adapter STATIC
        src/audio/OpenAlEfxAdapter.cpp
        src/audio/PcmBridge.cpp
        src/audio/WetRenderer.cpp
    )
    target_include_directories(spp_efx_adapter PRIVATE src)
    target_compile_options(spp_efx_adapter PRIVATE -fvisibility=hidden -fvisibility-inlines-hidden)
    target_link_libraries(spp_efx_adapter PRIVATE OpenAL spp_core)

    # Device gate. Loaded by the mod with dlopen(), so a failure to load
    # libopenal.so disables only this probe. $ORIGIN makes the loader look for
    # libopenal.so next to the probe, inside the mod directory. Whether bionic
    # honours $ORIGIN here is what the device run will show.
    add_library(spp_openal_probe SHARED src/audio/OpenAlProbe.cpp)
    target_include_directories(spp_openal_probe PRIVATE src)
    target_link_libraries(spp_openal_probe PRIVATE spp_efx_adapter OpenAL spp_core)
    target_link_options(spp_openal_probe PRIVATE "-Wl,-rpath,$ORIGIN")
    set_target_properties(spp_openal_probe PROPERTIES OUTPUT_NAME "spp_openal_probe")
endif()

add_library(${MOD_LIBRARY_NAME} SHARED
    src/main.cpp
    src/mod/Config.cpp
    src/mod/SppBedrockMod.cpp
    src/runtime/BedrockWorld.cpp
    src/runtime/Engine.cpp
    src/runtime/FmodTap.cpp
)

set_target_properties(${MOD_LIBRARY_NAME} PROPERTIES OUTPUT_NAME "${MOD_LIBRARY_NAME}")

target_include_directories(${MOD_LIBRARY_NAME}
    PRIVATE
        src
        "${LEVI_PRELOADER_INCLUDE_DIR}"
)

target_compile_options(${MOD_LIBRARY_NAME}
    PRIVATE
        $<$<COMPILE_LANG_AND_ID:CXX,Clang,GNU>:-fvisibility=hidden -fvisibility-inlines-hidden>
)

target_link_options(${MOD_LIBRARY_NAME}
    PRIVATE
        "-Wl,-z,max-page-size=16384"
)

find_library(log-lib log REQUIRED)
target_link_libraries(${MOD_LIBRARY_NAME} PRIVATE
    spp_core
    preloader
    ${log-lib}
    nlohmann_json::nlohmann_json
    Boost::pfr
    magic_enum::magic_enum
    fmt::fmt
)

if(NOT CMAKE_STRIP)
    message(FATAL_ERROR "CMAKE_STRIP is required to strip the generated library.")
endif()

if(SPP_ENABLE_OPENAL_EFX)
    # The mod calls the probe only in this variant.
    target_compile_definitions(${MOD_LIBRARY_NAME} PRIVATE SPP_OPENAL_PROBE=1)
endif()

add_custom_command(TARGET ${MOD_LIBRARY_NAME} POST_BUILD
    COMMAND "${CMAKE_STRIP}" --strip-unneeded "$<TARGET_FILE:${MOD_LIBRARY_NAME}>"
    COMMENT "Stripping symbols from $<TARGET_FILE_NAME:${MOD_LIBRARY_NAME}>"
    VERBATIM
)

configure_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/manifest.json.in"
    "${CMAKE_CURRENT_BINARY_DIR}/manifest.json"
    @ONLY
)

set(LEVI_PACKAGE_ROOT "${CMAKE_CURRENT_BINARY_DIR}/package")
set(LEVI_PACKAGE_MOD_DIR "${LEVI_PACKAGE_ROOT}/${MOD_ID}")
set(LEVI_PACKAGE_FILE "${CMAKE_CURRENT_BINARY_DIR}/${MOD_ID}-${MOD_VERSION}-${CMAKE_ANDROID_ARCH_ABI}.levipack")

set(LEVI_PACKAGE_COMMANDS
    COMMAND "${CMAKE_COMMAND}" -E rm -rf "${LEVI_PACKAGE_ROOT}"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${LEVI_PACKAGE_MOD_DIR}"
    COMMAND "${CMAKE_COMMAND}" -E copy "$<TARGET_FILE:${MOD_LIBRARY_NAME}>" "${LEVI_PACKAGE_MOD_DIR}/lib${MOD_LIBRARY_NAME}.so"
    COMMAND "${CMAKE_COMMAND}" -E copy "${CMAKE_CURRENT_BINARY_DIR}/manifest.json" "${LEVI_PACKAGE_MOD_DIR}/manifest.json"
    COMMAND "${CMAKE_COMMAND}" -E copy_directory "${CMAKE_CURRENT_SOURCE_DIR}/config" "${LEVI_PACKAGE_MOD_DIR}/config"
)
set(LEVI_PACKAGE_DEPENDS ${MOD_LIBRARY_NAME})
if(SPP_ENABLE_OPENAL_EFX)
    # The EFX variant carries OpenAL Soft (1.25.2) and the probe next to the mod.
    list(APPEND LEVI_PACKAGE_COMMANDS
        # Copy under the SONAME file name. The probe's DT_NEEDED entry uses that name.
        COMMAND "${CMAKE_COMMAND}" -E copy "$<TARGET_SONAME_FILE:OpenAL>" "${LEVI_PACKAGE_MOD_DIR}/$<TARGET_SONAME_FILE_NAME:OpenAL>"
        COMMAND "${CMAKE_COMMAND}" -E copy "$<TARGET_FILE:spp_openal_probe>" "${LEVI_PACKAGE_MOD_DIR}/libspp_openal_probe.so"
    )
    list(APPEND LEVI_PACKAGE_DEPENDS OpenAL spp_openal_probe)
endif()

add_custom_target(levi_package
    ${LEVI_PACKAGE_COMMANDS}
    COMMAND python3 "${CMAKE_CURRENT_SOURCE_DIR}/scripts/package_levi.py" "${LEVI_PACKAGE_FILE}" "${LEVI_PACKAGE_MOD_DIR}"
    WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
    DEPENDS ${LEVI_PACKAGE_DEPENDS}
    COMMENT "Packaging ${MOD_ID} for LeviLauncher"
    VERBATIM
)
