#!/usr/bin/env bash
# The launcher plays a game as a standalone export does: it starts
# the dedicated server and the client side by side (here a bots process with one
# bot, which awaits the server's fingerprint, plays for eight seconds and ends),
# and then asks the server to stop. A copy of the game plays beside it, and
# a second start of the same one says that it is running. Prints the clients'
# logs, the servers', and the launchers' exit codes. Run from the repository root.
#
#   launched.sh <rawframe-play> <rawframe-server> <rawframe-bots> <game>
set -euo pipefail

play="$1"
server="$2"
bots="$3"
# Paths as the programs under test read them: Git's bash on Windows names
# D:/a as /d/a, which only its own tools understand.
native() {
    if command -v cygpath >/dev/null 2>&1; then cygpath -m "$1"; else printf '%s\n' "$1"; fi
}
game="$(native "$PWD")/$4"
work="$(native "$(mktemp -d)")"
trap 'rm -rf "$work"' EXIT

# A port nothing holds right now.
port="$(python3 "$(dirname "$0")/../../../tools/free_port.py")"

# Every path in the three files is under their directory.
cat >"$work/server.conf" <<CONF
host.iteration_rate = 120
world.tick_rate = 60
kest.game = $game
network.quic.self_signed = true
network.quic.fingerprint_file = fingerprint
replication.endpoint = 127.0.0.1:$port
CONF
cat >"$work/client.conf" <<CONF
host.maximum_iterations = 960
host.iteration_rate = 120
kest.game = $game
kest.plan_only = true
network.quic.pin_file = fingerprint
bots.count = 1
bots.endpoint = 127.0.0.1:$port
CONF
cat >"$work/play.conf" <<CONF
play.server = $(native "$server")
play.server_config = server.conf
play.server_log = server.log
play.client = $(native "$bots")
play.client_config = client.conf
play.client_log = client.log
CONF
echo "play.free_port = true" >>"$work/play.conf"
mkdir "$work/copy"
cp "$work"/*.conf "$work/copy/"
# Its server keeps a save, and so the port the files name.
printf '%s\n' "save.directory = save" "save.namespace = 72756e6e657273000000000000000001" >>"$work/copy/server.conf"

"$play" --config "$work/play.conf" &
playing=$!
"$play" --config "$work/copy/play.conf" &
beside=$!
for _ in $(seq 200); do
    [ -e "$work/client.log" ] && break
    sleep 0.05
done
again=0
"$play" --config "$work/play.conf" 2>"$work/again.txt" || again=$?
status=0
wait "$playing" || status=$?
copy=0
wait "$beside" || copy=$?
cat "$work/client.log" "$work/server.log" "$work/copy/client.log" "$work/copy/server.log" "$work/again.txt"
kept=moved
grep -q "\"endpoint\":\"127.0.0.1:$port\"" "$work/copy/server.log" && kept=kept
grep -q "\"endpoint\":\"127.0.0.1:$port\"" "$work/server.log" && kept=shared
echo "play: exit $status, a copy $copy, its port $kept, started again $again"
