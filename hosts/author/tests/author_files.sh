#!/usr/bin/env bash
# A game's files moved, removed, and its folders made through a session,
# in a copy of the plaza: a folder made and listed though empty, a
# texture moved into it with its sidecar, its identity kept and the game's
# line renamed, then the folder renamed with it inside, and the game cooked
# from where it is now; an empty folder removed, and a texture removed
# with its sidecar and its line. Refused: the game's description, a path
# leaving the directory, a target taken, a file not there, a folder made
# twice, a folder moved into itself, and a
# path through a link.
#
# usage: author_files.sh <rawframe-author> <rawframe-cook> <repository> <work directory>
set -euo pipefail

author=$1
cook=$2
repository=$3
# Paths as the programs under test read them: Git's bash on Windows names
# D:/a as /d/a, which only its own tools understand.
native() {
    if command -v cygpath >/dev/null 2>&1; then cygpath -m "$1"; else printf '%s\n' "$1"; fi
}
work="$(native "$4")"
rm -rf "$work"
mkdir -p "$work"
cp -R "$repository/games/plaza" "$work/plaza"
trap 'echo "failed at line $LINENO"; [ -f "$work/replies" ] && tail -20 "$work/replies"' ERR
game="$work/plaza/plaza.game"
# A texture of its own to remove, declared as an import would.
cp "$work/plaza/paving.png" "$work/plaza/spare.png"
sed 's/"resourceId": *"[0-9a-f]\{32\}"/"resourceId": "5bae0000000000000000000000000001"/' \
    "$work/plaza/paving.png.rfmeta" >"$work/plaza/spare.png.rfmeta"
echo "texture 5bae000000000001 spare.png" >>"$work/plaza/plaza.game"
# As a checkout on Windows may have them, their lines ended with CRLF: a
# line is found by its last word all the same.
for text in plaza.game paving.png.rfmeta; do
    awk '{ printf "%s\r\n", $0 }' "$work/plaza/$text" >"$work/crlf"
    mv "$work/crlf" "$work/plaza/$text"
done
# A link in the game to a folder outside it, which nothing moves or
# removes through (where the system makes links).
mkdir -p "$work/elsewhere"
echo kept >"$work/elsewhere/kept.txt"
ln -s "$work/elsewhere" "$work/plaza/elsewhere" 2>/dev/null || true
# And one to itself, which is no file to list.
ln -s itself "$work/plaza/itself" 2>/dev/null || true
resource=$(sed -n 's/.*"resourceId": *"\([0-9a-f]\{32\}\)".*/\1/p' "$work/plaza/paving.png.rfmeta")

reply() { grep "\"id\":$1," "$work/replies"; }

{
    echo '{"kind":"authoring.hello","id":1,"surfaceGeneration":1}'
    echo '{"kind":"authoring.make_folder","id":2,"folder":"art"}'
    echo '{"kind":"authoring.make_folder","id":3,"folder":"empty/deeper"}'
    echo '{"kind":"authoring.assets","id":4}'
    echo '{"kind":"authoring.move_file","id":5,"from":"paving.png","to":"art/paving.png"}'
    echo '{"kind":"authoring.move_file","id":6,"from":"art","to":"textures"}'
    echo '{"kind":"authoring.assets","id":7}'
    echo '{"kind":"authoring.remove_file","id":8,"path":"empty"}'
    echo '{"kind":"authoring.remove_file","id":9,"path":"spare.png"}'
    echo '{"kind":"authoring.move_file","id":10,"from":"plaza.game","to":"other.game"}'
    echo '{"kind":"authoring.move_file","id":11,"from":"crate.png","to":"../crate.png"}'
    echo '{"kind":"authoring.move_file","id":12,"from":"crate.png","to":"sky.hdr"}'
    echo '{"kind":"authoring.move_file","id":13,"from":"nothing.png","to":"art/nothing.png"}'
    echo '{"kind":"authoring.make_folder","id":14,"folder":"textures"}'
    echo '{"kind":"authoring.move_file","id":15,"from":"textures","to":"textures/inner"}'
    echo '{"kind":"authoring.remove_file","id":16,"path":"kest.project"}'
    echo '{"kind":"authoring.remove_file","id":21,"path":"KEST.project"}'
    echo '{"kind":"authoring.move_file","id":19,"from":"elsewhere/kept.txt","to":"kept.txt"}'
    echo '{"kind":"authoring.remove_file","id":20,"path":"elsewhere"}'
    echo '{"kind":"authoring.cook","id":17,"output":"'"$work/content"'","cache":null}'
    # Each wait ends as the reply comes; four minutes only bounds a cook
    # on a sanitized tree under load.
    for _ in $(seq 2400); do
        grep -q '"id":17,"answer"\|"id":17,"error"' "$work/replies" 2>/dev/null && break
        sleep 0.1
    done
    echo '{"kind":"authoring.end","id":18}'
} | "$author" session "$game" --cook "$cook" >"$work/replies" || true

