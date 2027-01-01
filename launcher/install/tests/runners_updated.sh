#!/usr/bin/env bash
# A player's library updated from a publisher's mirror, as a
# launcher would, and played from the library alone, which plays the
# Composition it has active: runners' cooked content is packed
# twice, as 0.1.0 and 0.2.0, each signed and added to the mirror with its
# Composition. The player's library, the publisher's key set pinned, is
# updated to 0.1.0 and plays from it; updated to 0.2.0, whose resources are the same, it fetches
# no blob; rolled back, it plays 0.1.0 again with the mirror gone; a blob
# that rots is healed from the mirror; and collect removes nothing either
# kept Composition needs. Then the same mirror, served over HTTPS by a web
# server whose certificate a test authority signed, updates a second
# library to the same blobs, once that authority is trusted and not before.
# Last, the publisher releases each on the stable channel,
# and a third library follows it: through a release, past a replayed
# pointer and one signed by a key it does not pin, both refused, to a
# rollback, and past a game that an engine to come built, after which it plays.
#
# usage: runners_updated.sh <rawframe-install> <rawframe-build> <rawframe-arena> <repository> <cooked content> <work directory>
#                           <rawframe-build of an engine to come>
set -euo pipefail

install=$1
build=$2
arena=$3
repository=$4
cooked=$5
work=$6
to_come=$7

rm -rf "$work"
mkdir -p "$work/elsewhere"
game=$(sed -n 's/.*"resourceId": "\([0-9a-f]*\)".*/\1/p' "$repository/games/runners/runners.game.rfmeta")
mirror=$work/mirror
player=$work/player
kid=$("$build" key rawframe "$work/keys" | cut -d' ' -f2)
mkdir -p "$mirror/keys" "$player/keys"
cp "$work/keys/rawframe.keys" "$mirror/keys/"
cp "$work/keys/rawframe.keys" "$player/keys/"

publish() {
    "$build" "$cooked" "$work/build-$1" rawframe/runners "$1" linux x86_64 client build.development tool \
        "$work/keys/$kid.key" >/dev/null
    local root
    root=$("$build" install "$work/build-$1" "$mirror" | cut -d' ' -f2)
    "$build" compose "$mirror" "$root" tool "$work/$1.composition" >/dev/null
}
publish 0.1.0
publish 0.2.0

active() {
    "$install" status "$player" | awk '$1 == "active" { print $3 }'
}

play() {
    cat >"$work/arena.conf" <<CONF
host.maximum_iterations = 240
host.iteration_rate = 120
world.tick_rate = 60
# What is played only shows the Composition opened; a machine loaded by
# other work makes a debug tree's World fall behind for longer than its
# overload limit, which is no update's fault.
world.overload_ms = 0
kest.game_resource = $game
content.library = $player
network.loopback.latency_ms = 10
replication.endpoint = arena
bots.count = 2
bots.endpoint = arena
CONF
    (cd "$work/elsewhere" && "$arena" --config "$work/arena.conf" >"$work/log.ndjson" 2>"$work/errors.txt")
    # The library alone names the Composition: the one active.
    grep -q "\"code\":\"composition_opened\".*\"composition\":\"sha256:$(basename "$(active)")\"" "$work/log.ndjson"
}

"$install" update "$player" "$work/0.1.0.composition" "$mirror" | tee "$work/first.txt"
grep -q 'fetched [1-9][0-9]* blobs' "$work/first.txt"
play

# The same resources under another version: a new Build, no new blob.
"$install" update "$player" "$work/0.2.0.composition" "$mirror" | tee "$work/second.txt"
grep -q 'fetched 0 blobs' "$work/second.txt"
test "$("$install" status "$player" | grep -c '^retained ')" -eq 1

# Back to 0.1.0 with nothing to fetch from.
mv "$mirror" "$work/away"
"$install" rollback "$player"
play
mv "$work/away" "$mirror"

# A blob that rots is fetched again.
rotten=$(find "$player/sha256" -type f | sort | head -n 1)
printf 'rotted' >"$rotten"
"$install" heal "$player" "$mirror" | tee "$work/healed.txt"
grep -q 'fetched 1 blobs, [0-9]* bytes, healed 1' "$work/healed.txt"
"$install" collect "$player" | tee "$work/collected.txt"
grep -q 'collected 0 blobs' "$work/collected.txt"
play

