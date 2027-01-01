# Debugging

Where to look when a program, a test or a played game misbehaves.

## Logs

Every host program writes its diagnostics as newline-delimited JSON on standard output: one record a line, each with a domain, a code, a severity and typed fields. `diagnostics.minimum_severity` filters them. A game's own records, from its systems' `rawframe.log` calls and `print`, are coded `game_log` with the system and the tick; `kest.log_level` and `kest.log_mute` choose which of them are written. Records are bounded and redacted before any sink writes them; a full buffer drops the newest record and counts the loss in a record of its own. A program's summaries at its stop (`tick_summary`, `frame_summary`, `kest_summary` and others) say how its run went, and most tests read them.

Where a frame's time goes, any program says at its stop: `iteration_summary` how long the Host's iterations took and how long until their picture was handed over, `phase_summary` the same for each participant in each phase, with its share of them all. Loading is in the shares and in the longest, not in the median. A participant that waits for the device, or for a window to take its picture, counts the wait as its own. Where the picture is made beside the World (`host.drawing_beside`), `iteration_summary` also says how long iterations waited for the picture before (`waitedP50`, `waitedP95`) how many went on without one (`withoutPicture`), and how many pictures were made beside (`picturesBeside`). `host.drawing_beside = false` runs all phases in one row, which tells a fault of the two threads from any other.

### What a frame waited for

The summaries say how long parts took, not which one a slow frame waited for. For that, any program that reads and writes files takes a timeline:

```sh
rawframe-client --config client.conf --set timeline.file=timeline.json
```

