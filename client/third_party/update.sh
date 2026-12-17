#!/bin/sh
# Replace one vendored third-party tree with another upstream tag.
#
#   ./update.sh SDL release-3.4.22
#
# This repository is SHA-256 and git cannot fetch from GitHub's SHA-1
# repositories (submodule and subtree are both refused), so the update is a
# shallow clone plus `git archive` extraction. The diff left in the working
# tree is what the owner reviews before committing; PIN must be updated with
# the new tag and upstream commit afterwards.
set -eu

name="$1"
tag="$2"

repo_root="$(git rev-parse --show-toplevel)"
url=$(awk -v n="$name" '$1 == n {print $2; exit}' "${repo_root}/client/third_party/PIN")
if [ -z "$url" ]; then
    echo "no entry for '$name' in client/third_party/PIN" >&2
    exit 1
fi

work="${repo_root}/tmp/deps/$name-$tag"
rm -rf "$work"
mkdir -p "$work"
git clone -q --depth 1 --branch "$tag" "$url" "$work"

commit=$(git -C "$work" rev-parse HEAD)
dest="${repo_root}/client/third_party/$name"
rm -rf "$dest"
mkdir -p "$dest"
git -C "$work" archive "$tag" | tar -x -C "$dest"
rm -rf "$work"

echo "vendored $name $tag (upstream commit $commit)"
echo "update the matching line in client/third_party/PIN, then review:"
git -C "$repo_root" diff --stat -- "client/third_party/$name" | tail -5
