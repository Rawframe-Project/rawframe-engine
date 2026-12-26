# Changelog

All notable changes to this project are recorded here, grouped as Added, Changed, Fixed, Removed and Security. The project uses [Semantic Versioning](https://semver.org/). Before 1.0.0, any release may change the API, the file formats and the wire protocol.

## [0.12.0](https://github.com/Rawframe-Project/rawframe-engine/compare/v0.11.0...v0.12.0) (2026-12-26)

This release draws a railway journey through a whole day: water one sees into, clouds and stars, smoke lit by its own thickness, rooms lit by what they see of the sky, lamps with soft shadows. It plays what a player sees evenly, since everything a client shows goes by one clock that never leaps. It starts games sooner, draws them with less work, and shows how far the loading is.

**Security:** update if you run scripts you did not write. In every release so far a Kest script, a mod's too, could read and write memory it had given back. Kest 0.23.2 ends the ways a script can take in this engine ([#1220](https://github.com/Rawframe-Project/rawframe-engine/pull/1220), [#1245](https://github.com/Rawframe-Project/rawframe-engine/pull/1245)). A script that was refused twice could also end the process ([#1191](https://github.com/Rawframe-Project/rawframe-engine/pull/1191)), and a server now keeps only a bounded part of what a script reports ([#1197](https://github.com/Rawframe-Project/rawframe-engine/pull/1197)).

**Updating a game from 0.11.0:**

1. Read your Kest for the shapes under "Kest 0.23.2" below: older versions could answer wrongly without a word.
2. Give the components that have new fields their numbers. `rawframe-author migrate <game description> <scene>` brings scenes over, all but a `SunDisc`, whose `share` you set yourself.
3. Say `"double_sided": true` in the material of whatever is seen from behind.
4. Cook the game again with this version's tools, then bake its rooms again.
5. Update server and players together, as with every version. What else changes is marked **Breaking** below.

### Added

- **Water:** a surface material that declares `"thickness": "behind"` is as thick as the way through it to what lies behind, in each pixel, so a bed goes over into the water's own color ([#925](https://github.com/Rawframe-Project/rawframe-engine/pull/925)). `rawframe.model.Mirror` draws the scene once more as a flat surface shows it, on water, a floor or a pane of glass ([#844](https://github.com/Rawframe-Project/rawframe-engine/pull/844), [#1074](https://github.com/Rawframe-Project/rawframe-engine/pull/1074)), and only while a pixel shows it ([#1202](https://github.com/Rawframe-Project/rawframe-engine/pull/1202), [#1254](https://github.com/Rawframe-Project/rawframe-engine/pull/1254)).
- **Sky:** `rawframe.model.Clouds` draws two layers of clouds that drift with their wind and take their light from the hour, and `rawframe.model.Stars` draws stars ([#961](https://github.com/Rawframe-Project/rawframe-engine/pull/961)). Far hills shade the land past the sun's cascades ([#822](https://github.com/Rawframe-Project/rawframe-engine/pull/822)).
- **Rooms:** a `.volume` document and `rawframe.model.LightVolume` light a room by what each place in it sees of the sky, at any hour and while it moves ([#855](https://github.com/Rawframe-Project/rawframe-engine/pull/855), [#956](https://github.com/Rawframe-Project/rawframe-engine/pull/956)). A room's windows show the hour's own outside ([#1171](https://github.com/Rawframe-Project/rawframe-engine/pull/1171)). `rawframe-bake` bakes the light rooms throw back, bounce by bounce ([#940](https://github.com/Rawframe-Project/rawframe-engine/pull/940)), and holds the scene at one moment meanwhile ([#977](https://github.com/Rawframe-Project/rawframe-engine/pull/977)).
- **Lamps:** `PointLight` and `SpotLight` have a `radius`, which softens their shadows and gives them a size in what mirrors them ([#1119](https://github.com/Rawframe-Project/rawframe-engine/pull/1119)). A headset keeps hard shadows ([#1137](https://github.com/Rawframe-Project/rawframe-engine/pull/1137)). Every lamp the shadow atlas holds casts, up to 64 a view ([#1041](https://github.com/Rawframe-Project/rawframe-engine/pull/1041)).
- **Smoke and effects:** smoke is hidden and lit by how thick it is, and shades itself toward the sun ([#916](https://github.com/Rawframe-Project/rawframe-engine/pull/916), [#921](https://github.com/Rawframe-Project/rawframe-engine/pull/921), [#1029](https://github.com/Rawframe-Project/rawframe-engine/pull/1029), [#1105](https://github.com/Rawframe-Project/rawframe-engine/pull/1105)). The lamps that reach it light it, so steam under a street lamp is no longer black ([#1205](https://github.com/Rawframe-Project/rawframe-engine/pull/1205)). An emitter's `wear` lets the air tear old smoke ([#890](https://github.com/Rawframe-Project/rawframe-engine/pull/890)), `rateOverStretch` and `rateOverLoop` beat with a way or a loop ([#958](https://github.com/Rawframe-Project/rawframe-engine/pull/958)), `brightnessParameter` turns it to soot ([#936](https://github.com/Rawframe-Project/rawframe-engine/pull/936)), and `subsurfaceWeight` lets light through leaves ([#1011](https://github.com/Rawframe-Project/rawframe-engine/pull/1011)).
- **Air:** `rawframe.model.WindSource` moves the air at a place and leaves a wake, as a train does; plants bow in it without a change to their materials ([#1013](https://github.com/Rawframe-Project/rawframe-engine/pull/1013)). A rule asks for the air at a place by `rawframe.wind` ([#1089](https://github.com/Rawframe-Project/rawframe-engine/pull/1089)), and `air_drag` lets it push a body, in 2D and 3D ([#1109](https://github.com/Rawframe-Project/rawframe-engine/pull/1109)).
- **Camera:** `LocalExposure` lifts dark places of a picture and lowers bright ones ([#990](https://github.com/Rawframe-Project/rawframe-engine/pull/990)). A `Camera` leans by `roll` and rides in the turn of what it is on by `model.RIDE` ([#1121](https://github.com/Rawframe-Project/rawframe-engine/pull/1121)), `model.Clearance` keeps it out of walls ([#1161](https://github.com/Rawframe-Project/rawframe-engine/pull/1161)), and `AutoExposure` lets an evening stay darker than the noon ([#1100](https://github.com/Rawframe-Project/rawframe-engine/pull/1100)). `rawframe.model.Coming` names a view before it is shown, so that it is loaded by then ([#932](https://github.com/Rawframe-Project/rawframe-engine/pull/932)). [A page of its own](https://github.com/Rawframe-Project/rawframe-engine/blob/main/docs/user/camera-and-light.md) covers the camera and the light ([#928](https://github.com/Rawframe-Project/rawframe-engine/pull/928)).
- **Models:** `rawframe.model.Casting` says whether a model is drawn, casts shadows, or both ([#957](https://github.com/Rawframe-Project/rawframe-engine/pull/957), [#975](https://github.com/Rawframe-Project/rawframe-engine/pull/975)). A kind of a stand casts by shapes made for it, a coarser one for each distance, the last a flat outline turned to the sun ([#1212](https://github.com/Rawframe-Project/rawframe-engine/pull/1212)).
- **Loading:** a screen with a bar shows how far a game's loading is, from the window's first moment ([#1077](https://github.com/Rawframe-Project/rawframe-engine/pull/1077), [#1090](https://github.com/Rawframe-Project/rawframe-engine/pull/1090), [#1111](https://github.com/Rawframe-Project/rawframe-engine/pull/1111)). A `loading` line in the game's description puts a picture of the game's own in its place, with parts that follow how far the loading is ([#1217](https://github.com/Rawframe-Project/rawframe-engine/pull/1217)). A game asks `view.loading()` whether its loading still covers the window, so that a race or a train can wait for its player ([#1256](https://github.com/Rawframe-Project/rawframe-engine/pull/1256)).
- **Frame systems:** a `frame` line in a game's description runs a Kest function in every frame drawn, with the moment shown ([#945](https://github.com/Rawframe-Project/rawframe-engine/pull/945)).
- **Jumps:** `world.jumped(entity)` tells that something was put elsewhere, as at a respawn or a portal, and it is no longer slid there. A game that interpolates its poses names `rawframe.world.jumps` as interpolated too ([#978](https://github.com/Rawframe-Project/rawframe-engine/pull/978), [#987](https://github.com/Rawframe-Project/rawframe-engine/pull/987)).
- **Physics:** a stand's trees and boulders can be `solid`: they stop what walks or drives into them ([#1117](https://github.com/Rawframe-Project/rawframe-engine/pull/1117)), and walkers are led round them ([#1132](https://github.com/Rawframe-Project/rawframe-engine/pull/1132)). A static mesh may be a sensor, so that a rule can ask whether a place is in the river ([#1132](https://github.com/Rawframe-Project/rawframe-engine/pull/1132)). A ray says what the ground is of: `RayHit3D.material` is the game's material of the triangle or the cell it met ([#1216](https://github.com/Rawframe-Project/rawframe-engine/pull/1216)).
- **Interface:** `ui game.ui designed 1920 1080 least 0.6` sizes a whole UI by the view it is designed for, sharp at every size ([#1166](https://github.com/Rawframe-Project/rawframe-engine/pull/1166)). Present and frame systems have the doors of `rawframe.view`, so `worldToPoint` puts a name over a head ([#1219](https://github.com/Rawframe-Project/rawframe-engine/pull/1219)).
- **Graphics cards:** `render.adapter` chooses one by a part of its name ([#924](https://github.com/Rawframe-Project/rawframe-engine/pull/924)), and the next one is tried where one makes no device ([#934](https://github.com/Rawframe-Project/rawframe-engine/pull/934)).
- **Cooking:** a refused document is told before anything slow is cooked ([#1008](https://github.com/Rawframe-Project/rawframe-engine/pull/1008)), `--once` cooks each source once for daily work ([#1049](https://github.com/Rawframe-Project/rawframe-engine/pull/1049)), and a cook deletes what its last two manifests do not name ([#1173](https://github.com/Rawframe-Project/rawframe-engine/pull/1173)).
- **Exporting on Windows:** the preset `windows-shipping` builds what a player gets, optimised and without the checks that serve development, and `rawframe-export` takes a game's programs from the folder `player/` beside it. No program names the folders of whoever built it any longer, on any system ([#1200](https://github.com/Rawframe-Project/rawframe-engine/pull/1200)).
- **Logs:** a Host says as it stops how long its iterations took and which participant took the time ([#1014](https://github.com/Rawframe-Project/rawframe-engine/pull/1014)).

### Changed

- **Breaking:** cook every game again. The scene's shaders, meshes, stands and program materials have new forms, and what was cooked before is refused, or drawn plain with a warning ([#891](https://github.com/Rawframe-Project/rawframe-engine/pull/891), [#925](https://github.com/Rawframe-Project/rawframe-engine/pull/925), [#980](https://github.com/Rawframe-Project/rawframe-engine/pull/980), [#1117](https://github.com/Rawframe-Project/rawframe-engine/pull/1117), [#1186](https://github.com/Rawframe-Project/rawframe-engine/pull/1186), [#1195](https://github.com/Rawframe-Project/rawframe-engine/pull/1195), [#1212](https://github.com/Rawframe-Project/rawframe-engine/pull/1212), [#1251](https://github.com/Rawframe-Project/rawframe-engine/pull/1251)).
  - A mesh gets up to eight coarser levels and is drawn no finer than its picture shows. One that must not change on its way to the distance takes `"levels": false` in its sidecar ([#980](https://github.com/Rawframe-Project/rawframe-engine/pull/980)).
  - A picture whose sides are no multiple of four stays uncompressed and takes four times the memory. It was not drawn at all before, and nothing said so ([#1208](https://github.com/Rawframe-Project/rawframe-engine/pull/1208)).
  - A material whose inline Slang node gathers from a texture with an offset that is no constant is refused. Give the offset as a constant, or gather at a moved coordinate ([#1163](https://github.com/Rawframe-Project/rawframe-engine/pull/1163)).
  - A stand's `shadow <level> <to m>` is refused: write `shadow <to m> <mesh> <material>` with that level's mesh and material for the same picture ([#1212](https://github.com/Rawframe-Project/rawframe-engine/pull/1212)).
  - `rawframe-build` packs only what `rawframe-cook` cooked without `--once`, so cook the folder with it before packing. Studio and `rawframe-author` cook once ([#1049](https://github.com/Rawframe-Project/rawframe-engine/pull/1049)).
- **Breaking:** a face is drawn from its front alone. A leaf or a cloth of one sheet, or a room modelled as a box and seen from inside, says `"double_sided": true` in its material's `states`, or `doubleSided` in its glTF. Shadows keep both sides ([#1135](https://github.com/Rawframe-Project/rawframe-engine/pull/1135)).
- **Breaking:** components with new fields, last in each. What a game makes in Kest gives the numbers too:

  | Component | New | As before with |
  | --- | --- | --- |
  | `PointLight`, `SpotLight` | `radius`, `drawn` ([#1119](https://github.com/Rawframe-Project/rawframe-engine/pull/1119)) | `0.0, 0.0` |
  | `Camera`, `Coming` | `roll` ([#1121](https://github.com/Rawframe-Project/rawframe-engine/pull/1121)) | `0.0` |
  | `AutoExposure` | `dark`, `bright`, `darkCompensation` ([#1100](https://github.com/Rawframe-Project/rawframe-engine/pull/1100)) | `0.0, 0.0, 0.0` |

  A Kest program that writes out a whole `RayHit3D` names its `material` too ([#1216](https://github.com/Rawframe-Project/rawframe-engine/pull/1216)).

- **Breaking:** `SunDisc.luminance` is now `share`, times as bright as the `Sun`'s light makes a disc of its `angle`. Write `1.0` for the true disc, whose glow is much stronger, or `luminance * 0.8 * pi * (angle / 2)^2 / illuminance` for one as bright as before ([#1120](https://github.com/Rawframe-Project/rawframe-engine/pull/1120)).
- **Breaking:** rooms look different, and their pictures are baked again.
  - A room with a `LightVolume` takes light from places inside its walls alone ([#939](https://github.com/Rawframe-Project/rawframe-engine/pull/939)).
  - A picture holds the room alone, and the windows show the hour ([#1171](https://github.com/Rawframe-Project/rawframe-engine/pull/1171)).
  - `rawframe-bake` takes each probe four times unless `bake.bounces` says otherwise, so rooms come out brighter and a bake takes longer. It exits with 70 where it saw no probe, left one out or did not finish. Particles are not in the picture: a room lit by a fire of particles needs a lamp there ([#940](https://github.com/Rawframe-Project/rawframe-engine/pull/940)).
- **Breaking:** the opacity of smoke is how much of a whole puff there is, no longer how much of the picture it hides, so smoke of a low opacity gets denser. For as much as before at an opacity `a`, write `-ln(1 - a) / 5.3`, 0.13 for 0.5, or give the emitter a smaller `thickness` ([#1029](https://github.com/Rawframe-Project/rawframe-engine/pull/1029)).
- **Breaking:** 3D physics gives other results than 0.11.0 for the same input: the engine is built on Maul3D 1.14.0 and Maul2D 1.11.0 ([#869](https://github.com/Rawframe-Project/rawframe-engine/pull/869), [#898](https://github.com/Rawframe-Project/rawframe-engine/pull/898), [#935](https://github.com/Rawframe-Project/rawframe-engine/pull/935), [#947](https://github.com/Rawframe-Project/rawframe-engine/pull/947), [#1047](https://github.com/Rawframe-Project/rawframe-engine/pull/1047), [#1082](https://github.com/Rawframe-Project/rawframe-engine/pull/1082), [#1112](https://github.com/Rawframe-Project/rawframe-engine/pull/1112), [#1185](https://github.com/Rawframe-Project/rawframe-engine/pull/1185), [#1199](https://github.com/Rawframe-Project/rawframe-engine/pull/1199), [#1231](https://github.com/Rawframe-Project/rawframe-engine/pull/1231)).
  - Balls and capsules roll truly over tiles and edges, long bodies rest up to 5 cm from where they did, stacks settle flatter and a column of boxes no longer falls over by itself, and what sleeps on a thing wakes when that is destroyed.
  - `Contact3D.touching` leaves out triggers, and bodies that are only passed without pressing on them; `overlapping` tells of triggers ([#935](https://github.com/Rawframe-Project/rawframe-engine/pull/935), [#942](https://github.com/Rawframe-Project/rawframe-engine/pull/942)).
  - The digest of a 3D world with static bodies is another. Record kept ones anew ([#1161](https://github.com/Rawframe-Project/rawframe-engine/pull/1161)).
- **Breaking:** checkpoints are of a second generation. It holds what the physics keeps beside the World, and the World's own order, so that a restored World goes on exactly as the one it was taken of. An older engine refuses it; the first generation is still read ([#1188](https://github.com/Rawframe-Project/rawframe-engine/pull/1188), [#1213](https://github.com/Rawframe-Project/rawframe-engine/pull/1213)).
- **Breaking:** a shot cast back to what its player saw goes no further back than that player's round trip, and at most 250 ms of it. Players beyond some 220 ms aim ahead by the rest. `replication.compensated_lag_ms` sets it, up to 1,000 ([#1010](https://github.com/Rawframe-Project/rawframe-engine/pull/1010)).
- **Breaking:** a game that declares a second component of the type `rawframe.model.Wind` ([#1226](https://github.com/Rawframe-Project/rawframe-engine/pull/1226)), or of a listener, a sound zone or a sound surface ([#1222](https://github.com/Rawframe-Project/rawframe-engine/pull/1222)), is refused with the number of its line or the component's name. Before, one of the two did nothing.
- **Breaking:** a server refuses to start with a replicated component whose value fits in no publish or no datagram. It ran before, and never sent it ([#852](https://github.com/Rawframe-Project/rawframe-engine/pull/852)).
- **Breaking:** a run whose last iteration or drain fails exits with 70, or 75 for an overload, where it exited with 0 ([#1172](https://github.com/Rawframe-Project/rawframe-engine/pull/1172)).
- **A second graphics card:** of two cards a game takes the faster one, unless Windows' own settings or `render.adapter` name the other ([#924](https://github.com/Rawframe-Project/rawframe-engine/pull/924), [#1103](https://github.com/Rawframe-Project/rawframe-engine/pull/1103)).
- **Building the engine** builds OpenSSL and MsQuic once more, some minutes at the first configure ([#1200](https://github.com/Rawframe-Project/rawframe-engine/pull/1200)).
- **A first start** after the update compiles the game's pipelines anew.
- **In C++:** `QuicSettings::sendBuffering` is gone, and a send counts in `pendingBytes` until the other side has acknowledged it ([#1107](https://github.com/Rawframe-Project/rawframe-engine/pull/1107)). `render_scene::eyeOf` is `placeOf` ([#1121](https://github.com/Rawframe-Project/rawframe-engine/pull/1121)).

#### Kest 0.23.2

**Breaking:** the engine moves from Kest 0.16.0 to 0.23.2 ([#1031](https://github.com/Rawframe-Project/rawframe-engine/pull/1031), [#1123](https://github.com/Rawframe-Project/rawframe-engine/pull/1123), [#1191](https://github.com/Rawframe-Project/rawframe-engine/pull/1191), [#1220](https://github.com/Rawframe-Project/rawframe-engine/pull/1220), [#1245](https://github.com/Rawframe-Project/rawframe-engine/pull/1245)). Every version before 0.20.0 could answer wrongly without a word. Look for these once; all are right now:

- A parameter, or a field of one, that is assigned from another name (`if b < a { a = b }`) and read elsewhere in the body.
- A name in a function that is a constant's too: a parameter, a `let`, or one that a `for`, a `match` or an `if let` binds.
- A field of a local called as a module with a constant so called, as `math.PI` of a local `math`, and a field called as a case of its own type.
- A function handed in under a name that is taken, such as `hash` or `math.abs`, and a call beside a number of the same name.
- `x.f(a)` in a generic used with several types, where the file declares a function called as one of the language's own, such as `len`.
- A negated value written as an optional number, `~` of a written `u8`, `u16` or `u32`, an `f32` made from a whole number of 2^53 and above, and in a `const` the comparison of a `u64` of 2^63 and above.
- An `f32` written next to half way between two is the nearest one now: `1.0000001788139343` is another bit than before.

Then start the game, or open it in Studio: that compiles every script and names what is refused. Two rules are new:

- What a `scratch` block made does not leave it: write `best = world.names[at]`, not `best = found[at]`, and write into what is older than the block outside it (`K0507`). Two kinds of right programs are refused with it too:
  - a call in the block that is given a list of lists of lists with something older in it, puts what it makes into that, and gives back what is in it. Write that call's lines in the block itself;
  - a tree that a function gives back, such as `[Node]` with a `[Node]` in each node, where the block then puts something older into one list of it and something of its own into another. Make the tree in the block itself.
- A call through a value that may be one of several functions no longer says `fails`: write `if !f(w) { return false }` in place of `try f(w)` (`K0373`).

The deterministic profile is another, so look at replays and saves first. A reload now asks for every function the engine calls, and a choice of several functions promises only what each of them does ([#1220](https://github.com/Rawframe-Project/rawframe-engine/pull/1220)).

### Faster

- **Starting:** a game is read once and by several threads ([#1080](https://github.com/Rawframe-Project/rawframe-engine/pull/1080), [#1094](https://github.com/Rawframe-Project/rawframe-engine/pull/1094)), a program is compiled only for how its models are drawn ([#1095](https://github.com/Rawframe-Project/rawframe-engine/pull/1095)), on all workers behind the loading screen ([#1104](https://github.com/Rawframe-Project/rawframe-engine/pull/1104)), and beside the frames while one plays ([#967](https://github.com/Rawframe-Project/rawframe-engine/pull/967)). Reading The Golden Line until its World starts went from 1.2 to 0.3 seconds on a Mac by sharing it among threads ([#1094](https://github.com/Rawframe-Project/rawframe-engine/pull/1094)), and its whole start with a warm cache from 3.0 to 1.6 seconds on the graphics built into a desktop processor by the last step alone ([#1104](https://github.com/Rawframe-Project/rawframe-engine/pull/1104)).
- **Drawing:** meshes lie in a few large buffers ([#1056](https://github.com/Rawframe-Project/rawframe-engine/pull/1056)), a picture is made and handed over beside the next one's beginning ([#1040](https://github.com/Rawframe-Project/rawframe-engine/pull/1040), [#1170](https://github.com/Rawframe-Project/rawframe-engine/pull/1170)), shadows are cast only by what shades the view ([#1069](https://github.com/Rawframe-Project/rawframe-engine/pull/1069), [#1098](https://github.com/Rawframe-Project/rawframe-engine/pull/1098), [#1184](https://github.com/Rawframe-Project/rawframe-engine/pull/1184)), a plant's wind is worked out once ([#1186](https://github.com/Rawframe-Project/rawframe-engine/pull/1186)), and copies run with the passes ([#1180](https://github.com/Rawframe-Project/rawframe-engine/pull/1180)).
- **Views:** a split screen and a headset's eyes share their meshes and textures ([#919](https://github.com/Rawframe-Project/rawframe-engine/pull/919)), and what a World draws is loaded before it comes into view ([#859](https://github.com/Rawframe-Project/rawframe-engine/pull/859)).
- **Physics:** the other processor cores help with a step in which many bodies are awake, for the same result to the bit: 2,048 crates that touch take half the time ([#1224](https://github.com/Rawframe-Project/rawframe-engine/pull/1224)).
- **Lamps:** a lamp's shadows are drawn anew only where something in them moved, also in a coach that sways ([#1234](https://github.com/Rawframe-Project/rawframe-engine/pull/1234)), and a pixel weighs only the lamps that reach near it ([#1241](https://github.com/Rawframe-Project/rawframe-engine/pull/1241)). A lamp too faint to show at a pixel is left out there, fading and never popping, for 2 to 3 ms a picture in The Golden Line on an Apple M5 Pro ([#1251](https://github.com/Rawframe-Project/rawframe-engine/pull/1251)).
- **Servers:** a publish visits only what changed ([#1073](https://github.com/Rawframe-Project/rawframe-engine/pull/1073), [#1079](https://github.com/Rawframe-Project/rawframe-engine/pull/1079)), poses at rest sleep ([#1025](https://github.com/Rawframe-Project/rawframe-engine/pull/1025), [#1036](https://github.com/Rawframe-Project/rawframe-engine/pull/1036)), and what rests on a client costs next to nothing ([#1066](https://github.com/Rawframe-Project/rawframe-engine/pull/1066)).
- **Digests** are taken with the processor's own instructions where it has them ([#1071](https://github.com/Rawframe-Project/rawframe-engine/pull/1071)).
- **Cooking:** a change to one importer no longer cooks everything anew ([#1038](https://github.com/Rawframe-Project/rawframe-engine/pull/1038), [#1052](https://github.com/Rawframe-Project/rawframe-engine/pull/1052)).

### Fixed

- **What a player sees moves evenly.** Everything a client shows goes by a clock that runs at the World's rate and never stands or leaps while there is something newer. Before, a player's own unpredicted place, as a seat's camera, was shown up to 19 ms off, so a train seemed to be thrown back ([#1209](https://github.com/Rawframe-Project/rawframe-engine/pull/1209)).
- **A game played alone is not held to the internet's budget:** its own player is sent everything at once, so parts of a train no longer come late ([#1192](https://github.com/Rawframe-Project/rawframe-engine/pull/1192)).
- **On Windows a server writes a checkpoint over an older one.** It failed, and the old one stayed ([#1218](https://github.com/Rawframe-Project/rawframe-engine/pull/1218)).
- **Shots:** one cast back meets a body where the player saw it, also after a jump or a lost state ([#997](https://github.com/Rawframe-Project/rawframe-engine/pull/997)).
- **Sounds:** a game may declare several components of type `rawframe.sound.Parameters`, and all of them count. Only the last one did ([#1222](https://github.com/Rawframe-Project/rawframe-engine/pull/1222)).
- **Input:** a player is heard as soon as its input is given back ([#860](https://github.com/Rawframe-Project/rawframe-engine/pull/860)), or once it was too far ahead ([#873](https://github.com/Rawframe-Project/rawframe-engine/pull/873)), and a trigger held through a loss of focus is read again ([#1106](https://github.com/Rawframe-Project/rawframe-engine/pull/1106)).
- **Prediction:** a client runs its predicted systems in the server's order ([#1164](https://github.com/Rawframe-Project/rawframe-engine/pull/1164)), and what a prediction takes back is not shown or heard twice ([#903](https://github.com/Rawframe-Project/rawframe-engine/pull/903), [#965](https://github.com/Rawframe-Project/rawframe-engine/pull/965)).
- **Entities:** all values of one are shown and sent together ([#852](https://github.com/Rawframe-Project/rawframe-engine/pull/852)), and the last entity's ID can be retired ([#1068](https://github.com/Rawframe-Project/rawframe-engine/pull/1068)).
- **Figures** move their limbs evenly between ticks ([#970](https://github.com/Rawframe-Project/rawframe-engine/pull/970)).
- **Light:**
  - A surface keeps the hue of a warm light on its far side ([#1054](https://github.com/Rawframe-Project/rawframe-engine/pull/1054)), and one under a coat reflects as in the coat ([#1030](https://github.com/Rawframe-Project/rawframe-engine/pull/1030)).
  - A masked material is lit like an opaque one ([#1195](https://github.com/Rawframe-Project/rawframe-engine/pull/1195)), and leaves and stones of an effect like a model ([#1006](https://github.com/Rawframe-Project/rawframe-engine/pull/1006)).
  - The first picture after a cut is exposed by its own light ([#878](https://github.com/Rawframe-Project/rawframe-engine/pull/878)), and a glow is as wide on every screen ([#1099](https://github.com/Rawframe-Project/rawframe-engine/pull/1099)).
- **A window** is black until its first picture. It was white on Windows, and had the system's color on macOS ([#1250](https://github.com/Rawframe-Project/rawframe-engine/pull/1250)).
- **Effects:** smoke that the air tears keeps its look when one of its first frames fails ([#1253](https://github.com/Rawframe-Project/rawframe-engine/pull/1253)).
- **Browsers** draw the scene again ([#1159](https://github.com/Rawframe-Project/rawframe-engine/pull/1159)), and a game that holds the cursor there hears the mouse's buttons ([#1250](https://github.com/Rawframe-Project/rawframe-engine/pull/1250)).
- **Large games:** a scene may be past 1 MiB ([#1093](https://github.com/Rawframe-Project/rawframe-engine/pull/1093)), and a frame that the graphics card has no room for is left out instead of ending the game ([#1007](https://github.com/Rawframe-Project/rawframe-engine/pull/1007)). After a frame that failed, decals that were new in it are drawn ([#1248](https://github.com/Rawframe-Project/rawframe-engine/pull/1248)).
- **Cooking on Windows:** a material with a program of its own is cooked where the engine and the Slang compiler lie on two drives ([#1247](https://github.com/Rawframe-Project/rawframe-engine/pull/1247)).
- **Radiance pictures:** the faintest grey of a picture narrower than 8 texels can be read back ([#1257](https://github.com/Rawframe-Project/rawframe-engine/pull/1257)).
- **Studio:** a collaborator whose record or answer is large is no longer cut off ([#1107](https://github.com/Rawframe-Project/rawframe-engine/pull/1107)). What is held or dragged is let go where it is when Windows takes the mouse away ([#1250](https://github.com/Rawframe-Project/rawframe-engine/pull/1250)).
- **Failures are told once:** a system that keeps failing is named once a minute, not every tick ([#861](https://github.com/Rawframe-Project/rawframe-engine/pull/861)), and a material that the card refuses is named in the log ([#865](https://github.com/Rawframe-Project/rawframe-engine/pull/865)).

### Not tried

- **On a Mac's own screen:** the engine was built, tested and timed on an Apple M5 Pro without a window, but its window has not been seen there since pictures are handed over beside the next one's beginning ([#1170](https://github.com/Rawframe-Project/rawframe-engine/pull/1170)). Resizing it, minimizing it and the whole screen are what to look at first.
- **iOS** is built and played in the simulator only, which has no graphics device: what it draws was not seen, there or on a phone. Of 93 test programs one is red there, that of the tools' link to a running game, which no player's program holds ([#1274](https://github.com/Rawframe-Project/rawframe-engine/issues/1274)).

## [0.11.0](https://github.com/Rawframe-Project/rawframe-engine/compare/v0.10.0...v0.11.0) (2026-12-23)

This release draws outdoor places: terrains with levels of detail, plants by the thousand, a sky that gives light and changes, fog, wind and visual effects from documents. Navigation gains kinds of ground, volumes, obstacles and flow fields; audio gains walls that hide sounds, air, mixer snapshots and sounds that follow a game's values. A large World reaches a player far from the server whole, where parts of it could stay missing.

**Updating a game from 0.10.0:** cook its content again, and look at the whole numbers of its Kest: one that does not fit its type now stops a system, where it wrapped. Update server and players together: a server now lets in only clients of its own engine version. What else changes is marked **Breaking** below.

### Added

- **Terrain and plants:**
  - **Breaking:** a terrain document is `terrain 2`. It says how much of each sample a layer covers, may leave cells open (`holes`), and may go on in a neighboring terrain without a seam (`beside`). `terrain 1` is refused; [docs/user/assets.md](https://github.com/Rawframe-Project/rawframe-engine/blob/main/docs/user/assets.md) has the steps from one to the other ([#708](https://github.com/Rawframe-Project/rawframe-engine/pull/708)).
  - A terrain is drawn in chunks with up to four levels of detail ([#713](https://github.com/Rawframe-Project/rawframe-engine/pull/713)). Each cell is still drawn with the one layer that covers most of it. To blend the layers, write a material that reads their weights: a `groundtexture` line in the game's description gives them to it as a texture ([#719](https://github.com/Rawframe-Project/rawframe-engine/pull/719)).
  - A cover document grows grass and stones on terrains, by their layers, their slope and the splines kept clear. A `cover` line names it and `rawframe.model.Cover` on an entity shows it. The device places the clumps in view, so nothing about them is kept or sent ([#720](https://github.com/Rawframe-Project/rawframe-engine/pull/720), [#735](https://github.com/Rawframe-Project/rawframe-engine/pull/735), [#751](https://github.com/Rawframe-Project/rawframe-engine/pull/751)).
  - A stand document puts plants at given places, with up to four levels a kind that fade into each other, and one of them for the shadow. A `stand` line names it and `rawframe.model.Stand` on an entity shows it. The device chooses what is drawn each frame ([#793](https://github.com/Rawframe-Project/rawframe-engine/pull/793)).
- **Sky, light and air,** each a component of `rawframe.model`:
  - `SkyLight` sets what a sky gives, apart from how it looks. `SkyChange` blends in a second sky, and `SunDisc` draws the sun ([#744](https://github.com/Rawframe-Project/rawframe-engine/pull/744)). `SunShadows` says how far the sun's shadows reach ([#790](https://github.com/Rawframe-Project/rawframe-engine/pull/790)).
  - `Fog` is air of a height and a thickness that takes the sky's light and glows round the sun ([#712](https://github.com/Rawframe-Project/rawframe-engine/pull/712)).
  - `Wind` is one wind for a World, with gusts. Materials read it by `rawframe/wind@1` ([#749](https://github.com/Rawframe-Project/rawframe-engine/pull/749)).
  - **Breaking:** what stands in a `ReflectionProbe`'s box is lit by the probe's picture in place of the sky, and so is the fog in it. A room gets brighter or darker by what its picture holds. A probe on a turned entity turns with it. Where boxes of one priority and size overlap, their entities' order decides, not the distance. Bake the picture again if it was made for reflections alone or on a turned entity, or set the probe's `intensity` ([#797](https://github.com/Rawframe-Project/rawframe-engine/pull/797)).
  - `ACES` is a fourth tonemapper of the `Camera`. AgX stays the default ([#712](https://github.com/Rawframe-Project/rawframe-engine/pull/712)).
- **Effects:**
  - A `*.rfvfx` document describes a visual effect of up to 16 emitters that play together ([#729](https://github.com/Rawframe-Project/rawframe-engine/pull/729)). `rawframe.model.Vfx` plays it on an entity, and gives values to the document's first four parameters, of up to 13, while it plays ([#763](https://github.com/Rawframe-Project/rawframe-engine/pull/763)).
  - A particle whose material is lit takes the light of the sun and the sky ([#791](https://github.com/Rawframe-Project/rawframe-engine/pull/791)), and indoors that of the room's `ReflectionProbe` ([#818](https://github.com/Rawframe-Project/rawframe-engine/pull/818)). The particles of one effect also shade each other and cast a shadow, as one body. Lamps do not light particles.
- **Materials:**
  - Thin surfaces, such as leaves and paper, let light through: `subsurface_weight`, `subsurface_color` and `subsurface_scatter_anisotropy` with `geometry_thin_walled` ([#747](https://github.com/Rawframe-Project/rawframe-engine/pull/747)).
  - A material reads textures in the vertex stage too, up to fourteen in all ([#702](https://github.com/Rawframe-Project/rawframe-engine/pull/702)).
  - `rawframe/water_ripples@1` gives level water its normal and roughness, moved by wind and current ([#765](https://github.com/Rawframe-Project/rawframe-engine/pull/765)).
- **Meshes:** **Breaking:** a mesh is drawn multiplied by the color its glTF gives each vertex (`COLOR_0`), its opacity too where the material blends or is masked. A file that keeps masks there comes out dark or see-through: take them out, or rename them to an attribute of your own and name it under `values` in the asset's settings. A material reads up to two such sets of four numbers by `rawframe/vertex_values@1` ([#802](https://github.com/Rawframe-Project/rawframe-engine/pull/802), [#820](https://github.com/Rawframe-Project/rawframe-engine/pull/820)).
- **Navigation:**
  - `navigation.flow` leads any number of agents to one place by one search they share, and `navigation.gridFlow` does it on a tilemap ([#700](https://github.com/Rawframe-Project/rawframe-engine/pull/700)).
  - `area` lines name kinds of ground, each with a cost a meter and a cost to step in, and `navigation.Surface` gives a body one of them ([#632](https://github.com/Rawframe-Project/rawframe-engine/pull/632)). A `navigation.Volume` marks or closes ground while the game runs ([#633](https://github.com/Rawframe-Project/rawframe-engine/pull/633)).
  - Agents steer round a `navigation.Obstacle`, and `navigation.AvoidLayers` says who avoids whom ([#630](https://github.com/Rawframe-Project/rawframe-engine/pull/630), [#659](https://github.com/Rawframe-Project/rawframe-engine/pull/659)).
  - `nodes` and `length` on a game's `navigation` line set how far one path search may go ([#660](https://github.com/Rawframe-Project/rawframe-engine/pull/660)).
- **Audio:**
  - Walls hide the sounds behind them, for a sound whose document asks for `occlusion`, in a game whose client predicts with 3D physics. An `acoustics` line names a document of the materials that let a share of each band through, and `rawframe.sound.Surface` gives a body one ([#641](https://github.com/Rawframe-Project/rawframe-engine/pull/641), [#647](https://github.com/Rawframe-Project/rawframe-engine/pull/647)).
  - A sound's `air` makes its highs fade with distance ([#639](https://github.com/Rawframe-Project/rawframe-engine/pull/639)).
  - A mixer's `snapshots` are brought in and out by `sound.snapshot` and `sound.release` ([#631](https://github.com/Rawframe-Project/rawframe-engine/pull/631)), or by a `rawframe.sound.Zone` while the listener is in it ([#662](https://github.com/Rawframe-Project/rawframe-engine/pull/662)).
  - A sound's `parameters` move its gain and pitch by curves, and `rawframe.sound.Parameters` on the emitter's entity gives them their values ([#800](https://github.com/Rawframe-Project/rawframe-engine/pull/800)).
  - In C++, a sound begins and stops on the mixer frame asked for ([#657](https://github.com/Rawframe-Project/rawframe-engine/pull/657)), and a mixer plays placed sounds through an HRTF set ([#655](https://github.com/Rawframe-Project/rawframe-engine/pull/655)). No client setting turns the set on yet.
- **Kest:** `rawframe.clock` tells the hour of a World's day, without sending anything ([#739](https://github.com/Rawframe-Project/rawframe-engine/pull/739)). The standard library has turns (`std.turn`), places in `f64` (`std.place`), more mathematics and wrapping arithmetic ([#826](https://github.com/Rawframe-Project/rawframe-engine/pull/826)).
- **Studio:**
  - Choosing and dragging in the viewport go as in other editors: box choice with modifiers, and a click on nothing chooses none ([#663](https://github.com/Rawframe-Project/rawframe-engine/pull/663)).
  - The gizmo keeps its size on the screen and is grabbed where it is drawn ([#640](https://github.com/Rawframe-Project/rawframe-engine/pull/640), [#645](https://github.com/Rawframe-Project/rawframe-engine/pull/645), [#661](https://github.com/Rawframe-Project/rawframe-engine/pull/661)). The ground's grid reaches the horizon ([#650](https://github.com/Rawframe-Project/rawframe-engine/pull/650)). What is dragged follows the pointer at once ([#649](https://github.com/Rawframe-Project/rawframe-engine/pull/649), [#658](https://github.com/Rawframe-Project/rawframe-engine/pull/658)).
  - A played game's picture is shared with Studio on the device where the adapter can, with no copy through memory ([#620](https://github.com/Rawframe-Project/rawframe-engine/pull/620)).

### Changed

- **Breaking:** a server lets in only a client of its own engine version, a patch release included. A refused client logs why ([#801](https://github.com/Rawframe-Project/rawframe-engine/pull/801)). The simulation changed in many places, so two versions would not agree:
  - Built on Maul2D 1.6.0 and Maul3D 1.8.4: 2D and 3D physics give other results than before ([#627](https://github.com/Rawframe-Project/rawframe-engine/pull/627), [#762](https://github.com/Rawframe-Project/rawframe-engine/pull/762), [#789](https://github.com/Rawframe-Project/rawframe-engine/pull/789), [#824](https://github.com/Rawframe-Project/rawframe-engine/pull/824), [#832](https://github.com/Rawframe-Project/rawframe-engine/pull/832)). Small bodies no longer sink into the ground, and boxes lie level on finely cut ground. A server pays for such ground now: about a third of a microsecond a step for each triangle under a body.
  - A terrain is a height field to the physics, with its holes ([#798](https://github.com/Rawframe-Project/rawframe-engine/pull/798)), and each of its cells is split along one diagonal or the other in turn ([#719](https://github.com/Rawframe-Project/rawframe-engine/pull/719)). What stands on it, the navmesh and the height between samples change a little: make a navmesh or a placement again that you kept from before.
  - Characters climb steps at any speed. One a little higher than `stepHeight` now stops them; set it larger to climb it ([#806](https://github.com/Rawframe-Project/rawframe-engine/pull/806)). One that stands up or climbs a step is met at its new height by those that move after it in the same tick ([#832](https://github.com/Rawframe-Project/rawframe-engine/pull/832)).
  - `navigation.graphNext` and `navigation.gridNext` find ways longer than a kilometer. A game that relied on a far goal having no way must compare the distance itself. A grid path to a place that is walled off leads toward the cell nearest it, where it stayed at the start ([#624](https://github.com/Rawframe-Project/rawframe-engine/pull/624), [#700](https://github.com/Rawframe-Project/rawframe-engine/pull/700)).
  - A game with more than 4,096 agents has them steered, where the step failed ([#700](https://github.com/Rawframe-Project/rawframe-engine/pull/700)).
- **Breaking:** a cooked mesh is of a new generation, some 9 % smaller by The Golden Line's meshes. A mesh and a program material cooked before are refused, or drawn plain: cook a game again ([#702](https://github.com/Rawframe-Project/rawframe-engine/pull/702), [#745](https://github.com/Rawframe-Project/rawframe-engine/pull/745), [#802](https://github.com/Rawframe-Project/rawframe-engine/pull/802)). In C++, `SceneDraw::normal` is gone ([#820](https://github.com/Rawframe-Project/rawframe-engine/pull/820)).
- **Breaking:** the engine is built on Kest 0.16.0, and a game's Kest may need changes ([#826](https://github.com/Rawframe-Project/rawframe-engine/pull/826)):
  - A whole number that does not fit its type stops the system: `+`, `-` and `*` past either end, an unsigned one below nought too, and a conversion such as `u8(300)`. A sum that means to wrap, such as a hash, says so with `std.wrapping`. A real made whole is held to the type's ends, as before.
    - It shows while the game runs, not when it is cooked. What the system did in that tick is dropped, and it runs again in the next; everything else goes on.
    - The server's log has a `system_failed` warning with the system, the tick, `K0671` and the place, such as `game/quarry.kest:110:55`. Studio's Console shows the same line.
  - A shift whose count is the width of its type or more stops the system too, where it gave nought, or -1 for a negative number shifted right.
  - An answer that says whether a call worked has to be looked at, or dropped with `let _ = `. `try` is a keyword, and `_` names nothing.
  - A type is not written under the whole of its module, as `shop.stock.Crate`. What belongs to a type that ends in `>>` begins on its line, and `f(x<a, y<b>>(n))` needs a space before the first `<`.
  - A function put where a promise is asked for, as `deterministic` or `no.alloc`, has to make that promise.
  - `std.random` gives other draws for the same seed. The World's own streams do not change.
  - A `kest.project` that names a determinism profile names `kest-det 9`. Look at your replays and saves first.
- **Breaking:** in a present system `world.tick()` is the server's tick the client is shown, no longer a count of the client's own runs. A system that needs a count keeps its own ([#718](https://github.com/Rawframe-Project/rawframe-engine/pull/718)).
- **Breaking:** particles are simulated on the client's processor, by Maul VFX, and by the World's time. A game's particles look the same while nothing about their emitter changes ([#704](https://github.com/Rawframe-Project/rawframe-engine/pull/704), [#759](https://github.com/Rawframe-Project/rawframe-engine/pull/759), [#778](https://github.com/Rawframe-Project/rawframe-engine/pull/778)), but:
  - An emitter or an effect with a material that is not unlit is lit now. Give it an unlit one to keep its look ([#791](https://github.com/Rawframe-Project/rawframe-engine/pull/791)).
  - Particles in the air keep the motion they were born with when an emitter changes. When it is turned off or leaves the view they fly on until their life ends, where they vanished with it.
  - A changed rate, life or speed acts in the same frame. A burst's places are drawn anew, so its particles start from other places.
  - A 3D view draws an emitter's farthest particle first.
  - Births lie along the way a moving emitter went. One that jumps gives its particles no velocity.
  - An emitter past its limit is thinned evenly, and a view past its own holds back the farthest emitters. Local players who share a screen may each see fewer.
  - The log's summaries say `particlesDrawn` in place of `particlesSpawned`.
- **Breaking:** a reverb's tail is Maul Audio's, so it sounds different, on the web and below 44.1 kHz too. `density` and `diffusion` are gone from an `audio.mixer` document, and one that has them is refused ([#606](https://github.com/Rawframe-Project/rawframe-engine/pull/606), [#634](https://github.com/Rawframe-Project/rawframe-engine/pull/634), [#636](https://github.com/Rawframe-Project/rawframe-engine/pull/636)). In C++, `Reverb::density`, `Reverb::diffusion` and `EffectParameter::Diffusion` are gone.
- **Breaking:** `Bloom` has a second field: `model.Bloom(0.04)` becomes `model.Bloom(0.04, 0.0)`. Above nought, only light brighter than that threshold spreads ([#773](https://github.com/Rawframe-Project/rawframe-engine/pull/773)).
- **Breaking:** `replication.egress_bytes_per_second` is the most a player is sent. Never more than 192 KiB is under way that their client has not answered, so a slow connection no longer fills with what is old by its arrival. A setting of several megabytes a second may send less than it says ([#794](https://github.com/Rawframe-Project/rawframe-engine/pull/794)).
- **Breaking:** pictures change in a few places, and no setting brings the old ones back ([#712](https://github.com/Rawframe-Project/rawframe-engine/pull/712)):
  - The back of a double-sided material is lit as a front of its own, and a decal lies on the side that is seen.
  - A mirrored model shows the right side to a material that asks which it is, and in its shadow.
  - A dielectric of a low specular weight reflects less at grazing angles.
  - Light brighter than the picture can hold is white with every tonemapper.
- Screen-space reflections follow the material's normal ([#745](https://github.com/Rawframe-Project/rawframe-engine/pull/745)).
- What moves keeps far more of its detail with temporal antialiasing, though not all: in our test, wires in motion keep 0.86 to 0.93 of it, where they kept 0.57 to 0.78, and 0.99 at rest. Fine grass is there in motion now but grainier than before ([#817](https://github.com/Rawframe-Project/rawframe-engine/pull/817)).
- **Breaking:** textured surfaces at a grazing angle are sharper. A client may hold 1 GiB of a game's textures where it held 256 MiB; `scene.texture_budget_mib = 256` brings the old limit back. An export for the web or a phone keeps 256 MiB ([#716](https://github.com/Rawframe-Project/rawframe-engine/pull/716)).
- Meshes draw faster, on a Mac where they cast shadows, and take less of the device's memory, 28 bytes a vertex in place of 48 ([#820](https://github.com/Rawframe-Project/rawframe-engine/pull/820)). On Direct3D 12 a frame's textures are kept for the next one, which shortens its submit ([#815](https://github.com/Rawframe-Project/rawframe-engine/pull/815)).
- A client makes a frame while the device draws the last. A picture may be seen up to one frame later where the device is the slower one; `render.frames_in_flight = 1` goes back to the least delay ([#792](https://github.com/Rawframe-Project/rawframe-engine/pull/792)).
- `rawframe-cook` cooks sources side by side, `--jobs` says how many, and keeps the shader programs it built ([#779](https://github.com/Rawframe-Project/rawframe-engine/pull/779)).
- **Breaking:** a UI range holds its value within its limits where its step is tiny beside them: `UiRangeValue` and `UiDragValue` read the limit, where they read a value past it ([#628](https://github.com/Rawframe-Project/rawframe-engine/pull/628)).

### Fixed

- Two faults of Kest 0.9.0 that wrote past their room in ordinary programs: a struct with no fields in an array, and a generic that holds what a function giving nothing answers ([#826](https://github.com/Rawframe-Project/rawframe-engine/pull/826)).
- Compiling a downloaded game or mod has a ceiling on its work beside its 64 MB, so none can hold a client at its start ([#826](https://github.com/Rawframe-Project/rawframe-engine/pull/826)).
- A client that joined a large World with a large budget could miss parts of it for good ([#794](https://github.com/Rawframe-Project/rawframe-engine/pull/794)). What a player sees is measured to the nearest point of a thing's shape, so a large floor or wall no longer goes missing when its middle is far ([#638](https://github.com/Rawframe-Project/rawframe-engine/pull/638)).
- On a slow device a player could not move at all: at three frames a second or fewer every command came too late. They can now, and below ten frames a second more of their input counts. The same held a player who joined while the server made up lost time, or whose machine had slept ([#836](https://github.com/Rawframe-Project/rawframe-engine/pull/836)).
- Everything fell through some grounds, and no longer does: a tilemap with 248 or more solid cells in a row, which had no collision at all ([#627](https://github.com/Rawframe-Project/rawframe-engine/pull/627)), and every terrain of a World past the 32nd of full size ([#798](https://github.com/Rawframe-Project/rawframe-engine/pull/798)). A `Body2D` box more than some 248 times as long as it is thick was refused, and is made now ([#627](https://github.com/Rawframe-Project/rawframe-engine/pull/627)).
- Rays, casts and overlaps find a fast body where it is after a tick, also rewound by `castRayAt`. A shot across the front of a fast car went through before ([#832](https://github.com/Rawframe-Project/rawframe-engine/pull/832)).
- A second session of one client starts as the first did ([#732](https://github.com/Rawframe-Project/rawframe-engine/pull/732)).
- A game with many large textures is drawn whole: what does not fit in one frame's uploads goes over in several ([#716](https://github.com/Rawframe-Project/rawframe-engine/pull/716)). A game may name up to 16,384 of each kind of content, and one with a sequence cooks ([#709](https://github.com/Rawframe-Project/rawframe-engine/pull/709)).
- **Breaking:** a game checked out with CRLF line endings is the same game as one with LF. One that opened with CRLF before has a new fingerprint and is cooked again once ([#715](https://github.com/Rawframe-Project/rawframe-engine/pull/715)).
- A burst of particles fired in a frame that was never drawn is in the next one ([#681](https://github.com/Rawframe-Project/rawframe-engine/pull/681)). Motion blur and antialiasing measure from the frame drawn last ([#777](https://github.com/Rawframe-Project/rawframe-engine/pull/777)).
- A failed cook names the file, the place in it and the reason ([#683](https://github.com/Rawframe-Project/rawframe-engine/pull/683)).
- A game on the web fills its page, has its own title, and starts its sound in time ([#731](https://github.com/Rawframe-Project/rawframe-engine/pull/731)).
- A game on the web whose program runs out of stack stops with an error. It wrote over its own data and went on ([#842](https://github.com/Rawframe-Project/rawframe-engine/pull/842)).

## [0.10.0](https://github.com/Rawframe-Project/rawframe-engine/compare/v0.9.0...v0.10.0) (2026-12-04)

This release adds physics joints, springs, forces and contact dominance; typed message queues and component lifecycles for a server's systems; timers, logging and debug drawing in Kest; grid and waypoint paths; unreliable and audience-wide game messages; ASTC and ETC2 textures for phones; spatial audio cones, Doppler and output devices; and Studio's edit view drawn in its own process. Games with bodies or UI nodes get a new schema fingerprint, so their checkpoints from 0.9.0 are refused. Navmesh tiles bake anew, and a client and a server must be on the same build.

### Added

- **Physics:**
  - Characters climb steps up to `stepHeight`, ride moving platforms, push dynamic bodies and crouch, inside the deterministic step ([#399](https://github.com/Rawframe-Project/rawframe-engine/pull/399)).
  - `Force3D` and `Force2D` act on a dynamic body through every step while the entity holds them. `Align3D` and `Align2D` pull a body to a world pose with a spring, within a force and a torque budget ([#407](https://github.com/Rawframe-Project/rawframe-engine/pull/407)).
  - Joints take a `kind`: distance (a rod or a rope, with a spring), wheel (suspension and a driven axle), pulley and gear, beside the generic joint ([#410](https://github.com/Rawframe-Project/rawframe-engine/pull/410)).
  - The generic 3D joint springs its free linear axes and one angular axis ([#585](https://github.com/Rawframe-Project/rawframe-engine/pull/585)). The 2D slider springs back toward where it was made ([#567](https://github.com/Rawframe-Project/rawframe-engine/pull/567)). A joint without `springHertz` steps as before.
  - **Breaking:** `Body2D` and `Body3D` take `dominance`, a signed byte. In a contact between two dynamic bodies, the lower one does not push the higher, so a vehicle is no longer shoved by the crates it drives into. The schema gains `i8` for it. A body at dominance nought steps to the same bits as before. A save written before this loads with dominance nought. A checkpoint of a game with bodies taken before this is refused. A scene authored against the old body layout is refused until `rawframe-author migrate` moves it ([#572](https://github.com/Rawframe-Project/rawframe-engine/pull/572)).
- **World and Kest:**
  - Typed message queues between a server's systems: `queue <name> <type> lasts <ticks>`, written through `Queue.<name>` and read once by each reader, oldest first ([#400](https://github.com/Rawframe-Project/rawframe-engine/pull/400)).
  - Systems learn which components entities gained and lost, with each lost one's last value, and which entities were destroyed ([#413](https://github.com/Rawframe-Project/rawframe-engine/pull/413)).
  - Checkpoints of Worlds that use queues or lifecycles carry them in new optional chunks. Other Worlds capture the same bytes as before, and such a checkpoint does not restore in 0.9.0.
  - `rawframe.timer`: `Lifespan` destroys its entity after its ticks, and `Timer` fires once or every period. The engine counts both, a predicting client too, and a checkpoint keeps them ([#323](https://github.com/Rawframe-Project/rawframe-engine/pull/323), [#405](https://github.com/Rawframe-Project/rawframe-engine/pull/405)).
  - `rawframe.log` writes a game's own records from its systems, bounded per run, with `kest.log_level` and `kest.log_mute`. `std.io`'s `print` becomes an info record ([#402](https://github.com/Rawframe-Project/rawframe-engine/pull/402)).
  - `rawframe.random` gains `weighted`, `shuffle`, and even sampling on and in circles, disks, spheres and triangles, deterministic on every platform ([#322](https://github.com/Rawframe-Project/rawframe-engine/pull/322)).
- **Navigation:**
  - A tilemap document gives tiles a cost a meter with `cost` lines, from 0.001, the least the grid takes, to 1,000. A cost outside that is refused with an error naming its line. `navigation.gridNext` answers the next turn of the cheapest way across a tilemap's cells, on four or eight neighbours. An engine before this refuses a tilemap with `cost` lines.
  - A `waypoints` game line gives a game waypoint and road components. `navigation.graphNext` answers the next waypoint of the cheapest way. A waypoint whose place is not finite, or a road whose cost or length is out of bounds, is left out while the rest of the graph stands. Each is told once as a warning naming it, `navigation_waypoint_refused` or `navigation_road_refused`. A graph past 4,096 waypoints or 16,384 roads is refused whole and told as `navigation_graph_refused`, with the counts, the limits and the reason, each time what is gathered changes ([#618](https://github.com/Rawframe-Project/rawframe-engine/pull/618)).
  - A program importing `rawframe.navigation` runs in a game without a `navigation` line, answering no way ([#610](https://github.com/Rawframe-Project/rawframe-engine/pull/610)).
- **Networking:**
  - A game message can go to everyone, to whoever sees an entity, or to the holders of a component, beside one player ([#543](https://github.com/Rawframe-Project/rawframe-engine/pull/543)).
  - A `message` or `command` line may end `unreliable` or `unreliable_ordered`, sending it in a datagram of its own where the newest value wins. Only games that ask send the two new payload types, and the lines are part of the game's fingerprint ([#551](https://github.com/Rawframe-Project/rawframe-engine/pull/551)).
  - The components a game lists with `interpolate` blend the local player's own pose between its last two ticks, so it moves smoothly at any frame rate ([#571](https://github.com/Rawframe-Project/rawframe-engine/pull/571)).
  - A server no longer encodes or compares a chunk of values nothing wrote since the last publish ([#554](https://github.com/Rawframe-Project/rawframe-engine/pull/554)).
- **Rendering:**
  - `scene.debug_layers` draws colliders, lights' reach and a ground grid over a running development client ([#532](https://github.com/Rawframe-Project/rawframe-engine/pull/532)). `rawframe.debug` draws lines, arrows, boxes and spheres from a game's present systems, on 32 channels ([#409](https://github.com/Rawframe-Project/rawframe-engine/pull/409)).
  - `render.pipeline_cache` keeps the driver's pipeline cache between runs ([#544](https://github.com/Rawframe-Project/rawframe-engine/pull/544)). `scene.pipeline_states` asks for last run's effect pipelines while the game loads ([#549](https://github.com/Rawframe-Project/rawframe-engine/pull/549)). Both are checked as untrusted files and are off without the setting.
  - Textures in ASTC 4x4 and ETC2 RGBA8 are drawn where the device samples them; elsewhere they are refused and reported once ([#591](https://github.com/Rawframe-Project/rawframe-engine/pull/591)).
  - `render.device` takes `software` beside `hardware` and `any`, for the rasterizer on the CPU even where a GPU is present ([#599](https://github.com/Rawframe-Project/rawframe-engine/pull/599)).
  - A device can share a frame's picture with another process, taking turns, for a picture drawn in one program and shown in another ([#607](https://github.com/Rawframe-Project/rawframe-engine/pull/607), [#609](https://github.com/Rawframe-Project/rawframe-engine/pull/609)). With `render.offscreen`, `render.share` names a file that describes two textures the client places its pictures into in turn. Once an editor notes that it took them, the client stops reading its pictures back. `frame_share` says how it went ([#614](https://github.com/Rawframe-Project/rawframe-engine/pull/614)).
- **Cooking:** textures cook to ASTC 4x4 or ETC2 for a phone's target, through Arm's astc-encoder 5.7.1 and etcpak 2.1, vendored and built to give the same bytes on every machine ([#597](https://github.com/Rawframe-Project/rawframe-engine/pull/597)).
- **Audio:**
  - The output lists its devices, follows the system's default as it changes, and plays on a chosen device by its key. When the chosen device goes, sound moves to the default and returns when the device comes back. A device that refuses a stream is passed over with no gap in the sound ([#535](https://github.com/Rawframe-Project/rawframe-engine/pull/535), [#546](https://github.com/Rawframe-Project/rawframe-engine/pull/546), [#580](https://github.com/Rawframe-Project/rawframe-engine/pull/580), [#589](https://github.com/Rawframe-Project/rawframe-engine/pull/589)).
  - A sound's `attenuation` takes `"falloff": "curve"` with two to sixteen points ([#595](https://github.com/Rawframe-Project/rawframe-engine/pull/595)), an emission `cone`, and `doppler` ([#605](https://github.com/Rawframe-Project/rawframe-engine/pull/605)). An existing sound plays as before.
  - A source or listener that moves faster than 3,430 m/s, ten times the speed of sound, between two updates is taken as teleported. Its motion counts for nothing that update, so a respawn or a camera cut does not bend the pitch. Slower motion keeps its Doppler: a sustained move at 500 m/s holds the pitch at its clamp ([#616](https://github.com/Rawframe-Project/rawframe-engine/pull/616)).
- **Input:** `rawframe.cursor` sets the cursor's mode (hidden, captured, confined), one of the system's twelve shapes, or an image from the game's textures. The texture must be imported with `"exact": true` ([#552](https://github.com/Rawframe-Project/rawframe-engine/pull/552), [#569](https://github.com/Rawframe-Project/rawframe-engine/pull/569)).
- **UI:**
  - Nodes take size bounds, an aspect ratio, and flex lines that wrap, with their alignment and gap ([#398](https://github.com/Rawframe-Project/rawframe-engine/pull/398)).
  - `transparency` fades a node and its subtree, and a style's `opacity` sets and animates it ([#412](https://github.com/Rawframe-Project/rawframe-engine/pull/412)).
  - A document node may name `safeArea` edges to reach past the area a phone's notch or bar covers while its content stays clear. `ui.safeArea()` tells present systems how much is covered ([#401](https://github.com/Rawframe-Project/rawframe-engine/pull/401)).
  - **Breaking:** a field's `editInput` says what it takes (text, digits, a number, letters, an email, a password or a URL), which chooses a phone's on-screen keyboard. Typed text is kept to it, and the field is kept clear of the keyboard. Checkpoints of games with UI nodes taken before this are refused ([#603](https://github.com/Rawframe-Project/rawframe-engine/pull/603)). On a phone, a field that edits asks for the on-screen keyboard of its kind, and the keyboard is let go when editing stops ([#619](https://github.com/Rawframe-Project/rawframe-engine/pull/619)).
- **Studio:**
  - The edit view draws the scene in Studio's own process and frame, with no `rawframe-server` or `rawframe-client` needed to edit. Play still needs both and says so when they are missing ([#574](https://github.com/Rawframe-Project/rawframe-engine/pull/574), [#577](https://github.com/Rawframe-Project/rawframe-engine/pull/577), [#582](https://github.com/Rawframe-Project/rawframe-engine/pull/582), [#568](https://github.com/Rawframe-Project/rawframe-engine/pull/568), [#570](https://github.com/Rawframe-Project/rawframe-engine/pull/570)).
  - Studio logs `edited_viewport_pace`, how long the edit view's frames and camera moves took, as the edited game closes ([#584](https://github.com/Rawframe-Project/rawframe-engine/pull/584)).
- **Windows:** `tools/setup_windows.sh` installs what the tests need for one user: `aioquic` 1.9.2 and the pinned Slang compiler ([#601](https://github.com/Rawframe-Project/rawframe-engine/pull/601)).

### Changed

- **Breaking:** The engine is built on Maul UI 1.3.9, Maul Window 0.16.1, Maul Unicode 1.3.2, Maul Tween 1.1.4, Maul Nav 1.6.1 and Maul RHI 0.32.0. Each is vendored from its release archive with its SHA-256 checked. What a game sees change ([#592](https://github.com/Rawframe-Project/rawframe-engine/pull/592), [#596](https://github.com/Rawframe-Project/rawframe-engine/pull/596)):
  - 3D agents' paths run much closer to the shortest way, so paths, corridors and path lengths change, mostly shorter.
  - Navmesh tiles bake under generator 7, so every tile's fingerprint changes. A client and a server must be on the same build.
  - Shader containers are format 3, and every committed container's bytes change.
  - Maul RHI pins its shader tools to the Vulkan SDK 1.4.341.1. A material that needs its own program cooks only through those tools. A Studio package bundles exactly them, and its build fails where a tool is not its pin. A cook on Windows makes the bytes a cook on Linux makes.
- The engine is built on Maul2D 1.4.0 and Maul3D 1.4.1. A 2D distance joint's spring now sags and swings as its frequency and damping give, so bodies hung on one hang lower and bounce more ([#555](https://github.com/Rawframe-Project/rawframe-engine/pull/555), [#558](https://github.com/Rawframe-Project/rawframe-engine/pull/558)).
- The engine is built on Kest 0.9.0. Programs compute what they did ([#578](https://github.com/Rawframe-Project/rawframe-engine/pull/578)).
- Simulation math (exponentials, logarithms, powers and trigonometry) comes from the engine's own functions, so it gives the same bits on every platform ([#583](https://github.com/Rawframe-Project/rawframe-engine/pull/583), [#590](https://github.com/Rawframe-Project/rawframe-engine/pull/590)). Results may move in the last bit:
  - played animation, whose pose digest moves;
  - a placed item's rotation, and turns and sizes Studio writes;
  - cooked meshes, bakes, environment maps, sRGB textures and resampled audio;
  - path lengths.
- Studio's viewport is drawn at the window's own pixels and paced evenly under `render.frame_rate`. `render.frame_transfer_mib` (16 to 256) sets how many bytes a frame may upload and read back ([#559](https://github.com/Rawframe-Project/rawframe-engine/pull/559), [#562](https://github.com/Rawframe-Project/rawframe-engine/pull/562)).

### Fixed

- `world::weightedChoice` chooses nothing when the weights total past 64 bits, as for all-zero weights, and agrees with `rawframe.random`'s `weighted`. Before, it drew against a wrapped total, so the choice was not proportional to the weights ([#397](https://github.com/Rawframe-Project/rawframe-engine/pull/397)).
- On Windows, a host's loop and the collaboration host wait on a high-resolution timer, so a client or Studio is no longer held near 64 iterations a second, whatever frame rate it asks for ([#565](https://github.com/Rawframe-Project/rawframe-engine/pull/565), [#576](https://github.com/Rawframe-Project/rawframe-engine/pull/576)).
- On Windows, configure checks the Perl it will build OpenSSL with and names `RAWFRAME_PERL` when that Perl cannot. Before, the build failed deep inside OpenSSL ([#547](https://github.com/Rawframe-Project/rawframe-engine/pull/547)).
- The Kest library is embedded again when one of its modules is removed ([#404](https://github.com/Rawframe-Project/rawframe-engine/pull/404)).

## [0.9.0](https://github.com/Rawframe-Project/rawframe-engine/compare/v0.8.1...v0.9.0) (2026-11-27)

This release fixes identities the tools could mint twice on some processors. No wire, save, checkpoint or cooked format changes.

### Changed

- On Windows, build with the `clang-cl` that Visual Studio installs. MSVC's standard library refuses a Clang older than the one it ships with, so a separately installed LLVM stops compiling the engine when Visual Studio updates ([#235](https://github.com/Rawframe-Project/rawframe-engine/pull/235)).

### Fixed

- The tools mint every new identity from the operating system's secure random source: a new game's components and resources (`rawframe-author new` and Studio's new game), an imported asset, a new scene, an entity an extension makes, Studio's records and the cook's subassets. Before, they read `std::random_device`, which libstdc++ answers from the processor's RDSEED instruction, and AMD's Zen 5 processors answer it with zero for many calls under load. Two identities could then be the same, and a game made from a template could be refused with "two components share a stable ID" ([#236](https://github.com/Rawframe-Project/rawframe-engine/pull/236)).

## [0.8.1](https://github.com/Rawframe-Project/rawframe-engine/compare/v0.8.0...v0.8.1) (2026-11-08)

This release fixes which repository Studio's git works in. No wire, save, checkpoint or cooked format changes.

### Fixed

- Studio runs git for its Changes tab in the game's directory even when `GIT_DIR`, `GIT_WORK_TREE`, `GIT_INDEX_FILE` or git's other repository variables are set, as git sets `GIT_DIR` for a hook it runs from a linked worktree. Before, git worked in the repository those variables named, so Studio's status, add and commit could act on another repository than the game's. A child process can now be started without chosen variables of its parent, through `process::ChildSettings::withheld` ([#227](https://github.com/Rawframe-Project/rawframe-engine/pull/227)).

## [0.8.0](https://github.com/Rawframe-Project/rawframe-engine/compare/v0.7.0...v0.8.0) (2026-11-05)

This release moves the engine to Maul2D 1.3.1. Body poses step to the same bits as before, but the 2D physics digest changes for every world, and a few edge cases of 2D physics act differently. No wire, save, checkpoint or cooked format changes.

### Changed

- **Breaking:** The engine is built on Maul2D 1.3.1, from 0.6.0, vendored from its release archive with its SHA-256 checked. What a game sees change ([#225](https://github.com/Rawframe-Project/rawframe-engine/pull/225)):
  - The 2D physics digest changes for every world, since Maul2D's world hash now covers each shape's broadphase box and each body's sleep threshold. Body poses are unchanged: a scene of 20 bouncing balls ends on the same bits after 120 ticks.
  - Rays, sweeps, overlaps and character moves between steps see a shape that moved more than 0.1 m in the last step where it is now, instead of missing it or finding it where it was.
  - A body with a fixed rotation no longer turns when a game gives it an angular velocity or an angular impulse.
  - A bullet body passes no wall when more than 64 shapes crowd its path, and a character meeting more than 16 surfaces keeps those of the lowest shape slots.
  - The 2D step fails at a tick shorter than 1 microsecond or longer than 10 seconds, before it changes anything, instead of leaving the world standing still. A dedicated server with 2D physics takes a `world.tick_rate` of 1 to 1,000,000.
  - `Physics2DStatistics::targets` counts only kinematic targets carried out. A target too far to reach in one tick within Maul2D's 100 km/s speed limit is cleared, as before, but no longer counted.

## [0.7.0](https://github.com/Rawframe-Project/rawframe-engine/compare/v0.6.1...v0.7.0) (2026-11-05)

This release moves the engine to Maul Nav 1.2.0, Maul UI 1.3.3 and Maul Unicode 1.1.2. A navmesh's tiles bake to new bytes, and agents that avoid each other move by slightly different amounts. No wire, save, checkpoint or cooked format changes, and the engine keeps no baked tile across runs.

### Changed

- **Breaking:** The engine is built on Maul Nav 1.2.0, from 0.2.0, vendored from its release archive with its SHA-256 checked. `rawframe/navigation`'s API does not change. What a game sees change ([#222](https://github.com/Rawframe-Project/rawframe-engine/pull/222)):
  - A navmesh's tile bytes and fingerprint change: tiles bake under generator 6 and tile format 4. The fingerprint a server reports in its `navigation_summary` record moves.
  - A walkable strip one cell thin now gets a polygon, so a path may cross it, and heights along long edges are sampled more finely, which reaches the height of a path's points over uneven ground. Paths over the same polygons are otherwise unchanged.
  - Avoidance velocities are rounded to binary32 and never pass an agent's maximum speed, so a game's agents that avoid each other in `rawframe.navigation.avoid`, as tycoon's customers do, move by slightly different amounts each step.
  - A navigation query past 1e100 m from the navmesh's origin finds nothing.
- The engine is built on Maul UI 1.3.3 and Maul Unicode 1.1.2, each vendored from its release archive with its SHA-256 checked. Maul Window, Maul Tween and Maul RHI stay at 0.12.0, 1.0.0 and 0.15.0. Layouts, styles, draw lists, line breaks, shaped text, glyph images and the accessibility tree are unchanged; line breaking takes 1 to 2% longer, since Maul Unicode now checks every iterator it is given ([#221](https://github.com/Rawframe-Project/rawframe-engine/pull/221)).

## [0.6.1](https://github.com/Rawframe-Project/rawframe-engine/compare/v0.6.0...v0.6.1) (2026-11-05)

### Fixed

- A link to a tooling endpoint or a shared session's host no longer holds whatever the endpoint sends. A line past the most its protocol sends at once ends the link: 4 MiB for the tooling protocol, and a 16 MiB session record for the authoring one. `rawframe-author connect` then says "the endpoint sent a line past 4 MiB", and the debug adapter says "the game's tooling endpoint sent a line past 4 MiB". What the endpoint says unasked and is not yet taken is kept up to 64 MiB, each line counted with 64 bytes more, and past that the oldest lines are let go. `rawframe-author connect` and the debug adapter never take such lines, so they held every one before. `ToolingLink` and `HostLink` gain `overran()`, and `link.h` gains `kMostUnheardBytes` and `kUnheardLineCost`. The engine's own endpoints send no such line, so nothing they do changes ([#219](https://github.com/Rawframe-Project/rawframe-engine/pull/219)).

## [0.6.0](https://github.com/Rawframe-Project/rawframe-engine/compare/v0.5.0...v0.6.0) (2026-11-05)

### Changed

- **Breaking:** A window request that Maul Window answers too large, such as a file dialog's choice of more files than it takes (256 by Maul Window's default), completes with the new `window::Outcome::TooLarge` instead of `Failed`. Apart from file dialogs, the engine reads the outcome only of a clipboard read, and only whether it is `Done`, so nothing else acts differently ([#215](https://github.com/Rawframe-Project/rawframe-engine/pull/215)).
- **Breaking:** `view::FileDialogs::Answer` gains `failure`, which says why a dialog that was neither chosen from nor closed gave no paths: `Failed` (the platform could not show it, no chosen file could be given as a path, or its paths could not be read), `Denied` (the platform refused to show it) or `TooMany` (more files were chosen than a dialog takes) ([#215](https://github.com/Rawframe-Project/rawframe-engine/pull/215)).

### Fixed

- Studio says why a file dialog gave no paths: "the file dialog failed", "the file dialog was refused", or "more files were chosen than the dialog takes; nothing was done". Before, it said nothing, as for a dialog the user closed, so a failure could not be told from a cancel. A closed dialog, and one another dialog replaced, still say nothing ([#215](https://github.com/Rawframe-Project/rawframe-engine/pull/215)).

## [0.5.0](https://github.com/Rawframe-Project/rawframe-engine/compare/v0.4.0...v0.5.0) (2026-11-05)

This release moves the engine to Maul UI 1.3.2, Maul Window 0.12.0 and Maul Unicode 1.0.0, and the debug adapter now says how a debugged game went. No wire, save, checkpoint or cooked format changes.

### Changed

- **Breaking:** The engine is built on Maul UI 1.3.2, Maul Window 0.12.0 and Maul Unicode 1.0.0, each vendored from its release archive with its SHA-256 checked. Maul Tween 1.0.0 and Maul RHI 0.15.0 stay. Maul Unicode 1.0.0 has 0.13.0's API, data and results. Layouts, styles, draw lists, line breaks, shaped text, glyph images and the accessibility tree are unchanged. What users see change, from Maul Window 0.8.1 to 0.12.0 ([#212](https://github.com/Rawframe-Project/rawframe-engine/pull/212)):
  - In Studio, a file dialog choice that holds a file the platform cannot give as a path gives the other paths, and Studio says some of the files chosen were left out. Before, the whole dialog failed and Studio did nothing. Such a file is a path that is not UTF-8, a portal's choice that is no local file, or an item with no file system path on Windows.
  - On X11, a paste takes only the answer to its own clipboard read, and a drop only its own conversion's answer, never a late answer to an earlier one. A read whose answer does not come fails after five seconds, and a drop is then delivered truncated, which Studio says.
  - On X11, an IBus or Fcitx commit or composition is held up to the text limit, and one past it resets the input state instead of being dropped. On X11 and Wayland, a compose sequence that types 64 bytes or more types its text instead of nothing.
  - On Wayland, a drag that enters while a drop is still being read is refused.
  - On Windows, a composition's caret, selection or clause inside a surrogate pair ends before the pair. A generic HID gamepad takes its controls from the first 32 Button and Generic Desktop capabilities, whatever other pages it has, so a pad with many controls gets its buttons, axes and hats. A pad whose reports cannot be read, or that is left with no controls, is not added.
  - In the browser, text another script pushes and a typed key's character turn a lone surrogate into U+FFFD instead of being lost.
  - On Android, a drop of a document the game cannot be granted no longer ends the game, and a drop's copy no longer waits without end on a provider that sends nothing.
- **Breaking:** `window::Windows::dialogFiles` returns a `window::DialogFiles`: the paths, and `truncated` when the platform left chosen files out. `view::FileDialogs::Answer` carries `truncated` ([#212](https://github.com/Rawframe-Project/rawframe-engine/pull/212)).

### Fixed

- The debug adapter says how a debugged game went: "the game's tooling endpoint kept silent" for a game that stopped answering, as one held by a native debugger does, or "closed" for one that stopped. It says so in the response to the request that found it, and in an `output` event before the session's `terminated` event. Before, a request was answered "the game's tooling endpoint went" either way, and a poll that found the game gone ended the session with no reason at all ([#214](https://github.com/Rawframe-Project/rawframe-engine/pull/214)).
- `rawframe-author connect` says "the endpoint closed" for a record sent after the endpoint closed but before the close was seen. Before, it said "the record could not be sent" ([#214](https://github.com/Rawframe-Project/rawframe-engine/pull/214)).

## [0.4.0](https://github.com/Rawframe-Project/rawframe-engine/compare/v0.3.0...v0.4.0) (2026-11-04)

### Changed

- **Breaking:** A QUIC connection that ends because nothing came from the peer for its idle timeout is reported with the new `network::CloseReason::Silent`, where it was `PeerGone`. Game sessions still end with `EndReason::PeerGone`, so no game result changes ([#209](https://github.com/Rawframe-Project/rawframe-engine/pull/209)).
- **Breaking:** An authoring tooling link opens its QUIC with a 30 s idle timeout instead of 10 s, so the endpoint's own idle timeout decides when silence ends the link. With the server's default `network.quic.idle_timeout_ms` of 10000 nothing changes. Against a server set above that, Studio's play preview, which sends and polls without waiting, notices a server gone silent after that server's timeout, up to 30 s, instead of after 10 s ([#209](https://github.com/Rawframe-Project/rawframe-engine/pull/209)).
- The engine is built on Maul UI 1.3.0, vendored from its release archive with its SHA-256 checked. It names the same Maul Window, Unicode, Tween and RHI releases as 1.2.0, so those stay. No engine result changes: Maul UI 1.3.0's fixes are to a password field the engine never makes and to accessibility updates of kinds the engine never sends ([#207](https://github.com/Rawframe-Project/rawframe-engine/pull/207)).

### Fixed

- `rawframe-author connect` says "the endpoint kept silent" for an endpoint that stops answering, whichever comes first: its 10 s wait for a reply or the connection's idle timeout. When the idle timeout came first, it said "the endpoint closed" ([#209](https://github.com/Rawframe-Project/rawframe-engine/pull/209)).

## [0.3.0](https://github.com/Rawframe-Project/rawframe-engine/compare/v0.2.2...v0.3.0) (2026-11-04)

### Changed

- A browser's WebTransport connection is closed with H3_SETTINGS_ERROR (0x109) when its SETTINGS frame carries one of HTTP/2's setting identifiers (0x00 or 0x02 to 0x05) or names one identifier twice. Before, it opened a session. RFC 9114 requires the first, and the second keeps the frame to one form. Unknown identifiers, including the grease ones browsers send, are still passed over, and browsers send neither refused kind ([#203](https://github.com/Rawframe-Project/rawframe-engine/pull/203)).

## [0.2.2](https://github.com/Rawframe-Project/rawframe-engine/compare/v0.2.1...v0.2.2) (2026-11-04)

### Fixed

- `rawframe-author connect` names what happened when a record gets no reply. "The endpoint closed" now means the endpoint closed the connection, and "the endpoint kept silent" means the connection stayed open but no reply came within ten seconds. A record that could not be sent, such as one past the stream's 4 MiB, now gets "the record could not be sent". Before, all three printed "the endpoint closed". Standard output and the exit status are unchanged ([#194](https://github.com/Rawframe-Project/rawframe-engine/pull/194)).

## [0.2.1](https://github.com/Rawframe-Project/rawframe-engine/compare/v0.2.0...v0.2.1) (2026-11-04)

### Fixed

- A navmesh bake whose area is finite but far from the grid, such as one reaching 1e30 m, is refused as `Invalid` without first converting its tile places to an index, which was undefined behavior. A game's navigation bakes the area its static geometry changed, and a game's scripts place that geometry. An area that bakes today bakes the same tiles ([#190](https://github.com/Rawframe-Project/rawframe-engine/pull/190)).

## [0.2.0](https://github.com/Rawframe-Project/rawframe-engine/compare/v0.1.2...v0.2.0) (2026-11-04)

This release moves the engine to Maul UI 1.2.0 and the Maul Window, Unicode, Tween and RHI releases it builds against. Word movement, a screen reader's words, a few text input details and one window API change with it. The tilemap, terrain, scatter and blockout writers now keep every digit a number needs. No wire, save or cooked format changes.

### Changed

- **Breaking:** The engine is built on Maul UI 1.2.0, Maul Window 0.8.0, Maul Unicode 0.13.0, Maul Tween 1.0.0 and Maul RHI 0.15.0, each vendored from its release archive with its SHA-256 checked. Layout, line breaks, shaping, draw lists, glyph images and the shader containers are unchanged. What users see change ([#176](https://github.com/Rawframe-Project/rawframe-engine/pull/176), [#179](https://github.com/Rawframe-Project/rawframe-engine/pull/179)):
  - Moving and deleting by word in Studio's and a game UI's text fields, and the words a screen reader steps through, follow Unicode's word properties, as listed in [Maul UI 1.2.0's release notes](https://github.com/Rawframe-Project/maul-ui/releases/tag/v1.2.0). Superscripts, fractions, enclosed digits and the other General_Category No code points (912 of 915) are no longer words on their own; circled and squared letters, modifier and tone letters, and some punctuation and symbols of other scripts now are. Text of ordinary letters and digits moves as before.
  - In a game UI's field of lines, one Enter adds one line break and Tab only moves focus on every platform. On the web, Wayland, IBus, Fcitx and with the Win32 input method, a line feed or tab also arrived as text, so one Enter could add two line breaks and Tab typed a tab before moving focus. No control character reaches typed text any more.
  - A triple click in an editable text selects a paragraph across U+2028, a vertical tab or a form feed, where it stopped there.
  - On macOS, iOS, Android and the web, an input method's caret or selection inside a surrogate pair ends before the pair.
- **Breaking:** `window::Windows::requestTextInput` no longer takes a caret: the new `requestTextInputCaret` sets it, and its completion carries `RequestKind::TextInputCaret`. The engine's window host asks for text input only as editing starts or stops, so moving the caret no longer resets an input method's composition on Wayland ([#176](https://github.com/Rawframe-Project/rawframe-engine/pull/176)).
- **Breaking:** The tilemap, terrain, scatter and blockout writers write a number that needs more than nine significant digits with as many digits as it needs, so such a document reads back to its own values. Before, an edit through the authoring session, which Studio's modes use, rounded every such number in the document, including ones the edit never touched. A number of nine digits or fewer is written as before ([#180](https://github.com/Rawframe-Project/rawframe-engine/pull/180)).
- **Breaking:** Dragging a solid across Studio's blockout plan writes the height it carries over exactly as it was, where a height of more than six significant digits was rounded to six. Snapped X and Z within the default 10,000 m extent, and shorter heights, are written as before; past that extent a snapped X or Z is now exact too, so 10000.75 is written 10000.75 where it was 10000.8 ([#185](https://github.com/Rawframe-Project/rawframe-engine/pull/185)).
- **Breaking:** `animation::ClipLimits::maximumKeys` is renamed `maximumTrackKeys`, and `ClipLimits` gains `maximumClipKeys`, 4,194,304 by default. A clip document or glTF animation of more keys than that is refused as `OverLimit` before its keys are read. A glTF of about 200 KB could make `rawframe-animation from-gltf` build about 22 GB of tracks within the old limits ([#167](https://github.com/Rawframe-Project/rawframe-engine/pull/167)).

### Fixed

- Loading a cooked texture no longer holds a second encoding of it to check its form: the header, index, descriptor and padding are compared where they lie. Loading an 8192 x 8192 RGBA8 texture with its levels peaked at about 1 GiB and now takes about 683 MiB ([#172](https://github.com/Rawframe-Project/rawframe-engine/pull/172)).
- A blockout cylinder whose `sides` is negative or past what a count holds is refused without first converting it to a count, which was undefined behavior ([#181](https://github.com/Rawframe-Project/rawframe-engine/pull/181)).
- A scatter with a spacing far below its area, such as 5e-45, is placed without overflowing the index of its lookup squares, which was undefined behavior. The Runtime, the cook and Studio place scatters from their source text. Every scatter's placements are the same as before ([#183](https://github.com/Rawframe-Project/rawframe-engine/pull/183)).

## [0.1.2](https://github.com/Rawframe-Project/rawframe-engine/compare/v0.1.1...v0.1.2) (2026-11-03)

### Fixed

- Importing a damaged Ogg Vorbis sound no longer frees memory the importer never allocated, or reads and writes past the comment list when the file declares a very large number of comments ([#130](https://github.com/Rawframe-Project/rawframe-engine/pull/130), [#134](https://github.com/Rawframe-Project/rawframe-engine/pull/134)).
- A damaged Ogg Vorbis file of a few kilobytes can no longer make the sound importer spend seconds and close to 200 MB before refusing it: what the Vorbis decoder holds at once is now bounded ([#144](https://github.com/Rawframe-Project/rawframe-engine/pull/144)).
- Vorbis setup headers that made the decoder overflow an `int` are handled: a lattice codebook of many dimensions and a codeword of 31 bits decode, and a list codebook whose value count passes what an `int` holds is refused, where each was undefined behavior before ([#148](https://github.com/Rawframe-Project/rawframe-engine/pull/148), [#152](https://github.com/Rawframe-Project/rawframe-engine/pull/152)).
- A Vorbis comment header whose vendor string or comments run past their packet is refused before the decoder reads it ([#155](https://github.com/Rawframe-Project/rawframe-engine/pull/155)).
- An Ogg Vorbis sound with a very large number of comments no longer takes time in proportion to the square of their count to import: a source of a few megabytes could hold the importer for a minute or more ([#157](https://github.com/Rawframe-Project/rawframe-engine/pull/157)).
- A sound source that decodes to samples that are not finite numbers is refused instead of being imported and cooked ([#150](https://github.com/Rawframe-Project/rawframe-engine/pull/150)).
- A glTF sampler with a wrap mode or filter glTF does not define is refused instead of being cooked as something else ([#120](https://github.com/Rawframe-Project/rawframe-engine/pull/120)).
- A glTF accessor's index count is checked against the mesh's index limit before the importer allocates room for it, so a small source can no longer end the `cook` process or make it allocate gigabytes ([#122](https://github.com/Rawframe-Project/rawframe-engine/pull/122)).
- The mesh and animation importers refuse glTF accessors whose data is not aligned to their component type, as glTF 2.0 requires ([#136](https://github.com/Rawframe-Project/rawframe-engine/pull/136)).
- Importing a run-length encoded (RLE8 or RLE4) BMP that ends its last row and then the bitmap, as encoders commonly write it, no longer makes the image decoder pass a null pointer to `memset`, which is undefined behavior ([#165](https://github.com/Rawframe-Project/rawframe-engine/pull/165)).
- `rawframe-animation from-gltf` refuses a joint name that is not UTF-8 instead of writing a skeleton no reader takes back ([#126](https://github.com/Rawframe-Project/rawframe-engine/pull/126)).
- `rawframe-animation from-gltf` refuses a channel that drives a joint already driven the same way, or a track past the clip's limit, before reading its keys. glTF channels may share one sampler, so a glTF of a few kilobytes could make it build gigabytes of tracks before refusing it ([#166](https://github.com/Rawframe-Project/rawframe-engine/pull/166)).
- Before admission, a frame within a few bytes of the pre-admission bound gets the same outcome whether it arrives whole or split ([#117](https://github.com/Rawframe-Project/rawframe-engine/pull/117)).

## [0.1.1](https://github.com/Rawframe-Project/rawframe-engine/compare/v0.1.0...v0.1.1) (2026-11-01)

### Fixed

- A connection no longer ends as a protocol violation when several of a game's messages or commands arrive together. Over QUIC, what a peer sent in a tick can arrive at once, and a game's message and command lanes, bounded by its largest message and command, refused it when it passed that size, whole records included. Only a record held waiting for the rest of it is bounded now ([#115](https://github.com/Rawframe-Project/rawframe-engine/pull/115)).

## [0.1.0](https://github.com/Rawframe-Project/rawframe-engine/compare/v0.0.1...v0.1.0) (2026-10-30)

This release changes the replication wire: clients and servers built before it cannot connect to ones built after, and both are refused at admission. No saved or cooked format changes.

### Added

- `replication.mapping_bytes_per_publish` (64 bytes to 128 KiB, 16 KiB by default) bounds the bytes of entity mappings a publish sends one connection. Retirements go first, then declarations ([#53](https://github.com/Rawframe-Project/rawframe-engine/pull/53), [#59](https://github.com/Rawframe-Project/rawframe-engine/pull/59)).
- `replication.mappings_per_publish` (1 to 16,384, 4,096 by default) bounds how many entities a publish declares to one connection. On a Ryzen 9 5900X a client takes 3.0 to 3.8 ms to take 4,001 declarations in one pump, in a shipping build; a phone may take several times as long, so a game that targets phones may want a lower value ([#61](https://github.com/Rawframe-Project/rawframe-engine/pull/61)).

### Changed

- **Breaking:** Replication sends entity mappings as runs of IDs, and a client acknowledges each declaration whole and in turn. A client or server built before 0.1.0 is refused at admission ([#61](https://github.com/Rawframe-Project/rawframe-engine/pull/61)).
- **Breaking:** A client no longer acknowledges a mapping retirement, and the replication wire no longer has `mapping_retire_ack`. A client or server built before 0.1.0 is refused at admission ([#60](https://github.com/Rawframe-Project/rawframe-engine/pull/60)).
- **Breaking:** `NavigationError::Capacity` is removed, and navigation's refusals follow Maul Nav 0.2.0: a navmesh or avoidance that runs out of room, memory included, refuses with `NavigationError::Limit`, and a setting or input past a bound Maul Nav publishes, such as a zero cell size, refuses with `NavigationError::Invalid` ([#65](https://github.com/Rawframe-Project/rawframe-engine/pull/65)).
- Entity mappings take far less traffic. A publish declares its entities as one run of IDs in a single frame, and a retirement costs a few bytes for what was declared together, or a byte or two an ID for what a removal scatters. Before, every mapping frame was 13 to 14.5 bytes ([#61](https://github.com/Rawframe-Project/rawframe-engine/pull/61)).
- A connection's control frames go to the transport together, in pieces of up to 1,024 bytes, instead of one stream send each. A frame still goes out in the Host iteration it was sent in, or at the latest at the next one ([#50](https://github.com/Rawframe-Project/rawframe-engine/pull/50)).
- A navmesh's fingerprint changes with Maul Nav 0.2.0's tile format; its paths do not. The engine bakes navmeshes in memory at game start and stores no tiles ([#65](https://github.com/Rawframe-Project/rawframe-engine/pull/65)).
- The engine is built on Maul2D 0.6.0, Maul Nav 0.2.0, Maul RHI 0.13.0, Maul Audio 0.4.0, Maul Window 0.7.0, Maul UI 0.4.0, Maul Unicode 0.8.0 and, new, Maul Tween 0.12.0, each vendored from its release archive with its SHA-256 checked. Maul3D stays at 0.7.0. 2D physics results are unchanged ([#64](https://github.com/Rawframe-Project/rawframe-engine/pull/64), [#65](https://github.com/Rawframe-Project/rawframe-engine/pull/65), [#68](https://github.com/Rawframe-Project/rawframe-engine/pull/68), [#74](https://github.com/Rawframe-Project/rawframe-engine/pull/74), [#75](https://github.com/Rawframe-Project/rawframe-engine/pull/75), [#81](https://github.com/Rawframe-Project/rawframe-engine/pull/81), [#82](https://github.com/Rawframe-Project/rawframe-engine/pull/82), [#83](https://github.com/Rawframe-Project/rawframe-engine/pull/83), [#84](https://github.com/Rawframe-Project/rawframe-engine/pull/84), [#85](https://github.com/Rawframe-Project/rawframe-engine/pull/85), [#86](https://github.com/Rawframe-Project/rawframe-engine/pull/86), [#91](https://github.com/Rawframe-Project/rawframe-engine/pull/91)).

### Fixed

- A player joining in view of many entities no longer loses its connection during the join. The server declares them over several publishes within the mapping budget, the player's own entity first ([#53](https://github.com/Rawframe-Project/rawframe-engine/pull/53)).
- Removing most of a connection's entities at once, destroyed or out of its interest, no longer ends the connection. Their retirements go over several publishes, and a removed entity stands still on the client until its retirement arrives ([#59](https://github.com/Rawframe-Project/rawframe-engine/pull/59)).
- Replication settings made in code refuse a mapping budget above 128 KiB, the bound the configuration key already had ([#58](https://github.com/Rawframe-Project/rawframe-engine/pull/58)).
- Over QUIC, a peer that stops acknowledging guaranteed events is ended within 2 s as exhausted, not only at the 10 s idle timeout. A stream send now stays pending until the peer has acknowledged it ([#51](https://github.com/Rawframe-Project/rawframe-engine/pull/51)).
- On Direct3D 12, the engine's shaders compute what their source says, as on Vulkan, Metal and WebGPU: DXC no longer treats their float math as fast and rearranges it. A material a game cooks gets the same strict DXIL ([#86](https://github.com/Rawframe-Project/rawframe-engine/pull/86)).
- On a slow Android device, a touch no longer waits long enough for Android to show "Application Not Responding". A window frame runs a further Host iteration only while it has taken less than 16 ms, so input is read between slow iterations ([#46](https://github.com/Rawframe-Project/rawframe-engine/pull/46)).
- Closing Studio during Play no longer waits up to 1.5 s for an answer it never used. On the Windows test machine it took 1.57 s instead of 3.02 s ([#48](https://github.com/Rawframe-Project/rawframe-engine/pull/48)).
- A platform's refusal of an accessibility adapter, such as UI Automation off a thread in a COM apartment, reaches the game as `UiError::Unavailable` instead of `UiError::Invalid` ([#96](https://github.com/Rawframe-Project/rawframe-engine/pull/96)).
- Configuring the iOS simulator tree on macOS no longer stops before MsQuic and OpenSSL are built: macOS's bash 3.2 refused how the build scripts wrote the job count ([#41](https://github.com/Rawframe-Project/rawframe-engine/pull/41)).

## 0.0.1

The first release. It is below 1.0.0, so any release may change the API, the file formats and the wire protocol.

Rawframe Engine is under the Rawframe Source-Available License 1.1, which is not an open source license. The libraries vendored under `third_party/` keep their own licenses, each named in `docs/operations/dependencies.md`: MIT (the Maul family, Kest, HarfBuzz, MsQuic, cgltf and others), Apache-2.0 (OpenSSL, the OpenXR SDK, Wuffs), BSD-3-Clause (Opus, Zstandard, OpenType Sanitizer), the FreeType License, Unicode-3.0 (the CLDR data and Maul Unicode's tables), and public domain or MIT-0 (miniaudio). "Rawframe", "Kest" and "Maul" are trademarks; the README links the policy.

Platforms (`docs/operations/platforms.md`): Linux x86-64 with Vulkan is checked on every tier, and the web with WebGPU in the full tier. Linux arm64, Windows (Direct3D 12, built with clang-cl), macOS (Metal) and Android (Vulkan, in an emulator) are built and played by the extended nightly. iOS runs in the simulator on request. OpenXR is checked against Monado, headless. The dedicated server builds wherever the engine does.

Building (`docs/operations/development.md`) takes CMake 3.28, Ninja and ccache with GCC 14 and Clang 20: `cmake --preset clang-development && cmake --build out/clang-development`. The first configure builds MsQuic and OpenSSL into `~/.cache/rawframe`. The shader containers are committed, so the Slang and DXC toolchain is needed only for materials with programs of their own.

The engine is built on Maul2D 0.5.0, Maul3D 0.7.0, Maul RHI 0.9.0, Maul Nav 0.0.4 and Maul Audio 0.0.1, from their release archives; Maul Unicode 0.3.0 at 45523494; Maul Window 0.13.0 and its main after it, at a0b6e441; Maul UI 0.5.11 and its main after it, at c680614c; and Kest at fa092f54, a main commit with no release (`docs/operations/dependencies.md`).

The release carries the tagged source archive, `SHA256SUMS`, an SPDX SBOM and a build provenance attestation. There are no prebuilt binaries.

### Added

- Games written in Kest and a game description: components, systems in fixed World phases, scenes, prefabs and scatters, seeded random streams, and reloading the program and scenes while a server runs.
- Networked play through an authoritative server over QUIC, and WebTransport for browsers: replication with spatial interest and districts, client prediction with exact resimulation and predicted effects, interpolation, lag-compensated rays, guaranteed messages and player commands, a game's own admission rule, and headless bots.
- 2D and 3D physics through Maul2D and Maul3D, with characters, joints, attachments, collision classes and queries; navmeshes and agent avoidance through Maul Nav.
- A 2D canvas of sprites, tilemaps, particles and trails, and a 3D renderer with physically based materials, cascaded and atlas shadows, clustered lights, image-lit skies, reflection probes, ambient occlusion, screen-space reflections, decals, bloom, depth of field, motion blur, anti-aliasing, tonemapping and grading, render textures, split screen and render scale; Vulkan, Direct3D 12, Metal and WebGPU.
- Previews in a running game and in Studio split up to four ways, each view made when its region is first placed ([#26](https://github.com/Rawframe-Project/rawframe-engine/pull/26), [#28](https://github.com/Rawframe-Project/rawframe-engine/pull/28)).
- A frame that cannot be made is reported in `frame_failed` with the outcome Maul RHI gave and, where one of the device's limits refused it, that limit; `frame_summary` reports the most any frame took of each frame limit and the limit the frames came closest to ([#27](https://github.com/Rawframe-Project/rawframe-engine/pull/27), [#37](https://github.com/Rawframe-Project/rawframe-engine/pull/37)).
- Materials as graph documents, with instances, canvas and post-process materials, and materials with programs of their own.
- Skeletal animation with graphs, state machines, blend spaces, masks, IK and root motion, posed on the server only where gameplay needs it.
- UI as World data: flex layout, style classes with transitions, shaped and translated text, text fields with input methods, navigation without a pointer, and screen readers on every platform.
- Input through action sets with contexts, rebinding, local players, gamepads, touch, haptics and tracked controllers and hands.
- Spatial sound through a declared mixer and sounds, with streaming Opus.
- Localization with string tables, translations, MessageFormat 2.0 messages, CLDR plurals and numbers, and pseudo-localization.
- Checkpoints and curated saves, migrated across layout changes.
- Cooking of textures, glTF meshes, sounds, fonts, materials, animation, scenes, blockouts, terrains, tilemaps and text, with receipts and a derived-data cache.
- Signed Builds, libraries updated by chunk difference, Compositions, Releases on channels, and export to a native folder, a website, Android and iOS.
- Mods with data, event, service and replacement points, run untrusted.
- Authoring without an editor: typed operations with undo, `rawframe-author` sessions, MCP tools for AI agents, shared sessions over QUIC, and previews in a running game.
- Studio, an editor over the same operations, with play in the viewport, profiling and network panels, and Kest extensions.
- Debugging Kest from VS Code with breakpoints and stepping, and a tooling endpoint for inspecting running games.
- OpenXR headsets, with flat and headset players in one game.
