# Development

How to set up a machine, build the engine, run one test, and regenerate what is generated.

## Contents

- [Toolchain](#toolchain)
- [Building](#building)
- [Running tests](#running-tests)
- [Playing a game from a build](#playing-a-game-from-a-build)
- [Generated files](#generated-files)
- [The shared machine](#the-shared-machine)

## Toolchain

The build needs CMake 3.28, Ninja and ccache, with GCC 14 and Clang 20 (`gcc-14`, `clang-20` and `clang-format-20` by those names, as the presets and the check call them). On Debian or Ubuntu, `apt-get install` each package below under the name given.

| For | Packages |
|---|---|
| The window module (Wayland and X11) | `libwayland-dev`, `wayland-protocols`, `libxkbcommon-dev`, `libxkbcommon-x11-dev`, `libxcb1-dev`, `libxcb-randr0-dev`, `libxcb-xkb-dev`, `libxcb-cursor-dev`, `libxcb-xinput-dev` |
| Maul Audio's devices (opened at run time; only the headers build) | `libpipewire-0.3-dev`, `libpulse-dev`, `libasound2-dev` |
| The web build | `libc++-20-dev-wasm32`, `libclang-rt-20-dev-wasm32`, `wasi-libc`, `lld-20`, Node.js 18 or later |
| The QUIC tests, which play a browser with an independent HTTP/3 implementation | `python3 -m pip install --user --require-hashes -r tools/python/aioquic.txt`, with `--break-system-packages` where the system asks for it (on Windows, `tools/setup_windows.sh` does it). It is the release CI plays with; a distribution's `python3-aioquic` works, but nothing checks it |
| The web download budget | `brotli` |
| Window tests, which find, click and capture windows by name | `xvfb`, `libxtst6`, `x11-utils` (`xwininfo`), `x11-apps` (`xwd`) |
| Pixel tests on the CPU | `mesa-vulkan-drivers` (lavapipe) |

Optional, each turning a skipped test into a run one:

- **Browser tests:** Puppeteer and its browser under `/opt/webtest` (or `RAWFRAME_NODE_MODULES` and `PUPPETEER_CACHE_DIR`).
- **The shader toolchain:** the pinned Slang compiler 2026.19 at `~/.cache/rawframe/slang-2026.19/bin/slangc` (or `RAWFRAME_SLANGC`), and the DXC, `spirv-cross`, `spirv-val`, `spirv-dis` and `spirv-as` of the Vulkan SDK 1.4.341.1 on the path. DXC and `spirv-cross` must be the SDK's, the releases Maul RHI pins, or its tools refuse to cook. `python3 tools/gen_shaders.py --fetch-sdk ~/.cache/rawframe/vulkan-sdk-1.4.341.1` fetches and checks the SDK's tools on Linux and macOS (`tools/check.sh` puts its `bin` first on `PATH`: on Linux the fetch's own, where DXC finds its library in the `lib` beside it on its own, and on macOS the installed SDK's `sdk/macOS/bin`, whose DXC finds its library on its own too) and its installer on Windows ([platforms](platforms.md#windows)); `python3 tools/gen_shaders.py --fetch-slang ~/.cache/rawframe/slang-2026.19` installs the Slang compiler for one user on any of them, and `python3 tools/gen_shaders.py --tools` prints each tool beside its pin. It is Maul RHI's fetcher, told to bring `spirv-dis` and `spirv-as` on Linux too. A game's material may be cooked with a distribution's SPIR-V tools; the engine's own containers and Studio's package take only the pinned ones. With these tools, a cook on Windows makes the bytes a cook on Linux makes. With all of them present and each its pin, as `--tools` says, `tools/check.sh` cooks a material that needs its own program through them, and a test that finds no toolchain fails rather than skips. The checks on GitHub ask for it outright.

The first configure of each machine builds MsQuic and OpenSSL once into `~/.cache/rawframe` (or `$RAWFRAME_DEPENDENCY_CACHE`), in about twenty seconds; see [dependencies.md](dependencies.md).

## Building

Every build is a preset of `CMakePresets.json`, built in `out/<preset>`:

```sh
cmake --preset clang-development
cmake --build out/clang-development
```

| Preset | What it is |
|---|---|
| `gcc-debug`, `clang-debug` | No optimization, every assertion on. |
| `gcc-development`, `clang-development` | Optimized with debug information and every assertion on: the tree for daily work. |
| `gcc-shipping`, `clang-shipping` | Optimized, internal assertions off; contract checks stay. The tick budget is measured here. |
| `clang-sanitize` | AddressSanitizer and UndefinedBehaviorSanitizer; the only tree that builds the fuzz targets. |
| `clang-thread` | ThreadSanitizer. |
| `wasm-development`, `wasm-shipping` | The web build (wasm32-wasi without threads): the modules `tools/web_modules.txt` lists and the web client. Tests run under Node. |
| `windows-development` | `clang-cl` on Windows, drawing through Direct3D 12. |
| `windows-shipping` | The programs a player on Windows gets: optimised, without what serves development alone, each with its symbols in a `.pdb` beside it, which stays with us. |
| `android-development` | arm64-v8a at API 29, with `RAWFRAME_ANDROID_NDK` naming NDK r29. |
| `ios-simulator` | The iOS simulator, against LLVM 20's libc++ built by `tools/build_libcxx_ios.sh`. |

`-DRAWFRAME_WINDOWS_VULKAN=ON` has a Windows build draw through Vulkan, in a tree of its own: it runs on the machine's real cards what Linux and Android draw with. A build has one driver, so a program cannot be asked for the other. The workflow `windows-programs` builds such programs with its input `vulkan`.

Clang's native trees on Linux read the standard library's headers from a file parsed once, below `~/.cache/rawframe/precompiled` and shared by every tree that compiles alike, which takes a third off the work of building the modules. A source includes what it uses all the same: GCC's trees and the web build read each source as it is, and refuse one that does not. `-DRAWFRAME_PRECOMPILE=OFF` turns it off. Which headers are in it stands in `cmake/precompiled.h`; a change there compiles everything again, and no header of ours goes in. Where a package brings other system headers, the next build configures the tree again and makes a new file.

`RAWFRAME_BUILD_TESTS=OFF` leaves the tests out. Every module is listed in the root `CMakeLists.txt` and in `tools/modules.txt`; nothing is discovered from the directory tree.

## Running tests

Each module's tests are one executable, `rawframe_<module>_tests`, registered with CTest under the module's name. Programs and scenarios are registered under their own names.

```sh
ctest --test-dir out/clang-development -R '^world$'          # one module's tests
out/clang-development/modules/world/rawframe_world_tests --list   # the cases in it
out/clang-development/modules/world/rawframe_world_tests Barrier  # the cases whose name contains Barrier
```

Tests read the source tree's files through `RAWFRAME_TEST_FILES` and start programs from the build tree. Window, browser, headset and played-game tests run under their own X server (`tools/xvfb_run.sh`) and carry the label `integration`; see [checks.md](checks.md). Xvfb makes its socket in `/tmp/.X11-unix`, which must be writable (mode 1777): under WSL, WSLg mounts that folder read-only, and Xvfb then does not start.

No pull request runs the tests on Windows; the night does, on GitHub's machine, with the exports and Studio's package. For a change to how files are written, processes are started or paths are built, start it by hand before the request is ready (some 35 minutes): `gh workflow run extended.yml --ref <branch> -f only=windows`.

## Playing a game from a build

`rawframe-export` makes a game into a folder that plays on its own: the game cooked and signed, the dedicated server, the client and the launcher beside it. From a built tree:

```sh
tree=out/clang-development
"$tree/hosts/export/rawframe-export" games/runners /tmp/runners \
  --cook "$tree/hosts/cook/rawframe-cook" --build "$tree/hosts/build/rawframe-build" \
  --server "$tree/hosts/dedicated_server/rawframe-server" \
  --client "$tree/hosts/client/rawframe-client" --play "$tree/launcher/play/rawframe-play"
/tmp/runners/runners
```

The launcher, named after the game's directory, starts the game's server on this machine and, beside it, a client pinned to it. [Exporting](../user/exporting.md) covers the web target and signing.

## Generated files

Some files are committed because CI cannot regenerate them. Never edit them by hand; change the generator or its input, run it, and commit both.

| Path | Generator | Command |
|---|---|---|
| `modules/*/src/generated/*.mrsc` | The shader containers, compiled from each module's `shaders/*.slang` for every driver family (SPIR-V, WGSL, MSL, DXIL) | `tools/gen_shaders.py`, with the shader toolchain above |
| `modules/render_scene_gpu/src/generated/program_scene.digest` | The digest of the scene shaders a game's material programs are linked with | `tools/gen_shaders.py` |
| `modules/render_scene_gpu/tests/generated/*.mrsc` | The test materials' containers, from `tests/materials/*.slang` | `tools/gen_shaders.py` |
| `modules/localization/src/generated/` | The CLDR tables | `tools/generate_cldr.py` |
| `modules/base/src/generated/math_constants.h` | The constants of the engine's own exponential, logarithm and trigonometry, each computed to 80 digits and rounded once | `tools/gen_math_constants.py` |
| `modules/render_scene_gpu/shaders/split_sum.slang` | The curve by which surfaces reflect the light from all around, fitted to the integral of the lobe they give a lamp | `tools/fit_split_sum.py --write`, which without `--write` tells how far the curve is off |
| `modules/material/library/` | The material functions every graph may call | `tools/make_functions.py modules/material/library` |
| `modules/studio/icons/icons.rgba`, `modules/studio/src/icons.h` | Studio's icons, drawn by a headless Chrome | `tools/make_studio_icons.py` |
| `modules/build/tests/golden/` | The packing format's golden vectors | the build tests with `RAWFRAME_WRITE_GOLDEN=1` |
| Sounds and pictures of the sample games | Made from nothing but noise and sines, so the games carry no one else's recording | `tools/make_cannon.py`, `make_knock.py`, `make_music.py`, `make_shore.py`, `make_sky.py`, `make_stone.py`, `make_waves.py`, each with its output path; their noise is `tools/lattice_noise.py` |

A build embeds only the shader container its driver reads, so the committed containers are the source of every shipped shader; no shipped program compiles one.

Cooking all of the engine's containers builds eight at once, or as many as `JOBS` says. On four cores that takes a minute and a half and under 1 GB of memory, so on the shared machine it wants a slot of the heavy-job wrapper, as a cook of a game does. `JOBS=1` takes four minutes and some 400 MB, and needs none.

**The usual way to cook is on GitHub,** which takes three minutes in all and none of your processor. Cook here only to try something, or without a network. Push the branch as `cook/<name>`, the one name the pre-push hook lets through with containers that do not fit their shaders yet. `gh workflow run cook-shaders.yml --ref cook/<name>` cooks with the pinned tools on Linux, and `gh run download <run> --name shaders --dir <worktree>` lays the containers that changed, and their stamps, into the worktree. Nothing is committed there. Delete the branch afterwards.

**To try a shader, the Mac is fastest:** all containers, the two programs and a picture of a small game took 47 seconds on an M5 Pro with eight jobs, in a tree built before. Name the tools, cook with `--try`, and build, in this order, since a build embeds the containers and links a game's materials with their digest:

```sh
export RAWFRAME_SLANGC=~/.cache/rawframe/slang-2026.19/bin/slangc
export PATH=~/.cache/rawframe/vulkan-sdk/sdk/macOS/bin:$PATH
python3 -B tools/gen_shaders.py --try
cmake --build out/mac-development --target rawframe_host_arena rawframe_host_cook_tool -j 8
```

Cook the game with that build, and draw it with `render.offscreen = true` and a `render.capture`. Nothing of it is committed: what goes into a branch is cooked on GitHub, or here on Linux or Windows. It shows Metal's picture alone, so a time or a fault of another driver is still looked for there.

Beside each directory of containers, `containers.stamp` names the flags DXC compiled their DXIL with, and each container's SHA-256 with that of the sources it was built from, imported modules among them, and that of the cook that made it ([what is in it](checks.md#the-shader-containers-stamps)); `tools/gen_shaders.py` writes it. Cook on Linux or Windows: the Mac's DXC writes the same programs in other bytes, so there `tools/gen_shaders.py --try` cooks them for trying and leaves the stamps, and the check refuses them. The check runs `tools/gen_shaders.py --check`, which needs no shader tool and fails when a container is missing, not the bytes its stamp names, or built from sources that have changed since, cooked by other tools than this tree's, when the DXIL was compiled without `-Gis` or with other flags than the vendored `mrhi_dxil.py` passes, when a module's `generated` directory holds a container no source gives, or when a module's CMake files (every `CMakeLists.txt` and `.cmake` under `modules/`) embed one `tools/gen_shaders.py` does not make. Without `-Gis` DXC folds the float math, so D3D12 would compute other than the source and the other drivers, and `tools/gen_shaders.py` refuses to cook, a game's material too, with a Maul RHI that passes no `-Gis`.

## The shared machine

The workspace's machine is shared by other sessions and the CI runner. Run full builds and the `pr`, `full` and `nightly` tiers through the workspace's heavy-job wrapper, which holds a job to its share of the processor; on Windows, the tiers run in the workspace's WSL distribution through `tools/linux.sh`:

```sh
"$RAWFRAME_ROOT/tools/heavy.sh" tools/check.sh pr                                  # on Linux
"$RAWFRAME_ROOT/tools/heavy.sh" "$RAWFRAME_ROOT/tools/linux.sh" tools/check.sh pr   # on Windows
```

Stop any server, client or emulator a run started when the run ends, by the PID it was started with.
