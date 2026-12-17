#!/bin/sh
# Replace one vendored third-party tree with another upstream tag.
#
#   third_party/update.sh <name> <tag>
#
# This repository is SHA-256 and git cannot fetch from GitHub's SHA-1
# repositories (submodule and subtree are both refused), so the update is a
# shallow clone plus `git archive` extraction. The diff left in the working
# tree is what the owner reviews before committing; the PIN file must be
# updated with the new tag and upstream commit afterwards.
#
# A name is looked up in third_party/PIN (what the core links, and the
# client with it) and then in client/third_party/PIN (what only the client
# links); the tree is replaced next to the entry that names it.
set -eu

name="$1"
tag="$2"

repo_root="$(git rev-parse --show-toplevel)"
url=""
pin_dir=""
for pin in "${repo_root}/third_party/PIN" "${repo_root}/client/third_party/PIN"; do
    url=$(awk -v n="$name" '$1 == n {print $2; exit}' "$pin")
    if [ -n "$url" ]; then
        pin_dir="$(dirname "$pin")"
        break
    fi
done
if [ -z "$url" ]; then
    echo "no entry for '$name' in third_party/PIN or client/third_party/PIN" >&2
    exit 1
fi

work="${repo_root}/tmp/deps/$name-$tag"
rm -rf "$work"
mkdir -p "$work"
git clone -q --depth 1 --branch "$tag" "$url" "$work"

commit=$(git -C "$work" rev-parse HEAD)
dest="$pin_dir/$name"
rm -rf "$dest"
mkdir -p "$dest"
git -C "$work" archive "$tag" | tar -x -C "$dest"
rm -rf "$work"

echo "vendored $name $tag (upstream commit $commit)"
echo "update the matching line in $(basename "$pin_dir")/PIN, then review:"
git -C "$repo_root" diff --stat -- "$dest" | tail -5
