#!/usr/bin/env bash
# What a player is told where the game ends by itself and nobody reads what the
# launcher writes: a client that ends with a fault, a server that never listens,
# and a machine with no room for the launcher's own folder, each in the language
# the player's system has. A stand-in for zenity keeps the words. Needs a
# display, as the box itself does.
#
#   told.sh <rawframe-play>
set -euo pipefail

play="$1"
work="$(mktemp -d)"
trap 'rm -rf "$work"' EXIT
mkdir "$work/bin"
cat >"$work/bin/zenity" <<ZENITY
#!/bin/sh
printf '%s\n' "\$@" >>"$work/told"
[ -e "$work/again" ] && rm "$work/again" && "$play" --config "$work/play.conf" 2>/dev/null
exit 0
ZENITY
cat >"$work/wait" <<'WAIT'
#!/bin/sh
exec sleep 20
WAIT
printf '#!/bin/sh\nexit 7\n' >"$work/fail"
chmod +x "$work/bin/zenity" "$work/wait" "$work/fail"
touch "$work/server.conf" "$work/client.conf"

told() {
    cat >"$work/play.conf" <<CONF
play.server = $2
play.server_config = server.conf
play.client = $3
play.client_config = client.conf
play.client_log = client.log
play.title = Runners
play.says = true
play.grace_ms = 100
CONF
    rm -f "$work/told"
    LC_ALL="$1" PATH="$work/bin:$PATH" "$play" --config "$work/play.conf" 2>"$work/said" && return 1
    tr '\n' ' ' <"$work/told" | sed "s#$work/##g"
    echo
}
told tr_TR.UTF-8 "$work/wait" "$work/fail"
told de_DE.UTF-8 "$work/fail" "$work/wait"
# A second start while its box is open: held up by nothing, told the same.
touch "$work/again"
TMPDIR="$work/none" told fr_FR.UTF-8 "$work/wait" "$work/wait"
