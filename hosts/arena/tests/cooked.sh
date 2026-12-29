#!/usr/bin/env bash
# Cooks a game some of whose materials are programs of their own, which only
# the shader toolchain builds. Where there is none it says so and exits 77, for
# the test to skip, unless RAWFRAME_REQUIRE_SHADER_TOOLCHAIN is set.
#
# usage: cooked.sh <rawframe-cook> <sources> <content> <cache>
# Where RAWFRAME_KEPT_PROGRAMS names a folder, the programs the shader toolchain
# builds are kept there from run to run, each under a digest of all it is
# built from. With RAWFRAME_PROGRAMS_ONCE one that is not there is built once,
# not twice and compared: the check compares them in one tree.
set -euo pipefail

if [ -n "${RAWFRAME_KEPT_PROGRAMS:-}" ] && [ ! -e "$4/programs" ]; then
    mkdir -p "$4" "$RAWFRAME_KEPT_PROGRAMS"
    ln -sfn "$RAWFRAME_KEPT_PROGRAMS" "$4/programs"
fi
if told=$("$1" ${RAWFRAME_PROGRAMS_ONCE:+--once} "$2" "$3" "$4" 2>&1); then
    exit 0
fi
if grep -q "the shader toolchain builds, and the cook was given none" <<<"$told" &&
    [ -z "${RAWFRAME_REQUIRE_SHADER_TOOLCHAIN:-}" ]; then
    echo "skip: no shader toolchain"
    exit 77
fi
echo "$told"
exit 1