As it ends, the file holds the last seconds (`timeline.seconds`) of each thread before the stop began, and the stop itself: the Host's iterations and every participant's phases in them, each system of each tick, presented and predicted ones too, the drawing and the handing over of frames beside it, and each task on a worker, by the participant that asked for it. A wait is a span of its own. Open it at [ui.perfetto.dev](https://ui.perfetto.dev), a page of Google's. It reads the file in the browser, but the page itself reports its use to Google. Arrows lead from where work was asked for to where it was done, and from its end to the wait it ended. From the end of a slow frame, go back along them.

`tools/timeline.py` goes back along them for every frame of the file and says what frames wait for, on average and in the slowest ones:

```sh
tools/timeline.py timeline.json                       # a client's frames, each to the end of its handing over
tools/timeline.py timeline.json --each "iteration"    # a server's iterations
```

Each moment is told once, by the one span the frame could not do without. So making what stands on top faster makes the frame faster, and making what is not there faster does nothing. "Until it was begun" is the time from asking for a piece of work to its beginning, in which its thread was asleep or busy with something else, and "nothing recorded" is time in which a thread had no span, as a Host that rests until its next iteration.

It is Chrome's trace format, so other viewers read it too. Each thread keeps its last 65,535 spans and the file 262,144 or some 64 MB, the newest; `timeline_written` in the log says how far back it goes. A program that crashes writes none.

A slow picture that comes once in ten minutes catches itself: with `timeline.longer_than_ms=50` whatever led to a picture or a tick over 50 ms is written beside that file as it happens, `timeline-long-1.json` and on, at most eight in a run. `timeline_written` says how long it took (`tooLongMs`) and which file it is (`long`). The first pictures of a game that still loads are long too and use up the eight: set the limit above those. Files of the run before are written over one by one, so delete them first. The Host copies the rings for it, which holds it up for a moment, so the picture after one may be a little late too.

A module that wants a finer step records one with `execution::SpanScope` on the timeline its context gives it (`ParticipantContext::timeline`), under a name asked for once.

A launch failure before diagnostics exist (an unknown argument, a configuration that does not parse) goes to standard error as plain text and exits with 64, or 65 for the configuration. Otherwise the exit code is the run's reason in its portable category, and the reason itself is logged once as the run ends.

## Crashes

A host program that crashes writes a bounded crash record to standard error before it ends as it would have: what happened, the code and address, the thread, the program's base address and up to 32 return addresses. Symbolize the addresses against the program's base with `llvm-symbolizer` from the same build. On Android and iOS standard error is the client's log.

Assertions (`RAWFRAME_ASSERT`) are on in the debug, development and sanitizer trees and compiled out of `shipping`; contract checks (`RAWFRAME_CHECK`, `RAWFRAME_PANIC`) stay in every build.

## Sanitizers

`clang-sanitize` runs every test under AddressSanitizer and UndefinedBehaviorSanitizer; `clang-thread` under ThreadSanitizer. Suppressions for other libraries' leaks and races are in `tools/libraries.lsan` and `tools/thread.tsan`, each entry with its reason. A sanitizer's report is always a finding: such a test is never run again to see whether it passes.

## A running game

A dedicated server or client configured with `tooling.endpoint` and `tooling.token_file` serves a tooling endpoint beside the game's own protocol (ALPN `rawframe-tooling-v1`), admitting clients by token for the grants `tooling.grants` names (`inspect`, `view`, `debug` and others). Through it:

- `rawframe-author connect <endpoint> <pin file> <token file>` reads the World: its status, its entities a page at a time, and one entity's components by field name.
- `rawframe-debug` speaks the Debug Adapter Protocol: line and function breakpoints in Kest, stepping, and each frame's locals while the server waits inside its tick. [Debugging Kest](../user/debugging-kest.md) shows how to attach from VS Code.
- Studio's Profiler and Network panels read each system's time and each connection's replication.

The endpoint must be on the loopback address of the same machine for the debugger.

## Prediction divergence

A predicting client checksums its player's confirmed state and the server compares it with its own; a mismatch is logged as `prediction_divergence`: a connection's first, and then each time it has had twice as many, with the count. A server that captures them logs each. In development builds:

- `replication.divergence_capture` on the server and `bots.divergence_capture` on a client keep the latest checksummed records with what they hashed, so both sides of a divergence can be set side by side.
- `bots.divergence_drill` flips one bit of every state a client hashes, so the server must find each record diverged: a check that divergence detection still works.

Neither exists in a shipping build.

## Drawing

`render.adapter` runs the same client on another graphics card of the machine, and `render.device = software` on the processor.

The modules' tests read no configuration. `RAWFRAME_TEST_ADAPTER=radeon` runs those of `render`, `render_scene_gpu`, `render_canvas_gpu`, `cover_gpu` and `studio` on the card with that in its name, and each case prints `card:` and the name of the one it got. A name no card has fails the run, so that a slip does not run them on the card someone else is timing on. A character's test in closed rooms (`physics2d`, `physics3d`) names a room that fails by its number, and `RAWFRAME_FIRST_ROOM=<number> RAWFRAME_ROOMS=1` plays that one again; each night it plays hundreds that no run had before.

The drawn tests of the arena and of the bake follow it too, but for one that asks for the software rasterizer.

Not everything that draws follows it: the tests of the client, Studio and the exports, which need Linux and its X server, and those of the author's thumbnails still open the fastest card, a headset's test the one its runtime names, and the cases of `render` about choosing a card the one they choose. So while someone is timing, run the modules' programs and the drawn tests one by one and not the whole of `ctest`.

A pass that reads a part of a buffer or a texture that nobody wrote gets what an earlier frame left there, which can look right for a long time. Maul RHI can fill it with a value that shows (NaN, magenta). After a change of a pass, set `def.fillTransients = true` by hand in `Device::State::found` (`modules/render/src/device.cpp`), run the module's tests and look at a picture, and take it out again. Never time a frame with it.

## Window tests

Window tests run under an X server of their own (`tools/xvfb_run.sh`), so tests started at the same moment never share a display. To watch one, run its command from `ctest -N -V -R <name>` without the wrapper. A played-game test passes on records its programs log; its full output is in `out/<preset>/Testing/Temporary/LastTest.log`.
