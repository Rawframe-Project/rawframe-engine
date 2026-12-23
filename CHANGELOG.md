# Changelog

All notable changes to this project are recorded here, grouped as Added, Changed, Fixed, Removed and Security. The project uses [Semantic Versioning](https://semver.org/). Before 1.0.0, any release may change the API, the file formats and the wire protocol.

## [0.11.0](https://github.com/Rawframe-Project/rawframe-engine/compare/v0.10.0...v0.11.0) (2026-12-23)


### ⚠ BREAKING CHANGES

* **render:** A mesh whose glTF has `COLOR_0` is now drawn multiplied by it, its opacity too where the material blends or is masked. A file that keeps masks or other numbers there comes out dark or see-through. Take `COLOR_0` out of it, or rename it to an attribute of your own, such as `_MASK`, name that under `values` in the asset's settings and read it in the material by `rawframe/vertex_values@1`. In C++, `render_scene::SceneDraw::normal` is gone: the renderer works it out from `model`.
* **deps:** a query or a character that meets a fast body gives another result than with Maul3D 1.8.3. A server and its clients must be of the same engine version, which admission checks.
* **render:** this takes back #790's change to `rawframe.model.Fog`, which no release has. `model.Fog(..., height, start, 0.0, color, glow)` becomes `model.Fog(..., height, start, color, glow)` again. 0.10 has no `Fog`, so a game that comes from it has nothing to change.
* **deps:** The engine is built on Kest 0.16.0, and a game's Kest may need changes:
    - A whole number that does not fit its type stops the system: `+`, `-` and `*` past either end, an unsigned one below nought too, and a conversion such as `u8(300)`. A sum that means to wrap says so with `std.wrapping`.
    - A shift whose count is the width of its type or more stops the system too (`K0604`), where it gave nought.
    - An answer that says whether a call worked has to be looked at, as `set`, `remove` and `fit` give one, or dropped with `let _ = `.
    - `try` is a keyword, and `_` names nothing.
    - A type is not written under the whole of its module, as `shop.stock.Crate`. What belongs to a type that ends in `>>` begins on its line, and `f(x<a, y<b>>(n))` needs a space before the first `<`.
    - A type is written at most 128 deep, and a program's types hold at most 1,048,576 values and cases together.
    - A function put where a promise is asked for, as `deterministic` or `no.alloc`, has to make that promise.
    - `std.random` gives other draws for the same seed.
    - A `kest.project` that names a determinism profile names `kest-det 9`, once its replays and saves were looked at.
* **deps:** bodies on a mesh or a terrain, and characters beside wide boxes, give other results than with Maul3D 1.8.2. A server and its clients must be of the same engine version, which admission checks.
* **render:** what stands in a `ReflectionProbe`'s box is lit by the probe's picture in place of the sky, and the air of a `Fog` in it has the picture's light. A room gets brighter or darker by what its picture holds. A probe on an entity that is turned turns its box and its picture too, which stood along the World's axes before. Where boxes of one priority and size overlap, their entities' order decides, not the distance. Bake the picture again if it was made for reflections alone or on a turned entity, or raise the probe's `intensity`.
* **physics:** characters with a step height move differently at steps. A riser a little higher than `stepHeight`, which they climbed before, now stops them: set a larger `stepHeight` to climb it. A server and its clients must be of the same engine version, which admission checks since #801.
* **render:** particles are lit where their material is, which is every material not said to be unlit, so an emitter or an effect with one looks different now: give it an unlit material to keep it as it was. An effect's `angle`, `turn` and `game_wind` begin to act. A `particles.vfx` document has at most 13 parameters, no longer 16, and one with more is refused.
* **cook:** a cooked mesh is generation 3. Cook a game's content again with this engine; one cooked before is refused.
* **network:** a server refuses a client of any other version of the engine, a patch release included. Update players and server together.
* **replication:** `replication.egress_bytes_per_second` is the most a player is sent. A player never has more than 192 KiB under way that their client has not answered, so a server with a setting of several megabytes a second may send less than it says.
* **physics:** bodies, characters and rays on a terrain give other results than before. A server and its clients must be of the same version. Admission does not check that yet ([#766](https://github.com/Rawframe-Project/rawframe-engine/issues/766)).
* **render:** `rawframe.model.Fog` has a field `ease` after `start`: `model.Fog(..., height, start, color, glow)` becomes `model.Fog(..., height, start, 0.0, color, glow)`, which looks as before.
* **deps:** rays and characters on a mesh or a terrain give other results than with Maul3D 1.8.1. A server and its clients must be of the same version. Admission does not check that yet ([#766](https://github.com/Rawframe-Project/rawframe-engine/issues/766)).
* **render:** a program material cooked before this does not write the new picture. Once any view has screen-space reflections, the device refuses such a material's pipelines, and the engine's plain material is drawn in its place in every view, also in those without reflections and in the shadows. Cook a game's materials again.
* **render:** `rawframe.model.Bloom` has a second field: `model.Bloom(0.04)` becomes `model.Bloom(0.04, 0.0)`, which looks as before.
* **render:** a changed rate, life or speed of an emitter acts in the frame it is given, where it could be a thirtieth of a second late, and the places a burst's particles start from are drawn anew.
* **deps:** 3D physics gives other results than with Maul3D 1.4.1. A server and its clients must be of the same version.
* **render:** a game's particles look the same while nothing about their emitter changes, and differ in these:
    - Births are spread along the way a moving emitter went.
    - Particles in the air keep the motion they were born with when a game changes the emitter. Size, color, flipbook and streak still follow it at once, and a streak is drawn back by the emitter's acceleration and drag as they are now.
    - Within an emitter, a 3D view draws the farthest particle first.
    - An emitter held to its particle limit is thinned evenly, a burst past it is cut, and a view past its limit holds back the farthest emitters. What is in the air is kept.
    - An emitter whose motion changes every frame takes the new values up to thirty times a second.
    - An emitter turned off, or crowded out by nearer ones, shows its particles until they die.
    - An emitter that jumps gives its particles no velocity, where it gave one held to 100 m/s.
    - Particles still in view stay when their emitter leaves it.
    - With several local players a view may draw fewer particles than it did alone, and a frame full of particles draws the nearest that fit its upload budget.
    - `particlesSpawned` is gone from the drawing summaries; `particlesDrawn` takes its place.
* **render:** a cell of a terrain is split into its two triangles along one diagonal or the other in turn, where every cell was split along the same one. The mesh, the navmesh, what stands on the ground and the height between samples change in half of the cells, by at most the height between the middles of a cell's two diagonals. Samples, seams and the cooked form are as before. Cook a game again as usual; a navmesh or a placement kept from an earlier version should be made again. Update a server and its clients together: the terrain's cooked bytes are the same, so an old client is let in and collides with the ground as it was split before.
* **render:** existing pictures change, as listed above: double-sided models from behind and their decals, dielectrics of a low specular weight at grazing angles, mirrored models, and light past what the target holds. No setting brings the old pictures back.
* **render:** textured surfaces seen at a grazing angle look sharper, and a client may hold 1 GiB of its materials' textures where it held 256 MiB. `scene.texture_budget_mib = 256` goes back to the old bound.
* **content:** a game checked out with CRLF line endings that already opened has a new fingerprint and is cooked again once.
* **kest:** in a present system `world.tick()` is the server's tick the client is shown, no longer a count of the client's own runs. A system that needs such a count keeps its own in a presentation component.
* **navigation:** two results change for a game that uses nothing new. `navigation.graphNext` and `navigation.gridNext` find ways longer than 1,000 m, up to 10,000 km, where they found none; a game that relied on far goals having no way must compare the distance itself. A game with more than 4,096 agents has them steered, where the step failed.
* **content:** a terrain document begins `terrain 2`. `terrain 1` is refused: its `layers` part, a layer for each cell, becomes a `weights` part for each layer but the first, with `ff` at each corner of every cell that had the layer. docs/user/assets.md has the steps. A cell under a millimeter and a layer's name over 64 bytes are refused too.
* **deps:** a mixer running below 44.1 kHz now hears a reverb's tail, where it heard only its early reflections.
* **audio:** `audio::EffectParameter::Diffusion`, `audio::Reverb::density` and `audio::Reverb::diffusion` are gone, and an `audio.mixer` document whose reverb carries `density` or `diffusion` is refused. Every reverb's tail is Maul Audio's, so it sounds different; on the web and in a mixer running below 44.1 kHz a reverb has no tail, only its early reflections.
* **deps:** a UI range whose step is tiny beside its limits now holds its value within them (Maul UI 1.3.10), so `UiRangeValue` and `UiDragValue` read the limit at either end where they read a value past it before.
* **deps:** Maul2D 1.6.0 moves the 2D digest of every world, so a client and a server must be on the same build. Worlds whose joints share a body, worlds with sensors, and worlds with fast bodies or bullets step to other results. A Body2D box about 248 times longer than it is thick, and a tilemap row of 248 or more contiguous solid cells, were refused under 1.4.0 (the row took the whole tiles body with it) and are now made.
* **deps:** a grid path (`navigation.gridNext`) on eight moves, every included area at one cost, whose end is walled off before any jump point now leads toward the cell nearest the end instead of standing at the start. Games that ask a tilemap's way toward a place it cannot reach see their walkers move toward it.

### Added

* **audio:** a game's values move the gain and pitch of a playing sound ([#800](https://github.com/Rawframe-Project/rawframe-engine/issues/800)) ([4e2c3e6](https://github.com/Rawframe-Project/rawframe-engine/commit/4e2c3e6558ffe8e68616788cc82325e5c5048807))
* **audio:** a sound's highs fade with distance as in air ([#639](https://github.com/Rawframe-Project/rawframe-engine/issues/639)) ([c149d72](https://github.com/Rawframe-Project/rawframe-engine/commit/c149d72e7ddd430d6b4a5231abf0e417b49b8431))
* **audio:** an acoustic scene's walls hide the sounds behind them ([#641](https://github.com/Rawframe-Project/rawframe-engine/issues/641)) ([20b83a1](https://github.com/Rawframe-Project/rawframe-engine/commit/20b83a1a8fb752e29eb979bb3954f0566ae8b86d))
* **audio:** hear placed voices through an HRTF set ([#655](https://github.com/Rawframe-Project/rawframe-engine/issues/655)) ([0c07845](https://github.com/Rawframe-Project/rawframe-engine/commit/0c0784513283aff6203b5f2fd6e53096ea4e55b0))
* **audio:** hear the World's static bodies as an acoustic scene ([#647](https://github.com/Rawframe-Project/rawframe-engine/issues/647)) ([6eb9e31](https://github.com/Rawframe-Project/rawframe-engine/commit/6eb9e31ce5d1934c7fd6584c254799999d68252d))
* **audio:** mixer snapshots a present system brings in and out ([#631](https://github.com/Rawframe-Project/rawframe-engine/issues/631)) ([3dfa115](https://github.com/Rawframe-Project/rawframe-engine/commit/3dfa1155340cb9bf11527648a45be239f90b24c9))
* **audio:** play and stop on the mixer frame asked for ([#657](https://github.com/Rawframe-Project/rawframe-engine/issues/657)) ([9446f92](https://github.com/Rawframe-Project/rawframe-engine/commit/9446f9291a8ba96c930063272f1898ea47cc506c))
* **audio:** take Maul Audio's reverb tail for the engine's own ([#606](https://github.com/Rawframe-Project/rawframe-engine/issues/606)) ([16ac8cb](https://github.com/Rawframe-Project/rawframe-engine/commit/16ac8cb92c41d925964bce5e5fb7a5946b9b508b))
* **audio:** zones that bring a mixer snapshot in where the listener is ([#662](https://github.com/Rawframe-Project/rawframe-engine/issues/662)) ([c016050](https://github.com/Rawframe-Project/rawframe-engine/commit/c016050296e790bbc7af57f93449c63f6c817390))
* **content:** cook a terrain as a ground of blended layers and holes ([#708](https://github.com/Rawframe-Project/rawframe-engine/issues/708)) ([1ad2aa3](https://github.com/Rawframe-Project/rawframe-engine/commit/1ad2aa3bc738c0df645cd761b69ad3eb3889ef76))
* **content:** cook visual effects as documents ([#729](https://github.com/Rawframe-Project/rawframe-engine/issues/729)) ([a3fafbc](https://github.com/Rawframe-Project/rawframe-engine/commit/a3fafbc2bf46150015b52cffaad962e384920622))
* **cook:** a smaller cooked mesh, with colors and a game's own values ([#802](https://github.com/Rawframe-Project/rawframe-engine/issues/802)) ([9554cdf](https://github.com/Rawframe-Project/rawframe-engine/commit/9554cdff8f6facdca5a28b1eae1b6972f96ebd34))
* **kest:** a clock that tells the hour of a World's day ([#739](https://github.com/Rawframe-Project/rawframe-engine/issues/739)) ([5d9c51f](https://github.com/Rawframe-Project/rawframe-engine/commit/5d9c51f7b9aab93171f8c6175ba169f1b1661a04))
* **kest:** give a present system the tick its client is shown ([#718](https://github.com/Rawframe-Project/rawframe-engine/issues/718)) ([9ca9361](https://github.com/Rawframe-Project/rawframe-engine/commit/9ca9361b6184e47bacc48e3e61b9e41138045951))
* **material:** add water_ripples, level water's normal and roughness ([#765](https://github.com/Rawframe-Project/rawframe-engine/issues/765)) ([17bd4bf](https://github.com/Rawframe-Project/rawframe-engine/commit/17bd4bfa2877cfa6e58d3dbafc9413f954b346a9))
* **material:** let light through leaves and other thin surfaces ([#747](https://github.com/Rawframe-Project/rawframe-engine/issues/747)) ([ab9827b](https://github.com/Rawframe-Project/rawframe-engine/commit/ab9827b1183ef54564a35f3ff06533078d7d2a9d))
* **material:** read textures in the vertex stage, and up to fourteen ([#702](https://github.com/Rawframe-Project/rawframe-engine/issues/702)) ([87f926e](https://github.com/Rawframe-Project/rawframe-engine/commit/87f926e797a542e7ab0571c1893a8b852f442adf))
* **navigation:** links, jumps and drops, and shared flow fields ([#700](https://github.com/Rawframe-Project/rawframe-engine/issues/700)) ([a706195](https://github.com/Rawframe-Project/rawframe-engine/commit/a706195d1bb957228a73302326c42053826e0291))
* **navigation:** named areas of ground with their costs ([#632](https://github.com/Rawframe-Project/rawframe-engine/issues/632)) ([2860d51](https://github.com/Rawframe-Project/rawframe-engine/commit/2860d51802104ea1e5162f7194c4f41af757c241))
* **navigation:** obstacles agents steer round, and avoidance layers ([#659](https://github.com/Rawframe-Project/rawframe-engine/issues/659)) ([4d0f66d](https://github.com/Rawframe-Project/rawframe-engine/commit/4d0f66d9f0a4985a1d952c9b8c42bb4cffa7d8db))
* **navigation:** obstacles and layers in agent avoidance ([#630](https://github.com/Rawframe-Project/rawframe-engine/issues/630)) ([7adc30a](https://github.com/Rawframe-Project/rawframe-engine/commit/7adc30afc740caa3fa896cf649b34abbc6f30657))
* **navigation:** set how far one path search may go ([#660](https://github.com/Rawframe-Project/rawframe-engine/issues/660)) ([436ee8e](https://github.com/Rawframe-Project/rawframe-engine/commit/436ee8e198a74efe5a04204ba928acfdf9d81255))
* **navigation:** volumes that mark or close ground at run time ([#633](https://github.com/Rawframe-Project/rawframe-engine/issues/633)) ([ec9468d](https://github.com/Rawframe-Project/rawframe-engine/commit/ec9468dbd69b7f5c76fbf65c495876db4c1fec33))
* **physics:** collide a terrain as height fields ([#798](https://github.com/Rawframe-Project/rawframe-engine/issues/798)) ([c1ccdb1](https://github.com/Rawframe-Project/rawframe-engine/commit/c1ccdb1edc5ab232ba7d4528ae8c15e56adacb37))
* **render:** a bloom of only what is brighter than a threshold ([#773](https://github.com/Rawframe-Project/rawframe-engine/issues/773)) ([e17f53e](https://github.com/Rawframe-Project/rawframe-engine/commit/e17f53e3b301e3ff60f3b57a08c0033215e9a99c))
* **render:** a cover document and where its clumps stand ([#720](https://github.com/Rawframe-Project/rawframe-engine/issues/720)) ([8272aa1](https://github.com/Rawframe-Project/rawframe-engine/commit/8272aa12bde261f2f7bed00ad3c9389975ff59cb))
* **render:** a fog that comes in softly and a sun's shadows' reach ([#790](https://github.com/Rawframe-Project/rawframe-engine/issues/790)) ([6dc4126](https://github.com/Rawframe-Project/rawframe-engine/commit/6dc4126f5f7ba63575c699837b8bd20514c95c20))
* **render:** a fog, an ACES tonemapper, and leaves lit from behind ([#712](https://github.com/Rawframe-Project/rawframe-engine/issues/712)) ([f6ab7d1](https://github.com/Rawframe-Project/rawframe-engine/commit/f6ab7d1cf860af758ac4bf375e0dc8768fcacf69))
* **render:** a reflection probe lights the room it stands in ([#797](https://github.com/Rawframe-Project/rawframe-engine/issues/797)) ([2098181](https://github.com/Rawframe-Project/rawframe-engine/commit/20981813d109728f3650060b98743b57213dcf57))
* **render:** an entity plays a visual effect from its document ([#763](https://github.com/Rawframe-Project/rawframe-engine/issues/763)) ([c870ee4](https://github.com/Rawframe-Project/rawframe-engine/commit/c870ee44a55e2b2140d198e508c09943cc086d33))
* **render:** draw a mesh's color, and give its values to materials ([#820](https://github.com/Rawframe-Project/rawframe-engine/issues/820)) ([c8f3171](https://github.com/Rawframe-Project/rawframe-engine/commit/c8f3171051f69da4c3794eea743d95b9029f2311))
* **render:** draw a terrain in chunks with levels of detail ([#713](https://github.com/Rawframe-Project/rawframe-engine/issues/713)) ([16b589a](https://github.com/Rawframe-Project/rawframe-engine/commit/16b589a90b46685cf55158cd227954e2d6c34bd5))
* **render:** draw a wood of many plants by their distance ([#793](https://github.com/Rawframe-Project/rawframe-engine/issues/793)) ([9bacfd6](https://github.com/Rawframe-Project/rawframe-engine/commit/9bacfd6539f096f104d703852ec0c73f019219f1))
* **render:** draw the gizmo over the picture at its size on the screen ([#645](https://github.com/Rawframe-Project/rawframe-engine/issues/645)) ([3dfd109](https://github.com/Rawframe-Project/rawframe-engine/commit/3dfd10914f41732bbd70f252b4f8543927cffc3b))
* **render:** draw the ground's grid per pixel to the horizon ([#650](https://github.com/Rawframe-Project/rawframe-engine/issues/650)) ([9c4f963](https://github.com/Rawframe-Project/rawframe-engine/commit/9c4f963e7c4ed9a97ba4e173fd8c6aa8f7bde59f))
* **render:** draw what grows on a game's grounds ([#751](https://github.com/Rawframe-Project/rawframe-engine/issues/751)) ([5e87374](https://github.com/Rawframe-Project/rawframe-engine/commit/5e873743d6a8945c91092b781dc2ca316c41042b))
* **render:** grow a cover's clumps on the device ([#735](https://github.com/Rawframe-Project/rawframe-engine/issues/735)) ([770a22c](https://github.com/Rawframe-Project/rawframe-engine/commit/770a22ca34f722a36ce14fe3ed1bea960741d5a7))
* **render:** hand a terrain's heights and layers to the GPU ([#719](https://github.com/Rawframe-Project/rawframe-engine/issues/719)) ([b73176b](https://github.com/Rawframe-Project/rawframe-engine/commit/b73176bbbbde801323a4cc4ac19ab9dc8923c40a))
* **render:** light an effect's particles as the body they make ([#791](https://github.com/Rawframe-Project/rawframe-engine/issues/791)) ([18811f8](https://github.com/Rawframe-Project/rawframe-engine/commit/18811f84a388351cdbb913c9d0d385a4b461a202))
* **render:** light an effect's particles indoors by the room ([#818](https://github.com/Rawframe-Project/rawframe-engine/issues/818)) ([0982407](https://github.com/Rawframe-Project/rawframe-engine/commit/098240729ec9705dd0020f2df62677ea6e0e114f))
* **render:** make a frame while the device draws the last ([#792](https://github.com/Rawframe-Project/rawframe-engine/issues/792)) ([7aa3670](https://github.com/Rawframe-Project/rawframe-engine/commit/7aa367030459167a60b270cdd6254760e1bcd08c))
* **render:** one gizmo geometry for drawing and picking ([#640](https://github.com/Rawframe-Project/rawframe-engine/issues/640)) ([5e50324](https://github.com/Rawframe-Project/rawframe-engine/commit/5e503240362b3aef0ba19470f1f513a93006e1ce))
* **render:** one wind for a World, which materials bend to ([#749](https://github.com/Rawframe-Project/rawframe-engine/issues/749)) ([a42ab25](https://github.com/Rawframe-Project/rawframe-engine/commit/a42ab2566e73fcf60d8711e8a30914026b375bbe))
* **render:** simulate the particles with Maul VFX ([#704](https://github.com/Rawframe-Project/rawframe-engine/issues/704)) ([0fdbdee](https://github.com/Rawframe-Project/rawframe-engine/commit/0fdbdeea1509aa909d0fa95414c9e502d8473f4c))
* **render:** take an emitter's rate, life and speed every frame ([#759](https://github.com/Rawframe-Project/rawframe-engine/issues/759)) ([2f478ad](https://github.com/Rawframe-Project/rawframe-engine/commit/2f478adb135546716a19a5a1e424286a11f7eaad))
* **render:** take the ease of a fog out again ([#819](https://github.com/Rawframe-Project/rawframe-engine/issues/819)) ([3f9f85e](https://github.com/Rawframe-Project/rawframe-engine/commit/3f9f85e7f3a74a45b44dac97e7633a1919760772))
* **render:** the light a sky gives, a sun's disc, a sky that changes ([#744](https://github.com/Rawframe-Project/rawframe-engine/issues/744)) ([d4cdff4](https://github.com/Rawframe-Project/rawframe-engine/commit/d4cdff41403a2a5cf7013ac9f92ce8cb4a9a4003))
* **render:** turn screen-space reflections by the material's normal ([#745](https://github.com/Rawframe-Project/rawframe-engine/issues/745)) ([8c07f37](https://github.com/Rawframe-Project/rawframe-engine/commit/8c07f37f23f6216b12dd2f685f6c4f2bff6331de))
* **studio:** choose and drag in the viewport as other editors do ([#663](https://github.com/Rawframe-Project/rawframe-engine/issues/663)) ([36525f1](https://github.com/Rawframe-Project/rawframe-engine/commit/36525f1e52b2e7b19ae9c7c4bfa6622c2a79f155))
* **studio:** draw a played game's picture from its shared textures ([#620](https://github.com/Rawframe-Project/rawframe-engine/issues/620)) ([d6a73cc](https://github.com/Rawframe-Project/rawframe-engine/commit/d6a73cc25014786c010856c2652dee32cca933bc))


### Fixed

* **audio:** give the web's reverb its tail through Maul Audio ([#634](https://github.com/Rawframe-Project/rawframe-engine/issues/634)) ([4bd4574](https://github.com/Rawframe-Project/rawframe-engine/commit/4bd457484fd32c95e07fdf758baf17d07b7bf89a))
* **check:** run the Studio viewport pace test alone ([#656](https://github.com/Rawframe-Project/rawframe-engine/issues/656)) ([fe5f873](https://github.com/Rawframe-Project/rawframe-engine/commit/fe5f8735d5452f4d8b963b856f09c637422feac8))
* **check:** run two tests right on a Mac, and watch Metal's options ([#803](https://github.com/Rawframe-Project/rawframe-engine/issues/803)) ([00be5f2](https://github.com/Rawframe-Project/rawframe-engine/commit/00be5f2872e8c6dd3157a490a1d87d408e621cf4))
* **content:** cook a game of many meshes, or with a sequence ([#709](https://github.com/Rawframe-Project/rawframe-engine/issues/709)) ([f46fe1d](https://github.com/Rawframe-Project/rawframe-engine/commit/f46fe1d1f33c5752a1fab1f6ec132f74573d0896))
* **content:** read a game checked out with CRLF as the same game ([#715](https://github.com/Rawframe-Project/rawframe-engine/issues/715)) ([6a8ce66](https://github.com/Rawframe-Project/rawframe-engine/commit/6a8ce664d9744276dcf0c75c91173474c453faf0))
* **cook:** say where a source was refused, and three media fixes ([#683](https://github.com/Rawframe-Project/rawframe-engine/issues/683)) ([b5481bf](https://github.com/Rawframe-Project/rawframe-engine/commit/b5481bf4e665d9740c8bac552af77ae8ac8a2e02))
* **deps:** move Kest to 0.16.0, and bound the work of compiling ([#826](https://github.com/Rawframe-Project/rawframe-engine/issues/826)) ([f7ef84b](https://github.com/Rawframe-Project/rawframe-engine/commit/f7ef84b3319491dd2b511b093314a413b369ba5b))
* **deps:** move Maul3D to 1.8.2 ([#789](https://github.com/Rawframe-Project/rawframe-engine/issues/789)) ([5e8bccb](https://github.com/Rawframe-Project/rawframe-engine/commit/5e8bccbb29d544639e13fe05436dc69904cafc2d))
* **deps:** move Maul3D to 1.8.3 ([#824](https://github.com/Rawframe-Project/rawframe-engine/issues/824)) ([539bf5e](https://github.com/Rawframe-Project/rawframe-engine/commit/539bf5ec838d9a81c6455a33adce5eac08ba124e))
* **deps:** move Maul3D to 1.8.4 ([#832](https://github.com/Rawframe-Project/rawframe-engine/issues/832)) ([7237449](https://github.com/Rawframe-Project/rawframe-engine/commit/7237449bf6ed2632822e04d66bfe3f047b3789ee))
* **network:** let in only a client of the server's engine version ([#801](https://github.com/Rawframe-Project/rawframe-engine/issues/801)) ([f8d9b7e](https://github.com/Rawframe-Project/rawframe-engine/commit/f8d9b7e7c0363b18b299b8d002b523deaf8f2de9))
* **physics:** let characters climb steps at any speed ([#806](https://github.com/Rawframe-Project/rawframe-engine/issues/806)) ([84493b8](https://github.com/Rawframe-Project/rawframe-engine/commit/84493b84974ec57cabe2d700320749b12c97cda3))
* **render:** draw what a game with many large textures names ([#716](https://github.com/Rawframe-Project/rawframe-engine/issues/716)) ([53ff67e](https://github.com/Rawframe-Project/rawframe-engine/commit/53ff67e20490dd76d6b0698cd3390b638f221853)), closes [#667](https://github.com/Rawframe-Project/rawframe-engine/issues/667) [#672](https://github.com/Rawframe-Project/rawframe-engine/issues/672) [#673](https://github.com/Rawframe-Project/rawframe-engine/issues/673) [#674](https://github.com/Rawframe-Project/rawframe-engine/issues/674) [#675](https://github.com/Rawframe-Project/rawframe-engine/issues/675) [#676](https://github.com/Rawframe-Project/rawframe-engine/issues/676) [#678](https://github.com/Rawframe-Project/rawframe-engine/issues/678) [#696](https://github.com/Rawframe-Project/rawframe-engine/issues/696)
* **render:** keep what moves as sharp as what stands ([#817](https://github.com/Rawframe-Project/rawframe-engine/issues/817)) ([5a6010f](https://github.com/Rawframe-Project/rawframe-engine/commit/5a6010fc060ed35db2e96a84e3d3de124a4107f2))
* **render:** let a plant's two levels share its pixels in turn ([#831](https://github.com/Rawframe-Project/rawframe-engine/issues/831)) ([1b6875b](https://github.com/Rawframe-Project/rawframe-engine/commit/1b6875b8dd83e8190f4c793c7ab55a36e6b8f98d))
* **render:** let particles go on by the World's time ([#778](https://github.com/Rawframe-Project/rawframe-engine/issues/778)) ([d4b9e10](https://github.com/Rawframe-Project/rawframe-engine/commit/d4b9e10257c8c6f11cec9f2ae2b01492e4701b55))
* **render:** measure motion from the frame drawn last ([#777](https://github.com/Rawframe-Project/rawframe-engine/issues/777)) ([8a99dc3](https://github.com/Rawframe-Project/rawframe-engine/commit/8a99dc3903cedaf653fb396630554dce290098ed))
* **render:** spawn the particles of frames the device did not take ([#681](https://github.com/Rawframe-Project/rawframe-engine/issues/681)) ([dbf4596](https://github.com/Rawframe-Project/rawframe-engine/commit/dbf4596a50f405afa938b62a9e368caf82dc8785)), closes [#244](https://github.com/Rawframe-Project/rawframe-engine/issues/244)
* **replication:** bound what is under way by what a client answers ([#794](https://github.com/Rawframe-Project/rawframe-engine/issues/794)) ([c5553df](https://github.com/Rawframe-Project/rawframe-engine/commit/c5553dfa7f03c0711c611abc9b2d7ad3c9ba3050))
* **replication:** let a client that fell behind be heard again ([#836](https://github.com/Rawframe-Project/rawframe-engine/issues/836)) ([12ff9bd](https://github.com/Rawframe-Project/rawframe-engine/commit/12ff9bd22c162c4893a4d8c8a33a44a77a4ff0b0))
* **replication:** measure interest to the nearest of a body's shape ([#638](https://github.com/Rawframe-Project/rawframe-engine/issues/638)) ([b521eb9](https://github.com/Rawframe-Project/rawframe-engine/commit/b521eb9039983f05e13b470fb96fec31acb08b4f))
* **replication:** start a second session as the first one started ([#732](https://github.com/Rawframe-Project/rawframe-engine/issues/732)) ([cf3c66f](https://github.com/Rawframe-Project/rawframe-engine/commit/cf3c66f95f8780440bb0496513c4a01814d90d39)), closes [#724](https://github.com/Rawframe-Project/rawframe-engine/issues/724)
* **studio:** count each Play's own pictures before sharing and the tile ([#646](https://github.com/Rawframe-Project/rawframe-engine/issues/646)) ([fcfce0c](https://github.com/Rawframe-Project/rawframe-engine/commit/fcfce0ca410d33cce71ca47fc0b02500724694dd))
* **studio:** draw a dragged entity where the pointer has it ([#649](https://github.com/Rawframe-Project/rawframe-engine/issues/649)) ([1a069c8](https://github.com/Rawframe-Project/rawframe-engine/commit/1a069c806e362c048da9815f8970a572e635bf53))
* **studio:** keep the outline and the gizmo on what a drag moves ([#658](https://github.com/Rawframe-Project/rawframe-engine/issues/658)) ([c2b8336](https://github.com/Rawframe-Project/rawframe-engine/commit/c2b833638ab9d7f792019ec2e3e49067412df137))
* **studio:** pick the gizmo where it is drawn and show Scale's ([#661](https://github.com/Rawframe-Project/rawframe-engine/issues/661)) ([826d401](https://github.com/Rawframe-Project/rawframe-engine/commit/826d401acbcf0358901cce5e0d003f6bdf0596dd))
* **web:** fill the page, name it after the game and play sound in time ([#731](https://github.com/Rawframe-Project/rawframe-engine/issues/731)) ([045d65a](https://github.com/Rawframe-Project/rawframe-engine/commit/045d65a0cf48ed35f25c0060d7b4a97dc887e9e8)), closes [#730](https://github.com/Rawframe-Project/rawframe-engine/issues/730)
* **web:** trap where the stack runs out, not write over the data ([#842](https://github.com/Rawframe-Project/rawframe-engine/issues/842)) ([21dc089](https://github.com/Rawframe-Project/rawframe-engine/commit/21dc0899037d87279a669f0d2e8ed169c62ccc0e))


### Changed

* **cook:** cook sources side by side, and keep built programs apart ([#779](https://github.com/Rawframe-Project/rawframe-engine/issues/779)) ([f693c3e](https://github.com/Rawframe-Project/rawframe-engine/commit/f693c3ed551e9f289e702b48dc3dc889f3747c81))
* **render:** prepare no scene in a turn that draws none ([#799](https://github.com/Rawframe-Project/rawframe-engine/issues/799)) ([6a9ce3d](https://github.com/Rawframe-Project/rawframe-engine/commit/6a9ce3dfcfcc5b9e640141d004dd5bab232e3875))
* **render:** take a sky's light where its picture is read ([#753](https://github.com/Rawframe-Project/rawframe-engine/issues/753)) ([8b3e551](https://github.com/Rawframe-Project/rawframe-engine/commit/8b3e551d96ca84d924cf0d97413ab4dab0d898df))


### Build

* **deps:** move Maul Audio to 0.9.0 ([#636](https://github.com/Rawframe-Project/rawframe-engine/issues/636)) ([df2e4af](https://github.com/Rawframe-Project/rawframe-engine/commit/df2e4af1944cd654545b6a81c27f69d31cb22b04))
* **deps:** move Maul Nav to 1.7.0 ([#624](https://github.com/Rawframe-Project/rawframe-engine/issues/624)) ([099a86f](https://github.com/Rawframe-Project/rawframe-engine/commit/099a86f443c8b3b8e3743f865c3d92cc43b60e2a))
* **deps:** move Maul2D to 1.6.0 ([#627](https://github.com/Rawframe-Project/rawframe-engine/issues/627)) ([b6abb06](https://github.com/Rawframe-Project/rawframe-engine/commit/b6abb06683ac2e34244cc5560d756066052ef2f3))


### Chores

* **deps:** move Maul3D to 1.8.1 ([#762](https://github.com/Rawframe-Project/rawframe-engine/issues/762)) ([646ef7d](https://github.com/Rawframe-Project/rawframe-engine/commit/646ef7d133538255073e4f2f235c65ba892cb1cf))
* **deps:** pin Maul Window 0.17.0 and Maul UI 1.3.11 ([#628](https://github.com/Rawframe-Project/rawframe-engine/issues/628)) ([3c514ec](https://github.com/Rawframe-Project/rawframe-engine/commit/3c514ec2250f805b8283f6158c80b6f1038850bd))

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
