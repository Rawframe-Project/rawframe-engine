#!/usr/bin/env bash
# Cooks a game (cooked.sh) and draws it (drawn.py), one test, so that a machine
# without the shader toolchain skips both.
#
# usage: cooked_drawn.sh <rawframe-cook> <sources> <content> <cache> <python> <drawn.py's arguments>
set -euo pipefail

here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
code=0
bash "$here/cooked.sh" "$1" "$2" "$3" "$4" || code=$?
[ "$code" -ne 77 ] || exit 0
[ "$code" -eq 0 ] || exit "$code"
exec "$5" "$here/drawn.py" "${@:6}"
