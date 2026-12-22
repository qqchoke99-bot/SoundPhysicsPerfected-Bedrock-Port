cmake_minimum_required(VERSION 3.20)
project(SoundPhysicsPerfectedBedrock VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

option(SPP_BUILD_TESTS "Build host-side SPP parity tests" ON)
option(SPP_BUILD_ANDROID_NATIVE "Build the Android/LeviLauncher shared library" OFF)

add_library(spp_core STATIC
    src/acoustics/RayMath.cpp
    src/acoustics/Doppler.cpp
    src/acoustics/RoomReverb.cpp
    src/acoustics/ListenerRayTracer.cpp
    src/runtime/RuntimeGate.cpp
    src/runtime/WorldQuery.cpp
    src/runtime/SoundLifecycle.cpp
    src/runtime/ExternalAudioBridge.cpp
)
target_include_directories(spp_core PUBLIC include)
target_compile_options(spp_core PRIVATE -Wall -Wextra -Wpedantic -Wconversion -Wshadow)

if(SPP_BUILD_ANDROID_NATIVE)
    message(FATAL_ERROR "Android native delivery is intentionally gated: the Bedrock world adapter, FMOD source backend, and verified LeviLauncher entrypoint are not implemented yet. Do not package the host core as a native mod.")
endif()

if(SPP_BUILD_TESTS)
    enable_testing()
    add_executable(spp_core_tests tests/spp_core_tests.cpp)
    target_link_libraries(spp_core_tests PRIVATE spp_core)
    add_test(NAME spp_core_tests COMMAND spp_core_tests)
endif()
