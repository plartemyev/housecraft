#!/bin/sh
# Build the spike: host window or Android APK, one command each.
#
#   ./build.sh host                          — Linux SDL3 window
#   ./build.sh android [abi]                 — APK for the given ABI
#                                              (armeabi-v7a and arm64-v8a
#                                              are built in turn by default)
#
# Requires: cmake, ninja, a JDK (javac), the autotools and make (for
# libsodium, third_party/libsodium.sh); for android: the NDK and the SDK
# with build-tools 36, platforms android-36 (aapt2, d8, zipalign,
# apksigner are found through SDL_ANDROID_HOME).
set -eu

here="$(cd "$(dirname "$0")" && pwd)"
build_root="${here}/tmp"

sdk="${ANDROID_HOME:-${ANDROID_SDK_ROOT:-$HOME/Android/Sdk}}"
ndk_version="28.2.13676358"
ndk="${ANDROID_NDK_HOME:-${sdk}/ndk/${ndk_version}}"

libsodium="$here/../third_party/libsodium.sh"
icu="$here/../third_party/icu.sh"

run_build() {
    build_dir="$1"; shift
    cmake -S "$here" -B "$build_dir" -G Ninja "$@"
    cmake --build "$build_dir"
}

case "${1:-}" in
    host)
        "$libsodium" host
        "$icu" host
        run_build "${build_root}/build-host" \
            -DCMAKE_BUILD_TYPE=Release
        echo "run: ${build_root}/build-host/app/housecraft"
        ;;
    android)
        if [ ! -d "$ndk" ]; then
            echo "NDK not found at $ndk (set ANDROID_NDK_HOME)" >&2
            exit 1
        fi
        if [ -n "${2:-}" ]; then
            abis="$2"
        else
            abis="armeabi-v7a arm64-v8a"
        fi
        for abi in $abis; do
            echo "=== $abi ==="
            "$libsodium" "$abi"
            "$icu" "$abi"
            run_build "${build_root}/build-android-${abi}" \
                -DCMAKE_BUILD_TYPE=Release \
                -DCMAKE_TOOLCHAIN_FILE="${ndk}/build/cmake/android.toolchain.cmake" \
                -DANDROID_ABI="$abi" \
                -DANDROID_PLATFORM=android-24 \
                -DSDL_ANDROID_PLATFORM_ROOT="${sdk}/platforms/android-36" \
                -DSDL_ANDROID_HOME="$sdk"
            cmake --build "${build_root}/build-android-${abi}" --target hc-apk
        done
        ;;
    *)
        echo "usage: $0 host | android [abi]" >&2
        exit 1
        ;;
esac
