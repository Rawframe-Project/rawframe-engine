#!/usr/bin/env bash
# Replaces third_party/astcenc with Arm's ASTC encoder library (the
# astcenc*.cpp and .h of Source/, never the command line's, and LICENSE.txt)
# of one exact revision, taken from a checkout's object store, never from
# its working tree. CMakeLists.txt there is the engine's and is kept.
#
#   tools/update_astcenc.sh <checkout> <revision>
#
# Files are extracted with the time they are written, not their commit's,
# so a build that already ran builds everything from them again.
set -euo pipefail
cd "$(dirname "$0")/.."

checkout="$1"
revision="$(git -C "$checkout" rev-parse --verify "$2^{commit}")"
target="third_party/astcenc"

keep="$(mktemp)"
if [[ -f "$target/CMakeLists.txt" ]]; then
    cp "$target/CMakeLists.txt" "$keep"
fi
rm -rf "$target"
mkdir -p "$target"
mapfile -t files < <(git -C "$checkout" ls-tree --name-only "$revision" Source/ | grep -E '^Source/astcenc(_[a-z0-9_]+)?\.(cpp|h)$')
git -C "$checkout" archive "$revision" LICENSE.txt "${files[@]}" | tar -x -m -C "$target"
if [[ -s "$keep" ]]; then
    cp "$keep" "$target/CMakeLists.txt"
fi
rm "$keep"
echo "$target is now $revision; update the table in docs/operations/dependencies.md"
