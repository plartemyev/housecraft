#!/bin/sh
# Build the vendored ICU4C (third_party/icu) for one target, out of tree so
# the vendored tree stays pristine:
#
#   third_party/icu.sh host|armeabi-v7a|arm64-v8a
#
# Output: tmp/icu/<target>/lib/libicu{data,uc,i18n}.a and include/ at the
# repository root. core/build.sh and client/build.sh call this before
# configuring; a build newer than the vendored configure script is kept.
# The Android builds cross-compile against the host build, whose tools
# (icupkg, genccode, ...) therefore stay in place.
set -eu

here="$(cd "$(dirname "$0")" && pwd)"
src="$here/icu/source"
root="$(cd "$here/.." && pwd)"
target="${1:-}"

sdk="${ANDROID_HOME:-${ANDROID_SDK_ROOT:-$HOME/Android/Sdk}}"
ndk="${ANDROID_NDK_HOME:-${sdk}/ndk/28.2.13676358}"
tc="$ndk/toolchains/llvm/prebuilt/linux-x86_64/bin"

host_build() {
    out="$root/tmp/icu/host"
    lib="$out/lib/libicuuc.a"
    if [ -f "$lib" ] && [ -f "$root/tmp/icu/build-host/bin/icupkg" ] \
        && [ "$lib" -nt "$src/configure" ]; then
        return 0
    fi
    build="$root/tmp/icu/build-host"
    rm -rf "$build" "$out"
    mkdir -p "$build" "$out"
    cd "$build"
    "$src/configure" \
        --disable-shared --enable-static --disable-tests --disable-samples \
        --disable-extras --disable-layoutex --disable-icuio --disable-dyload \
        --with-data-packaging=static --prefix="$out" \
        >"$build/configure.log" 2>&1 \
        || { tail -20 "$build/configure.log"; exit 1; }
    make -j"$(getconf _NPROCESSORS_ONLN)" >"$build/make.log" 2>&1 \
        || { tail -30 "$build/make.log"; exit 1; }
    make install >"$build/install.log" 2>&1
}

cross_build() {
    abi="$1"; host_alias="$2"; cc="$3"; cxx="$4"; cflags="$5"
    out="$root/tmp/icu/$abi"
    lib="$out/lib/libicuuc.a"
    if [ -f "$lib" ] && [ "$lib" -nt "$src/configure" ]; then
        echo "icu $abi: up to date"
        exit 0
    fi
    host_build
    build="$root/tmp/icu/build-$abi"
    rm -rf "$build" "$out"
    mkdir -p "$build" "$out"
    cd "$build"
    export CC="$tc/$cc" CXX="$tc/$cxx"
    export AR="$tc/llvm-ar" RANLIB="$tc/llvm-ranlib" NM="$tc/llvm-nm" STRIP="$tc/llvm-strip"
    export CFLAGS="-fPIC $cflags" CXXFLAGS="-fPIC $cflags"
    export LDFLAGS="-Wl,-z,max-page-size=16384"
    "$src/configure" \
        --host="$host_alias" --with-cross-build="$root/tmp/icu/build-host" \
        --disable-shared --enable-static --disable-tools --disable-tests \
        --disable-samples --disable-extras --disable-layoutex --disable-icuio \
        --disable-dyload --with-data-packaging=static --prefix="$out" \
        >"$build/configure.log" 2>&1 \
        || { tail -20 "$build/configure.log"; exit 1; }
    make -j"$(getconf _NPROCESSORS_ONLN)" >"$build/make.log" 2>&1 \
        || { tail -30 "$build/make.log"; exit 1; }
    make install >"$build/install.log" 2>&1
    echo "icu $abi: $lib"
}

case "$target" in
    host)
        host_build
        echo "icu host: $root/tmp/icu/host/lib/libicuuc.a"
        ;;
    armeabi-v7a)
        [ -x "$tc/clang" ] || { echo "NDK toolchain not found at $tc (set ANDROID_NDK_HOME)" >&2; exit 1; }
        cross_build armeabi-v7a armv7a-linux-androideabi \
            armv7a-linux-androideabi24-clang armv7a-linux-androideabi24-clang++ \
            "-Os -mfloat-abi=softfp -mfpu=vfpv3-d16 -mthumb -marm -march=armv7-a"
        ;;
    arm64-v8a)
        [ -x "$tc/clang" ] || { echo "NDK toolchain not found at $tc (set ANDROID_NDK_HOME)" >&2; exit 1; }
        cross_build arm64-v8a aarch64-linux-android \
            aarch64-linux-android24-clang aarch64-linux-android24-clang++ \
            "-Os -march=armv8-a"
        ;;
    *)
        echo "usage: $0 host|armeabi-v7a|arm64-v8a" >&2
        exit 1
        ;;
esac