# Over HTTPS: a test authority signs a certificate for localhost and
# 127.0.0.1, and a web server serves the mirror with it. Both are valid from
# a fixed day long past, not from the second they are signed: a machine's
# clock may be set back a few seconds while the test runs (one setting it
# from an HTTPS Date header did), and a certificate signed in the
# second before is then not yet valid. `openssl ca` dates them, which every
# OpenSSL and LibreSSL the tests run with can.
keys=$work/authority
mkdir -p "$keys"
# Git Bash would read the subjects as paths.
export MSYS2_ARG_CONV_EXCL='/CN='
cat >"$keys/ca.cnf" <<'CNF'
[ca]
default_ca = test
[test]
database = index.txt
new_certs_dir = .
serial = serial
default_md = sha256
policy = anything
copy_extensions = copy
unique_subject = no
[anything]
commonName = supplied
[authority]
basicConstraints = critical, CA:true
keyUsage = critical, keyCertSign, cRLSign
subjectKeyIdentifier = hash
[server]
basicConstraints = CA:false
subjectAltName = DNS:localhost, IP:127.0.0.1
authorityKeyIdentifier = keyid
CNF
(
    cd "$keys"
    : >index.txt
    echo 01 >serial
    openssl req -new -newkey rsa:2048 -nodes -subj /CN=rawframe-test-authority \
        -keyout authority.key -out authority.csr 2>/dev/null
    openssl ca -batch -notext -config ca.cnf -selfsign -keyfile authority.key -in authority.csr -extensions authority \
        -startdate 20200101000000Z -enddate 20991231235959Z -out authority.pem 2>/dev/null
    openssl req -new -newkey rsa:2048 -nodes -subj /CN=localhost -keyout server.key -out server.csr 2>/dev/null
    openssl ca -batch -notext -config ca.cnf -cert authority.pem -keyfile authority.key -in server.csr -extensions server \
        -startdate 20200101000000Z -enddate 20991231235959Z -out server.pem 2>/dev/null
)
python=${PYTHON:-$(command -v python3 || command -v python)}
"$python" "$(dirname "$0")/serve_mirror.py" "$mirror" "$keys" "$work/port" 2>"$work/serve.txt" &
server=$!
trap 'kill "$server" 2>/dev/null || true' EXIT
for _ in $(seq 300); do
    [ -s "$work/port" ] && break
    if ! kill -0 "$server" 2>/dev/null; then
        cat "$work/serve.txt"
        echo "the mirror's web server ended before it listened"
        exit 1
    fi
    sleep 0.1
done
port=$(cat "$work/port")
fetched=$work/fetched
mkdir -p "$fetched/keys"
cp "$work/keys/rawframe.keys" "$fetched/keys/"

# Not trusting the test authority, the update is refused and changes nothing.
if "$install" update "$fetched" "$work/0.1.0.composition" "https://localhost:$port" 2>"$work/untrusted.txt"; then
    echo "an update from a server no trusted authority vouches for went through"
    exit 1
fi
grep -q 'not trusted for the host' "$work/untrusted.txt"
test -z "$("$install" status "$fetched")"

# Trusting it, the library fetches what the first did, by name and then by
# address, and holds the same blobs as the library updated from disk.
"$install" update "$fetched" "$work/0.1.0.composition" "https://localhost:$port/" \
    --authorities "$keys/authority.pem" | tee "$work/fetched.txt"
test "$(cut -d, -f1 "$work/fetched.txt")" = "$(cut -d, -f1 "$work/first.txt")"
"$install" update "$fetched" "$work/0.2.0.composition" "https://127.0.0.1:$port" \
    --authorities "$keys/authority.pem" | tee "$work/fetched-again.txt"
grep -q 'fetched 0 blobs' "$work/fetched-again.txt"
diff -r "$player/sha256" "$fetched/sha256"
player=$fetched
play

# Channels: the publisher releases 0.1.0 on stable, and a
# third library follows it over HTTPS; then 0.2.0, which it follows with
# nothing to fetch.
over=("https://localhost:$port" --authorities "$keys/authority.pem")
"$build" release "$mirror" "$work/0.1.0.composition" 0.1.0 stable "$work/keys/$kid.key" | tee "$work/release-1.txt"
first_release=$(awk '{ print $2 }' "$work/release-1.txt")
followed=$work/followed
mkdir -p "$followed/keys"
cp "$work/keys/rawframe.keys" "$followed/keys/"
"$install" follow "$followed" rawframe/runners stable "${over[@]}" | tee "$work/follow-1.txt"
grep -q "followed rawframe/runners stable to 0.1.0, release $first_release, sequence 1" "$work/follow-1.txt"
cp -R "$mirror/channels" "$work/replay"
"$build" release "$mirror" "$work/0.2.0.composition" 0.2.0 stable "$work/keys/$kid.key"
"$install" follow "$followed" rawframe/runners stable "${over[@]}" | tee "$work/follow-2.txt"
grep -q "to 0.2.0, .*sequence 2" "$work/follow-2.txt"
grep -q 'fetched 0 blobs' "$work/follow-2.txt"
# The same pointer again is current, and changes nothing.
"$install" follow "$followed" rawframe/runners stable "${over[@]}" | tee "$work/follow-current.txt"
grep -q "^current rawframe/runners stable, release .*, sequence 2$" "$work/follow-current.txt"
# The first pointer served again is a replay, and changes nothing.
mv "$mirror/channels" "$work/current"
cp -R "$work/replay" "$mirror/channels"
if "$install" follow "$followed" rawframe/runners stable "${over[@]}" 2>"$work/replayed.txt"; then
    echo "a replayed channel pointer was followed"
    exit 1
