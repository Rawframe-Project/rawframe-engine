#!/usr/bin/env bash
# A dedicated server playing a game (runners unless named), and a client
# whose player joins it from a real window drawn on the one device,
# while the screen is watched: prints every log and how many pixels the screen lit at most. A
# machine with no adapter the configuration allows skips, unless
# RAWFRAME_REQUIRE_GPU is set, as the check sets it where lavapipe is.
# Run under an X server whose root window is black (Xvfb -br), from the
# repository root.
#
# Its window is resized to 800 by 600 once the screen is lit. The client is
# asked to stop once it said it made the frames its settings name
# (`render.tell_frames`), and has run five seconds at least: a loaded
# machine takes longer over them, and its iterations only bound it.
#
# usage: drawn.sh <rawframe-server> <rawframe-client> <client settings>
#                 [game] [server settings] [bots]
#
# [bots], none unless given, play beside the client's own player in its
# process: flat players beside one on a headset.
set -uo pipefail

here="$(dirname "$0")"
log="$(mktemp)"
work="$(mktemp -d)"
trap 'rm -rf "$log" "$work"' EXIT
RAWFRAME_PLAY_WORK="$work" bash "$here/../../bots/tests/play.sh" "$1" "$2" "${6:-0}" 1 36000 "${4:-games/runners/runners.game}" "${5:-/dev/null}" "$3" \
    >"$log" 2>&1 &
play=$!
(
    began=""
    while kill -0 "$play" 2>/dev/null; do
        if [ -s "$work/bots-1.pid" ]; then
            began="${began:-$SECONDS}"
            # Without a device, or after a frame that failed, nothing more
            # is drawn to wait for.
            if grep -qsE '"device_unavailable"|"code":"(frame|scene_drawing|drawing)_failed"' "$work/bots-1.log" ||
                { [ $((SECONDS - began)) -ge 5 ] && grep -qs '"code":"frames_made"' "$work/bots-1.log"; }; then
                kill -INT "$(cat "$work/bots-1.pid")" 2>/dev/null
                break
            fi
        fi
        sleep 0.2
    done
) &
watcher=$!
python3 "$here/screen.py" "$play" "" 800x600
wait "$play"
status=$?
kill "$watcher" 2>/dev/null
wait "$watcher" 2>/dev/null
if grep -q '"device_unavailable"' "$log" && [ -z "${RAWFRAME_REQUIRE_GPU:-}" ]; then
    echo "skip: no device"
    exit 0
fi
cat "$log"
exit "$status"
