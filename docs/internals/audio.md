# Audio

How a client hears its mirrored World. The modules are `audio` (decoding, the mixer, declared sounds, streaming and device output over Maul Audio) and `world_audio` (emitters and the listener in the World). A dedicated server carries the sound components as plain values and links none of this.

## Documents

- A game's **mixer** (`mixer` line) is an `audio.mixer` document: the one tree of buses with sends that routes all sound, and the concurrency sets sounds share voices in. Each bus carries a role from a closed set, so a player's volume settings bind to a role, never to a name. Its snapshots are named mixes: `audio::Snapshots` keeps each one's weight, moving toward in or out over the seconds a present system sent it with, and each frame lays the active ones over the document's faders and effect values in the order they came in, writing what changed to the mixer as a fader or an effect parameter; the role volumes stay on top, as the mixer adds them to every fader. A snapshot with an identity may also be brought in by a `rawframe.sound.Zone`: each frame `WorldAudio` finds the zones the listener is in, about their poses, takes the one of the highest priority (the least entity among equals), and when its snapshot is another than the frame before's, releases the old over its zone's fade and activates the new over its own; the hearing then updates the snapshots, so a zone entered moves its mix that frame.
- A **sound** (`sound` lines) is an `audio.sound` document: its variants and how one is picked, the ranges a play draws its volume and pitch from, how it loops, the bus it routes to, the voices it shares, and how it fades with distance. A sound is declared once and played by identity.
- A game's **acoustics** (`acoustics` line) is an `audio.acoustics` document: the materials static bodies are made of, each by identity with the share it lets through in three bands.
- A game's **music** (`music` line) is an `audio.music` document: clips of stems at a tempo, playlists of clips, and the transitions between them, each stem a declared sound.

All are parsed and checked, never executed.

## Playing

Each play of a declaration is an instance: it picks its variant, draws its volume and pitch, counts in its concurrency set, fades with its distance from the listener (its highs too, by its `air`, through a filter of Maul Audio's direct effect the mixer keeps for each voice, made with the mixer so the mix thread allocates nothing), is hidden by the walls of an acoustic scene when it asks for `occlusion` (Sounds keeps a Maul Audio spatializer whose ray queries go to the scene, steps it at each update and at each such play so a sound starts behind its wall, and hands each instance's occlusion and transmission to the same filter), and goes virtual rather than silent when it has no voice, so it comes back at the right place when one frees. An entity with a `rawframe.sound.Emitter` component plays its declared sounds from where its pose puts it; the one active listener is bound to the client's player. Present systems play sounds through emitters of their own, and a predicted effect may name a sound ([prediction.md](prediction.md#effects)).

## Walls

The acoustic scene is the client's own predictor's static geometry. A predictor with 3D physics lends it, with the predictor's World, through world_kest's `ClientStatics` capability (`rawframe/world_kest/client_statics.h`) from when it is made until it ends; physics3d's `StaticGeometrySource` is the read-only part of its queries this passes on. The hearing participant asks for the capability where there is one and gives `WorldAudio::hearStatics` what it lends each frame, holding nothing across frames, so a predictor gone is never read. `WorldAudio` reads the geometry again only when the source or its revision changes, reads each shape's `rawframe.sound.Surface` from the predictor's World, and makes a new `AcousticScene` for the Sounds when either changed: the scene's material nought lets nothing through, and the game's declared materials follow in their order. A client that predicts no 3D physics lends nothing, and every path is clear.

## The mix

The mixer sums playing sounds through the layout's buses, their effects, faders and sends, into interleaved stereo. Two threads meet only through bounded queues:

- the owner thread plays, stops and changes things through a command queue;
- the mix thread renders without locks, allocation or blocking, and hands back what finished through a second queue, so every release happens on the owner's thread.

A mixer given an HRTF set (`MixerSettings::hrtf`, loaded at its own rate; a set loaded at another is refused, since its responses would place every sound wrong) is binaural until told otherwise (`Mixer::setBinaural`). It makes a Maul Audio binaural effect for each voice with the mixer, so the mix thread allocates nothing, and hears a mono voice that has a place through it: the voice unpanned, then its air and occlusion filter, then both ears from where it is. Stereo voices, voices without a place, and every voice of a mixer that is not binaural keep their pan. Sounds hands each spatial instance's place in the listener's frame (+x right, +y up, -z ahead) at its play and, while the mixer is binaural, at each update. The set the engine carries is Maul Audio's SADIE II KU100 at 48 kHz (Apache-2.0), in `third_party/maul-audio/data/hrtf/` with its notice. Its output is close across platforms but not bit for bit, so its tests hold each level to -50 dB of what was measured.

The mixer counts the frames it has rendered (`Mixer::clock`), and a play or a stop may name the frame it happens on: the mix thread begins a voice at that frame within its block, leaving the frames before it silent, and starts a stop's fade on its frame. Music lands on the beat this way, whatever the block size or when the owner thread asked. A frame already rendered when asked for happens at once, counted late.

An output opens a device at its own rate through Maul Audio (PipeWire, PulseAudio or ALSA, each opened at run time on Linux; WASAPI on Windows; Core Audio on Apple's platforms; AAudio on Android), and its real-time thread renders a mixer made at that rate into every buffer the device asks for. It follows the device it should be on, by the notifications Maul Audio queues, taken in once a frame: a stream on the default is moved by the library, and one on a chosen device is made again on the default when that device goes and on the device when its key comes back, at the rate its mixer was made at, the platform converting where the new device runs at another. Devices are chosen by key, never by id, since an id dies with its device. In the browser, which plays sound from its own thread, the client renders into a sink once a frame and the page drains it onto an AudioContext.

## Music

`audio::Music` plays a music document over the Sounds, on the mixer's clock. A change asked for lands on a frame it works out from the clip playing: its start, tempo and beats per bar give the next beat, bar or end. Each stem of a clip is a play of its sound with that frame as its `at`, so the stems begin together, to the frame; a stop with its fade lands on the same frame. The player hands the mixer what lands within a lead of a fifth of a second, keeping a margin of a twentieth, so a frame is never asked for after the mix thread rendered it, and keeps the clips after it (a playlist's next, a looped clip again) as segments it hands over the same way.

The music is presentation, as other sound is. A present system's `sound.music`, `sound.silence` and `sound.stem` set what the client's `PresentedVolumes` hold, and the hearing participant hands what changed to the Music each frame. From silence, music begins on the next bar of the World's grid: the participant gives the Music how far that grid, begun at the tick `sound.music` named, has run at the time the client shows (`ClientView::seconds`), and the Music lands on its next bar in the bars of the first clip. Gameplay counts the same grid with `sound.beatAt`, pure Kest over ticks, so it gives the same beat on every machine without reading the audio clock.

## Clips and streaming

Clips are cooked into one of two forms: 16-bit PCM WAVE, the short-form tier, or Opus, the lossy tier, for long sounds. Every decoder is bounded and refuses what it does not fully understand. A streamed sound stays encoded in memory and is decoded a little ahead of where it plays, on an executor's worker, into a bounded ring the mix thread reads. The mix thread never decodes and never waits: a ring run dry is silence, counted. A game's sounds are read by resource identity and held while the loader lives, so nothing the mixer plays is evicted under it.

`audio.play` turns playback on for a client; `audio.record` records what a client heard to a file, which tests read instead of a device.
