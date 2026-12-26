# Platforms

Linux is where the engine is developed and fully checked. The other targets are built and played by the extended nightly run (`.github/workflows/extended.yml`) and the scripts below.

| Target | Window and input | Drawing | Where it is checked |
|---|---|---|---|
| Linux x86-64 | Wayland and X11 | Vulkan | every tier |
| Linux arm64 | Wayland and X11 | Vulkan | extended nightly |
| Windows | Win32 | Direct3D 12 | extended nightly |
| macOS | AppKit | Metal | extended nightly |
| Web | a canvas, without Emscripten | WebGPU | the `full` tier: the web build under Node, a page against a dedicated server, real browsers |
| Android | NativeActivity | Vulkan | extended nightly, in an emulator |
| iOS | UIKit | Metal | `ios.yml`, on request, in a simulator |
| OpenXR headsets | the runtime's | Vulkan, made by the runtime | every tier, against Monado's headless service |

The dedicated server builds wherever the engine does and never links rendering, window, UI or audio code.

## Windows

`windows-development` builds with `clang-cl` and MSVC's libraries, from a shell with MSVC's developer environment. Use the `clang-cl` Visual Studio installs (`VC\Tools\Llvm\x64\bin`, first on `PATH`): MSVC's STL refuses a Clang older than the one it ships with, so a separately installed LLVM breaks the build when Visual Studio updates. Configure needs Git's bash (`RAWFRAME_BASH`), Python, and, the first time it builds OpenSSL, a Windows Perl with its core modules such as Strawberry Perl: Git's perl lacks `Locale::Maketext::Simple`. Configure takes `-DRAWFRAME_PERL=` or the `RAWFRAME_PERL` environment variable, then `C:/Strawberry/perl/bin/perl.exe`, then a `perl` on the path, and stops at once, naming `RAWFRAME_PERL`, when the one it found cannot load that module. The tests take more, each for one user and nothing system-wide. `tools/setup_windows.sh`, from Git's bash, installs Python's `aioquic` with `pip --user` for `network_quic`'s WebTransport test, and Slang 2026.19 under `%USERPROFILE%\.cache\rawframe` (through `tools/gen_shaders.py --fetch-slang`), naming it in the user environment variable `RAWFRAME_SLANGC`, as the Vulkan SDK's own `slangc` is another release. The rest of the shader toolchain is the Vulkan SDK 1.4.341.1, from the installer `python third_party/maul-rhi/tools/fetch_shader_tools.py <folder>` downloads and checks, with its `Bin` on the path ahead of the developer environment's: the Windows SDK that environment puts first has a DXC of its own, which Maul RHI's tools refuse. The script ends by printing each tool beside its pin ([development](development.md#toolchain)). Only a Windows build sees bugs of the MSVC ABI, so a change to platform code is checked by dispatching `extended` with `only: windows` before it merges.

`tools/remote_build.sh <target>...` builds targets of a pushed branch on GitHub (`.github/workflows/windows-programs.yml`) and puts the programs into `out/windows-remote`, for a machine that has the graphics card and no room to build:

```sh
git push
tools/remote_build.sh rawframe_host_arena rawframe_render_scene_gpu_tests
out/windows-remote/modules/render_scene_gpu/rawframe_render_scene_gpu_tests.exe Barrier
```

Run them from the worktree's root, where the tests read the engine's files. A program that a test starts is not found that way, so such tests want a build of your own. With `--vulkan` before the targets the programs draw through Vulkan in place of Direct3D 12, and land in `out/windows-remote-vulkan`. `built.txt` beside the programs names their commit, driver and compiler: a time is compared only with one of a build made the same way.

## Android

Set `RAWFRAME_ANDROID_NDK` to NDK r29, then configure and build `android-development`.

```sh
tools/android_apk.sh <out.apk> out/android-development/hosts/android_client/librawframe_client.so <package> <label>
ADB="adb -s emulator-5554" tools/android_tests.sh out/android-development [<pattern>]
ADB="adb -s emulator-5554" tools/android_play_exported.sh out/android-development games/tycoon
```

`android_apk.sh` makes the client's package with the SDK's own tools and no Gradle; with a keystore and alias it signs a release package. `android_tests.sh` pushes the test programs and the source files they read to the device and runs them there. `android_play_exported.sh` exports a game on the device and plays the package made; `android_read_aloud.sh` prints the UI as accessibility services read it.

## iOS

The engine is compiled for the iOS simulator against LLVM 20's libc++, which `tools/build_libcxx_ios.sh <prefix>` builds from its released source (Xcode's libc++ lacks parts of C++23's library before iOS 26).

```sh
cmake --preset ios-simulator && cmake --build out/ios-simulator
tools/ios_tests.sh out/ios-simulator [<pattern>]
tools/ios_play.sh out/ios-simulator
tools/ios_play_exported.sh out/ios-simulator [<game>]
```

`RAWFRAME_IOS_DEVICE` names the simulator, the booted one when unset.

## OpenXR

`tools/xr_run.sh <command>` runs a command against a headless Monado service of its own (a simulated headset and two simple controllers) and sets `RAWFRAME_REQUIRE_XR`, so a test that finds no runtime fails instead of skipping. A game names its runtime in `xr.runtime`; the loader's own `XR_RUNTIME_JSON` is never trusted.

## Studio packages

`tools/package_studio.sh <build tree> <output> [<game>...]` packages Studio for an author without a build: Studio, the cook, the server, the client, the authoring tool, the thumbnail tool, the debug adapter with its VS Code extension, everything Export runs, the pinned shader toolchain where the machine has one (it stops, naming each, when a tool found is not its pin), the web player, the templates and the named sample games. The web player is made on Linux by the `wasm-shipping` preset and is the same for every system, so packaging elsewhere names that tree in `RAWFRAME_WEB_TREE`; with none beside the tree packaged it stops, and `RAWFRAME_WEB_TREE=none` packages a Studio that cannot export to the web. It writes into a new or an empty folder only; `--anew` before the build tree empties an older package's first, with whatever an author made in it. What an exported game's players run comes from the tree `RAWFRAME_PLAYER_TREE` names, of the `windows-shipping` preset (or `clang-shipping`), and is packed as `player/`; without it the script says that exports run development programs. The export takes all of `player/` or refuses, and only if its version is the tools' own. At the end `tools/build_paths.py` looks through the package for the folders of the machine that made it, and the script fails when it finds one. The extended nightly's Windows package takes the player its `web-player` job built.
