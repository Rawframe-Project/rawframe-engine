#!/usr/bin/env bash
# Installs on a GitHub-hosted Ubuntu 24.04 runner what one part of
# tools/check.sh needs, so that no test there skips for a missing tool.
#
#   tools/setup_ci.sh <part>
#   tools/setup_ci.sh shaders    only what tools/gen_shaders.py cooks with
#
# What is downloaded rather than installed by apt goes under
# ~/.cache/rawframe and ~/webtest, which CI keeps in caches; each is pinned,
# and taken from the cache where it is there already.
set -euo pipefail
cd "$(dirname "$0")/.."

part=${1:?usage: tools/setup_ci.sh <part>}
cache=$HOME/.cache/rawframe
webtest=$HOME/webtest
mkdir -p "$cache"

# Runs a command that downloads up to four times: a runner's network fails
# now and then, a name lookup most of all. A server that goes silent fails
# nothing and holds the job for as long as it may run, so each command below
# has a time of its own, several times what it takes.
fetched() {
    local pause
    for pause in 5 15 45; do
        "$@" && return 0
        echo "setup_ci.sh: failed, again in ${pause}s: $*" >&2
        sleep "$pause"
    done
    "$@"
}

packages=(ninja-build ccache clang-20 libclang-rt-20-dev)
case "$part" in
rules) packages=(clang-format-20) ;;
shaders) packages=(python3) ;;
*)
    # The window, audio and QUIC libraries, then what the tests run: a
    # software Vulkan and an X server, a headset runtime, and the tools
    # that find, click and capture windows by name.
    packages+=(gcc-14 g++-14 lld-20 llvm-20
        libwayland-dev wayland-protocols libxkbcommon-dev libxkbcommon-x11-dev libxcb1-dev
        libxcb-randr0-dev libxcb-xkb-dev libxcb-cursor-dev libxcb-xinput-dev libxtst6
        libpipewire-0.3-dev libpulse-dev libasound2-dev
        mesa-vulkan-drivers xvfb xauth x11-utils x11-apps xkb-data
        monado-service libopenxr1-monado libopenxr-loader1 libopenxr-dev
        dbus-daemon python3-dbus fonts-liberation)
    ;;
esac
case "$part" in
wasm-development | web-budget)
    packages+=(libc++-20-dev-wasm32 libclang-rt-20-dev-wasm32 wasi-libc brotli
        libnss3 libatk1.0-0t64 libatk-bridge2.0-0t64 libcups2t64 libgbm1 libdrm2
        libxcomposite1 libxdamage1 libxfixes3 libxrandr2 libxshmfence1
        libpango-1.0-0 libcairo2 libasound2t64)
    ;;
esac
# The packages are downloaded first: ended halfway, a download only starts
# again, where an install would leave packages half set up. What apt says stays
# in the log, for the time it stops at one.
echo "::group::Packages"
download_packages() {
    sudo timeout -k 10 "$1" apt-get update -q &&
        sudo timeout -k 10 "$2" apt-get install -y -q --no-install-recommends --download-only "${packages[@]}"
}
# The runner's image asks the mirror of the cloud it stands in first, by the
# list in apt-mirrors.txt. Now and then that one
# gives a package at a crawl, the same one at every try, which apt takes for no
# failure; without it apt asks Ubuntu's own. The lists take two
# seconds and the packages some 10, and one install in ten met the crawl.
if ! download_packages 15 40; then
    echo "setup_ci.sh: the packages came too slowly, so without the cloud's mirror" >&2
    echo http://archive.ubuntu.com/ubuntu/ | sudo tee /etc/apt/apt-mirrors.txt >/dev/null
    fetched download_packages 60 180
fi
sudo timeout -k 10 300 apt-get install -y -q --no-install-recommends "${packages[@]}"
echo "::endgroup::"
[ "$part" = rules ] && exit 0

# What plays a browser's side of the network in the tests, for the user.
if [ "$part" != shaders ]; then
    fetched timeout -k 10 120 python3 -m pip install -q --require-hashes --break-system-packages -r tools/python/aioquic.txt
fi

# The shader toolchain, at the releases the engine and Maul RHI pin, each
# checked against its SHA-256 by its fetcher.
slang=$cache/slang-$(sed -n 's/^SLANG_VERSION = "\(.*\)"$/\1/p' tools/gen_shaders.py)
[ -x "$slang/bin/slangc" ] || fetched timeout -k 10 300 python3 -B tools/gen_shaders.py --fetch-slang "$slang"
sdk=$cache/vulkan-sdk-$(sed -n 's/^SDK = "\(.*\)"$/\1/p' third_party/maul-rhi/tools/shader_tools.py)
[ -x "$sdk/bin/dxc" ] || fetched timeout -k 10 300 python3 -B tools/gen_shaders.py --fetch-sdk "$sdk"

if [ -n "${GITHUB_PATH:-}" ]; then
    echo "$sdk/bin" >>"$GITHUB_PATH"
    echo "RAWFRAME_SLANGC=$slang/bin/slangc" >>"$GITHUB_ENV"
fi
case "$part" in wasm-development | web-budget) ;; *) exit 0 ;; esac

# Node 24: Node 22's V8 crashes in its garbage collector's stack walk on
# the engine's web tests.
node_version=24.22.3
node_sha256=4f2b175a6d53a5c617a80dba2676238a0688cef28c6da4eba35c7d844e66fcfb
mkdir -p "$webtest"
if [ ! -x "$webtest/node-$node_version/bin/node" ]; then
    archive=$(mktemp)
    fetched curl -fsSL --max-time 180 -o "$archive" \
        "https://nodejs.org/dist/v$node_version/node-v$node_version-linux-x64.tar.xz"
    echo "$node_sha256  $archive" | sha256sum -c --quiet -
    mkdir -p "$webtest/node-$node_version"
    tar -xJf "$archive" -C "$webtest/node-$node_version" --strip-components=1
    rm "$archive"
fi
export PATH="$webtest/node-$node_version/bin:$PATH"
echo "$webtest/node-$node_version/bin" >>"${GITHUB_PATH:-/dev/null}"

# Puppeteer brings the Chrome release it was made for. It takes a browser for
# installed where its program is there, whatever else is missing, so a try ended
# while Chrome was unpacked must leave nothing to the next.
browser_installed() {
    rm -rf "$webtest/cache" "$webtest/node_modules"
    (cd "$webtest" && PUPPETEER_CACHE_DIR=$webtest/cache timeout -k 10 180 \
        npm install --no-fund --no-audit --save-exact "puppeteer@$puppeteer_version")
}
puppeteer_version=25.19.0
if ! grep -qs "\"version\": \"$puppeteer_version\"" "$webtest/node_modules/puppeteer/package.json"; then
    [ -f "$webtest/package.json" ] || echo '{"private":true}' >"$webtest/package.json"
    fetched browser_installed
fi
