#!/usr/bin/env bash
# Runners' players keep their scores between visits (the per-player
# scope): two bots play as the sessions runner-0 and runner-1, and each is
# kept when the arena stops; the next arena gives each their save as they
# join. A reader of the test's own finds each player's slot by the identity
# its session derives, checks the save, and that no score went back. Run
# from the repository root.
#
#   players_saved.sh <rawframe-arena>
set -euo pipefail

arena="$1"
# Paths as the programs under test read them: Git's bash on Windows names
# D:/a as /d/a, which only its own tools understand.
native() {
    if command -v cygpath >/dev/null 2>&1; then cygpath -m "$1"; else printf '%s\n' "$1"; fi
}
here="$(native "$PWD")"
work="$(native "$(mktemp -d)")"
trap 'rm -rf "$work"' EXIT

cat >"$work/arena.conf" <<CONF
host.maximum_iterations = 120
host.iteration_rate = 120
world.tick_rate = 60
kest.game = $here/games/runners/runners.game
network.loopback.latency_ms = 10
replication.endpoint = arena
bots.count = 2
bots.endpoint = arena
bots.session = runner
save.directory = $work/saves
save.namespace = 72756e6e657273000000000000000001
# What is checked is what the run did, not how fast a loaded machine
# ticks: stopped as overloaded, the script ends before it.
world.degraded_ms = 600000
world.overload_ms = 0
# Saves kept as it stops are synced to a disk a loaded machine shares.
host.shutdown_budget_ms = 30000
CONF

# Each player's shots as kept, after checking the save and its slot.
shots() {
    python3 - "$work/saves" <<'PY'
import hashlib, struct, sys
out = []
for n in range(2):
    identity = hashlib.sha256(b"rawframe.player.identity.v1" + b"runner-%d" % n).digest()[:16]
    data = open("%s/p-%s.rfsave" % (sys.argv[1], identity.hex()), "rb").read()
    body, digest = data[:-32], data[-32:]
    assert hashlib.sha256(body).digest() == digest, "digest"
    assert struct.unpack_from("<I", body, 8)[0] == 2
    at = 8 + 4 + 16
    length = struct.unpack_from("<H", body, at)[0]
    assert body[at + 2:at + 2 + length] == b"runner"
    at += 2 + length
    assert struct.unpack_from("<I", body, at)[0] == 1
    at += 4 + 16 + 8
    size, fields = struct.unpack_from("<IH", body, at)
    assert (size, fields) == (16, 4)
    at += 6
    described = []
    for _ in range(fields):
        length = body[at]
        name = body[at + 1:at + 1 + length]
        offset, kind = struct.unpack_from("<IB", body, at + 1 + length)
        described.append((name, offset, kind))
        at += 1 + length + 5
    assert described == [(b"shots", 0, 3), (b"hits", 4, 3), (b"cooldown", 8, 3), (b"taken", 12, 3)], described
    assert struct.unpack_from("<I", body, at)[0] == 1
    at += 4
    assert body[at:at + 16] == struct.pack("<QQ", *struct.unpack(">QQ", identity)), "identity"
    at += 16
    assert struct.unpack_from("<Q", body, at)[0] == 1
    at += 8
    shots, hits, cooldown, taken = struct.unpack_from("<iiii", body, at)
    assert at + 16 == len(body), "trailing"
    out.append(shots)
print(" ".join(map(str, out)))
PY
}

(cd . && "$arena" --config "$work/arena.conf" >"$work/first.log")
[ "$(grep -c '"code":"save_kept".*"slot":"p-' "$work/first.log")" -eq 2 ]
first=$(shots)
"$arena" --config "$work/arena.conf" >"$work/second.log"
[ "$(grep -c '"code":"player_save_loaded"' "$work/second.log")" -eq 2 ]
second=$(shots)
echo "shots $first, then $second"
read -r a0 a1 <<<"$first"
read -r b0 b1 <<<"$second"
[ "$b0" -ge "$a0" ]
[ "$b1" -ge "$a1" ]

# One's save there and not to be opened, by its rights on Windows and elsewhere,
# where root reads anything, as a link to itself: they are turned away, ask
# again each second, and come in with it as soon as it can be read. Neither way
# is it gone for a moment, or they would begin anew.
one=$(ls "$work"/saves/p-*.rfsave | head -1)
if command -v icacls >/dev/null 2>&1; then
    shut() { icacls "$one" //deny '*S-1-1-0:(RD)' >/dev/null; }
    opened() { icacls "$one" //remove:d '*S-1-1-0' >/dev/null; }
else
    shut() { mv "$one" "$work/aside" && ln -s "$(basename "$one")" "$one"; }
    opened() { mv -f "$work/aside" "$one"; }
fi
shut
sed 's/^host.maximum_iterations = .*/host.maximum_iterations = 600/' "$work/arena.conf" >"$work/longer.conf"
"$arena" --config "$work/longer.conf" >"$work/third.log" &
arena_runs=$!
for _ in $(seq 200); do
    grep -q '"code":"player_save_unread"' "$work/third.log" && break
    sleep 0.02
done
opened
wait "$arena_runs"
[ "$(grep -c '"code":"player_save_unread"' "$work/third.log")" -eq 1 ]
[ "$(grep -c '"code":"player_save_loaded"' "$work/third.log")" -eq 2 ]
if grep '"code":"player_save_refused"' "$work/third.log"; then exit 1; fi
echo "players kept across runs"
