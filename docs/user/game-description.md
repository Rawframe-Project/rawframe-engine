# The game description

A game is a Kest program and a game description, `<name>.game`: lines the engine parses and never executes, saying what Kest cannot say yet. Paths are relative to the description and stay within its directory, links included, as do those a game's documents name each other by. They are written with `/`, without `\`, `:`, `<`, `>`, `"`, `|`, `?` and `*`; no part ends in a space or a dot or is a name Windows keeps for a device (`con`, `nul`, `com1`), so a game reads the same on every system. A `#` starts a comment that runs to the end of its line. A description has at most 65,536 lines and 8 MiB, a line at most 4,096 words, and a game at most 4,096 components (the engine's among them), as many server systems, and as many `present` and `frame` systems together. Its `spawn` lines make at most 1,048,576 entities in all. The Kest types of its components have at most 262,144 fields together, each case of a field that is an enum counted too and each component for itself: a game past that holds its largest types in fewer components. What its scenes and spawns may hold together is in [scenes and authoring](scenes-and-authoring.md). Of its sources a Kest file has at most 1 MiB, a stand 128 MiB and any other document, a scene or a terrain, 16 MiB, and a cooked game names at most 16,384 files of each kind (meshes, textures, materials and the rest). The parser's own documentation, with every rule, is in `modules/world_kest/include/rawframe/world_kest/game.h`.

## Contents

