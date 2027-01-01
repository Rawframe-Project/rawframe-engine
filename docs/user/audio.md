# Sound

A game declares its mixer and its sounds as documents, and entities play them through emitter components. A dedicated server carries the components as plain values and plays nothing. How it works is in [audio internals](../internals/audio.md).

## The mixer

A game's `mixer` line names an `audio.mixer` document: one tree of buses from the master, each with a volume, effects (dynamics, reverb and others) and sends to other buses, and the concurrency sets sounds share voices in. A `rawframe/reverb@1` effect takes `decay` (seconds to fall 60 dB, 0.1 to 20), `preDelay` (nought to half a second), `early` and `late` (the early reflections' and the tail's levels in decibels), `damping` (how much faster the highs die, nought to one) and `mix`; its tail is Maul Audio's reverb, its early reflections the engine's.

Effects that color a sound, each `bypass`able and each `mix` the wet share, nought dry to one wet:

| Type | Fields |
|---|---|
| `rawframe/chorus@1` | `delay` (5 to 50 ms, default 20 ms), moved by an oscillator of `rate` (0.01 to 20 Hz, default 1) and `depth` (nought to one of the delay either way, default 0.5); `feedback` (-0.95 to 0.95); `mix` (default 0.5) |
| `rawframe/flanger@1` | As a chorus, with a `delay` of 0.5 to 10 ms (default 2 ms) |
| `rawframe/phaser@1` | `stages` (2 to 12, even, default 4) of all-pass, whose notches move round `center` (50 to 10,000 Hz, default 800) by `depth` of two octaves either way at `rate`; `feedback`; `mix` (default 0.5) |
| `rawframe/tremolo@1` | A level that dips by `depth` (default 0.5) at the bottom of each cycle at `rate` |
| `rawframe/distortion@1` | The signal driven by `drive` (nought to 48 dB) into a `shape`'s curve: `soft` (tanh, the default), `hard` (a clip at full scale) or `fold` (a sine's, which folds back what passes full scale); then `level` (-48 to 24 dB); `mix` (default one) |
| `rawframe/waveshaper@1` | As a distortion, through its own `curve`: 2 to 64 points from -1 to 1, spread evenly over the input from -1 to 1, the curve straight between them |
| `rawframe/bitcrusher@1` | `bits` (1 to 24, default 8) each sample keeps, and `sampleRate` (500 to 48,000, default 48,000), how many are taken a second, each held until the next; `mix` (default one) |
| `rawframe/pitch_shift@1` | `semitones` (-24 to 24, required) up or down, keeping the sound's length, by Maul Audio's pitch shifter over a `window` (a power of two from 256 to 8,192 frames at 48 kHz, default 2,048, and near as long at every other rate, within 256 and 8,192 of the frames there: at 8 kHz the shortest is 32 ms, not 5) that is also its latency, 43 ms by default; the dry signal is delayed to meet it; `mix` (default one) |

A chorus, a flanger and a phaser move their right channel's oscillator a quarter cycle on from the left's, so the two sound apart. What a game or a snapshot moves while they play glides over a block of the mixer's, a shift over a quarter of its window; only a bitcrusher's `bits` and `sampleRate` are heard as they change.

```json
{
  "kind": "audio.mixer",
  "formatVersion": 1,
  "master": {
    "busId": "b64c164e5d653e5c", "name": "master", "role": "master",
    "effects": [ { "type": "rawframe/dynamics@1", "processor": "limiter", "threshold": -1, "attack": 0.001 } ],
    "children": [
      { "busId": "72d352d73ed19e64", "name": "music", "role": "music", "volume": -12 },
      { "busId": "691c5abeb88d55ee", "name": "effects", "role": "sfx", "volume": -6 }
    ]
  }
}
```

A bus's `role` is what a player's volume settings bind to, never its name.

The limiter on the master is the game's to write: the engine adds none. Loud sounds together, and a loud one at another pitch, may pass full scale, and a device may cut what does hard, which is heard as crackling. A limiter holds it below: nothing passes its `threshold` and `makeup`, for it sees a peak a millisecond and a half before it is heard, and its bus is heard that much later, by twice that through two of them. Put one on the master rather than on one of several buses that play the same sound, which would no longer be heard together. One with a `key` follows the other bus instead, and holds nothing. A client whose mix is past full scale for ten milliseconds of a second says so once in its log, as `mix_past_full_scale`.

