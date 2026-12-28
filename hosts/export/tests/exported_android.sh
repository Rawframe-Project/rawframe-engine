#!/usr/bin/env bash
# A game exported for Android, shown on this machine: the package's
# client configuration pins the identity the exported server holds, and the
# exported server, started as it was written, admits a bot that plays from
# the package's own library with the package's pin, reaching the server on
# this machine's loopback in place of the address a phone would use. Prints
# one summary line.
#
#   exported_android.sh <rawframe-export> <rawframe-cook> <rawframe-build>
#                       <rawframe-server> <rawframe-bots> <game directory> <output>
#                       [ios]
#
# Given ios, the game is exported for iOS the same way, with
# `--ios-client` naming a stand-in for the iOS build's client bundle, which
# is not built here: the application made from it carries the game, and its
# Info.plist names it by the publisher and the game.
set -uo pipefail

export_tool="$1"
cook="$2"
build="$3"
server="$4"
bots="$5"
out="$7"
target_name="${8:-android}"
rm -rf "$out" "$out.client" "$out.game"
# The game with an HRTF set beside its sounds, whose license goes along.
game="$out.game/$(basename "$6")"
mkdir -p "$out.game"
cp -R "$6" "$game"
cp "$(dirname "$0")/../../../third_party/maul-audio/data/hrtf/sadie2-ku100-48k.maudhrtf" "$game/ears.maudhrtf"
printf '{\n  "schema": 1,\n  "resourceId": "9d1c5a0b7e2f43868a15c0de4b7793f1",\n  "importer": "rawframe.hrtf"\n}\n' \
    >"$game/ears.maudhrtf.rfmeta"
client=()
if [ "$target_name" = ios ]; then
    mkdir -p "$out.client/rawframe-client.app"
    printf '<plist><dict><key>CFBundleIdentifier</key><string>dev.rawframe.client</string>
<key>CFBundleName</key><string>Rawframe</string></dict></plist>\n' >"$out.client/rawframe-client.app/Info.plist"
    printf 'stand-in\n' >"$out.client/rawframe-client.app/rawframe-client"
    printf '=== Stand-in ===\n\nits terms\n' >"$out.client/rawframe-client.app/rawframe-client.licenses.txt"
    client=(--ios-client "$out.client/rawframe-client.app")
fi
# A port nothing holds: the check's trees run this test at once, and a
# game's own port is one, so a bot could reach another tree's server.
port="$(python3 "$(dirname "$0")/../../../tools/free_port.py")"
"$export_tool" "$game" "$out" --target "$target_name" --address 10.0.2.2 --port "$port" --cook "$cook" \
    --build "$build" --server "$server" ${client[@]+"${client[@]}"} || exit 1
site="$out/$target_name/game"
pin=$(sed -n 's/^network.quic.pin = //p' "$site/client.conf")
held=$(openssl x509 -in "$out/server/identity.pem" -outform der | sha256sum | cut -d' ' -f1)
pinned=no
[ -n "$pin" ] && [ "$pin" = "$held" ] && pinned=yes
target=$(grep -o '"target":"[a-z]*"' "$out/export.receipt")

# Bounded to half a minute of iterations as well, so it ends where it
# cannot be asked to (an interrupt from Git's bash on Windows).
printf 'host.maximum_iterations = 3600\n' >>"$out/server/server.conf"
(cd "$out/server" && exec ./rawframe-server --config server.conf) >"$out/server.log" 2>&1 &
served=$!
for _ in $(seq 200); do
    grep -q '"code":"listening"' "$out/server.log" 2>/dev/null && break
    sleep 0.05
done
# The package's configuration, but for where the server is and how long the
# bot plays.
sed -e "s/^bots.endpoint = .*/bots.endpoint = 127.0.0.1:$port/" -e '/^bots.player/d' -e '/^render\./d' \
    -e '/^audio\./d' -e '/^scene\./d' -e '/^window\./d' "$site/client.conf" >"$site/bots.conf"
printf 'host.maximum_iterations = 360\nbots.count = 1\n' >>"$site/bots.conf"
"$bots" --config "$site/bots.conf" >"$out/bots.log" 2>&1
kill -INT "$served" 2>/dev/null
wait "$served"
admitted=$(grep -o '"admitted":[0-9]*' "$out/bots.log" | head -1 | cut -d: -f2)
application=""
if [ "$target_name" = ios ]; then
    made="$out/ios/$(basename "$game").app"
    application=", application $(grep -o '<string>local[.][a-z]*</string>' "$made/Info.plist")"
    cmp -s "$made/game/client.conf" "$out/ios/game/client.conf" && application="$application carrying the game"
fi
# What the package holds is named in it: the engine, the game's own notices, its
# HRTF set, and the libraries of the programs exported, those alone.
licenses=yes
for each in "Built with Rawframe" "SIL OPEN FONT LICENSE" "=== SADIE II D1 (KU100), 48 kHz ===" \
    "Copyright 2018 University of York" "TERMS AND CONDITIONS FOR USE" "=== Kest ===" "=== OpenSSL ==="; do
    grep -q "$each" "$site/LICENSES.txt" || licenses="no $each"
done
grep -q "=== cgltf ===" "$site/LICENSES.txt" && licenses="cgltf, which none of them links"
if [ "$target_name" = ios ] && ! grep -q "its terms" "$made/game/LICENSES.txt"; then
    licenses="none of the client's"
fi
if [ "$target_name" = android ] && ! grep -q "librawframe_client.so.licenses.txt" "$site/LICENSES.txt"; then
    licenses="not told that the client's are missing"
fi
cmp -s "$out/LICENSES.txt" "$site/LICENSES.txt" || licenses="no copy beside the package"
cmp -s "$out/LICENSES.txt" "$out/server/LICENSES.txt" || licenses="no copy beside the server"
echo "$target_name export: $target, pinned to the server's identity: $pinned, admitted ${admitted:-0}$application," \
    "licenses: $licenses"
