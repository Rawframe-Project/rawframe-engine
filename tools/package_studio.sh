#!/usr/bin/env bash
# Packages Studio for an author with no build of their own: Studio,
# the cook tool, the dedicated server, the client, the authoring tool, the
# thumbnail tool, the debug adapter with its VS Code extension, and
# what Export runs (the export and build tools, the launcher, the install
# tool, and the web player) from one build tree, with the shader
# toolchain where the machine has one, beside the templates and the
# sources of the games named, which Studio's start screen offers as
# samples. Studio opens as an application does, with no configuration and
# no script: double-clicked, it shows its start screen. A Windows
# tree's programs take the DLLs they import from the tree, and the C++
# runtime's from the system. Each game also has an MCP configuration giving
# an agent the game's authoring tools without Studio:
# `claude --mcp-config <game>.mcp.json` from the folder.
#
# The web player is made on Linux (the `wasm-shipping` preset) and is the
# same for every system: it is taken from the tree RAWFRAME_WEB_TREE names,
# else from the one beside the tree packaged. Without one nothing is
# packaged, since Studio would offer an export that cannot be made; a
# package meant to have none says so with RAWFRAME_WEB_TREE=none.
#
# What an exported game's players run is the shipping build's, where
# RAWFRAME_PLAYER_TREE names its tree (the `windows-shipping` preset, or
# `clang-shipping`): the folder's own server and client serve Studio.
#
# The folder is a new or an empty one: what an older package had and this one
# has not would stay in it, and a shader that moved would lie there twice.
# --anew empties an older package's folder first, with whatever an author made
# in it.
#
#   tools/package_studio.sh [--anew] <build tree> <folder> <game>...
set -euo pipefail
cd "$(dirname "$0")/.."

anew=
if [ "${1:-}" = --anew ]; then
    anew=1
    shift
fi

tree="$1"
into="$2"
shift 2
web="${RAWFRAME_WEB_TREE:-$(dirname "$tree")/wasm-shipping}"
if [ "$web" != none ]; then
    for file in hosts/web_client/rawframe-web-client.wasm third_party/maul-window/maul-window.mjs \
        third_party/maul-rhi/maul-rhi.mjs third_party/maul-ui/maul-ui.mjs; do
        if [ ! -e "$web/$file" ]; then
            echo "package_studio.sh: the web player's $file is not in $web: name a wasm-shipping tree in RAWFRAME_WEB_TREE, or RAWFRAME_WEB_TREE=none for a package that cannot export to the web" >&2
            exit 1
        fi
    done
fi
exe=""
[ -e "$tree/hosts/studio/rawframe-studio.exe" ] && exe=.exe
if [ -n "$(ls -A "$into" 2>/dev/null)" ]; then
    if [ -z "$anew" ]; then
        echo "package_studio.sh: $into holds something already: name a new folder, or say --anew to empty an older package's" >&2
        exit 1
    fi
    if [ ! -e "$into/rawframe-studio$exe" ]; then
        echo "package_studio.sh: $into holds no package of Studio, so it is not emptied" >&2
        exit 1
    fi
    find "$into" -mindepth 1 -delete
fi
mkdir -p "$into/games"
# Each program with the license texts of what it holds, which the build lays
# beside it (cmake/licenses.cmake) and an export reads.
take() {
    local to="$1" each
    shift
    mkdir -p "$to"
    for each in "$@"; do
        cp "$each" "$each.licenses.txt" "$to/"
    done
}
take "$into" "$tree/hosts/studio/rawframe-studio$exe" "$tree/hosts/cook/rawframe-cook$exe" \
    "$tree/hosts/dedicated_server/rawframe-server$exe" "$tree/hosts/client/rawframe-client$exe" \
    "$tree/hosts/author/rawframe-author$exe"
