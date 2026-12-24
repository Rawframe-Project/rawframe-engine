#!/usr/bin/env bash
# Replaces third_party/meshoptimizer with meshoptimizer's simplifier, the
# allocator it takes its memory from, its header, and LICENSE.md, of one exact
# revision, taken from a checkout's object store, never from its working tree.
# CMakeLists.txt there is the engine's and is kept.
#
#   tools/update_meshoptimizer.sh <checkout> <revision>
#
# Files are extracted with the time they are written, not their commit's,
# so a build that already ran builds everything from them again.
set -euo pipefail
cd "$(dirname "$0")/.."

checkout="$1"
revision="$(git -C "$checkout" rev-parse --verify "$2^{commit}")"
target="third_party/meshoptimizer"

keep="$(mktemp)"
if [[ -f "$target/CMakeLists.txt" ]]; then
    cp "$target/CMakeLists.txt" "$keep"
fi
rm -rf "$target"
mkdir -p "$target"
git -C "$checkout" archive "$revision" LICENSE.md src/allocator.cpp src/meshoptimizer.h src/simplifier.cpp |
    tar -x -m -C "$target"
if [[ -s "$keep" ]]; then
    cp "$keep" "$target/CMakeLists.txt"
fi
rm "$keep"
echo "$target is now $revision; update the table in docs/operations/dependencies.md"