64 sounds are heard at once. Where more would be, the loudest have the voices, as the listener hears them: their own volume, what their parameters make of it, and distance, but not a wall between or what a bus does to them. A new one takes the voice of the quietest, which fades out in 50 ms, if it is 3 dB louder than that one. A sound with a higher `priority` in its document (0 by default, up to 1000 either way) goes before every lower one, however quiet: give one above 0 to a sound that must be heard, such as speech or a signal, and one below 0 to what may go first, however loud. An endless sound above 0 holds its voice for as long as it plays within hearing. Music goes before all.

An endless sound without a voice keeps its place in time and comes in there when it is among the loudest again, or from its beginning with `"virtualization": "restart"`. What an emitter plays on while `playing` waits as well, endless or not. Any other is not heard, or is cut short, unless its document lets it wait: `"virtualization": "track_position"` for one that comes in where it would be by then, `"restart"` for one that comes in from its beginning. Either is lost if its length is over before it has a voice, so what must be heard needs a priority and not a wait. A client logs `voices_full` once where a sound was lost so, and `priority_sound_lost` where it had a priority above 0; `sounds_full` says that a sound was refused since 1,024 already play, wait or are out of hearing, none of which it goes before; its summary counts the lost ones (`lostForVoice`), how often one began to wait (`waitedForVoice`; an endless sound may end while it does) and those that gave their voice to another (`yieldedVoice`). Many endless sounds are the usual cause: twelve wheels with three loops each hold 36 voices for as long as they roll. A concurrency set holds how many of a kind sound at once.

A mixer's `snapshots` name mixes a game moves between, a pause menu's or one under water, each after the master and the concurrency sets:

```json
"snapshots": [
  {
    "name": "paused",
    "buses": [ { "bus": "72d352d73ed19e64", "volume": -24 } ],
    "effects": [ { "bus": "691c5abeb88d55ee", "effect": 1, "parameter": "cutoff", "value": 800 } ]
  }
]
```

Each moves bus faders (by `busId`, a fader once) and effect values: an effect by its place in its bus's chain (`effect`, from nought), an equalizer's band by its place (`band`), and a `parameter` that may change while it plays, by the name its effect's own field has (`level`, `cutoff`, `resonance`, `feedback`, `mix`, `frequency`, `gain`, `q`, `threshold`, `ratio`, `attack`, `release`, `makeup`, `knee`, `decay`, `early`, `late`, `damping`, `rate`, `depth`, `center`, `drive`, `bits`, `sampleRate`, `semitones`), to a `value` in that field's range. At most 32 snapshots, each moving 64 effect values at most. A client's present systems bring one in with `sound.snapshot(name, seconds)` and take it out with `sound.release(name, seconds)`: its faders and values move to its own over those seconds, straight between, the one brought in last laid over the rest, and back when it is taken out. The player's volume settings stay on top of them. A snapshot an area of the World brings in has a `snapshotId`, 16 hex digits not all nought and used once, before its `name`.

### Headphones

A player on headphones may hear where a sound comes from all round, above and behind too, and not only left or right. A game offers it by the set of measured ears it carries, a file of its own:

1. Bring in an HRTF set, a `.maudhrtf` file, as any other [asset](assets.md). A package of Studio has one in `headphones/`, and the engine's sources in `third_party/maul-audio/data/hrtf/`: SADIE II's KU100 dummy head, 854 KB, under Apache-2.0.
2. Name its resource last in the mixer document: `"headphones": "<32 hex digits>"`.