# And the tool that draws a mesh's thumbnail, where the tree has the
# scene's renderer.
thumbnail="$tree/hosts/thumbnail/rawframe-thumbnail$exe"
[ -e "$thumbnail" ] && take "$into" "$thumbnail"
# The debug adapter and the VS Code extension that starts it, so a game's
# Kest is debugged from an editor without Studio.
take "$into" "$tree/hosts/debug/rawframe-debug$exe"
mkdir -p "$into/vscode"
cp tools/vscode/* "$into/vscode/"
# What Studio's Export runs: the export tool finds the others beside it.
take "$into" "$tree/hosts/export/rawframe-export$exe" "$tree/hosts/build/rawframe-build$exe" \
    "$tree/launcher/play/rawframe-play$exe" "$tree/launcher/install/rawframe-install$exe"
if [ -n "${RAWFRAME_PLAYER_TREE:-}" ]; then
    take "$into/player" "$RAWFRAME_PLAYER_TREE/hosts/dedicated_server/rawframe-server$exe" \
        "$RAWFRAME_PLAYER_TREE/hosts/client/rawframe-client$exe" \
        "$RAWFRAME_PLAYER_TREE/launcher/play/rawframe-play$exe" \
        "$RAWFRAME_PLAYER_TREE/launcher/install/rawframe-install$exe"
    cp "$RAWFRAME_PLAYER_TREE/version.txt" "$into/player/"
else
    echo "package_studio.sh: no shipping tree in RAWFRAME_PLAYER_TREE; what is exported runs development programs" >&2
fi
# Elsewhere than on Windows a development program carries its debugging
# information, with every folder it was built in.
if [ -z "$exe" ]; then
    find "$into" -maxdepth 2 -type f -name 'rawframe-*' ! -name '*.desktop' ! -name '*.txt' -perm -u+x -exec strip -S {} +
fi
# The shader toolchain, where this machine has one (RAWFRAME_SLANGC or
# slangc, dxc, spirv-cross, spirv-val, spirv-dis and spirv-as on the path),
# so the packaged cook builds a material graph the blob cannot fold:
# the generator and the sources it reads laid out as the engine's
# tree lays them, the programs in its bin, their libraries beside them on
# Windows and in its lib elsewhere, dxc's without their debugging symbols.
# Python is the machine's own. Each tool must be its pin, so the packaged
# cook makes the bytes the engine's own cook makes: it stops, naming each,
# when one is not (tools/gen_shaders.py --tools).
slangc="${RAWFRAME_SLANGC:-$(command -v slangc || true)}"
dxc="$(command -v dxc || true)"
cross="$(command -v spirv-cross || true)"
validator="$(command -v spirv-val || true)"
disassembler="$(command -v spirv-dis || true)"
assembler="$(command -v spirv-as || true)"
if [ -n "$slangc" ] && [ -n "$dxc" ] && [ -n "$cross" ] && [ -n "$validator" ] && [ -n "$disassembler" ] &&
    [ -n "$assembler" ]; then
    if ! RAWFRAME_SLANGC="$slangc" python3 -B tools/gen_shaders.py --tools >&2; then
        echo "package_studio.sh: the shader tools here are not the pinned ones; the package takes those only" >&2
        exit 1
    fi
    shaders="$into/shader-tools"
    mkdir -p "$shaders/tools" "$shaders/third_party/maul-rhi/tools" "$shaders/third_party/maul-rhi/contract" \
        "$shaders/modules/render_scene_gpu/shaders" "$shaders/modules/render/shaders" "$shaders/bin" "$shaders/lib"
    cp tools/gen_shaders.py tools/shader_containers.py "$shaders/tools/"
    cp third_party/maul-rhi/tools/*.py "$shaders/third_party/maul-rhi/tools/"
    cp third_party/maul-rhi/contract/mrhi.json "$shaders/third_party/maul-rhi/contract/"
    cp modules/render_scene_gpu/shaders/* "$shaders/modules/render_scene_gpu/shaders/"
    cp modules/render/shaders/*.slang "$shaders/modules/render/shaders/"
    cp "$slangc" "$dxc" "$cross" "$validator" "$disassembler" "$assembler" "$shaders/bin/"
    # Their license texts: Slang's from its own folder.
    mkdir -p "$shaders/licenses"
    cp third_party/shader-tools/*-LICENSE.txt "$shaders/licenses/"
    for each in LICENSE LICENSES third-party-notices; do
        [ ! -e "$(dirname "$slangc")/../$each" ] || cp -R "$(dirname "$slangc")/../$each" "$shaders/licenses/Slang-$each"
    done
    # Slang's libraries, and the compiler DXC loads by name; spirv-cross and
    # the SPIR-V tools load none. The Vulkan SDK's folder holds its own Slang
    # and layers beside them, which the package leaves out.
    if [ -n "$exe" ]; then
        cp "$(dirname "$slangc")"/*.dll "$(dirname "$dxc")/dxcompiler.dll" "$shaders/bin/"
    else
        cp -R "$(dirname "$slangc")/../lib/." "$shaders/lib/"
        rm -rf "$shaders/lib/pkgconfig"
        if [ "$(uname -s)" = Darwin ]; then
            # As it is signed: what is stripped is signed no longer.
            cp "$(dirname "$dxc")/../lib/libdxcompiler.dylib" "$shaders/lib/"
        else
            strip --strip-unneeded -o "$shaders/lib/libdxcompiler.so" "$(dirname "$dxc")/../lib/libdxcompiler.so"
        fi
    fi
else
    echo "package_studio.sh: no shader toolchain here; the packaged cook refuses a material graph the blob cannot fold" >&2
fi
# The web player a web export lays out, and its page from the sources.
if [ "$web" != none ]; then
    mkdir -p "$into/web/page"
    take "$into/web" "$web/hosts/web_client/rawframe-web-client.wasm"
    cp "$web/third_party/maul-window/maul-window.mjs" \
        "$web/third_party/maul-rhi/maul-rhi.mjs" "$web/third_party/maul-ui/maul-ui.mjs" "$into/web/"
    cp hosts/web_client/page/* "$into/web/page/"
fi
# What the package holds, for whoever is given it: each library once.
{
    printf 'Rawframe Studio\n\nThis package is Rawframe, under the license below. Its programs hold what is named after it,\n'
    printf 'each under the terms that follow its name.\n\n'
    cat LICENSE
    printf '\n'
    # shellcheck disable=SC2016
    find "$into" -name '*.licenses.txt' -print0 | sort -z | xargs -0 cat |
        awk '/^=== .* ===$/ { taken = !($0 in seen); seen[$0] = 1 } taken'
} >"$into/LICENSES.txt"
# The templates a new game is made from.
cp -R templates "$into/templates"
# What a game may offer its players on headphones, with its license.
mkdir "$into/headphones"
cp -R third_party/maul-audio/data/hrtf/. "$into/headphones/"
for game in "$@"; do
    cp -R "games/$game" "$into/games/$game"
    cat >"$into/$game.mcp.json" <<MCP
{"mcpServers": {"rawframe-$game": {"command": "./rawframe-author$exe", "args": ["mcp", "games/$game/$game.game"]}}}
MCP
done
# On Linux, its icon and a desktop entry beside it, double-clicked from
# the folder or copied to ~/.local/share/applications to sit in the
# desktop's menu, naming where the folder is now.
if [ "$(uname -s)" = Linux ]; then
    cp hosts/studio/resources/rawframe-studio.png "$into/"
    at="$(cd "$into" && pwd)"
    cat >"$into/rawframe-studio.desktop" <<DESKTOP
[Desktop Entry]
Type=Application
Name=Rawframe Studio
Comment=Make games with the Rawframe engine
Exec="$at/rawframe-studio"
Path=$at
Icon=$at/rawframe-studio.png
Terminal=false
Categories=Development;IDE;
StartupWMClass=rawframe-studio
DESKTOP
    chmod +x "$into/rawframe-studio.desktop"
fi
if [ -n "$exe" ]; then
    # Each program's beside it: the toolchain's in its bin too.
    for program in "$into"/*.exe "$into"/shader-tools/bin/*.exe; do
        [ -e "$program" ] || continue
        beside="$(dirname "$program")"
        for dll in $(llvm-objdump -p "$program" | sed -n 's/^ *DLL Name: //p' | tr -d '\r'); do
            [ -e "$beside/$dll" ] && continue
            found="$(find "$tree" -name "$dll" -print -quit)"
            [ -z "$found" ] && [ -e "/c/Windows/System32/$dll" ] && case "${dll,,}" in
            vcruntime* | msvcp* | concrt*) found="/c/Windows/System32/$dll" ;;
            esac
            [ -n "$found" ] && cp "$found" "$beside/"
        done
    done
fi
ls "$into"
# What leaves this machine does not tell whose it is.
python3 -B tools/build_paths.py "$into"