- [A small game](#a-small-game)
- [Program and components](#program-and-components)
- [Systems](#systems)
- [What the World starts with](#what-the-world-starts-with)
- [Networked play](#networked-play)
- [Physics and navigation](#physics-and-navigation)
- [Input](#input)
- [Presentation](#presentation)
- [Assets](#assets)
- [Text and UI](#text-and-ui)
- [Saves, admission and mods](#saves-admission-and-mods)
- [Settings of the game's own](#settings-of-the-games-own)

## A small game

```
program movers.kest
component 0d3f8a3e-7c55-4b8e-9d0e-2a61f3c4b5a1 game.position Position
component 5b1c9e22-4f07-4d3a-8c6b-91e7d2a0f4c8 game.velocity Velocity
system game.integrate simulation integrate write game.position read game.velocity
spawn 3 game.position x=0 y=0 game.velocity dx=1 dy=2
```

## Program and components

| Line | Meaning |
|---|---|
| `program <file.kest>` | The game's Kest program, compiled through the `kest.project` beside it. |
| `component <uuid> <name> <Kest type>` | A component: its durable identity, its name, and the Kest type that lays it out. `rawframe-author component <name> <Kest type>` writes the line with a new identity. Every component may be inserted and removed by the program. |
| `entity <component> <field>` | A field that holds a `rawframe.world.Entity`, written by checkpoints and saves as a reference. |
| `field <component> <field> ...` | Hints for editors and agents: `range <least> <most>`, `unit <unit>`, `color`, `labels ...`, `asset <kind>`. Hints only: any value of the field's type stays valid. |

## Systems

```
system <identity> <phase> <function> <columns and options>...
```

The phase is one of the World's (`simulation` for most gameplay). Columns follow in the function's order: `read`, `write`, `with` or `without` before a component, or `entities` for the matched entities. Options: `after` or `before` another system of the phase, `random <stream>` for each random stream it draws from, `lookup <component>` to read that component on any entity, `scan <component>` to read every holder at once, `added <component>`, `removed <component>` and `destroyed` to learn what came and went since it last ran (see [gameplay in Kest](gameplay-in-kest.md#what-came-and-went)), `predicted` to run on predicting clients too, `emits <effect>`, and `writes <queue>` or `reads <queue>` for a queue it writes or reads.

## What the World starts with

| Line | Meaning |
|---|---|
| `spawn <count> <component> <field>=<value>... ...` | Entities with the listed components; a field not given is zero. |
| `scene <file>` | A scene document whose entities the World starts with. |
| `prefab <16 hex digits> <file>` | A scene the program may spawn whole while it runs, with `scene.spawn(<identity>)`. |
| `scatter <file>` | Copies of a prefab placed over an area. |

## Networked play

| Line | Meaning |
|---|---|
| `replicate <component>...` | The components the server sends clients. |
| `player <component>...` | The components each connected player's entity starts with. |
| `input <component> [perceived]` | The player component a player's input is written into; `perceived` also records the moment the player saw, for lag-compensated queries. |
| `predict <component>...` | The player's components a client predicts from its own input. |
| `nearby <component>...` | Other entities' components a predicting client puts beside its player. |
| `interpolate <component>...` | Components shown between received states on every entity but the player's, and the player's drawn between its last two ticks. |
| `own <component>...` | Replicated components sent only to the connection whose player holds them. |
| `interest <component> <x> [<y> [<z>]] within <meters>` | Sends each connection only what lies within the radius of its player; on a physics pose, measured to the nearest of each body's shape. |
| `mapped <count>` | Entities one connection may hold at once, past the default 4,096. |
| `message <name> <Kest type>`, then optionally `unreliable` or `unreliable_ordered`, then optionally `holders <component>` | A message a server system sends one player, every player, every player who sees an entity, or, with `holders`, every player whose entity holds that component. Guaranteed unless `unreliable`: then each goes in a datagram of its own, may be lost, and is at most 1,024 bytes; `unreliable_ordered` also drops one older than the newest of its kind already taken. |
| `queue <name> <Kest type> lasts <ticks> [holds <count>]` | Values a server's systems write and later systems read, each kept that many ticks, at most `holds` at once (1,024 by default). See [gameplay in Kest](gameplay-in-kest.md#queues). |
| `command <name> <Kest type>`, then optionally `unreliable` or `unreliable_ordered` | A value a player's client sends the server, at most 1,024 bytes, guaranteed unless `unreliable` or `unreliable_ordered`, as for a message. |
| `effect <name> predicted\|confirmed_only [sound <id>] [felt <output> <amplitude> <hertz> <ms>]` | A presentation effect a predicted system emits. |

See [multiplayer](multiplayer.md).

## Physics and navigation

| Line | Meaning |
|---|---|
| `physics2d gravity <x> <y> [substeps <n>] [bodies <count>]` | 2D physics: the engine's `rawframe.physics2d` components and its step. Each tick is worked out in `substeps` equal parts, 1 to 64, 4 unless given: more hold stacks and joints better and cost more. How many a game needs goes with its [tick rate](dedicated-server.md#tick-rate-and-physics). A World holds so many `bodies` at once, 1 to 16,384, 4,096 unless given: those that stand still count too. Each past 4,096 takes memory whether it is there or not, some 12 KB in 3D, on the server and on every client, so name what the game needs. A game whose spawn lines and scenes alone make more does not start; a body made later that finds no room, or one of a saved World that had room for more, is an entity that everything passes through, and the log names the first eight of them (`body_refused`). A World kept with another count goes on from where its bodies are and how fast they go. |
| `physics3d gravity <x> <y> <z> [substeps <n>] [bodies <count>]` | 3D physics, y up, with the same `substeps` and `bodies`. A game has one physics line at most. |
| `collision class <name> <16 hex digits>` | A collision class. |
| `collision rule <class> <class> collide\|trigger\|ignore` | The rule between two classes. |
| `collision default collide\|trigger\|ignore` | The rule for every pair not listed. |
| `navigation [radius <m>] [height <m>] [step <m>] [slope <degrees>] [cell <m>] [nodes <count>] [length <m>]` | A navmesh for one agent, baked on the server from the static bodies. One search visits at most `nodes` polygons (8192 unless given, up to 1048576) and finds paths at most `length` meters long (1000 unless given, up to 10000000); a way past either answers the place nearest the goal it reached, and a goal farther than `length` in a straight line is not searched for at all, so the walker does not set out: a world kilometers wide raises them. An entity with a 3D pose and `rawframe.navigation.volume area=<name> halfX=<m> halfY=<m> halfZ=<m>` marks the ground in that box, turned only about +Y, as an area, or closes it with `area=0`; spawned, moved or removed, the ground is baked again. An entity with a 3D pose and `rawframe.navigation.obstacle radius=<m>` (a circle) or `halfX=<m> halfZ=<m>` (a box turned only about +Y), and `layers=<bits>`, is steered round by the agents, moving at its 3D velocity where it has one; a volume with `area=0` on it too closes the ground it stands on. An agent's `rawframe.navigation.avoid_layers layers=<bits> ignores=<bits>` puts it in groups and lets it pass through the agents and obstacles in the groups it ignores. Needs `physics3d`. |
| `area <name> <per meter> [enter <cost>]` | A kind of ground the navmesh is baked with (mud, water, a road): what a meter of it costs a path, a thousandth to a million, and what stepping into it costs, nought to a million. Its number is its place among the area lines from 2; plain ground is 1. A static body takes it with `rawframe.navigation.surface area=<name>`, a volume with `rawframe.navigation.volume area=<name>`. At most 62; needs `navigation`. |
| `waypoints` | Waypoints and roads the game places (`rawframe.navigation.waypoint`, `rawframe.navigation.road`), a graph its programs ask the way across with `navigation.graphNext`. Needs no physics. |

## Notices

| Line | Meaning |
|---|---|
| `notices <file>` | A text of the game's own: the fonts, sounds, models and code it did not make, each with its license. An [export](exporting.md#licenses) puts it in `LICENSES.txt`. |

## Input

| Line | Meaning |
|---|---|
| `actions <file>` | The game's action set ([input](input.md)). Needs `sample`. |
| `sample <program> <function>` | The client's sample function, which fills the input component from committed actions and the UI's presses. Needs `input`; without `actions` the game is played through its [UI](ui.md) alone. A game without `sample` is only watched: its player's input stays at nought. |

## Presentation

| Line | Meaning |
|---|---|
| `presentation <component>... on <component>\|player` | Components a drawing client attaches to each entity it mirrors that has the `on` component (or to its own player), written only by present and frame systems. They go when the entity loses that component, and come anew if it gets it back. |
| `presentation <component>...` | Components that present systems insert themselves, on entities they create or on those of the mirror. The client attaches them to nothing. |
| `present <identity> <function> <columns>...` | A present system, run by a drawing client over its mirror once a game tick. Its columns are components the client has: replicated ones and presentation state. |
| `frame <identity> <function> <columns>...` | A frame system: the columns of a present system, run in every frame a client draws, after that frame's blending and present systems. |
| `layout <players> (<x> <y> <width> <height>)...` | Split-screen regions for that many local players, as fractions of the window. |
| `aspect <width> <height> [<red> <green> <blue>]` | Every view kept to that shape, between bars of the color. |
| `rendertexture <16 hex digits> <width> <height> [every_frame\|on_demand]` | A picture a camera's view is drawn into, which a material reads. |
| `groundtexture <16 hex digits> weights [<which four>] <terrain file>` | A terrain's painted layers as a texture a material reads: four layers' weights, a channel each, a texel a sample. The second four are `2`, up to `4`; each four of a terrain has one line at most. The file is one a `mesh` line names. |
| `animator <16 hex digits> <graph> [parameters <component>] [subset <mask>]` | An animation graph entities play ([animation](animation.md)). |

## Assets

Each names a source beside the description by the identity components use for it; the cook makes the resource.

| Line | Source |
|---|---|
| `texture <16 hex digits> <file>` | An image a sprite or material shows. |
| `mesh <16 hex digits> <file>` | A glTF, a blockout or a terrain, for a model or a physics body. |
| `material <16 hex digits> <file>` | A material document. |
| `tilemap <16 hex digits> <file>` | A tilemap document. |
| `sequence <16 hex digits> <file>` | A timeline a sequence player plays. |
| `vfx <16 hex digits> <file>` | A [visual effect](assets.md#visual-effects) a `rawframe.model.Vfx` plays. |
| `cover <16 hex digits> <file>` | What grows on the game's grounds, which a `rawframe.model.Cover` shows. |
| `stand <16 hex digits> <file>` | Plants and stones at given places, which a `rawframe.model.Stand` shows and whose solid ones a physics body may be of. |
| `volume <16 hex digits> <file>` | A room lit by what each place in it sees of the sky, which a `rawframe.model.LightVolume` shows. See [light volumes](assets.md#light-volumes). |
| `analysis <16 hex digits> <file>` | A sound's tempo, beats, onsets and loudness, which `rawframe.analysis` reads ([audio](audio.md#beats-and-loudness)). |
| `font <16 hex digits> <file>` | A TrueType or OpenType font for UI text. |
| `mixer <file>` | The mixer layout ([audio](audio.md)). |
| `sound <16 hex digits> <file>` | A sound declaration. Needs `mixer`. |
| `acoustics <file>` | The acoustic materials static bodies are made of, as a client hears through them ([audio](audio.md#walls)). Once; needs `mixer`. |
| `music <file>` | The game's music: its clips, playlists and transitions ([audio](audio.md#music)). Once; needs `mixer`. |

## Text and UI

| Line | Meaning |
|---|---|
| `text <file>` | A string table or its translations ([localization](localization.md)). |
| `locale <tag>` | The project's default locale. |
| `label <16 hex digits> <table> <key> [<argument>]` | Words a UI node shows, by key. |
| `setting <key> <value>` | One of the engine's settings, as this game needs it ([below](#settings-of-the-games-own)). |
| `loading <file>` | What a player sees while the game loads ([UI](ui.md#a-loading-picture-of-the-games-own)). |
| `ui <file> [designed <width> <height> [least <times>]]` | The UI document: which nodes nest in which, how they start and what they show ([UI](ui.md)). `designed` names the view it is made for, and it is drawn larger or smaller with the player's, never under `least` times its size. |
| `styles <file>` | The UI's style classes. |

## Saves, admission and mods

| Line | Meaning |
|---|---|
| `save <document> <component>...` | The game's save: what it keeps of every persistent entity. |
| `save player <document> <component>...` | What each player keeps of their entity. |
| `admission <function>` | The program's admission rule, asked about each client the server would admit. Needs `replicate`. |
| `mods closed\|curated\|open` | Who may mod the game ([mods](mods.md)); closed without one. |
| `modapi <namespace> <version>` | The game's Mod API namespace and version. |
| `approve <publisher/name>` | A mod a curated game approves. |
| `extension <name> data\|event\|service\|replacement ...` | An extension point. |
| `prefer <point> <publisher/name>...` | Which mod keeps an exclusive point when several claim it. |

**What a later version of the game changes** in a `save` line, players keep their saves through:

- **A component added** is not in an older save. A player and an entity of a scene have the one your game gives them, as in a new World. An entity that the save itself makes, a house somebody built for example, comes back without it, so add it in a system where it is missing.
- **A field added** to a component starts at 0, `false` or none. One removed is dropped, and one whose type grew, from `i32` to `i64` say, keeps its value.
- **Any other change** of a field's type refuses the save: the World does not start, and a player plays without theirs. It is not written over.

**A field that holds an `Entity`** is saved by the persistent identity of what it names. It comes back as none:

- where that is gone;
- where it has no such identity, as a player has none: who carries a crate is not kept. The log names each such field once;
- in a player's save, where this server's World does not have it.

## Settings of the game's own

A game made with other settings than the engine's defaults names them, so that whoever plays it or runs a server for it gets the game its makers saw:

```
setting scene.shadow_side 2048
setting kest.fuel_per_system 1000000
```

**The order:** the engine's default, then the game's `setting`, then `server.conf` or `client.conf`, then the command line. The host and the player have the last word. The log says at the start what the game set (`game_settings`), and what of it the host or the player has otherwise.

| A game may set | Values |
|---|---|
| `kest.fuel_per_system`, `kest.heap_bytes` | 1,000 to 100,000,000 steps; 65,536 bytes to 1 GiB |
| `kest.sample_fuel`, `kest.sample_heap_bytes` | 1,000 to 10,000,000 steps; 65,536 bytes to 16 MiB |
| `kest.admission_fuel`, `kest.admission_heap_bytes` | 1,000 to 1,000,000 steps; 65,536 bytes to 16 MiB |
| `kest.prediction_heap_bytes` | 65,536 bytes to 64 MiB |
| `scene.shadow_cascades`, `scene.shadow_side` | 0 to 4; 64 to 4,096 |
| `scene.shadow_filter` | `hardware`, `soft`, `contact_hardening` |
| `scene.light_shadow_side` | 0, 512, 1024, 2048, 4096, 8192 |
| `scene.anti_aliasing`, `scene.msaa_samples` | `taa`, `fxaa`, `msaa`, `off`; 2 or 4 |
| `scene.texture_budget_mib` | 16 to 4,096 |
| `replication.compensated_lag_ms` | 0 to 1,000 |
| `replication.state_rate` | 0 to 1,000,000; more than the World has ticks a second is every tick |

A game may ask for less than a person may: it runs on machines that are not its maker's, and for whoever knocks at a server. Whoever wants more for a game sets it in their own `client.conf` or `server.conf`, whose ranges are wider. A client predicts with 1,000,000 steps at most, whatever `kest.fuel_per_system` says, so a predicted system stays below that for one player.

What each means is on the pages of [the client's settings](exporting.md) and [the server's](dedicated-server.md#configuration). Any other key is an error that names its line, in the cook too: paths, addresses, keys and logs are the host's or the player's, how many players there are and how much each is sent is paid for by the host, and what a mod's code may use is not the game's to widen.