reply 2 | grep -q '"answer":{"kind":"authoring.folder_made","folder":"art"}'
reply 3 | grep -q '"answer":{"kind":"authoring.folder_made","folder":"empty/deeper"}'
# Listed though nothing is in them.
reply 4 | grep -q '"folders":\[[^]]*"art"[^]]*"empty"[^]]*"empty/deeper"'
# The texture moved with its sidecar, the game's line renamed.
reply 5 | grep -q '"answer":{"kind":"authoring.moved","from":"paving.png","to":"art/paving.png","files":\["paving.png","paving.png.rfmeta"\],"lines":1,'
reply 6 | grep -q '"answer":{"kind":"authoring.moved","from":"art","to":"textures","files":\["art"\],"lines":1,'
grep -q "^texture 9f822820a44af4fc textures/paving.png$" "$game"
[[ -f "$work/plaza/textures/paving.png" && -f "$work/plaza/textures/paving.png.rfmeta" && ! -e "$work/plaza/art" ]]
# Its identity is its own still, as its sidecar keeps it.
reply 7 | grep -q '"path":"textures/paving.png","folder":"textures","importer":"rawframe.texture","id":"'"$resource"'"'
reply 8 | grep -q '"answer":{"kind":"authoring.removed","from":"empty","files":\["empty"\],"lines":0,'
reply 9 | grep -q '"answer":{"kind":"authoring.removed","from":"spare.png","files":\["spare.png","spare.png.rfmeta"\],"lines":1,'
if grep -q "spare.png" "$game"; then false; fi
[[ ! -e "$work/plaza/empty" && ! -e "$work/plaza/spare.png" && ! -e "$work/plaza/spare.png.rfmeta" ]]
reply 10 | grep -q '"code":"validation_failed"'
reply 11 | grep -q '"code":"validation_failed"'
reply 12 | grep -q '"code":"conflict"'
reply 13 | grep -q '"code":"target_not_found"'
reply 14 | grep -q '"code":"conflict"'
reply 15 | grep -q '"code":"validation_failed"'
reply 16 | grep -q '"code":"validation_failed"'
# By letters that some file systems take for the same.
reply 21 | grep -q '"error"'
[[ -f "$work/plaza/kest.project" ]]
if [ -L "$work/plaza/elsewhere" ]; then
    reply 19 | grep -q '"code":"validation_failed"'
    reply 20 | grep -q '"code":"validation_failed"'
    [[ -f "$work/elsewhere/kept.txt" && -L "$work/plaza/elsewhere" ]]
fi
# The description written again has the one ending.
if grep -q $'\r' "$game"; then false; fi
# The game cooks from where its files are now.
reply 17 | grep -q '"answer":{"kind":"authoring.cooked"'
grep -q 'textures/paving.png' "$work/content/cook.receipt"
echo "moved, removed, and made the plaza's files and folders and cooked it"
