#!/bin/sh
# The CI stand-in for "generated files are never edited by hand" (06 §4):
# regenerates everything into a scratch directory and fails on any
# difference against the committed files, then runs the tests.
#
#   core/check.sh
set -eu

here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
repo=$(CDPATH= cd -- "$here/.." && pwd)
scratch="$here/tmp/check"

rm -rf "$scratch"
mkdir -p "$scratch/gen" "$scratch/puml"

"$here/tmp/build-host/defgen" \
	--schema "$repo/core/schema.sql" \
	--events "$repo/core/events" \
	--gen "$scratch/gen" \
	--puml "$scratch/puml"

for f in hc_events.h hc_events.c; do
	if ! cmp -s "$scratch/gen/$f" "$repo/core/gen/$f"; then
		echo "check: core/gen/$f differs from the regenerated one;" \
			"run defgen and commit the result" >&2
		diff -u "$repo/core/gen/$f" "$scratch/gen/$f" | head -40 || true
		exit 1
	fi
done

for f in "$scratch"/puml/*.puml; do
	name=$(basename "$f")
	if ! cmp -s "$f" "$repo/docs/design/db/$name"; then
		echo "check: docs/design/db/$name differs from the regenerated" \
			"one; run defgen and commit the result" >&2
		diff -u "$repo/docs/design/db/$name" "$f" | head -40 || true
		exit 1
	fi
done

ctest --test-dir "$here/tmp/build-host" --output-on-failure
echo "check: generated files are current and the tests pass"
