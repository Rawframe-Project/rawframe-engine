# Rawframe Engine

A network-first engine for 2D and 3D games and real-time simulations: a C++23 core, games written in Kest and text documents, headless tools, and Studio as an optional editor over the same operations. [docs/internals/overview.md](docs/internals/overview.md) explains how the parts fit. Tests, documentation and pull requests follow the [repository standard](https://github.com/Rawframe-Project/.github/blob/main/docs/repository-standard.md).

It never compromises on:

1. **A game is made without Studio.** Every authoring change is a session operation a script can run, and it lands there first. Nothing is editor-only.
2. **The server decides.** Clients send input and commands, never state. Local play runs a server too.
3. **Determinism.** Simulation gives the same bits on every platform and compiler.
4. **One owner per concept.** One module, one name, one public path; no globals, singletons, service locators or static registration.
5. **Untrusted input.** Files, network data, scripts and mods are validated, bounded, refused with errors in every build, and fuzzed.

## Commands

```sh
cmake --preset clang-development && cmake --build out/clang-development   # the daily tree
tools/check.sh quick          # what the pre-push hook runs: rules, docs, format (< 30 s; 45 with a changed shader)
tools/check.sh changed        # also the tests the change reaches (< 2 min)
tools/check.sh pr             # the pull request check, and the integration tests; full and nightly go further
ctest --test-dir out/clang-development -R '^world$'                 # one module's tests
out/clang-development/modules/world/rawframe_world_tests Barrier    # the cases whose name contains Barrier
```

CI is the full check: before a push, run the tests the change reaches, not a whole tier. The tiers need Linux; `windows-development` builds natively for Direct3D 12 and the real GPU. [development.md](docs/operations/development.md) has the presets, the toolchain and the [generated files](docs/operations/development.md#generated-files).

Before pushing a change a played game can show, play it with the `verifying-a-change` skill and put what the run showed in the pull request. Passing tests do not show that the engine still plays.

## What no check will tell you

- **Generated and vendored files.** Shader containers, the CLDR tables, the math constants, the material functions, Studio's icons and the packing golden vectors are written by tools: change the input and regenerate. `third_party/` moves only through its update scripts ([dependencies.md](docs/operations/dependencies.md)).
- **The self-hosted runner** runs this repository's branches only. Never give it a job a fork's pull request can reach, and never check out a pull request's code under `pull_request_target`.
- **A skip is not a pass.** Without lavapipe or the shader toolchain, pixel and material tests skip; a rendering change is unchecked until they ran.
- **Shared caches.** Leave `~/.cache/rawframe` and the `out/<preset>` trees; they take many minutes to rebuild.
- **Simulation state** takes nothing from wall time, thread timing, addresses or a hash container's order, and its randomness only from declared World streams.
- **Kest stages, never mutates.** Scripts change the World through command buffers applied at barriers. Every new door says whether untrusted code may call it; one that writes, or reaches outside the World, is not safe for untrusted code.
- **Formats.** What leaves a process is written field by field in a declared order. A change to the wire, a checkpoint, a save, a Build or a cooked format is a new generation with its golden values in the same pull request, and only one is open at a time: ask the net lane first.
- **Failures** are `result::Result` passed on with `RAWFRAME_TRY`. Assertions state what must hold inside the engine; input from outside the process gets an error, never an assertion.
- **Fragment shaders** read every input they declare, since Direct3D 12 links stages by place.
- **Capacities** of the execution layer live in `rawframe/execution/bounds.h` alone.

## Testing

- Add a case to the module's existing test file, through public headers; cross-module scenarios go in `tests/scenarios/`. Test Studio through the authoring session, not its window.
- A flaky test is never retried: it gets an issue and the label `quarantined`, with the issue on the line above.
- A new reader of untrusted input gets a fuzz target (`rawframe_module_fuzz`) with seeds.

## Pull requests

Scopes: `base`, `execution`, `composition`, `host`, `world`, `kest`, `network`, `replication`, `physics`, `navigation`, `content`, `cook`, `packaging`, `launcher`, `render`, `material`, `ui`, `input`, `window`, `audio`, `animation`, `localization`, `scene`, `authoring`, `studio`, `tooling`, `xr`, `web`, `android`, `ios`, `games`, `deps`, `build`, `check`.

A change of results (a golden value, a format, a cooked output) says so in its body and names who sees it. A change to a game description line, a configuration key, a command line or a document format updates its page of `docs/user/`.

Several agents work here at once, each in one lane: [lanes.md](docs/operations/lanes.md) says what each owns, and `gh issue list --label "lane: world"` lists a lane's issues.
