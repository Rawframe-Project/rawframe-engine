#!/usr/bin/env bash
# A game exported, signed by a studio's own publisher key, and played
# from its folder as a player would: the folder's launcher starts its
# server, then its client in a real window, and is asked to stop three
# seconds after the player is admitted, as a player closing the game
# does, which it passes on to the client and then the server. Under CI's
# load the address sanitizer's tree has taken more than five seconds to
# admit the player; the client ends on its own after a minute regardless.
# Prints the keys the folder holds (the studio's key set, never its
# secret), the fonts the client read from the folder's library, the
# players admitted, the frames shown, whether the window carried the title
# the export was given and the game's own icon (its `icon.png`, a
# crate) at the sides it was made in, how each side stopped, and whether
# the launcher ended with the client's code. The game is exported from a
# folder named as Studio names a new game, with capitals and underscores,
# which its subject cannot carry: the launcher takes the folder's
# name. A machine with no adapter the client allows skips, unless
# RAWFRAME_REQUIRE_GPU is set. Run under an X server, from the repository
# root.
#
#   exported.sh <rawframe-export> <rawframe-cook> <rawframe-build> <rawframe-server> <rawframe-client>
#               <rawframe-play> <game directory> <output directory>
set -uo pipefail

out="$8"
rm -rf "$out" "$out.keys" "$out.game"
# The game under a folder name of an author's.
mkdir -p "$out.game"
cp -R "$7" "$out.game/Stalls_Market"
cp games/plaza/crate.png "$out.game/Stalls_Market/icon.png"
# Its description and controls as a checkout on Windows may have them.
for each in "$out.game"/Stalls_Market/*.game "$out.game"/Stalls_Market/*.actions; do
    awk '{ printf "%s\r\n", $0 }' "$each" >"$out.game/crlf"
    mv "$out.game/crlf" "$each"
done
# The studio's key, made apart from the folder.
kid="$("$3" key studio "$out.keys" | cut -d' ' -f2)"
# A port nothing holds right now.
port="$(python3 "$(dirname "$0")/../../../tools/free_port.py")"
"$1" "$out.game/Stalls_Market" "$out" --game "$(basename "$7").game" --port "$port" --key "$out.keys/$kid.key" \
    --publisher studio --cook "$2" --build "$3" --server "$4" --client "$5" --play "$6" --title "Stalls, a market" ||
    exit 1
# No box waits for a person here.
sed -i 's/^render.unavailable_says = true$/render.unavailable_says = false/' "$out/client.conf"
sed -i 's/^play.says = true$/play.says = false/' "$out/play.conf"
printf 'host.maximum_iterations = 7200\n' >>"$out/client.conf"
"$out/Stalls_Market" &
play=$!
for _ in $(seq 600); do
    grep -q '"code":"bots_admitted"' "$out/client.log" 2>/dev/null && break
    kill -0 "$play" 2>/dev/null || break
    sleep 0.1
done
sleep 3
titled=no
xwininfo -root -tree 2>/dev/null | grep -q '"Stalls, a market"' && titled=yes
window="$(xwininfo -root -tree 2>/dev/null | grep '"Stalls, a market"' | awk '{print $1}' | head -1)"
icons="$([ -n "$window" ] && xprop -id "$window" _NET_WM_ICON 2>/dev/null | grep -o 'Icon ([0-9]* x [0-9]*)' |
    grep -o '[0-9]* x' | tr -d ' x' | tr '\n' ' ')"
kill -TERM "$play" 2>/dev/null
status=0
wait "$play" || status=$?
if grep -q '"device_unavailable"' "$out/client.log" && [ -z "${RAWFRAME_REQUIRE_GPU:-}" ]; then
    echo "skip: no device"
    exit 0
fi
field() {
    grep -o "\"$2\":[^,}]*" "$out/$1" | head -1 | cut -d: -f2 | tr -d '"'
}
# Each side's own record of how it stopped. A window drawn on a software
# rasterizer under the check's load may stop in controlled overload; the
# launcher ends with the client's code, whatever it is.
stopped() {
    grep '"code":"stopped"' "$out/$1" | grep -o "\"$2\":[^,}]*" | head -1 | cut -d: -f2 | tr -d '"'
}
same=no
[ "$(stopped client.log exitCode)" = "$status" ] && same=yes
# The README names the controls as a player reads them: Space, not
# `space` or `key_` anything.
readable=no
grep -q 'keyboard Space' "$out/README.txt" && ! grep -qE 'key_|keyboard space' "$out/README.txt" && readable=yes
# Where the client never started, the server's own record says why: how
# it stopped and its last lines, a sanitizer's report among them.
if [ ! -f "$out/client.log" ]; then
    echo "the client never started; the launcher ended $status; the server's log ends:"
    tail -n 20 "$out/server.log" 2>/dev/null | cut -c1-400
fi
# Nothing in it, the logs of the run among it, tells whose machine built it. A
# development program's debugging information does, on every line, and goes
# first, as from Studio's package (tools/package_studio.sh); a shipping one has
# none.
clean=no
find "$out" -maxdepth 1 -type f -perm -u+x -exec strip -S {} +
python3 "$(dirname "$0")/../../../tools/build_paths.py" "$out" && clean=yes
echo "export: keys $(ls "$out/library/keys" | tr '\n' ' ')fonts read $(field client.log fontsRead)," \
    "admitted $(field client.log admitted), frames shown $(field client.log framesShown)," \
    "titled: $titled, icons: ${icons:-none}," \
    "client stopped $(stopped client.log exit), server stopped $(stopped server.log exit)," \
    "the launcher's code the client's: $same, controls readable: $readable, tells no build folder: $clean"
