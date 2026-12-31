#!/usr/bin/env bash
# Sets up a Windows machine, for this user alone and nothing system-wide,
# with what the engine's tests run beyond the build
# (docs/operations/platforms.md#windows): Python's aioquic, which plays a
# browser in network_quic's WebTransport test, installed for the user
# with pip into the Python on the path, the one configure finds; and the
# pinned Slang compiler, which cooks a material's own program, in the user's
# ~/.cache/rawframe, named by a user environment variable,
# RAWFRAME_SLANGC, which programs started afterwards see. The Vulkan SDK
# and Strawberry Perl have installers of their own. Run it from Git's
# bash; running it again installs the same again.
#
#   tools/setup_windows.sh
set -euo pipefail
cd "$(dirname "$0")/.."
case "$(uname -s)" in
MINGW* | MSYS* | CYGWIN*) ;;
*)
    echo "setup_windows.sh: this sets up Windows; elsewhere see docs/operations/development.md" >&2
    exit 2
    ;;
esac
# The aioquic release the test is played with; CI's Windows job takes the
# same.
python -m pip install --user --disable-pip-version-check --require-hashes -r tools/python/aioquic.txt
version="$(sed -n 's/^SLANG_VERSION = "\(.*\)"$/\1/p' tools/gen_shaders.py)"
said="$(python -B tools/gen_shaders.py --fetch-slang "$(cygpath -w "$HOME/.cache/rawframe/slang-$version")")"
echo "$said"
slangc="$(echo "$said" | sed -n 's/^RAWFRAME_SLANGC=//p' | tr -d '\r')"
[ -n "$slangc" ] || { echo "setup_windows.sh: the Slang compiler was not installed" >&2; exit 1; }
setx RAWFRAME_SLANGC "$slangc" >/dev/null
echo "RAWFRAME_SLANGC is $slangc for this user's programs started from now on"
# What the cook runs, beside its pin: the Vulkan SDK's tools pass once
# its installer has run and its Bin is on the path.
RAWFRAME_SLANGC="$slangc" python -B tools/gen_shaders.py --tools || echo "setup_windows.sh: install the Vulkan SDK the tools above name (docs/operations/platforms.md#windows)" >&2
