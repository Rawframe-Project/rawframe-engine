#!/usr/bin/env bash
# The launcher plays a game as a standalone export does: it starts
# the dedicated server and the client side by side (here a bots process with one
# bot, which awaits the server's fingerprint, plays for eight seconds and ends),
# and then asks the server to stop. It is started twice at once, as a player's
# double click too many does. Prints the clients' logs, the
# servers', and the launchers' exit codes. Run from the repository root.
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
# A second start of the same game beside the first, each on a port of its own.
sed -e 's/client\.log/second-client.log/; s/server\.log/second-server.log/' "$work/play.conf" >"$work/second.conf"
echo "play.free_port = true" | tee -a "$work/play.conf" >>"$work/second.conf"

second=0
"$play" --config "$work/second.conf" &
beside=$!
status=0
"$play" --config "$work/play.conf" || status=$?
wait "$beside" || second=$?
cat "$work/client.log" "$work/server.log" "$work/second-client.log" "$work/second-server.log"
echo "play: exit $status and $second"
