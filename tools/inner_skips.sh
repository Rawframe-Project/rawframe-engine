#!/usr/bin/env bash
# Names what the tests of a tree's last run skipped inside themselves. A case
# that skips itself passes, so what a machine lacks shows here and nowhere else.
#
#   tools/inner_skips.sh <build tree>
set -euo pipefail
# Bytes, since macOS's tr ends at one that is no UTF-8.
export LC_ALL=C

log="${1:?usage: tools/inner_skips.sh <build tree>}/Testing/Temporary/LastTest.log"
if [ ! -f "$log" ]; then
    echo "   no test has run in this tree"
    exit 0
fi
tr -d '\r' <"$log" | { grep -oE '^ *skip(ped)?: .*' || true; } | sed 's/^ *//' | sort | uniq -c |
    sed 's/^ */   skipped inside a test: /'
