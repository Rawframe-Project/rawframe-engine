# Troubleshooting

Every program logs one JSON record a line on standard output, and stops with a record saying why. Read the log first: most problems name themselves there.

## A game does not start

- **The game description is wrong.** `start_failed` has the first fault, and a `game_fault` record before it each of the others, up to twenty in all: the line, the word it read and the nearest name there is. `rawframe-cook` lists the same. What may only follow from another fault is told once that one is mended.
- **`kest` errors when the program loads.** The program did not compile, or an entry does not take the columns its `system` line lists in that order, or a Kest type does not have its component's size and alignment. The record names the file, line and entry.
- **A door is refused.** The program asks for a door its machine does not offer: a component's lookup a system did not declare with `lookup`, a stream not declared with `random`, or, for a mod, a door not marked safe for untrusted code. The record names the door.
- **A setting is refused.** A configuration line is malformed, repeated, or out of range; the server stops before it starts and says which.
- **No catalog.** The game's string tables and translations do not make a catalog: a translation of a key the table lacks, or a message reading an argument its source does not.
- **The processor is too old.** The error says that this processor cannot run the physics. On x86-64 a game with physics needs AVX2 and FMA, which in November 2026 95 of 100 players on Steam had. Nothing in the game or its settings changes that.
- **Content does not verify.** A Build, library or record failed its signature or digest. The installation is untouched; reinstall or update from the origin.

## Players cannot connect

- **The client is refused at admission.** The client's log says why, as `refused_by_server`, with the version of its own engine. Compatibility is exact, with no downgrade: both must have the same game and the same version of the engine, to the last number, since another version may work out a tick differently. Export both from the same tree, and update players and server together.
- **The certificate does not match.** A client pins the server's fingerprint; a server that made a new certificate wrote a new fingerprint file. Point the client at the current file, or give the server a certificate for its host name.
- **Browsers cannot reach the server.** The page reaches the server on the host it came from, at the port in `play.json`, over UDP. Open that UDP port, and serve the page from the same host.
- **A player is dropped.** The record says why: idle past the timeout, protocol strikes from malformed input, or guaranteed events that could not be delivered in time.

## The player jumps back

The client mispredicted: its predicted systems gave a result other than the server's. Look for `prediction_divergence` in the server's log, and see [multiplayer](multiplayer.md#responding-at-once-prediction) for what a predicted system may and may not do. In development, `replication.divergence_capture` and `bots.divergence_capture` keep both sides of a divergence to compare.

## The server falls behind

The server's `tick_summary` gives its tick durations. A World that falls behind catches up a few ticks an iteration, then closes admission (degraded) and finally reports itself overloaded. Systems that run out of fuel are named in the log; Studio's Profiler shows each system's time.

A server started along with a player's own game, as an exported game's launcher and Studio's Play do, does not end for it, nor does a player's client: the game plays slower instead, and `plays_slower` in the log says how much time was lost.

## Bodies pass through each other

- **A body could not be made.** The log names it and says why, as `body_refused`.
- **More bodies lie against each other than a World has room for:** 32,768 pairs of them, which some 2,900 bodies in one heap need. The log says so once, as `pairs_dropped`. Have fewer in one place, or let what stands be fewer, larger shapes.

## Something in the game never happens

A system that is refused changes nothing in that tick and is run again in the next, so a game goes on without it and nothing stops. The log names it, in the server's as `system_failed`, in the client's as `present_failed`, `frame_system_failed` or `predicted_failed`: once at the first failure, then once a minute with the number since. `error` has the reason and the line of the script. When it runs again the log says `system_runs_again`, `present_runs_again`, `frame_system_runs_again` or `predicted_runs_again`.

The most common reason is a component the script reads and the system's line in the game description does not name: add it as `read`, `scan` or `lookup`.

A `present` or `frame` system sees only what its client has: components on a `replicate` line, and those on a `presentation` line, which attaches them or, without `on`, leaves that to the systems. One that runs over any other is refused as the game loads. One that looks up any other is told of once in the client's log, as `present_looks_up_nothing`, and never finds one.

A game's admission rule that fails keeps the client out. The server's log has the reason in `admission_rule_failed`.

## Nothing is drawn or heard

- **No device.** A client whose graphics card cannot be used says so in a box and logs `device_unavailable`; `adapter_left_out` and `adapter_refused` before it name each card, its driver's version and the reason. The engine needs Direct3D 12 with feature level 12_0 and shader model 6 on Windows, and Vulkan 1.3 on Linux. The newest driver from the card's maker is the first thing to try. On Linux without a graphics card, Mesa's lavapipe (`mesa-vulkan-drivers`) is enough to play.
- **No sound.** Playback is on only with `audio.play`; a game that declares no mixer plays in silence.
- **An effect is missing.** A part of the picture failed on this graphics device and the game went on without it. The log names it and the reason once, as `part_left_out`. Please [report it](#reporting-a-problem) with that record: it is a fault of the engine or of the graphics driver. Setting `render.leave_out_parts` to `false` ends the game there instead.
- **A material is white, or a leaf is a flat card.** The materials' own shaders are not in use, most often because the game was cooked with another version of the engine: the log says `scene_programs_of_another_scene`, with how many materials it is. Cook the game again with the engine that plays it. Where the graphics device refused one, the log says `scene_program_refused`, with the material and the device's reason.
- **A material is missing.** A material that needs a shader of its own is refused by a cook without the shader toolchain, or with another engine version's; the cook names the material, and says which tool it did not find and where it looked.

## Reporting a problem

Open an issue with the program, the platform, what you did, and the log's last records. Security problems go through GitHub's private vulnerability reporting, never an issue.
