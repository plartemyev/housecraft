#!/bin/sh
# housecraft core — the host build, mirroring client/build.sh.
#
#   ./build.sh              build defgen, the core library and the tests
#   ./build.sh <cmake args> extra arguments to the configure step
set -eu

here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
build_root="$here/tmp"

"${here}/../third_party/libsodium.sh" host
"${here}/../third_party/icu.sh" host

mkdir -p "$build_root"
cmake -S "$here" -B "$build_root/build-host" -G Ninja \
	-DCMAKE_BUILD_TYPE=Release "$@"
cmake --build "$build_root/build-host"
echo "test: ctest --test-dir $build_root/build-host"
