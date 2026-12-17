#!/bin/sh
# Build the vendored libsodium (third_party/libsodium) for one target, out
# of tree so the vendored tree stays pristine:
#
#   third_party/libsodium.sh host|armeabi-v7a|arm64-v8a
#
# Output: tmp/libsodium/<target>/lib/libsodium.a and include/ at the
# repository root. core/build.sh and client/build.sh call this before
# configuring; a build newer than the vendored configure script is kept.
#
# The Android flags are upstream's dist-build/android-armv7-a.sh and
# android-armv8-a.sh (the NDK's clang wrappers, the armv7 float ABI, the
# 16 KB page size) with the full feature set instead of --enable-minimal.
set -eu

here="$(cd "$(dirname "$0")" && pwd)"
src="$here/libsodium"
root="$(cd "$here/.." && pwd)"
target="${1:-}"

sdk="${ANDROID_HOME:-${ANDROID_SDK_ROOT:-$HOME/Android/Sdk}}"
ndk="${ANDROID_NDK_HOME:-${sdk}/ndk/28.2.13676358}"
tc="$ndk/toolchains/llvm/prebuilt/linux-x86_64/bin"

host_flag=""
case "$target" in
    host)
        ;;
    armeabi-v7a)
        [ -x "$tc/clang" ] || { echo "NDK toolchain not found at $tc (set ANDROID_NDK_HOME)" >&2; exit 1; }
        export CC="$tc/armv7a-linux-androideabi24-clang"
        export AR="$tc/llvm-ar" RANLIB="$tc/llvm-ranlib" NM="$tc/llvm-nm" STRIP="$tc/llvm-strip"
        export CFLAGS="-Os -mfloat-abi=softfp -mfpu=vfpv3-d16 -mthumb -marm -march=armv7-a"
        export LDFLAGS="-Wl,-z,max-page-size=16384"
        host_flag="--host=armv7a-linux-androideabi"
        ;;
    arm64-v8a)
        [ -x "$tc/clang" ] || { echo "NDK toolchain not found at $tc (set ANDROID_NDK_HOME)" >&2; exit 1; }
        export CC="$tc/aarch64-linux-android24-clang"
        export AR="$tc/llvm-ar" RANLIB="$tc/llvm-ranlib" NM="$tc/llvm-nm" STRIP="$tc/llvm-strip"
        export CFLAGS="-Os -march=armv8-a+crypto"
        export LDFLAGS="-Wl,-z,max-page-size=16384"
        host_flag="--host=aarch64-linux-android"
        ;;
    *)
        echo "usage: $0 host|armeabi-v7a|arm64-v8a" >&2
        exit 1
        ;;
esac

out="$root/tmp/libsodium/$target"
lib="$out/lib/libsodium.a"
if [ -f "$lib" ] && [ "$lib" -nt "$src/configure" ]; then
    echo "libsodium $target: up to date"
    exit 0
fi

build="$root/tmp/libsodium/build-$target"
rm -rf "$build" "$out"
mkdir -p "$build" "$out"
cd "$build"
# shellcheck disable=SC2086
"$src/configure" \
    --disable-shared --enable-static --disable-pie --disable-soname-versions \
    --prefix="$out" $host_flag >"$build/configure.log" 2>&1 \
    || { tail -20 "$build/configure.log"; exit 1; }
make -j"$(getconf _NPROCESSORS_ONLN)" >"$build/make.log" 2>&1 \
    || { tail -30 "$build/make.log"; exit 1; }
make install >"$build/install.log" 2>&1
echo "libsodium $target: $lib"
