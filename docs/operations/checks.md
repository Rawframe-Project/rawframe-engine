# Checks

What verifies a change, locally and in CI, and the time each may take.

## Contents

- [Locally](#locally)
- [The shader containers' stamps](#the-shader-containers-stamps)
- [In CI](#in-ci)
- [Tests](#tests)
- [Fuzzing](#fuzzing)
- [Budgets](#budgets)

## Locally

`tools/check.sh` runs the checks in five tiers; each includes the one before it. Its builds are the presets of `CMakePresets.json`, in `out/<preset>`, reused from run to run, each with its logs beside it.

| Tier | Runs | Budget |
|---|---|---|
| `quick` | What builds nothing: the repository rules (`tools/check_repo.py`), the shader containers' stamps (`tools/gen_shaders.py --check`), the organization's documentation check, and `clang-format-20` on the changed C++ files. Where the change has a shader container or `tools/check_wgsl.mjs`, also every engine shader compiled by a browser's WebGPU. | under 30 seconds, 45 with the browser |
| `changed` | `quick`, and `clang-development` built, and the tests the change reaches but the integration ones. | under 2 minutes |
| `pr` | Every rule on every file; `clang-development` and `clang-sanitize` built side by side, each running the tests the change reaches, and `gcc-debug` and `wasm-development` built beside them, their tests left to `full`; every engine shader compiled by a browser's WebGPU, whatever changed; then the integration tests the change reaches, in `clang-development`, a few at a time. | under 10 minutes |
| `full` | Every test in `clang-development`, `clang-sanitize`, `gcc-debug` and `clang-thread`, the web build with its tests under Node, the web page against the dedicated server over WebTransport, every engine shader compiled by a browser's WebGPU, a real browser playing Runners and the plaza, and every integration test. | under 20 minutes |
| `nightly` | Also the integration tests whose client draws, under ThreadSanitizer, `clang-shipping` and `wasm-shipping`, the tick budget and the web download budget measured in them, and the elementary functions' errors against long double (`rawframe_elementary_ulps`). | extended |

CI is the full check, and nothing merges until it is green, so a push does not need a whole tier run first. Before one, build what the change touches and run the tests it reaches, by hand or with `changed`; `git config core.hooksPath tools/hooks` makes the pre-push hook run `quick`. The hook refuses a push while tracked files differ from `HEAD`, since the check reads the working tree and would otherwise pass a change left out of the commit. On Windows, inside the Rawframe workspace, it runs in the workspace's WSL distribution (`tools/linux.sh`). Run every tier that builds through the workspace's heavy-job wrapper. `JOBS` (default 8) bounds the jobs of the whole check, shared between the trees that build at once as each tree's share of the work: in `pr`, 2 for `clang-development`, 3 for `clang-sanitize` and 1 each for the gcc and web trees, which only build, and evenly in `full`. When their cache misses, configuring a tree builds the vendored OpenSSL and MsQuic, natively or for the web, each with half of `JOBS`: the two may build at once, and trees waiting on the same build use no processor.

`tools/check.sh <tier> <part>` runs one part of `pr`, `full` or `nightly` alone, which is how CI runs them: `rules`, a preset (`clang-development`, `clang-sanitize`, `gcc-debug`, `clang-thread`, or `wasm-development` with the browsers), `integration`, and in `nightly` also `drawn-thread`, `tick-budget` and `web-budget`.

The browser's step (`tools/check_wgsl.mjs`) reads the WGSL of the engine's own containers, those of `modules/*/src/generated`. It does not read those of the tests' materials, nor those a game cooks for materials of its own. Without Node, Puppeteer or its browser it is skipped and says which is missing; `RAWFRAME_REQUIRE_BROWSER`, set in CI, makes that a failure.

A test reached by a change is one whose module or host is changed, or depends on a changed module through `tools/modules.txt`, however indirectly; `tools/affected.py` decides. The cross-module scenarios run whenever any module is reached. A change the module graph cannot place (the root build files, a vendored library, a game, a template, the test harness) reaches every test.

Two requests can each be green and break main together. `tools/affected.py --meets <head>` names the modules where a request and what main has taken since meet, one having changed what the other uses. A vendored library counts there as the modules that link it. It says `everything` for a change that the module graph cannot place, with the file that made it so. Where it names any, `tools/check.sh changed` on the two merged finds out before the merge; where it names none, `quick` is enough.

The tests of every tier run under `tools/reap.py`, which on Linux takes over any process a test leaves behind as the test ends, and any helper a test forks away from itself, such as a daemon. Every test, and every process it starts, carries the test's name in `RAWFRAME_TEST_NAME` (the root `CMakeLists.txt` sets it), so a test's helper is left alone while the test runs. A server, client or helper still running a minute after its test ended, or ten seconds after the last test, is killed by its pid and named with its test, and the check fails: a stopped server ignores stop signals while its leak check runs, so one stuck there would otherwise outlive the run. A process that carries no test's name is killed a minute after it was handed over.

The documentation check skips the paths in `tools/docs-check-exclude.txt`: `third_party` alone, the vendored code, which follows its upstream's own documentation.

### The shader containers' stamps

Shader containers are committed, and no check can cook them again without the shader toolchain. `tools/gen_shaders.py --check` compares them with the stamps the cook left beside them instead. A stamp holds each container's digest, that of its sources, and that of the cook that made it, which covers:

- Maul RHI's tools, all but their comments: the passes that rewrite a program, the pins of DXC and SPIRV-Cross, the options they are run with, the Metal versions written and the container's format;
- the values of Maul RHI's contract that its container writer reads;
- the engine's own part, `build` in `tools/gen_shaders.py` and all it calls: the pin of Slang and the options.

When one of these changes, every container is cooked again, and so is every game: the digest a material's own program carries (`program_scene.digest`) holds the cook's too. Each container's line carries all three, because two branches that cooked with other tools change other lines, and git joins those without a conflict. A Maul RHI release that changes only its driver needs no cook. One whose driver reads a newer container format changes the writer too, so the old containers are refused.

## In CI

`.github/workflows/ci.yml` runs on every pull request, on every push to `main` and every night. A new push to a pull request cancels its running check. On `main` a run first waits until nothing has been pushed for five minutes, since pull requests merge in rows and the last push holds them all; a run that `main` has moved past ends as cancelled. In a row that goes on, the first push of every twenty minutes is checked all the same. After that each part of the check goes at its own pace: one already going finishes, and those waiting behind it collapse into the newest push's. A part that runs is never ended for a newer one: with a merge every few minutes none would finish, and the compiler cache that pull requests build from would stay as it was.

| Job | What it guards |
|---|---|
| `plan` | Whether there is code to check: not where a pull request changes documentation alone, nor where it is release-please's, from this repository rather than a fork, and changes only the changelog, the manifest and the version line, since `main`'s full check ran that code and no golden value holds the version. `check` is skipped then. Where there is, it picks the tier, `pr` on a pull request, `full` on `main`, `nightly` at night, and its parts. A pull request gets `integration` only where it changes something in `hosts/` or `launcher/`, whose tests those are; otherwise `main` runs them, and a red one there is mended before anything else merges. By hand, `gh workflow run ci --ref <branch> -f tier=full` runs any of the three on a branch. |
| `lint` | The organization's documentation check, from the pinned commit of `.github`, with the same exclusions as the local tier, and `zizmor` over the workflows: injection, persisted credentials, permissions, unpinned actions. |
| `metal` | On a pull request that changes a container for Metal, or the options Maul RHI compiles one with: Apple's compiler takes the Metal text of every one (`tools/metal_texts.swift`). The cook writes that text on Linux, where nothing can tell. |
| `check (<part>)` | One part of the tier, each on a GitHub-hosted Ubuntu machine of its own, with four jobs. `tools/setup_ci.sh` installs what the part needs, so no test skips for a missing tool. The programs that the shader toolchain builds of the tests' materials are kept from run to run, each under a digest of what it is built from: main's `clang-development` builds each new one twice, compares the two and saves it for every tree, and at night builds them all again and fails where one differs from the one kept. The other trees build once what they find no program for. Where a pull request reaches no test, `clang-sanitize` is not built: the sanitizers say nothing before one runs, and `clang-development` compiles it all. The longest trees share their tests between two machines, `1/2` and `2/2`: `clang-sanitize` always, `gcc-debug` and `clang-thread` where their tests run (`SHARD=1/2 tools/check.sh full clang-sanitize` runs the first of every two). |
| `tick-budget` | `tools/check.sh nightly tick-budget`, at night and by hand, on the self-hosted runner: the budget's ceilings are that machine's. The machine is shared, so it runs with twelve jobs at a lower priority. |
| `prune-caches` | After a run on `main`, deletes the cache entries its own replaced. |
| `required` | The one check the ruleset requires with the title check: every job passed, or was skipped for a documentation-only change or a release's. |

Each tree's compiler cache is saved by the runs on `main`, a native tree's before its tests, and only restored on a pull request or a branch's run, which so compiles what it changed and cannot change what `main` or another pull request builds from. The trees are compiled there with `RAWFRAME_LINE_TABLES=1`: their debug information holds files and lines, which the sanitizers' reports name, and leaves out variables and types, which took most of the cache. The pinned shader tools, the built OpenSSL and MsQuic, and the browser are cached the same way, keyed by the files that pin them. A failed part keeps its logs as an artifact for five days, except `clang-sanitize`, whose logs could hold a fuzz finding's input.

`required` fails for a pull request from a fork that changes code: the engine takes no outside code, and `pr-gate.yml` closes such a pull request. The self-hosted runner runs code from this repository's own branches only, and nothing that ships comes from it: release archives, their checksums, SBOMs and attestations are built by `release.yml` on a hosted runner from a clean checkout of the tag.

`pr-title.yml` checks that the title is a conventional commit with a scope from `AGENTS.md`. `codeql.yml` runs CodeQL on `main` and every night, reading the sources without a build on a hosted runner. `scorecard.yml` grades the repository's security practices weekly. Dependabot proposes updates of the pinned actions once a week.

**One module's tests on one machine:** `gh workflow run one-test.yml --ref <branch> -f preset=clang-thread -f targets=rawframe_world_tests -f tests='^world$'`. It builds what is named and runs it, from `main`'s compiler cache: for a case that is to fail without its mend, or a tree that is not built here. `-f times=20` runs it until it fails, twenty times at the most. No request is built with the thread sanitizer by itself, since a week of them would take some 3,000 machine minutes for one race: **a request that adds or moves work between threads names such a run in `clang-thread` in its Verification,** of the tests that reach the change, on the head it asks to merge. A run of `ci` by hand takes more than ten machines for the same answer.

`extended.yml` is the extended nightly run, which is not a required check: macOS, Linux on arm64, Android in its emulator, Windows with Direct3D 12 (with the sample games exported, played and read through UI Automation, and Studio packaged), and every fuzz target for five minutes. `ios.yml` builds for the iOS simulator and plays there, on request only. `windows-programs.yml` builds a branch's Windows programs for `tools/remote_build.sh`, on request only ([Windows](platforms.md#windows)). A red night opens an issue, `The nightly run is red`, which names the jobs and is kept to the last night's; a green night closes it.

At night its Arm job tries a character in 300 closed rooms that no run had before. A run by hand, a release's too, judges a commit and plays the fixed ones, unless `rooms` is set. A room that ever failed joins the fixed ones, in `laws_test.cpp` of the physics modules.

## Tests

Each module's tests are one executable registered under the module's name; scenarios across modules are in `tests/scenarios`, and each host program's tests beside it. The harness (`tests/harness`) registers named test functions with one failure macro, `RAWFRAME_EXPECT`, which reports and continues, and runs the fatal path in a child process.

Tests that drive windows, browsers, headsets or played games, or that hold a real-time bound, carry the label `integration`: they stay out of the `changed` tier, run in `clang-development` only, a few at a time, and are kept to one scenario for each path a player or an author takes that a module's own tests cannot reach. Studio has five: started, its command palette, a shared session joined, a game played in its viewport, and an export. A failing test is never run again: it fails the check. One known to fail now and then gets the label `quarantined`, with its issue in a comment on the line above. No pull request and no merge runs it. The nightly run does, last and through `tools/quarantined.py`, which prints each one that failed with its issue and its output, and does not count it.

Where lavapipe is installed, a device test that finds no adapter fails instead of skipping, and the loader sees lavapipe alone, so every run draws on the same rasterizer.

## Fuzzing

The fuzz targets (`tests/fuzz_*.cpp` beside each module that reads untrusted input) are built only in `clang-sanitize`. As tests, each runs a fixed 50,000 inputs from a fixed seed and its committed seed inputs, so a run is the same each time. CI's logs are public, so a failing fuzz target's output stops before libFuzzer prints the input; the finding is reproduced by running the target locally.

The extended nightly run fuzzes every target for five minutes through `tools/fuzz_target.sh`, which reports a finding by its target, kind and sanitizer report only. Five machines share the targets by their names (`tools/fuzz_shard.py`), and each runs two at a time. Each shard's corpus carries over in an Actions cache entry, minimized with libFuzzer's merge before it is saved; a shard that found something saves nothing. A crash becomes a regression test in its module's suite.

## Budgets

Over a budget, tests are pruned or merged before anything else is added. Integration tests are the expensive part: each plays a server, a client and a GPU on the processor, so they are kept to a few end-to-end scenarios. [benchmarks.md](benchmarks.md) covers the tick and download budgets the nightly tier measures.
