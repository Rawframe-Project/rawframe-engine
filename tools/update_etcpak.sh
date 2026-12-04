#!/usr/bin/env bash
# Replaces third_party/etcpak with what etcpak's ETC2 and EAC compression
# needs (ProcessRGB, its tables, dither and the headers they include), its
# decoder for the tests that check what was encoded (Decode and the bcdec it
# includes), and LICENSE.txt, of one exact revision, taken from a checkout's
# object store, never from its working tree. CMakeLists.txt there is the
# engine's and is kept.
#
#   tools/update_etcpak.sh <checkout> <revision>
#
# Files are extracted with the time they are written, not their commit's,
# so a build that already ran builds everything from them again.
set -euo pipefail
cd "$(dirname "$0")/.."

checkout="$1"
revision="$(git -C "$checkout" rev-parse --verify "$2^{commit}")"
target="third_party/etcpak"

keep="$(mktemp)"
if [[ -f "$target/CMakeLists.txt" ]]; then
    cp "$target/CMakeLists.txt" "$keep"
fi
rm -rf "$target"
mkdir -p "$target"
git -C "$checkout" archive "$revision" LICENSE.txt ProcessRGB.cpp ProcessRGB.hpp Tables.cpp Tables.hpp Dither.cpp \
    Dither.hpp ForceInline.hpp Math.hpp ProcessCommon.hpp Vector.hpp Decode.cpp Decode.hpp bcdec.c bcdec.h |
    tar -x -m -C "$target"
if [[ -s "$keep" ]]; then
    cp "$keep" "$target/CMakeLists.txt"
fi
rm "$keep"
echo "$target is now $revision; update the table in docs/operations/dependencies.md"
