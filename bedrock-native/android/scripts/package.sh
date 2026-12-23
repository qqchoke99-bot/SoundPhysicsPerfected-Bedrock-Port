#!/usr/bin/env bash
# Builds the SPP Bedrock LeviLauncher mod (.levipack) for Android arm64-v8a.
#
# Usage:
#   ANDROID_NDK_HOME=/path/to/ndk ./scripts/package.sh [arm64-v8a]
#
# Optional:
#   EXTRA_CMAKE_ARGS="-DSPP_ENABLE_OPENAL_EFX=ON"  extra configure arguments
#   BUILD_SUFFIX=-efx                              separate build directory
#
# Requires: CMake 3.22+, Ninja, Android NDK 28.2.13676358 (or compatible).
set -euo pipefail

ABI="${1:-arm64-v8a}"
ANDROID_PLATFORM="${ANDROID_PLATFORM:-android-28}"
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(cd "${SCRIPT_DIR}/.." && pwd)"
BUILD_DIR="${ROOT}/build-${ABI}${BUILD_SUFFIX:-}"
read -r -a EXTRA_ARGS <<< "${EXTRA_CMAKE_ARGS:-}"

if [[ -z "${ANDROID_NDK_HOME:-}" && -n "${ANDROID_HOME:-}" ]]; then
    ANDROID_NDK_HOME="${ANDROID_HOME}/ndk/28.2.13676358"
fi
if [[ -z "${ANDROID_NDK_HOME:-}" || ! -f "${ANDROID_NDK_HOME}/build/cmake/android.toolchain.cmake" ]]; then
    echo "Android NDK not found. Set ANDROID_NDK_HOME (or ANDROID_HOME with ndk/28.2.13676358)." >&2
    exit 1
fi

mkdir -p "${BUILD_DIR}"
cmake -S "${ROOT}" -B "${BUILD_DIR}" -G Ninja \
    -DCMAKE_TOOLCHAIN_FILE="${ANDROID_NDK_HOME}/build/cmake/android.toolchain.cmake" \
    -DANDROID_ABI="${ABI}" \
    -DANDROID_PLATFORM="${ANDROID_PLATFORM}" \
    -DANDROID_STL=c++_shared \
    -DCMAKE_BUILD_TYPE=Release ${EXTRA_ARGS[@]+"${EXTRA_ARGS[@]}"} 2>&1 | tee "${BUILD_DIR}/configure.log"

cmake --build "${BUILD_DIR}" --target levi_package --parallel 2>&1 | tee "${BUILD_DIR}/build.log"

echo "Built: ${BUILD_DIR}/spp_bedrock-0.1.0-${ABI}.levipack"
echo "Import it into LeviLauncher's mod manager, then launch Minecraft 1.26.62.1 through LeviLauncher."