fi
grep -q 'a replay' "$work/replayed.txt"
rm -r "$mirror/channels"
cp -R "$work/current" "$mirror/channels"
# A pointer signed by a key the library does not pin is refused.
"$build" key rawframe "$work/other" >/dev/null
other=$(ls "$work/other"/*.key)
"$build" point "$mirror" rawframe/runners stable "$first_release" "$other" >/dev/null
if "$install" follow "$followed" rawframe/runners stable "${over[@]}" 2>"$work/unsigned.txt"; then
    echo "a channel pointer signed by an unknown key was followed"
    exit 1
fi
rm -r "$mirror/channels"
cp -R "$work/current" "$mirror/channels"
# A rollback: stable points back at 0.1.0 under a higher sequence.
"$build" point "$mirror" rawframe/runners stable "$first_release" "$work/keys/$kid.key"
"$install" follow "$followed" rawframe/runners stable "${over[@]}" | tee "$work/follow-3.txt"
grep -q "to 0.1.0, release $first_release, sequence 3" "$work/follow-3.txt"
# A game that an engine to come built: this one's folders stay with the last of
# theirs, on the pointer of their own and on stable, and say that there is more.
cp -R "$mirror/channels/rawframe/runners/stable" "$work/stable-before"
"$to_come" "$cooked" "$work/build-3" rawframe/runners 0.3.0 linux x86_64 client build.development tool \
    "$work/keys/$kid.key"
third=$("$to_come" install "$work/build-3" "$mirror" | cut -d' ' -f2)
"$to_come" compose "$mirror" "$third" tool "$work/0.3.0.composition"
"$to_come" release "$mirror" "$work/0.3.0.composition" 0.3.0 stable "$work/keys/$kid.key" 2>"$work/moved.txt"
grep -q 'for folders exported with engine 99.0.0, .*stable itself stays at' "$work/moved.txt"
cmp "$work/stable-before" "$mirror/channels/rawframe/runners/stable"
code=0
"$install" follow "$followed" rawframe/runners stable "${over[@]}" >"$work/newer.txt" || code=$?
cat "$work/newer.txt"
test "$code" = 3
grep -q "^current rawframe/runners stable, release $first_release, sequence 3$" "$work/newer.txt"
grep -q "^newer engine 99.0.0, sequence 4$" "$work/newer.txt"
# With that pointer there and not to be read, nothing is released: the next would
# take its number again.
newer=$mirror/channels/rawframe/runners/stable.engine/99.0.0
mv "$newer" "$work/newer-pointer"
: >"$newer"
if "$build" release "$mirror" "$work/0.2.0.composition" 0.2.1 stable "$work/keys/$kid.key" 2>"$work/unread.txt"; then
    echo "released past a pointer that cannot be read"
    exit 1
fi
grep -q 'stable.engine.99.0.0 cannot be read' "$work/unread.txt"
mv -f "$work/newer-pointer" "$newer"
# What a system leaves in a folder is no pointer, and stops nobody.
: >"$(dirname "$newer")/.DS_Store"
# And a mend for this engine's folders after that, past every other sequence.
"$build" release "$mirror" "$work/0.2.0.composition" 0.2.1 stable "$work/keys/$kid.key"
"$install" follow "$followed" rawframe/runners stable "${over[@]}" >"$work/mended.txt" || true
grep -q "to 0.2.1, .*sequence 5" "$work/mended.txt"
grep -q "^newer engine 99.0.0, sequence 4$" "$work/mended.txt"
player=$followed
play
echo "runners updated, rolled back, healed, and played from the player's library, fetched over HTTPS," \
    "and followed on a channel through a release, a replay, an unknown key, a rollback, and a newer engine"
