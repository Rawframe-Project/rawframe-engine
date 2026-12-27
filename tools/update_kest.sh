#!/usr/bin/env bash
# Replaces third_party/kest with the library sources of one exact Kest
# revision, taken from a checkout's object store, never from its working tree.
#
#   tools/update_kest.sh <kest checkout> <revision>
#
# Files are extracted with the time they are written, not their commit's,
# so a build that already ran builds everything from them again.
set -euo pipefail
cd "$(dirname "$0")/.."

checkout="$1"
revision="$(git -C "$checkout" rev-parse --verify "$2^{commit}")"
target=third_party/kest

keep="$(mktemp)"
cp "$target/CMakeLists.txt" "$keep"
rm -rf "$target"
mkdir -p "$target"
paths=(include src lib LICENSE)
# What it holds of others, from the releases on that say so.
if git -C "$checkout" cat-file -e "$revision:LICENSES" 2>/dev/null; then
    paths+=(LICENSES)
fi
git -C "$checkout" archive "$revision" "${paths[@]}" | tar -x -m -C "$target"
rm "$target/src/main.c"
cp "$keep" "$target/CMakeLists.txt"
rm "$keep"
echo "third_party/kest is now $revision; update the table in docs/operations/dependencies.md"
