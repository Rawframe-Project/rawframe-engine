#!/usr/bin/env bash
# Cooks a game some of whose materials are programs of their own, which only
# the shader toolchain builds. Where there is none it says so and exits 77, for
# the test to skip, unless RAWFRAME_REQUIRE_SHADER_TOOLCHAIN is set.
#
# usage: cooked.sh <rawframe-cook> <sources> <content> <cache>
set -euo pipefail

if told=$("$1" "$2" "$3" "$4" 2>&1); then
    exit 0
fi
if grep -q "the shader toolchain builds, and the cook was given none" <<<"$told" &&
    [ -z "${RAWFRAME_REQUIRE_SHADER_TOOLCHAIN:-}" ]; then
    echo "skip: no shader toolchain"
    exit 77
fi
echo "$told"
exit 1
