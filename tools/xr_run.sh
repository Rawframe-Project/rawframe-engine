#!/usr/bin/env bash
# Runs a command against an OpenXR runtime of its own: Monado's
# service, headless (its null compositor, which shows nothing, its
# simulated headset, and a simulated simple controller in each hand),
# in a runtime directory of its own, so tests started at the same moment
# never share a service; its manifest named in RAWFRAME_XR_RUNTIME for
# tests that name it themselves, as a game names one in `xr.runtime`
# (the loader's own XR_RUNTIME_JSON is never trusted); and
# RAWFRAME_REQUIRE_XR set, so a test that finds no runtime fails instead of
# skipping. The service reads its standard input to quit, so it is given a
# pipe held open until the command ends. Vulkan is the caller's: the check's lavapipe
# (VK_DRIVER_FILES).
#
# With --hands, Monado runs its remote driver instead: Valve Index
# controllers that <program> places and presses over a socket, started
# beside the command with the port the driver listens on and a file to
# write once its first state is written, so a test presses what the
# simulated controllers never do. The command starts after that
# file, never on the driver's own first state.
#
# usage: xr_run.sh [--hands <program>] <command> [<argument>...]
set -uo pipefail

hands=""
if [ "${1:-}" = "--hands" ]; then
    hands="$2"
    shift 2
fi

manifest=""
for each in /usr/share/openxr/1/openxr_monado.json /usr/local/share/openxr/1/openxr_monado.json; do
    [ -f "$each" ] && manifest="$each" && break
done
if [ -z "$manifest" ] || ! command -v monado-service >/dev/null; then
    echo "xr_run.sh: Monado is not installed" >&2
    exit 1
fi
place="$(mktemp -d)"
service=""
driver=""
trap 'exec 4>&-; [ -z "$driver" ] || kill "$driver" 2>/dev/null; [ -z "$service" ] || { kill "$service" 2>/dev/null; wait "$service" 2>/dev/null; }; rm -rf "$place"' EXIT
chmod 700 "$place"
mkfifo "$place/input"
# Monado's settings are its own here, never the user's.
mkdir -p "$place/config/monado"
export XDG_RUNTIME_DIR="$place" XDG_CONFIG_HOME="$place/config" RAWFRAME_XR_RUNTIME="$manifest" XRT_COMPOSITOR_NULL=1
if [ -n "$hands" ]; then
    port="$(python3 -c 'import socket; s = socket.socket(); s.bind(("127.0.0.1", 0)); print(s.getsockname()[1])')"
    printf '{"active": "remote", "remote": {"version": 0, "port": %s}}\n' "$port" >"$place/config/monado/config_v0.json"
else
    export SIMULATED_ENABLE=1 SIMULATED_LEFT=simple SIMULATED_RIGHT=simple
fi
# A service makes the memory it shares with its clients under one name for the
# whole machine and drops the name at once, so two that start at the same
# moment may hold the same memory, and each then writes its devices over the
# other's. They start one at a time: its socket is there once its memory is
# its own. Only this script holds the lock, never the service.
exec 5>"${TMPDIR:-/tmp}/rawframe-monado.lock"
flock 5
monado-service <"$place/input" >"$place/service.log" 2>&1 5>&- &
service=$!
exec 4>"$place/input"
for _ in $(seq 1 400); do
    [ -S "$place/monado_comp_ipc" ] && break
    if ! kill -0 "$service" 2>/dev/null; then
        echo "xr_run.sh: Monado's service did not start" >&2
        cat "$place/service.log" >&2
        exit 1
    fi
    sleep 0.05
done
exec 5>&-
if [ -n "$hands" ]; then
    python3 "$hands" "$port" "$place/hands.ready" &
    driver=$!
    for _ in $(seq 1 400); do
        [ -e "$place/hands.ready" ] && break
        if ! kill -0 "$driver" 2>/dev/null; then
            echo "xr_run.sh: $hands ended before its first state" >&2
            exit 1
        fi
        sleep 0.05
    done
fi
RAWFRAME_REQUIRE_XR=1 "$@"
status=$?
[ "$status" -eq 0 ] || { echo "== Monado's service" >&2; tail -20 "$place/service.log" >&2; }
exit "$status"
