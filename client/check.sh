#!/bin/sh
# client/check.sh — the CI stand-in for the client's UI model and tests.
#
# Regenerates docs/design/ui/*.puml and the marked README blocks from
# client/ui/model.json into a scratch directory, fails on any difference
# against the committed files, validates the model against client/app/src and
# core/catalogs, renders the SVGs with plantuml when available and runs the
# host tests. Build the host first (./build.sh host), which builds uigen.
set -eu

here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
repo=$(CDPATH= cd -- "$here/.." && pwd)
uigen="$here/tmp/build-host/uigen"
scratch="$here/tmp/ui-check"

if [ ! -x "$uigen" ]; then
    echo "check: $uigen is not built; run ./build.sh host first" >&2
    exit 1
fi

rm -rf "$scratch"
mkdir -p "$scratch/puml"
cp "$repo/docs/design/ui/README.md" "$scratch/README.md"

"$uigen" \
    --model "$here/ui/model.json" \
    --catalogs "$repo/core/catalogs" \
    --ui "$here/app/src" \
    --ui-header "$here/app/src/ui.h" \
    --out "$scratch/puml" \
    --readme "$scratch/README.md"

for f in "$scratch"/puml/*.puml; do
    name=$(basename "$f")
    if [ ! -f "$repo/docs/design/ui/$name" ]; then
        echo "check: docs/design/ui/$name is missing; run uigen and commit it" >&2
        exit 1
    fi
    if ! cmp -s "$f" "$repo/docs/design/ui/$name"; then
        echo "check: docs/design/ui/$name differs from the generated one;" \
            "run uigen and commit the result" >&2
        diff -u "$repo/docs/design/ui/$name" "$f" | head -40 || true
        exit 1
    fi
done
for f in "$repo"/docs/design/ui/*.puml; do
    name=$(basename "$f")
    if [ ! -f "$scratch/puml/$name" ]; then
        echo "check: docs/design/ui/$name is not produced by client/ui/model.json" >&2
        exit 1
    fi
done
if ! cmp -s "$scratch/README.md" "$repo/docs/design/ui/README.md"; then
    echo "check: docs/design/ui/README.md generated blocks are stale;" \
        "run uigen and commit the result" >&2
    diff -u "$repo/docs/design/ui/README.md" "$scratch/README.md" | head -40 || true
    exit 1
fi

if ! command -v plantuml >/dev/null 2>&1; then
    echo "check: plantuml is required to verify docs/design/ui/*.svg" >&2
    exit 1
fi
(cd "$scratch/puml" && plantuml -tsvg ./*.puml >/dev/null 2>&1)
for f in "$scratch"/puml/*.svg; do
    name=$(basename "$f")
    if [ ! -f "$repo/docs/design/ui/$name" ]; then
        echo "check: docs/design/ui/$name is missing; render and commit it" >&2
        exit 1
    fi
    if ! cmp -s "$f" "$repo/docs/design/ui/$name"; then
        echo "check: docs/design/ui/$name differs from the rendered one;" \
            "render the SVGs and commit them" >&2
        exit 1
    fi
done
for f in "$repo"/docs/design/ui/*.svg; do
    name=$(basename "$f")
    if [ ! -f "$scratch/puml/$name" ]; then
        echo "check: docs/design/ui/$name has no source .puml in the model" >&2
        exit 1
    fi
done

ctest --test-dir "$here/tmp/build-host/app" --output-on-failure
echo "check: UI model, generated diagrams and client tests pass"