An [export](exporting.md#licenses) writes the license the set carries into `LICENSES.txt` by itself.

It is off until the player asks for it, since no program can tell headphones from loudspeakers for sure, and over loudspeakers it sounds wrong. A settings menu asks, and a present system says so with `sound.headphones(on)`; until one does, `audio.headphones` in the client's configuration holds, `false` by default. Sounds move from the one to the other while they play. The set is read when it is first asked for, and a client that never does spends nothing on it. A game that carries none, or one that does not read, stays as over loudspeakers, and the log says `headphones_unavailable` once.

Only a sound of one channel with an `attenuation` has a place to be heard from: a stereo clip, music and the interface stay as they are. The 32 loudest at the listener are heard so, each about six times the work of a panned one, and any past them are panned. A sound takes over from one of them when it is 3 dB louder.

Windows and macOS have a spatial sound of their own for headphones. The engine cannot see whether it is on, and with both on every sound is placed twice, which blurs it: say beside the setting that the system's is to be off.

### Controls

One number of the game's can move many sounds together: a train's speed, how deep it is in a tunnel, how tense a scene is. A mixer's `controls`, after its snapshots, name such numbers and say what each drives:

```json
"controls": [
  {
    "name": "bore",
    "glide": 0.3,
    "source": { "component": "51a3c0de44444a2b8c3d4e5f60718293", "field": "bore" },
    "drives": [
      { "bus": "691c5abeb88d55ee", "parameter": "volume", "curve": [ { "value": 0, "result": 0 }, { "value": 1, "result": -9 } ] },
      { "bus": "72d352d73ed19e64", "effect": 1, "parameter": "cutoff", "curve": [ { "value": 0, "result": 12000 }, { "value": 1, "result": 900 } ] }
    ]
  },
  {
    "name": "tension",
    "drives": [ { "bus": "3b0e6f2a91c4d857", "parameter": "volume", "curve": [ { "value": 0, "result": -80 }, { "value": 1, "result": 0 } ] } ]
  }
]
```

A control with a `source` reads its number from the World by itself, each frame, and no script pushes it: a `component` the game declares, by the 32 digits of its identity, and a `field` of it by its path in the type (`speed`, `where.bore`): a number, or a `bool` as nought and one. It is the component of the entity that hears, the client's player or the active listener; or of what that one is attached to, such as the car it sits in, and so on up to eight; or else of the only entity that has one. Where there is none, or several and none of these, the control has its own `value` (default 0); for several, or a component this client does not have, the log says `control_undecided` once. The cook does not look for the component: a client with sound refuses the game as it starts where the game declares no such component or it has no such number.

A control without a source is what only the client knows. Its present systems set it with `sound.control(name, value)`, and it is at its `value` until then. A name the document does not give, or one with a source, changes nothing, as does the number it already has.

A control goes to a new number over `glide` seconds (0 to 10, default at once). Each of its 1 to 16 `drives` moves one thing by a `curve` as a sound's own drives have it, of two to sixteen points, straight between them and held past its ends:

- **`volume`** is decibels, at most 24, on top of the bus's fader, its snapshots and the player's volume. What several controls give one bus adds up, to 24 at most.
- **`pitch`** is a ratio, 0.125 to 8, times the pitch of every sound played into the bus or a bus under it. What several give multiplies, with the buses above too, within the same two. A sound that waits out of hearing goes on by it as well. One that changes more often than every 0.15 s is followed smoothly, a twentieth of a second late, without a `glide` too. Music keeps the time of its bars and does not follow.
- **An effect's value** is named as a snapshot names it, by `effect`, `band` and `parameter`, in that field's range. One control alone drives it, and no snapshot may move it.

A mixer has at most 32 controls. For one entity's own sound, an engine among many, give the sound [parameters](#sounds) instead.

## Sounds

Each `sound <16 hex digits> <file>` line declares an `audio.sound` document: its variants (the clips, by resource), the ranges each play draws its volume and pitch from, whether it loops (`"loop": {}`, or between a `start` and an `end` in seconds), the bus it routes to, its concurrency set, and how it fades with distance: full within `minimumDistance`, silent from `maximumDistance`, and between them by a `falloff` of `inverse`, `inverse_square`, `linear`, `logarithmic` or `curve`. A curve gives its own points, `"curve": [ { "distance": 5, "gain": 1 }, { "distance": 20, "gain": 0.25 } ]`, two to sixteen, their distances rising within the two, each gain nought to one; the gain runs straight from point to point, and holds the first point's before it and the last's after. `inverse` and `inverse_square` keep to their law for three quarters of the maximum distance and fade to silence over the last. Every play of a loop begins at the start of its wave, and rises over five milliseconds where that is away from nought, so a loop cut out of a longer recording does not click; with `"loop": { "begin": "anywhere" }` each begins at a place of its own in it. Give it to a loop many entities play at once, such as the wheels of a train's coaches or a row of torches, which would otherwise sound as one, and to a room's tone that comes back often. An emission `cone` (`{ "innerDegrees": 60, "outerDegrees": 120, "outerGain": 0.25 }`, each angle the whole cone's) keeps a sound full in front of where its emitter faces (-Z of a 3D pose, +X of a 2D one), at `outerGain` behind, and between by angle. `doppler`, nought to four, makes its pitch follow its emitter's and the listener's motion toward each other: one is as sound in air does, nought (the default) none; the pitch is held to a half and twice. An entity that is put somewhere and not moved there bends no pitch where the game says so with [`world.jumped`](gameplay-in-kest.md). A move faster than ten times the speed of sound (3,430 m/s) between two of the client's updates counts as a teleport and shifts nothing; a supersonic mover slower than that keeps its shift, held at the clamp. `air`, nought to four, makes its highs fade with distance as in air: one is air at 20 degrees and half humidity (ISO 9613-1), where a 12 kHz tone 100 m away is 24 dB down and a 200 Hz one a tenth of a decibel; nought (the default) none. On a device that runs below 25,142 Hz, such as a headset in a call, there is no air. `occlusion` makes the walls of the client's acoustic scene hide it: `ray` by the one line from the listener to it, `volume` by points in a sphere of `occlusionRadius` meters (0.01 to 100, given with `volume` only) round it, the share of them the listener cannot see; `none` (the default) hears it through walls. What a wall hides comes through at its material's transmission, in three bands (up to 800 Hz, to 8 kHz, and above), each crossing of a surface letting its share through. A sound that goes behind a wall, or comes out, takes a tenth of a second to be heard so; one that starts there is at once. Without a scene every path is clear.

```json
{
  "kind": "audio.sound",
  "formatVersion": 1,
  "variants": [ { "resource": "1274499474142e189b67a3b499591324" } ],
  "pitch": { "minimum": 0.95, "maximum": 1.05 },
  "bus": "691c5abeb88d55ee",
  "concurrency": "jumps",
  "attenuation": { "minimumDistance": 2, "maximumDistance": 30, "falloff": "linear" }
}
```

A sound's `parameters` let the game's own numbers move it while it plays: an engine that gets louder and higher with its speed, rain that follows how hard it rains. Each has a `name` and the `value` it has where the game gives none, and a sound has at most four. Its `drives`, at most eight, say what a `parameter` moves: the sound's `gain` (nought to 4, 1 as it is) or its `pitch` (0.125 to 8), by a curve of two to sixteen points that runs straight between them and holds its ends:

```json
"parameters": [ { "name": "speed", "value": 18 } ],
"drives": [
  { "parameter": "speed", "of": "gain", "curve": [ { "value": 0, "result": 0 }, { "value": 18, "result": 1 } ] },
  { "parameter": "speed", "of": "pitch", "curve": [ { "value": 0, "result": 0.75 }, { "value": 18, "result": 1 } ] }
]
```

Drives that move the same thing multiply, within what one may give, and all of it is on top of the `volume` and `pitch` a play drew. A pitch that a number keeps moving follows it smoothly, a twentieth of a second late, so an engine whose speed changes once a tick climbs without steps. After 0.15 s without a change the next is heard at once; a sound with `doppler` that moves has one all the time, so there a single jump goes over in about a tenth of a second.

Clips are WAVE, Ogg Vorbis or MP3 files the cook turns into short clips or Opus, as each clip's sidecar `tier` says; long sounds stream.

What does not stream is held decoded, four bytes a sample at the clip's own rate, and all of it shares 64 MiB: about three minutes in two channels at 48 kHz. The sounds take their room in the order the game declares them. One that finds none, or cannot be read, goes unheard; the log names it (`audio.sound_unavailable`) and the others play. The cook tells of a game whose sounds are too large, with the longest clips. So give long loops, ambiences and music `"loading": "stream"` with `"tier": "opus"` in the clip's sidecar, without which the cook refuses it: a minute of it takes under 2 MiB while it plays, not 22. A clip may also come from another Package than the game's: the cook names it as none of its sources', and a client starts only with that Package.

## Music

A game's `music <file>` line names an `audio.music` document: the clips its music is made of, the playlists that play clips in turn, and the transitions between them.

- A **clip** has a `name`, a `tempo` (20 to 400 beats a minute), `beatsPerBar` (1 to 32, four by default) and a length in `bars` (1 to 1,024). Its one to eight `stems` play together, each a `name` used once in the clip, a `sound` the game declares by its identity, and a `volume` in decibels (-80 to +24, nought by default). A stem's sound has no `attenuation`, is not loaded `on_demand`, has one `pitch` and does not begin `anywhere` in its loop: music is heard at the listener, not placed in the World, and its stems keep in step. A stem whose sound loops keeps playing to the clip's end; one that does not plays once.
- A **playlist** has a `name` and one to 64 clips by name, played in turn and round again; `shuffle` plays each round in a new order.
- A **transition** goes `to` a clip or a playlist, `from` a clip, or from any clip when `from` is left out. It lands `on` the next `beat`, `bar` or the clip's `end`, or `now` (the default); the clip it leaves fades out over `fadeOut` seconds and the new one fades in over `fadeIn` (each nought to 60), through as many clips as that takes; `through` plays a clip on the way, a sting, before the new one begins.

Names are a lowercase letter, then letters, digits or underscores, each used once among the clips and the playlists. At most 64 clips, 32 playlists and 256 transitions.

```json
{
  "kind": "audio.music",
  "formatVersion": 1,
  "clips": [
    {
      "name": "calm",
      "tempo": 120,
      "bars": 8,
      "stems": [
        { "name": "pads", "sound": "00000000000000a1" },
        { "name": "drums", "sound": "00000000000000a2", "volume": -6 }
      ]
    },
    {
      "name": "chase",
      "tempo": 120,
      "bars": 4,
      "stems": [ { "name": "drums", "sound": "00000000000000b1" } ]
    }
  ],
  "transitions": [
    { "from": "calm", "to": "chase", "on": "bar", "fadeOut": 0.5 },
    { "to": "calm", "on": "end", "fadeIn": 1 }
  ]
}
```

A client's present systems pick the music. `sound.music(name, from)` goes to a clip or a playlist by the first transition from the clip playing to it, or the first from any clip; with no transition, at once. Its grid of bars begins at World tick `from`: music that starts from silence begins on the next bar of that grid as the client shows the World, so what is heard keeps the beat gameplay counts from the same tick ([more on that below](#keeping-the-beat)). Asked again the same, it changes nothing, so a present system may ask each tick. `sound.silence(seconds)` fades the music out. Where the server is lost the music fades out, and begins anew as it was last asked for once the client is let in again; what a present system asks for in between is heard. `sound.stem(name, decibels, seconds)` moves every stem of that name, playing now and in clips to come, to a level over seconds, in a straight line of gain as the fades go: layers brought in and out as play heats up.

The mixer starts and ends each clip on its frame, whatever the size of the blocks it renders. The cook refuses a music document that does not read or names a sound the game does not declare. A clip, playlist or stem a present system names and the document lacks changes nothing, and the client's log says so (`audio.music_unknown`). Long stems are best streamed, as other music is (`"loading": "stream"`, `"tier": "opus"`).

### Keeping the beat

`sound.beatAt(tick, from, ticksPerSecond, tempo, beatsPerBar)` gives the `Beat` (its `bar` and `beat` from nought, and the `fraction` of that beat) a grid begun at tick `from` is at on `tick`. It is made of ticks alone, so a system gives the same beat on the server and on every client: gameplay on the beat. `ticksPerSecond` is the game's `world.tick_rate`. A predicted system runs on a tick ahead of the one shown, by about the client's latency, so the beat it counts there comes before the one the player hears.

The music plays by the clock of the player's sound device, the World by the server's. While the two agree to 30 ms, each clip begins on the bar the World is at, moved by those few milliseconds, so they do not part however long the game runs. What parts them by more is:

- a World that is paused or falls behind, or a sound device that is changed as the music plays;
- a transition `on` `now` or `beat`, `through` a clip that is no whole number of bars, or to a clip of another tempo or meter, whose bars lie elsewhere from the same `from`.

The music then keeps its own bars, which is right for a game that does not count them: nothing jumps. A game played to the beat writes `"resync": true` at the end of the document. A clip then begins as far into its first bar as the World is, and once the World has gone on evenly for a second, a clip that has parted from it is taken up on the next beat, at the place where it would be: after a pause of five seconds, five seconds back. To give a new clip bars of its own, ask for it with the tick it is to begin on as `from`.

## Reading what is heard

A client's present systems read the mixer's buses by the names the mixer document gives them (the first, where two have one name), in decibels: `sound.peak(bus)` and `sound.rms(bus)` give the louder channel's peak and root mean square. The peak rises at once and falls over 0.3 s, so a short sound between two frames still shows; the root mean square is evened out over about a tenth of a second, which is nearer to how loud the bus seems. `sound.band(bus, index)` gives the bus's power in one of `sound.BANDS` (ten) octave bands: nought is centred on 31.25 Hz, and each next one is an octave up, to 16 kHz. A full-scale sine reads -3 in its band. A band too rises at once and falls over 0.3 s, as a music visual or a light that pulses with the score wants. The mixer reads a bus's bands from the first time a present system asks for them, so the first reads are silence.

Silence reads -200: a bus the mixer lacks, a band past the last, a band above half the mixer's rate, and every simulation. What is heard belongs to the client alone, so gameplay never reads it.

## Beats and loudness

A game can act on a sound's rhythm: spawn on the beat, pulse a light with the music, judge a player's tap against the drum. The cook analyzes a sound whose sidecar sets `"analyze": true` (leave it out for no analysis) and maps its subasset `analysis/sound`:

```json
{
  "schema": 1,
  "resourceId": "5d0c2a7e9b1f4c38a6e2d4f0b8c1a973",
  "importer": "rawframe.audio",
  "settings": { "tier": "opus", "analyze": true },
  "subassets": { "analysis/sound": "0b7e3f1a2c9d4e58b6a1c0d2e4f6a8b1" }
}
```

An `analysis <16 hex digits> <file>` line names the sound, and `rawframe.analysis` reads its analysis by that identity, in seconds from the sound's start:

| Function | Answers |
|---|---|
| `tempo(analysis)` | Beats a minute, 60 to 180 or near the one its sidecar states; nought for a sound with no onsets, or none that fit the pace stated |
| `confidence(analysis)` | How sure the tempo and its beats are, nought to one: about 0.9 for music with a steady beat, 0.1 for a sound that has none |
| `length(analysis)` | The sound's length |
| `beats(analysis)`, `beat(analysis, index)` | How many beats, and one's time; -1 past the last |
| `beatAfter(analysis, seconds)` | The first beat at that time or after it; `beats` for none |
| `onsets(analysis)`, `onset(analysis, index)`, `onsetAfter(analysis, seconds)` | The same of onsets, where sounds start (a drum hit, a note) |
| `strength(analysis, index)` | How strongly that onset stands out of the sound around it |
| `loudness(analysis, seconds)` | Its short-term loudness over the 3 s up to then, in LUFS, every tenth of a second; -200 for silence and outside the sound |

Two cooks of one WAVE file are made to give the same analysis on any machine. Those of an MP3 or Ogg Vorbis file may differ in the last bits, since decoding it may. Where machines have to agree, as a server and what predicts it do, give them one Build.

The analysis is made once, by the cook, and every process reads the same numbers: the server's systems, a client's prediction and its present systems. A beat a server's system acts on is the one the player hears. An identity the game does not name reads as a silent sound with no beats. A mod brings no analysis, as it brings no sounds; its program may read the game's.

The beats are what the cook finds by ear, a few milliseconds from where they were played, and a quick piece may be counted at half its pace (172 beats a minute as 86). Where the count is wrong, state the pace after `analyze` in the sidecar, `"tempo": 172` (30 to 300, whole): the cook then looks for the beats within 3 % of it. For music made to a known tempo, `sound.beatAt` counts the [grid itself](#keeping-the-beat).

```kest
import rawframe.analysis

// The next beat of the music at the song's time, and how far off it is.
fn nextBeat(song: f64) -> f64 {
    let index = analysis.beatAfter(0x5d0c2a7e9b1f4c38, song)
    return analysis.beat(0x5d0c2a7e9b1f4c38, index) - song
}
```

## Walls

A client's acoustic scene is its level's static 3D bodies, as its prediction steps the player among them: a game whose client predicts with 3D physics hears its sounds through them, and a game without client 3D physics has no occlusion. The scene is made again when a static body or a surface changes.

A static body's `rawframe.sound.Surface { material: u64 }` names what it is made of, a material of the document the game's `acoustics <file>` line names. Nought, a material the document does not declare, and a body without a Surface let nothing through. The `audio.acoustics` document declares one to 1,023 materials, each by a nonzero identity of 16 hex digits, used once, and the share of amplitude it lets through in each of the three bands, from the lows up, each nought to one:

```json
{
  "kind": "audio.acoustics",
  "formatVersion": 1,
  "materials": [
    {
      "id": "6f2a91c4d3b0e857",
      "transmission": [
        0.1,
        0.03,
        0.01
      ]
    }
  ]
}
```

The cook keeps the document with the game and refuses one that does not read.

## Playing

- An entity with a `rawframe.sound.Emitter` component plays its declared sounds from where its pose puts it, heard by the client's player. All it plays goes with it, a sound a `cue` began too; what still sounds when the entity goes away ends where it last was. Present systems play sounds through emitters of their own, so a sound is presentation and never reaches the server.
- An entity with a `rawframe.sound.Parameters { given: u32, first: f32, second: f32, third: f32, fourth: f32 }` beside its emitters gives the first `given` parameters of their sounds a value, in `first` to `fourth`: by their place in the document, not by their name, which only its own `drives` use. So the order of a sound's `parameters` is part of what the game's code relies on: two that change places there change what its numbers do, and nothing says so. The others, and all without the component, have the sound's own, and so has one given what is no number. A sound that plays on follows them from frame to frame; one a `cue` starts keeps those of that moment. A game may have several components of this type, each for entities of its own; an entity with two has the values of the one declared first.
- A game declares its `rawframe.sound.Listener`, its `rawframe.sound.Zone` and its `rawframe.sound.Surface` as one component each, for every entity that needs it. A second component of one of these types is an error: a client with sound finds it as it starts and refuses the game, and the error says which.
- An entity with a `rawframe.sound.Zone { snapshot: u64, halfX: f32, halfY: f32, halfZ: f32, fade: f32, priority: i32 }` is an area that changes how the World sounds: while the client's listener is in it, the mixer's snapshot of `snapshotId` `snapshot` comes in over `fade` seconds (a reverb's tail, a cave's muffled mix), and it goes out over them when the listener leaves. The area is a box of half sides `halfX`, `halfY` and `halfZ` about the entity's 3D pose and turned with it, or a rectangle of the first two about its 2D pose; a zone without a pose is the whole World, a default under every other. Where zones lie in one another, the one of the highest `priority` is heard; snapshot nought is the mix of no zone, so a zone of it keeps the zones under it out. A zone naming a snapshot the mixer does not give counts as no zone. A snapshot a zone brings in is moved by present systems' `sound.snapshot` and `sound.release` too, the last sent winning.
- A predicted effect may name a sound (`effect jump predicted sound <id>`), which the player hears at once and once.
- A cue that finds every voice taken by louder sounds is not played, unless its sound's `virtualization` lets it wait (above).

`audio.headphones` says that the player wears [headphones](#headphones). A client plays sound when `audio.play` is set; exported games set it. `audio.record` records what a client heard to a file instead, for tests.

## A game in the background

A player who goes to another window leaves the game playing. `background` in the mixer document says how loud, in decibels on top of everything else, from 0 to -80, which is silence. These are what a game has that says nothing:

```json
"background": { "unfocused": 0, "minimized": -80 }
```

- **`unfocused`**: another window has the focus. The game goes on, seen beside that one or wholly under it: music behind a browser plays on alike on every system.
- **`minimized`**: the player has put the game away. It is silent.

A field at its default is left out, as everywhere. The level changes by a fade of 0.3 s, down once the window has stood so for half a second and up at once. A game that is minimized as its sound begins is silent from the first. The sounds and the music play on unheard, so they come back where they would be. A game that is shown in a headset is never turned down, however its window stands.

A bus with `"playsInBackground": true` is heard as ever, with every bus under it: a call that a match is ready, or a voice chat. What it sends to a bus that is turned down, such as an echo they share, is not.

`audio.unfocused` and `audio.minimized` in the client's configuration are the player's own choice, in whole decibels, and go before the game's.

Windows, macOS and X11 tell of a minimized window. A game that fills the screen counts as minimized on Windows too while the player is on another of its desktops, has locked the session or has let the display go off. Wayland tells of one that its own button minimized, and of none that the desktop did: there the game goes on as `unfocused`. A phone suspends a game that is left, and a page's hidden tab runs no frames: both are silent, their calls too. Studio's viewport plays on however Studio's window stands, so these levels are heard in the game's own window alone.

## The player's device

Sound plays on the system's default output and follows it: plugging in headphones that become the default moves it there. `audio.device` in the client's configuration on the player's machine names another device by its key, which stays the same when the device is unplugged and plugged again; while that device is away the default plays, and sound returns to it when it comes back. A chosen device that another program takes for itself is left for the default after two seconds, and sound returns to it once that program lets it go. Each move is logged (`audio.output_moved`).
