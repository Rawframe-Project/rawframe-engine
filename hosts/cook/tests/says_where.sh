#!/usr/bin/env bash
# A game an agent wrote wrong in three places, cooked headless: the cook's
# output is all it has to find them by, so each failure names the file, the
# place in it and what was expected, and a program's whole compiler report
# follows its line. Then a material that needs a program of its own, cooked by
# a tool that has no shader tools beside it, and by one whose shader tools are
# another engine's: neither cooks it, and each says which folder it is about.
#
# usage: says_where.sh <rawframe-cook> <work directory> <a material with a program of its own>
set -euo pipefail

cook=$1
work=$2

rm -rf "$work"
game="$work/game"
mkdir -p "$game"
sidecar() {
    printf '{\n  "schema": 1,\n  "resourceId": "%032x",\n  "importer": "%s"%s\n}\n' "$2" "$3" "${4:-}" >"$game/$1.rfmeta"
}
printf 'program g.kest\n' >"$game/g.game"
sidecar g.game 1 rawframe.game
printf 'project g\nsource .\n' >"$game/kest.project"
sidecar kest.project 2 rawframe.kest
printf 'module g\n\nfn one() -> i32 {\n    return 1 + true\n}\n' >"$game/g.kest"
printf '{\n  "kind": "rawframe.scene",\n  "formatVersion": 1,\n  "schema": {\n    "game.body": "0000000000000001"\n  },\n  "entities": [\n    {\n      "id": "0d3f8a3e-7c55-4b8e-9d0e-2a61f3c4b5a1",\n      "components": {\n        "game.body": {\n          "height": 1.0\n        }\n      }\n    }\n  ]\n}\n' \
    >"$game/level.scene"
sidecar level.scene 3 rawframe.scene
printf 'x' >"$game/sky.png"
sidecar sky.png 4 rawframe.texture ',
  "settings": {
    "color": "srgb"
  }'

if "$cook" "$game" "$work/content" >"$work/said.txt" 2>&1; then
    echo "a broken game cooked"
    exit 1
fi
cat "$work/said.txt"
said() {
    grep -qE "$1" "$work/said.txt" || {
        echo "not said: $1"
        exit 1
    }
}
said '^rawframe-cook: g\.game: a program does not compile: game/g\.kest:4:[0-9]+: .* \[K[0-9]+\]'
said '^  error\[K[0-9]+\]'
said '^rawframe-cook: level\.scene: entities\[0d3f8a3e-7c55-4b8e-9d0e-2a61f3c4b5a1\]\.game\.body\.height: write 1, not 1\.0$'
said '^rawframe-cook: sky\.png\.rfmeta: [^ ]*color: a field at its default is omitted$'
said 'failed 3$'

apart="$work/apart"
mkdir -p "$apart"
cp "$cook" "$apart/"
rm -rf "$game"
mkdir "$game"
cp "$3" "$game/own.rfmaterial"
sidecar own.rfmaterial 5 rawframe.material
refused() {
    if "$apart/$(basename "$cook")" "$game" "$work/content" >"$work/said.txt" 2>&1; then
        cat "$work/said.txt"
        echo "a material cooked without its program"
        exit 1
    fi
    cat "$work/said.txt"
    said "^rawframe-cook: own\.rfmaterial: .*\(no shader tools: $1"
}
refused 'there is no .*apart.shader-tools\)$'
tools="$apart/shader-tools"
mkdir -p "$tools/tools" "$tools/bin"
refused 'there is no .*apart.shader-tools.tools.gen_shaders\.py\)$'
for each in slangc dxc spirv-cross spirv-val spirv-dis spirv-as; do
    touch "$tools/bin/$each" "$tools/bin/$each.exe"
done
printf 'import sys\nopen(sys.argv[2] + "/program_scene.digest", "w").write("%%032d" %% 7)\n' >"$tools/tools/gen_shaders.py"
refused "those in .*apart.shader-tools are another engine's, .* 0*7 "
rm -rf "$work"
echo "said where"
