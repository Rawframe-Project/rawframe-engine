#!/usr/bin/env bash
# What the server says on a processor without AVX2: played by QEMU as an Intel
# Nehalem of 2008 it ends at once and names the processor and what it lacks. As a
# Haswell, the first with both, it gets past that and asks for its configuration.
#
#   old_processor.sh <rawframe-server>
set -euo pipefail

server="$1"
as() {
    local code=0
    timeout 60 qemu-x86_64 -cpu "$1" "$server" --config /nowhere/server.conf 2>&1 || code=$?
    echo "ends with $code"
}
old="$(as Nehalem)"
new="$(as Haswell)"
printf 'Nehalem: %s\nHaswell: %s\n' "$old" "$new"
[[ "$old" == *"Nehalem"*"lacks AVX2 and FMA"*"ends with 78" ]]
[[ "$new" == *"cannot read the configuration file"*"ends with 64" ]]
