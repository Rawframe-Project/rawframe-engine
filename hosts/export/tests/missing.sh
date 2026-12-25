#!/usr/bin/env bash
# A web export whose web player is not there stops before anything is
# cooked, saying what is missing and where, and leaves no folder behind:
# it once failed a minute in, its folder half made. So does an export whose
# tools came with a player's programs that are not all there, or are another
# version's: it never packs some of them beside development ones.
#
#   missing.sh <rawframe-export> <rawframe-cook> <rawframe-build> <rawframe-server> <game directory> <work directory>
set -uo pipefail

work="$6"
rm -rf "$work"
mkdir -p "$work"
"$1" "$5" "$work/out" --target web --cook "$2" --build "$3" --server "$4" \
    --web-client "$work/nowhere/rawframe-web-client.wasm" >"$work/said.txt" 2>&1
echo "export: $?"
cat "$work/said.txt"
echo "folder left: $([ -e "$work/out" ] && echo yes || echo no)"
# Tools in a folder with no web player at all, as a package made without
# one: said as that, not as a file gone missing.
mkdir -p "$work/tools"
"$1" "$5" "$work/out" --target web --tools "$work/tools" --cook "$2" --build "$3" --server "$4" \
    >"$work/said.txt" 2>&1
echo "without a player: $?"
cat "$work/said.txt"
mkdir -p "$work/tools/player"
echo "0.0.1" >"$work/tools/player/version.txt"
suffix=""
case "$1" in *.exe) suffix=.exe ;; esac
"$1" "$5" "$work/out" --tools "$work/tools" --cook "$2" --build "$3" --play "$1" >"$work/said.txt" 2>&1
echo "half a player: $?"
cat "$work/said.txt"
cp "$4" "$work/tools/player/rawframe-server$suffix"
cp "$4" "$work/tools/player/rawframe-client$suffix"
"$1" "$5" "$work/out" --tools "$work/tools" --cook "$2" --build "$3" --play "$1" >"$work/said.txt" 2>&1
echo "another player: $?"
cat "$work/said.txt"
# A game nobody could play, having no controls.
"$1" "$(dirname "$5")/arena" "$work/out" --cook "$2" --build "$3" --server "$4" --client "$4" --play "$1" \
    >"$work/said.txt" 2>&1
echo "without controls: $?"
cat "$work/said.txt"
