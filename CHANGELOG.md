# Changelog

All notable changes to this project are recorded here, grouped as Added, Changed, Fixed, Removed and Security. The project uses [Semantic Versioning](https://semver.org/). Before 1.0.0, any release may change the API, the file formats and the wire protocol.

## [0.12.0](https://github.com/Rawframe-Project/rawframe-engine/compare/v0.11.0...v0.12.0) (2026-12-26)


### ⚠ BREAKING CHANGES

* **render:** the scene's shaders are another generation, so a game's material programs are cooked anew.
* **render:** the scene's shaders are another generation, so a game's material programs are cooked anew.
* **world:** a game that declares two components of type rawframe.model.Wind is refused everywhere; until now a server let the last one blow and the others did nothing. Declare one and give it to the entity that needs it. A checkpoint from before the second component was taken out is refused, since the game's components are others.
* **deps:** bodies that rest on each other step to other results than before, and the physics inside a checkpoint made with the older libraries is left aside, so its bodies start from their components.
* **audio:** a game that declares two components of type rawframe.sound.Listener, rawframe.sound.Zone or rawframe.sound.Surface is refused; until now the last one counted and the others did nothing. Declare one and give it to every entity that needs it. Where two kinds of presentation state each carry one, put it on a component both kinds have.
* **render:** a stand's `shadow <level> <to m>` line is refused, and a cooked stand is generation 3. Write `shadow <to m> <mesh> <material>` with that level's mesh and material for the same picture, and cook the game with this version's tools.
* **physics:** `RayHit3D` has a field more, so a Kest program that writes one out in full names `material` too.
* **world:** checkpoints of generation 2 written by a build of main before this are refused; no release has written one.
* **render:** a picture whose sides are no multiple of four cooks uncompressed and takes four times the memory; cook a game that has one anew.
* **render:** the scene's shaders shade masked materials anew, so a game's materials are cooked again; a client built from this draws no material programs of an older Build. Cook the game with this version's tools.
* **world:** checkpoints are written in their second generation, which an older engine refuses; the first is still read.
* **render:** the scene's shaders have a new vertex input, so a game's materials are cooked again; a client built from this draws no material programs of an older Build. Cook the game with this version's tools.
* **deps:** a `Character3D` can end up elsewhere than before over a wide floor made of one box, since its capsule cast no longer passes such a floor.
* **render:** a room's picture baked from now on holds the room alone, and its windows show the hour's own outside. Bake a game's rooms again to have it. A room with a `LightVolume` is lit a little otherwise at once, also with a picture baked before, since its places now see the land outside. A bake reads each side back with its depth, so one at 1080p needs a `render.frame_transfer_mib` of at least 24.
* **host:** a run whose last iteration or drain reports itself unhealthy exits with 70, or 75 for an overload that ends it, where it exited with 0.
* **deps:** The engine is built on Kest 0.22.0. Start your game or open it in Studio: that compiles every script and names what is refused. Look at replays and saves.
* **render:** the digest of a 3D physics world with static bodies is another, since their shapes meet one more kind of query. Record kept digests anew.
* **render:** a face is no longer seen from behind unless its material says `"double_sided": true` in its `states`, or its glTF `doubleSided`.
* **deps:** a material whose inline Slang node gathers from a texture with an offset that is no constant is refused by the cook. Give the gather a constant offset, or gather at a moved coordinate.
* **physics:** a static body of shape Mesh with `sensor = true`, which was refused before, is made and answers rays, sweeps and overlaps; and the navmesh of a game with solid trunks has them cut out.
* **render:** `PointLight` and `SpotLight` have two more fields. A game that makes one in Kest gives two more numbers (`0.0, 0.0` for what it had), scenes that hold one are brought over by `rawframe-author migrate <game description> <scene>`, and server and client must be of one build.
* **render:** `Camera` and `Coming` have one more field. A game that makes one in Kest gives one more number (`0.0` for what it had), scenes that hold one are brought over by running `rawframe-author migrate` once, and server and client must be of one build. In C++ `render_scene::eyeOf` is now `placeOf`.
* **authoring:** `network_quic::QuicSettings` has no `sendBuffering`. A send counts in `pendingBytes` until the other side has acknowledged it, as it did by default.
* **render:** `SunDisc.luminance` is now `share`, a factor on the true luminance: a game writes `1.0` for the true disc, or `luminance * 0.8 * pi * (angle / 2)^2 / illuminance` for one as bright as its old one (about 0.0008 for 370,000 cd/m² beside 26,000 lx and 0.0093 rad), reckoned anew where its `illuminance` changes. `rawframe-author migrate` cannot turn the one into the other, so a scene that holds a `SunDisc` has no disc after it until its `share` is set. Server and client must be of one build.
* **physics:** the cooked form of a stand is its second generation, so a game that has one is cooked again; content cooked before is refused.
* **deps:** a 3D simulation in which a box or a cylinder slides over edges level to within 5 mm gives other results from that tick on.
* **render:** `AutoExposure` has three more fields. A game that makes one in Kest gives three more numbers (`0.0, 0.0, 0.0` for what it had), scenes that hold one are brought over by `rawframe-author migrate`, and server and client must be of one build.
* **render:** `rawframe.model.Mirror` has a sixth field, `priority`. Add `u32(0)` where Kest makes one, and run `rawframe-author migrate` for scenes that have one.
* **deps:** a 3D simulation in which a body touches a mesh, a terrain or voxels in several directions at once gives other results from that tick on.
* **deps:** The engine is built on Kest 0.20.0. **Every version before it could answer wrongly without a word.** Read every script once for these, and say so in your notes if one is there. All of them are right now:
    - A parameter, or a field of one, that is assigned from another name (`if b < a { a = b }`) and read elsewhere in the body.
    - A name in a function that is a constant's too: a parameter, a `let`, or a name that a `for`, a `match` or an `if let` binds.
    - A field of a local that is called as a module is, where that module has a constant so called: `math.PI` of a local `math`. And a field called as a case of its own type is.
    - A function handed in under a name that is taken: `hash`, `math.abs`, a struct's or one of the file's.
    - A call beside a number of the same name: `let twice = 0` and `twice(n)`.
    - `x.f(a)` in a generic used with several types, where the file declares a function called as one of the language's own is, such as `hash` or `len`.
    - A negated value, `~x` or a literal written as an optional number; `~` of a written `u8`, `u16` or `u32`; an `f32` made from a whole number of 2^53 and above; and in a `const` the comparison of `u64` of 2^63 and above and of texts with a nought byte.
    - An `f32` written next to half way between two is the nearest one now: `1.0000001788139343` was 0x3F800002 and is 0x3F800001. Any game may hold such a number, and `text.real` reads as the source does.
* **cook:** `rawframe-build` refuses a cook made by Studio, `rawframe-author` or the agents' `game_cook`: cook the folder with `rawframe-cook` before packing it.
* **deps:** a 3D simulation in which a body with something asleep on it is destroyed, or made again because its pose or its `Body3D` was written, gives other results from that tick on, since what slept there wakes and falls.
* **render:** the opacity of smoke is how much of a whole puff there is, and no longer how much of the picture it covers, so smoke drawn at a low opacity becomes denser. It concerns particles of a lit material without an alpha cutoff, and all with `wear`. To hide as much as before at an opacity `a`, write `-ln(1 - a) / 5.3` (0.13 for 0.5), or give an effect's emitter a smaller `thickness`.
* **replication:** a shot cast back to what its player saw goes no further back than that player's round trip, and at most 250 ms of it: players further away than some 220 ms have to aim ahead by the rest. `replication.compensated_lag_ms` sets it, up to 1,000.
* **render:** cook a game again to give its meshes levels; what this engine cooks, an engine without this change refuses where a mesh has levels. A mesh that must not change on its way to the distance takes `"levels": false` in its sidecar.
* **render:** a room with a `rawframe.model.LightVolume` takes no more light from places outside its walls or in them, so it can be darker by a wall or a floor. Cook the game again: its volumes for the distances, its materials for the rest. A volume cooked before is still read and gives the light it had, but the materials of such a Build may be refused, as since #891. Bake a `ReflectionProbe`'s picture again if it was taken in such a room. A `mesh` of a volume whose faces look away from the room gives its light no way in; name it as a `sheet` or turn its faces.
* **deps:** a 3D game's long bodies on the edges of a mesh or a terrain come to rest elsewhere, up to 5 cm from before. Nobody has to cook a game again: nothing of Maul3D's is stored.
* **render:** a material with a program that was cooked before has to be cooked again: until then the engine warns `scene_programs_of_another_scene` and draws its models as if it had no program. A game that cooks as it is built does so by itself.
* **tooling:** `rawframe-bake` takes each probe four times unless `bake.bounces` says otherwise, so rooms baked again come out brighter and a bake needs up to four times the iterations. It exits with 70 where it saw no probe, left one out or did not finish. Particles, trails and beams are no longer drawn into a probe's picture: a room lit by a fire of particles needs a lamp where the fire is.
* **physics:** `Contact3D.touching` no longer counts a trigger. It is nought for a kinematic body that only stands in one, and for the trigger itself; `overlapping` tells of both.
* **deps:** balls, capsules, stacks and jointed bodies go on otherwise than with Maul3D 1.8.7, and `Contact3D.touching` leaves out what does not press on the body. A server and its clients must be of the same engine version, which admission checks.
* **replication:** a server is no longer made with a replicated component whose value no publish or no datagram holds even alone. It ran before and never sent that component. The error names the component, its bytes and the room there is.
* **deps:** boxes and hulls that touch one another can go on otherwise than with Maul3D 1.8.5. A server and its clients must be of the same engine version, which admission checks.
* **material:** program materials are format 7 and carry the digest of the scene shaders they were linked with; games with program materials are cooked again.
* **deps:** a fast body on static ground goes on otherwise than with Maul3D 1.8.4. A server and its clients must be of the same engine version, which admission checks.

### Added

* **composition:** show the loading screen while a game is read ([#1090](https://github.com/Rawframe-Project/rawframe-engine/issues/1090)) ([49bd098](https://github.com/Rawframe-Project/rawframe-engine/commit/49bd098ad691ba7d22f7c8f7931e601dfb1b69ac))
* **cook:** delete what the last two manifests do not name ([#1173](https://github.com/Rawframe-Project/rawframe-engine/issues/1173)) ([43d8f12](https://github.com/Rawframe-Project/rawframe-engine/commit/43d8f12ec98ff5acca7d685e7f1bf89ea530d4e1))
* **cook:** tell a refused document before anything slow is cooked ([#1008](https://github.com/Rawframe-Project/rawframe-engine/issues/1008)) ([f84d87a](https://github.com/Rawframe-Project/rawframe-engine/commit/f84d87afa7c81e26640350bfcfde5f891d2148ad))
* **host:** make a picture beside the next iteration ([#1040](https://github.com/Rawframe-Project/rawframe-engine/issues/1040)) ([f57a7da](https://github.com/Rawframe-Project/rawframe-engine/commit/f57a7da6a81caca981c951843f3f61922fdd063e))
* **host:** say at the stop where the iterations' time went ([#1014](https://github.com/Rawframe-Project/rawframe-engine/issues/1014)) ([c81d97f](https://github.com/Rawframe-Project/rawframe-engine/commit/c81d97f722dbffd06aa25bf05173faa37b0bab1d))
* **input:** let a game know that its loading still covers it ([#1256](https://github.com/Rawframe-Project/rawframe-engine/issues/1256)) ([6bd2fed](https://github.com/Rawframe-Project/rawframe-engine/commit/6bd2fed6702a11fdbe5cd8d478381d55fc652808))
* **kest:** let a rule ask how the air moves at a place ([#1089](https://github.com/Rawframe-Project/rawframe-engine/issues/1089)) ([ba8d0e2](https://github.com/Rawframe-Project/rawframe-engine/commit/ba8d0e2c923079b34b71ab85d482443c4856c53a))
* **kest:** let present systems ask where the World shows ([#1219](https://github.com/Rawframe-Project/rawframe-engine/issues/1219)) ([7849c7e](https://github.com/Rawframe-Project/rawframe-engine/commit/7849c7e616c359562ec3b8fe727a1a4390d6a463))
* **kest:** run a game's frame systems in every frame drawn ([#945](https://github.com/Rawframe-Project/rawframe-engine/issues/945)) ([5eb8210](https://github.com/Rawframe-Project/rawframe-engine/commit/5eb8210438e3c4ef5bec7fbc237babe5fc7a2816))
* **material:** refuse a program linked with another engine's scene ([#891](https://github.com/Rawframe-Project/rawframe-engine/issues/891)) ([9819023](https://github.com/Rawframe-Project/rawframe-engine/commit/98190239042ee09ae97b6c1f0b29dbe053016081)), closes [#833](https://github.com/Rawframe-Project/rawframe-engine/issues/833)
* **physics:** lead walkers round trees, and let a river be asked ([#1132](https://github.com/Rawframe-Project/rawframe-engine/issues/1132)) ([3068edf](https://github.com/Rawframe-Project/rawframe-engine/commit/3068edf8437141fb0ccf31ffbabe778f0f156150))
* **physics:** let a ray say what the ground is of ([#1216](https://github.com/Rawframe-Project/rawframe-engine/issues/1216)) ([b522a32](https://github.com/Rawframe-Project/rawframe-engine/commit/b522a32907d0ac311989b2fc6b09efbecb061242))
* **physics:** let the air push a body ([#1109](https://github.com/Rawframe-Project/rawframe-engine/issues/1109)) ([37cc910](https://github.com/Rawframe-Project/rawframe-engine/commit/37cc910663de022ed16d6277ca218873b4580abd))
* **physics:** let the trees of a stand stop what walks into them ([#1117](https://github.com/Rawframe-Project/rawframe-engine/issues/1117)) ([6140401](https://github.com/Rawframe-Project/rawframe-engine/commit/6140401f830a1b1546f3842f220719657347748f))
* **render:** cast a plant's shadow by shapes of its own ([#1212](https://github.com/Rawframe-Project/rawframe-engine/issues/1212)) ([2da5bf5](https://github.com/Rawframe-Project/rawframe-engine/commit/2da5bf57d906406891af8eb205bdf9a49291bef5))
* **render:** choose the graphics card by its name ([#924](https://github.com/Rawframe-Project/rawframe-engine/issues/924)) ([fb04c5d](https://github.com/Rawframe-Project/rawframe-engine/commit/fb04c5dd84fb94ccb944758306f83844f9af28c2))
* **render:** compile pipelines beside the frames ([#967](https://github.com/Rawframe-Project/rawframe-engine/issues/967)) ([9fd65b8](https://github.com/Rawframe-Project/rawframe-engine/commit/9fd65b856d1c9adfa4b5253b65e157f417632389))
* **render:** draw a face from its front alone unless told ([#1135](https://github.com/Rawframe-Project/rawframe-engine/issues/1135)) ([9c9e61d](https://github.com/Rawframe-Project/rawframe-engine/commit/9c9e61d5f8948251c14a077281d8c3c9bb7736ce))
* **render:** draw a mesh no finer than its picture shows ([#980](https://github.com/Rawframe-Project/rawframe-engine/issues/980)) ([c793a4c](https://github.com/Rawframe-Project/rawframe-engine/commit/c793a4c58c8661492e298daadef665ce004255ad))
* **render:** draw and light smoke by how thick it is ([#1029](https://github.com/Rawframe-Project/rawframe-engine/issues/1029)) ([f823d3c](https://github.com/Rawframe-Project/rawframe-engine/commit/f823d3c30f30d1bbe340a3c17b7f699e4738dc6c))
* **render:** draw clouds and stars over the sky ([#961](https://github.com/Rawframe-Project/rawframe-engine/issues/961)) ([4f26a32](https://github.com/Rawframe-Project/rawframe-engine/commit/4f26a32066993257d3ae8a2edd5aebe141557384))
* **render:** draw water one sees into, by the way through it ([#925](https://github.com/Rawframe-Project/rawframe-engine/issues/925)) ([bbe20f8](https://github.com/Rawframe-Project/rawframe-engine/commit/bbe20f849d887c388c80b36aa0c025d7db327fc4))
* **render:** expose each place of a picture by its own light ([#990](https://github.com/Rawframe-Project/rawframe-engine/issues/990)) ([31a4384](https://github.com/Rawframe-Project/rawframe-engine/commit/31a4384c0b2b81739c75bc40316e900224bdf023))
* **render:** far hills shade the land past the cascades ([#822](https://github.com/Rawframe-Project/rawframe-engine/issues/822)) ([fc9683f](https://github.com/Rawframe-Project/rawframe-engine/commit/fc9683f5eb271882a160ceb622c207576b584c20))
* **render:** give lamps a size, and soft shadows by it ([#1119](https://github.com/Rawframe-Project/rawframe-engine/issues/1119)) ([905b707](https://github.com/Rawframe-Project/rawframe-engine/commit/905b707444c8d8b720fb9113cbbd8fef905fd3dd))
* **render:** hold a device's meshes and textures once for all views ([#919](https://github.com/Rawframe-Project/rawframe-engine/issues/919)) ([e2dfd17](https://github.com/Rawframe-Project/rawframe-engine/commit/e2dfd17f25cf6f03bd480ec7bb8e2a7d17de636d))
* **render:** keep a camera out of walls ([#1161](https://github.com/Rawframe-Project/rawframe-engine/issues/1161)) ([04535b1](https://github.com/Rawframe-Project/rawframe-engine/commit/04535b1d1622fe0dd2147ee72e338c216342bc3e))
* **render:** leave what casts nothing out of the contact shadows ([#975](https://github.com/Rawframe-Project/rawframe-engine/issues/975)) ([a57f862](https://github.com/Rawframe-Project/rawframe-engine/commit/a57f862703d0a8e39064b4446d28d141d3179202))
* **render:** let a camera lean and ride in the turn of what it is on ([#1121](https://github.com/Rawframe-Project/rawframe-engine/issues/1121)) ([3375127](https://github.com/Rawframe-Project/rawframe-engine/commit/33751271507c70eb2a3e6cec28e2eddbfa73d8a7))
* **render:** let a leaf's particles let light through ([#1011](https://github.com/Rawframe-Project/rawframe-engine/issues/1011)) ([10090bc](https://github.com/Rawframe-Project/rawframe-engine/commit/10090bc77dc78fd0bc386026d92a489c4681e484))
* **render:** let a metered evening stay darker than the noon ([#1100](https://github.com/Rawframe-Project/rawframe-engine/issues/1100)) ([01746dc](https://github.com/Rawframe-Project/rawframe-engine/commit/01746dc9f0debc849698d605b2f1587c48b92b60))
* **render:** let a pane mirror the room behind it ([#1074](https://github.com/Rawframe-Project/rawframe-engine/issues/1074)) ([72ba49c](https://github.com/Rawframe-Project/rawframe-engine/commit/72ba49c00141d036e34fade4fe4f4f5116fd110d))
* **render:** let a smoke's color go by how thick it is ([#921](https://github.com/Rawframe-Project/rawframe-engine/issues/921)) ([316013b](https://github.com/Rawframe-Project/rawframe-engine/commit/316013b5a00d90cb507634690860060d1883c1cc))
* **render:** let a smoke's color go by how thick it is ([#921](https://github.com/Rawframe-Project/rawframe-engine/issues/921)) ([8e3236e](https://github.com/Rawframe-Project/rawframe-engine/commit/8e3236e06522d9e622d3288caac72777967cd59a))
* **render:** let a thick smoke wash out its puffs' creases ([#938](https://github.com/Rawframe-Project/rawframe-engine/issues/938)) ([b29caae](https://github.com/Rawframe-Project/rawframe-engine/commit/b29caae9d09900804ac6cf8a302ca7c6532ad2bb))
* **render:** let an effect's rates beat over a loop and over its way ([#958](https://github.com/Rawframe-Project/rawframe-engine/issues/958)) ([4c69b39](https://github.com/Rawframe-Project/rawframe-engine/commit/4c69b39981a3b62d1523583676aabfea48e73ff0))
* **render:** let every lamp the atlas holds cast shadows ([#1041](https://github.com/Rawframe-Project/rawframe-engine/issues/1041)) ([70f7b5f](https://github.com/Rawframe-Project/rawframe-engine/commit/70f7b5f909b35cd18b23abbf174bbbc8c96b6963))
* **render:** let the air move at a place ([#1013](https://github.com/Rawframe-Project/rawframe-engine/issues/1013)) ([159684b](https://github.com/Rawframe-Project/rawframe-engine/commit/159684b4e240a78f272f28e52ff8737d303ab448))
* **render:** let the air wear smoke away ([#890](https://github.com/Rawframe-Project/rawframe-engine/issues/890)) ([069fc60](https://github.com/Rawframe-Project/rawframe-engine/commit/069fc605ca12b3157f3af00b951a26b0a94b252f))
* **render:** light a room by what each place in it sees of the sky ([#855](https://github.com/Rawframe-Project/rawframe-engine/issues/855)) ([0cc98f3](https://github.com/Rawframe-Project/rawframe-engine/commit/0cc98f32f81ba2fe5f8c0f4a8eacb36502ca5079))
* **render:** light smoke by the lamps that reach it ([#1205](https://github.com/Rawframe-Project/rawframe-engine/issues/1205)) ([4ae4402](https://github.com/Rawframe-Project/rawframe-engine/commit/4ae4402508105d21c850367dd1e32dc3b4e51ade))
* **render:** light steam by how thick it is where it is seen ([#916](https://github.com/Rawframe-Project/rawframe-engine/issues/916)) ([95f3e49](https://github.com/Rawframe-Project/rawframe-engine/commit/95f3e4988f723f9ea6b2f1b83a122d685f45cb19))
* **render:** load ahead for a view a game says is coming ([#932](https://github.com/Rawframe-Project/rawframe-engine/issues/932)) ([dd385dd](https://github.com/Rawframe-Project/rawframe-engine/commit/dd385dd5f08345e4d188c6b9ca7aed041f9908c0))
* **render:** load what a World's models draw before it is in view ([#859](https://github.com/Rawframe-Project/rawframe-engine/issues/859)) ([dbf934e](https://github.com/Rawframe-Project/rawframe-engine/commit/dbf934e08821f8945663d5c261bb7287e2e4a631))
* **render:** make the sun's disc as bright as its light ([#1120](https://github.com/Rawframe-Project/rawframe-engine/issues/1120)) ([ff1e4fa](https://github.com/Rawframe-Project/rawframe-engine/commit/ff1e4fac45bb593788749781b1b8cfe359977aa8))
* **render:** mirror the scene on a flat surface ([#844](https://github.com/Rawframe-Project/rawframe-engine/issues/844)) ([9efa77e](https://github.com/Rawframe-Project/rawframe-engine/commit/9efa77ecabf8d3c7076bf3353eb63ae4e2bdf1d6))
* **render:** name a pipeline that a compiler does not end ([#1118](https://github.com/Rawframe-Project/rawframe-engine/issues/1118)) ([dcb0e4e](https://github.com/Rawframe-Project/rawframe-engine/commit/dcb0e4eec20ca2c68301d5daa0ab6b1bec0bc9b2))
* **render:** say how a model casts shadows ([#957](https://github.com/Rawframe-Project/rawframe-engine/issues/957)) ([ea7f732](https://github.com/Rawframe-Project/rawframe-engine/commit/ea7f732c0a51d72a41e3a50b543481315ac01af6))
* **render:** shade smoke by a map toward the sun, drawn in one order ([#1105](https://github.com/Rawframe-Project/rawframe-engine/issues/1105)) ([6efdb06](https://github.com/Rawframe-Project/rawframe-engine/commit/6efdb0699ababb65cc859e050b88c87a99f87c89))
* **render:** show how far a game's loading is ([#1077](https://github.com/Rawframe-Project/rawframe-engine/issues/1077)) ([1de4f0c](https://github.com/Rawframe-Project/rawframe-engine/commit/1de4f0c54f19c4b7e0f73c856965197f7941baba))
* **render:** show the hour's own outside through a room's windows ([#1171](https://github.com/Rawframe-Project/rawframe-engine/issues/1171)) ([3b9e207](https://github.com/Rawframe-Project/rawframe-engine/commit/3b9e207fe7c285a8721bc24a3d9754794a157804))
* **render:** try the next graphics card where one makes no device ([#934](https://github.com/Rawframe-Project/rawframe-engine/issues/934)) ([81a3b50](https://github.com/Rawframe-Project/rawframe-engine/commit/81a3b50e4a0e801bfb480cd94078e39fafc2e870))
* **render:** turn an effect's brightness by a parameter ([#936](https://github.com/Rawframe-Project/rawframe-engine/issues/936)) ([9d485c8](https://github.com/Rawframe-Project/rawframe-engine/commit/9d485c87db65a8bdecd486b9130291ab8d2adeae))
* **replication:** show what jumped there and not on its way ([#987](https://github.com/Rawframe-Project/rawframe-engine/issues/987)) ([68a0c7b](https://github.com/Rawframe-Project/rawframe-engine/commit/68a0c7b1f2bb71bf12edd549bed4124ea19f87aa))
* **tooling:** bake the light rooms throw back, bounce by bounce ([#940](https://github.com/Rawframe-Project/rawframe-engine/issues/940)) ([5395478](https://github.com/Rawframe-Project/rawframe-engine/commit/5395478a8cc2a0ea2e60940ff1efd886de538339))
* **tooling:** build a branch's Windows programs on GitHub ([#964](https://github.com/Rawframe-Project/rawframe-engine/issues/964)) ([bc9e7aa](https://github.com/Rawframe-Project/rawframe-engine/commit/bc9e7aaa6d5e80767e746f955a289e7179a7c812))
* **tooling:** hold the scene at one moment while its rooms are baked ([#977](https://github.com/Rawframe-Project/rawframe-engine/issues/977)) ([68494d4](https://github.com/Rawframe-Project/rawframe-engine/commit/68494d432c30784b8cc19026d6a78882d29bbefb))
* **tooling:** name the file behind an everything of affected.py --meets ([#1165](https://github.com/Rawframe-Project/rawframe-engine/issues/1165)) ([5cb8a95](https://github.com/Rawframe-Project/rawframe-engine/commit/5cb8a95152c271337d1a3a7527732b52a7b6bb6f))
* **tooling:** place vendored libraries and templates in --meets ([#1167](https://github.com/Rawframe-Project/rawframe-engine/issues/1167)) ([349c052](https://github.com/Rawframe-Project/rawframe-engine/commit/349c05221b9d7411e1252e62ada487e6be91ed36))
* **tooling:** say where a request and main can break each other ([#1130](https://github.com/Rawframe-Project/rawframe-engine/issues/1130)) ([73a9f2d](https://github.com/Rawframe-Project/rawframe-engine/commit/73a9f2dd035fab578b116518dcaf65ec97cc5898))
* **ui:** let a game draw its own loading picture ([#1217](https://github.com/Rawframe-Project/rawframe-engine/issues/1217)) ([5eb01be](https://github.com/Rawframe-Project/rawframe-engine/commit/5eb01be0665fb587b0443efb4c5beaa0da32a6ef))
* **ui:** size a game's UI by the view it is designed for ([#1166](https://github.com/Rawframe-Project/rawframe-engine/issues/1166)) ([2d87f4e](https://github.com/Rawframe-Project/rawframe-engine/commit/2d87f4e4f61b3b445006f258f30617b3e0c0ba60))
* **world:** let a game tell a jump from a move ([#978](https://github.com/Rawframe-Project/rawframe-engine/issues/978)) ([3cff792](https://github.com/Rawframe-Project/rawframe-engine/commit/3cff792312b152832aa20dd519ce0d96a9233e20))
* **world:** let a restored World number and walk entities as before ([#1213](https://github.com/Rawframe-Project/rawframe-engine/issues/1213)) ([e368514](https://github.com/Rawframe-Project/rawframe-engine/commit/e36851445c265256059fb94b61881c0a4c9e74c7))
* **world:** let a restored World step as the one it was taken of ([#1188](https://github.com/Rawframe-Project/rawframe-engine/issues/1188)) ([d8c1197](https://github.com/Rawframe-Project/rawframe-engine/commit/d8c119794ad88e9ace705b5a18797f8248aeb213))


### Fixed

* **animation:** move a figure's limbs evenly between ticks ([#970](https://github.com/Rawframe-Project/rawframe-engine/issues/970)) ([6844c70](https://github.com/Rawframe-Project/rawframe-engine/commit/6844c7016b7458ea659a9654db54e5f4d7a03d07))
* **audio:** hear every component of values a game declares ([#1222](https://github.com/Rawframe-Project/rawframe-engine/issues/1222)) ([61112df](https://github.com/Rawframe-Project/rawframe-engine/commit/61112df4f3c71c34e2d8c2f598cb4d0a17e072ff))
* **audio:** remember a cue a prediction took back by the World's time ([#965](https://github.com/Rawframe-Project/rawframe-engine/issues/965)) ([f463c98](https://github.com/Rawframe-Project/rawframe-engine/commit/f463c989b8e97c07d614f2ae91d5632e143ccda0))
* **authoring:** keep a collaborator whose record or answer is large ([#1107](https://github.com/Rawframe-Project/rawframe-engine/issues/1107)) ([82e55da](https://github.com/Rawframe-Project/rawframe-engine/commit/82e55da46280e12d8203a21a14ee1b42af56f698))
* **check:** allow the attribution lines of v0.11.0's squash ([#851](https://github.com/Rawframe-Project/rawframe-engine/issues/851)) ([a49489b](https://github.com/Rawframe-Project/rawframe-engine/commit/a49489b739ea9b99a4388d49b6d4d49b18eefe35))
* **check:** require the shader tools on Linux, skip them elsewhere ([#982](https://github.com/Rawframe-Project/rawframe-engine/issues/982)) ([e4269b1](https://github.com/Rawframe-Project/rawframe-engine/commit/e4269b1ce7e3e5773d6674e30eec03275da7534f))
* **content:** write the faintest grey so that it reads back ([#1257](https://github.com/Rawframe-Project/rawframe-engine/issues/1257)) ([23ffdfa](https://github.com/Rawframe-Project/rawframe-engine/commit/23ffdfa0b541a6473dbc8ed529df9c297708e22b))
* **cook:** build a material's program across two drives ([#1247](https://github.com/Rawframe-Project/rawframe-engine/issues/1247)) ([a9b2d43](https://github.com/Rawframe-Project/rawframe-engine/commit/a9b2d435cdf936720c96f50d296c493474a299e1))
* **deps:** move Kest to 0.20.0 ([#1031](https://github.com/Rawframe-Project/rawframe-engine/issues/1031)) ([67b8cb6](https://github.com/Rawframe-Project/rawframe-engine/commit/67b8cb68ca04fdcc7046f3c50a505cc4b7341d5e))
* **deps:** move Kest to 0.22.0 ([#1123](https://github.com/Rawframe-Project/rawframe-engine/issues/1123)) ([8b0d283](https://github.com/Rawframe-Project/rawframe-engine/commit/8b0d283f8a313be2c7bf2cf1690549888be8c627))
* **deps:** move Maul RHI to 0.45.1 ([#1115](https://github.com/Rawframe-Project/rawframe-engine/issues/1115)) ([0970ab9](https://github.com/Rawframe-Project/rawframe-engine/commit/0970ab920955ca1b2a1b67d25935bfe5b7d3df68))
* **deps:** move Maul RHI to 0.47.0 ([#1163](https://github.com/Rawframe-Project/rawframe-engine/issues/1163)) ([f9c5e6e](https://github.com/Rawframe-Project/rawframe-engine/commit/f9c5e6e419752ecb43933f348dae3ce06a23f284))
* **deps:** move Maul3D to 1.10.0 ([#1047](https://github.com/Rawframe-Project/rawframe-engine/issues/1047)) ([4b30070](https://github.com/Rawframe-Project/rawframe-engine/commit/4b30070121d10b801214b2d88fa799e2f431030c))
* **deps:** move Maul3D to 1.11.0 ([#1082](https://github.com/Rawframe-Project/rawframe-engine/issues/1082)) ([4b6c2f7](https://github.com/Rawframe-Project/rawframe-engine/commit/4b6c2f7027130adf52df9a32ae5a10ed370abad3))
* **deps:** move Maul3D to 1.12.1 ([#1112](https://github.com/Rawframe-Project/rawframe-engine/issues/1112)) ([b4b47cc](https://github.com/Rawframe-Project/rawframe-engine/commit/b4b47cc5932b0b0f20f1b52985a68c2786f11185))
* **deps:** move Maul3D to 1.13.0 and Maul2D to 1.10.0 ([#1185](https://github.com/Rawframe-Project/rawframe-engine/issues/1185)) ([4162bf1](https://github.com/Rawframe-Project/rawframe-engine/commit/4162bf1871f8d9e409adeda9aa630ba373b90604))
* **deps:** move Maul3D to 1.14.0 and Maul2D to 1.11.0 ([#1231](https://github.com/Rawframe-Project/rawframe-engine/issues/1231)) ([513ea8e](https://github.com/Rawframe-Project/rawframe-engine/commit/513ea8e77eece3f56a9f169f25b578c88bf1f51e))
* **deps:** move Maul3D to 1.8.5 ([#869](https://github.com/Rawframe-Project/rawframe-engine/issues/869)) ([3bc46ba](https://github.com/Rawframe-Project/rawframe-engine/commit/3bc46baaa83f70b86e33f25975478c1aa1e6aee4))
* **deps:** move Maul3D to 1.8.7 ([#898](https://github.com/Rawframe-Project/rawframe-engine/issues/898)) ([a3d310b](https://github.com/Rawframe-Project/rawframe-engine/commit/a3d310baae07f15a9b0b99196bbb0f906bea5e73))
* **deps:** move Maul3D to 1.8.9 ([#935](https://github.com/Rawframe-Project/rawframe-engine/issues/935)) ([50c0b5b](https://github.com/Rawframe-Project/rawframe-engine/commit/50c0b5bfc4394ce49b3b0c0ce27ba5d0f30ed3f5))
* **deps:** move Maul3D to 1.9.0 ([#947](https://github.com/Rawframe-Project/rawframe-engine/issues/947)) ([5d6a070](https://github.com/Rawframe-Project/rawframe-engine/commit/5d6a070765aaf269268a1f5a08e2c0c8c87bf417))
* **deps:** open a black window, with Maul Window 0.17.4 ([#1250](https://github.com/Rawframe-Project/rawframe-engine/issues/1250)) ([4657a87](https://github.com/Rawframe-Project/rawframe-engine/commit/4657a874db532964e7e623eb2e4b91fd0e83d8b7))
* **host:** end a run that failed last with its failure ([#1172](https://github.com/Rawframe-Project/rawframe-engine/issues/1172)) ([778426e](https://github.com/Rawframe-Project/rawframe-engine/commit/778426e30fdbe67c4725a3a8c845f2eff038f228))
* **host:** let a stop signal end no call under way ([#1002](https://github.com/Rawframe-Project/rawframe-engine/issues/1002)) ([ff10d85](https://github.com/Rawframe-Project/rawframe-engine/commit/ff10d85fad327ec5044bbdf8a45d694efa384e44))
* **host:** say a system that keeps failing once a minute, not every tick ([#861](https://github.com/Rawframe-Project/rawframe-engine/issues/861)) ([5aef7c2](https://github.com/Rawframe-Project/rawframe-engine/commit/5aef7c29c29763958e51b898082d72d23de77230))
* **input:** read a trigger held through a loss of focus again ([#1106](https://github.com/Rawframe-Project/rawframe-engine/issues/1106)) ([9197c68](https://github.com/Rawframe-Project/rawframe-engine/commit/9197c687a1f578287dd063354f109df0fe22eb99))
* **kest:** bound what is kept of a script's report ([#1197](https://github.com/Rawframe-Project/rawframe-engine/issues/1197)) ([1fbaa62](https://github.com/Rawframe-Project/rawframe-engine/commit/1fbaa62c1049ef6940e304960d55f9f29a6e746d))
* **kest:** give the wind's case the files its physics is made of ([#1125](https://github.com/Rawframe-Project/rawframe-engine/issues/1125)) ([6f1c798](https://github.com/Rawframe-Project/rawframe-engine/commit/6f1c798a8e1569ba09612b693698b0fdf6f61f49))
* **kest:** keep a scratch block's memory from being read after it ([#1220](https://github.com/Rawframe-Project/rawframe-engine/issues/1220)) ([9435ef7](https://github.com/Rawframe-Project/rawframe-engine/commit/9435ef76c25698ace8d065ae3abe8ceaa77e3647))
* **kest:** keep a script refused twice from ending the process ([#1191](https://github.com/Rawframe-Project/rawframe-engine/issues/1191)) ([bdb764b](https://github.com/Rawframe-Project/rawframe-engine/commit/bdb764b9dcebcb793ed79dd99c8ffa819e467a53)), closes [#1178](https://github.com/Rawframe-Project/rawframe-engine/issues/1178)
* **kest:** keep an array given back twice from outliving its block ([#1245](https://github.com/Rawframe-Project/rawframe-engine/issues/1245)) ([640b085](https://github.com/Rawframe-Project/rawframe-engine/commit/640b085559e2d093309e9d7ac7dbc5386a6fd949))
* **kest:** refuse a cooked game with an empty optional part ([#1072](https://github.com/Rawframe-Project/rawframe-engine/issues/1072)) ([100e187](https://github.com/Rawframe-Project/rawframe-engine/commit/100e187abc96fa34fe8c86776609123261178562))
* **physics:** cast a shot back to where a body was shown ([#997](https://github.com/Rawframe-Project/rawframe-engine/issues/997)) ([36b4ce3](https://github.com/Rawframe-Project/rawframe-engine/commit/36b4ce358dc66af364ecad29930d2a7142c468d0))
* **physics:** leave a trigger out of what a body touches ([#942](https://github.com/Rawframe-Project/rawframe-engine/issues/942)) ([a3940d6](https://github.com/Rawframe-Project/rawframe-engine/commit/a3940d6e70860132a3a165dbbb64749def16e91d))
* **render:** answer no point that is none, and forget a gone World ([#1240](https://github.com/Rawframe-Project/rawframe-engine/issues/1240)) ([acbc3fd](https://github.com/Rawframe-Project/rawframe-engine/commit/acbc3fd13372fea7bde3db07a113d36f41874c93))
* **render:** bake a room at 1080p without a setting ([#1187](https://github.com/Rawframe-Project/rawframe-engine/issues/1187)) ([7d29907](https://github.com/Rawframe-Project/rawframe-engine/commit/7d299073ca621201d15bf17557d840829ada10c8))
* **render:** bake a room from whole frames, without places in its walls ([#896](https://github.com/Rawframe-Project/rawframe-engine/issues/896)) ([bc289cf](https://github.com/Rawframe-Project/rawframe-engine/commit/bc289cfe2feacacc4c844486d519beb38e7980b9))
* **render:** bend the look into water no faster than it can come back ([#979](https://github.com/Rawframe-Project/rawframe-engine/issues/979)) ([820b88b](https://github.com/Rawframe-Project/rawframe-engine/commit/820b88b6d8576e9b9e0eca219b8ec20d846f2d2e))
* **render:** blend nothing in where a point was behind the eye ([#853](https://github.com/Rawframe-Project/rawframe-engine/issues/853)) ([1cc8209](https://github.com/Rawframe-Project/rawframe-engine/commit/1cc820973e5e5b2ebdf299ef2b05039e60a5e044))
* **render:** draw a decal anew that a failed frame did not ([#1248](https://github.com/Rawframe-Project/rawframe-engine/issues/1248)) ([282a551](https://github.com/Rawframe-Project/rawframe-engine/commit/282a551d75b31718ef3ff6ded3ad27b75539c519))
* **render:** draw a mirror only for a pixel that shows it ([#1254](https://github.com/Rawframe-Project/rawframe-engine/issues/1254)) ([06164f7](https://github.com/Rawframe-Project/rawframe-engine/commit/06164f77d459f6c1e60274fecb2a3c9cf97e7d0f))
* **render:** draw every picture, or say which and draw white ([#1208](https://github.com/Rawframe-Project/rawframe-engine/issues/1208)) ([5462367](https://github.com/Rawframe-Project/rawframe-engine/commit/5462367eaf48802770b61f6ddef608c94f116442))
* **render:** draw the scene in a browser again ([#1159](https://github.com/Rawframe-Project/rawframe-engine/issues/1159)) ([579cd59](https://github.com/Rawframe-Project/rawframe-engine/commit/579cd5986972d2d0fd424f1982fe7f79ebe4b8be))
* **render:** expose a cut's first picture by its own light ([#878](https://github.com/Rawframe-Project/rawframe-engine/issues/878)) ([cdd2127](https://github.com/Rawframe-Project/rawframe-engine/commit/cdd21272f2cf30703478b25f59b5ed713eed749b))
* **render:** fill a loading before its fade, and keep asked-for mirrors ([#1239](https://github.com/Rawframe-Project/rawframe-engine/issues/1239)) ([20ffc32](https://github.com/Rawframe-Project/rawframe-engine/commit/20ffc324340b7e1f25a7b784c6191d14af65ad40))
* **render:** gather the sky once for a room's mean light ([#907](https://github.com/Rawframe-Project/rawframe-engine/issues/907)) ([dfda577](https://github.com/Rawframe-Project/rawframe-engine/commit/dfda577861ed8327a3889ce88dc3875ca8039b2d))
* **render:** hand a view's questions on to its frame ([#1237](https://github.com/Rawframe-Project/rawframe-engine/issues/1237)) ([91747a4](https://github.com/Rawframe-Project/rawframe-engine/commit/91747a4221141a041f99766919420f7b15063434))
* **render:** keep a glow's width and light whatever the lines ([#1099](https://github.com/Rawframe-Project/rawframe-engine/issues/1099)) ([3c8be43](https://github.com/Rawframe-Project/rawframe-engine/commit/3c8be43c32edcd15f4c528c6c8bd4f0198c14b1e))
* **render:** keep a lamp's shadows hard in a headset ([#1137](https://github.com/Rawframe-Project/rawframe-engine/issues/1137)) ([c23c741](https://github.com/Rawframe-Project/rawframe-engine/commit/c23c741b54df269ff3ccad64f4a09119faf5f2e7))
* **render:** keep a room's light volume in the picture taken of it ([#893](https://github.com/Rawframe-Project/rawframe-engine/issues/893)) ([9be12b6](https://github.com/Rawframe-Project/rawframe-engine/commit/9be12b67e9ef669599c4ab36be5b4ac9ef58cc72))
* **render:** keep a warm light's hue on the side away from it ([#1054](https://github.com/Rawframe-Project/rawframe-engine/issues/1054)) ([ebda499](https://github.com/Rawframe-Project/rawframe-engine/commit/ebda4991e306e7684e492739df635d0492228658))
* **render:** keep the loading's screen while a pipeline is compiled ([#1111](https://github.com/Rawframe-Project/rawframe-engine/issues/1111)) ([e4a76f7](https://github.com/Rawframe-Project/rawframe-engine/commit/e4a76f79ecc9b4f3b574cfff1ad3f3ebe9362c72))
* **render:** leave a frame out that the device has no room for ([#1007](https://github.com/Rawframe-Project/rawframe-engine/issues/1007)) ([4d6caef](https://github.com/Rawframe-Project/rawframe-engine/commit/4d6caef789cb6e91a9973e7c5e053f96f9b9baa6))
* **render:** let a terrain shade as its Casting says ([#1088](https://github.com/Rawframe-Project/rawframe-engine/issues/1088)) ([aac0c62](https://github.com/Rawframe-Project/rawframe-engine/commit/aac0c62004a71a19302038e6c40e83149e389d46))
* **render:** let an effect's puffs shade by their whole size ([#847](https://github.com/Rawframe-Project/rawframe-engine/issues/847)) ([8bdd9a7](https://github.com/Rawframe-Project/rawframe-engine/commit/8bdd9a71c975af19593167ae3507a995d859a795))
* **render:** let grass bend in a source's air on Metal ([#1101](https://github.com/Rawframe-Project/rawframe-engine/issues/1101)) ([01a3f7c](https://github.com/Rawframe-Project/rawframe-engine/commit/01a3f7c6aba95e1e2aab82abc9c3a80e7ab6074b))
* **render:** let light go about in a lit body as it does in steam ([#999](https://github.com/Rawframe-Project/rawframe-engine/issues/999)) ([952aba2](https://github.com/Rawframe-Project/rawframe-engine/commit/952aba2454c429e645e414e6620ba710997ebc3a))
* **render:** let no number of waiting pipelines hold up a frame ([#989](https://github.com/Rawframe-Project/rawframe-engine/issues/989)) ([86e9944](https://github.com/Rawframe-Project/rawframe-engine/commit/86e9944d681ac9bc5486a7418f1e224ad9fa09eb))
* **render:** let steam keep the hue of the light around it ([#906](https://github.com/Rawframe-Project/rawframe-engine/issues/906)) ([34b44d1](https://github.com/Rawframe-Project/rawframe-engine/commit/34b44d18e7c4b05364c3f57e966da7a30d130116)), closes [#886](https://github.com/Rawframe-Project/rawframe-engine/issues/886)
* **render:** let the sun fall on leaves and stones as on a matte model ([#1006](https://github.com/Rawframe-Project/rawframe-engine/issues/1006)) ([7cb55a6](https://github.com/Rawframe-Project/rawframe-engine/commit/7cb55a6f9d62899ee773ab8a2141aa21a60e2f16))
* **render:** let what lies under a coat reflect as in the coat ([#1030](https://github.com/Rawframe-Project/rawframe-engine/issues/1030)) ([c185224](https://github.com/Rawframe-Project/rawframe-engine/commit/c18522436fa928b6be4bed828e68097e7e538a2f))
* **render:** light a coach in a tunnel by the places round it ([#956](https://github.com/Rawframe-Project/rawframe-engine/issues/956)) ([123af69](https://github.com/Rawframe-Project/rawframe-engine/commit/123af69c1e7bc722b9975d974013bf2b57a88039))
* **render:** light a particle's body by the place, not by the puff ([#983](https://github.com/Rawframe-Project/rawframe-engine/issues/983)) ([eacaf06](https://github.com/Rawframe-Project/rawframe-engine/commit/eacaf06a49d2ea8e81fb1607beaa0ab264661fbc))
* **render:** light a room by its own places alone, in mirrors too ([#939](https://github.com/Rawframe-Project/rawframe-engine/issues/939)) ([ff3cfc0](https://github.com/Rawframe-Project/rawframe-engine/commit/ff3cfc02a67e40e5e8261a2e203908735930a7a1))
* **render:** light an open place as the sky lights a surface ([#901](https://github.com/Rawframe-Project/rawframe-engine/issues/901)) ([9b135c6](https://github.com/Rawframe-Project/rawframe-engine/commit/9b135c6ff2c4aea19a0638ba465670a9091135e9))
* **render:** load for a coming view again once memory is there ([#954](https://github.com/Rawframe-Project/rawframe-engine/issues/954)) ([d5d65b1](https://github.com/Rawframe-Project/rawframe-engine/commit/d5d65b1b10ad948860c6b7888fb2c328019a307d))
* **render:** read one surface's past by its own motion ([#897](https://github.com/Rawframe-Project/rawframe-engine/issues/897)) ([0eccf47](https://github.com/Rawframe-Project/rawframe-engine/commit/0eccf47e41e281021060f1acd4b457c1f47d609c))
* **render:** say it when the device refuses a material's program ([#865](https://github.com/Rawframe-Project/rawframe-engine/issues/865)) ([7a37197](https://github.com/Rawframe-Project/rawframe-engine/commit/7a37197cc483a9ce1c9707b466d2ff396e6d2e39))
* **render:** shade a masked model like an opaque one ([#1195](https://github.com/Rawframe-Project/rawframe-engine/issues/1195)) ([aaf7f63](https://github.com/Rawframe-Project/rawframe-engine/commit/aaf7f63c157408bb11cd33aa0fa243caa578c825))
* **render:** tell a bake when a captured light will not come ([#918](https://github.com/Rawframe-Project/rawframe-engine/issues/918)) ([0a9d364](https://github.com/Rawframe-Project/rawframe-engine/commit/0a9d3640bbb8226cf24e1449a45798518ee1ec0a))
* **render:** wear a puff down to a smaller ball, not to a softer one ([#1091](https://github.com/Rawframe-Project/rawframe-engine/issues/1091)) ([dc9b118](https://github.com/Rawframe-Project/rawframe-engine/commit/dc9b118ffd5ca717cf969cf7199f43ee771c7c91))
* **render:** write the smoke's noise again if its frame failed ([#1253](https://github.com/Rawframe-Project/rawframe-engine/issues/1253)) ([de9800d](https://github.com/Rawframe-Project/rawframe-engine/commit/de9800da162deec4d4fae2685ceb5f4fd644673a))
* **replication:** claim a moment no further back than the link is long ([#1010](https://github.com/Rawframe-Project/rawframe-engine/issues/1010)) ([e642426](https://github.com/Rawframe-Project/rawframe-engine/commit/e64242629e5a16090184a2f20f53b2ae4a9f6418))
* **replication:** hear a client again that is too far ahead ([#873](https://github.com/Rawframe-Project/rawframe-engine/issues/873)) ([22f5b7e](https://github.com/Rawframe-Project/rawframe-engine/commit/22f5b7e8c7563568bc63f575e0d2f3aca26b9b7b))
* **replication:** hear a player as soon as its input is given back ([#860](https://github.com/Rawframe-Project/rawframe-engine/issues/860)) ([b5c01a7](https://github.com/Rawframe-Project/rawframe-engine/commit/b5c01a70dabfce29578b056be9457cfe0ece2b81))
* **replication:** let a server retire the last entity ID ([#1068](https://github.com/Rawframe-Project/rawframe-engine/issues/1068)) ([3945ad4](https://github.com/Rawframe-Project/rawframe-engine/commit/3945ad4cc348df25c12bbeb02a9e32c925cca784))
* **replication:** let the server's own player past the net's budget ([#1192](https://github.com/Rawframe-Project/rawframe-engine/issues/1192)) ([741d557](https://github.com/Rawframe-Project/rawframe-engine/commit/741d5574de18caf9ae750ec0b6cf2960f1324d59))
* **replication:** show and send an entity's values together ([#852](https://github.com/Rawframe-Project/rawframe-engine/issues/852)) ([5d8f35f](https://github.com/Rawframe-Project/rawframe-engine/commit/5d8f35fa3c590c1e8a9a64ece5c1b2e4efcaf1d2))
* **replication:** show everything on one even clock ([#1209](https://github.com/Rawframe-Project/rawframe-engine/issues/1209)) ([0a60236](https://github.com/Rawframe-Project/rawframe-engine/commit/0a6023627e84acad815824f6a3b0796d7fd7e875))
* **tooling:** bake a room that moves from where it is by then ([#923](https://github.com/Rawframe-Project/rawframe-engine/issues/923)) ([ab9acda](https://github.com/Rawframe-Project/rawframe-engine/commit/ab9acda7b487900cfa65ccca1cc7da376d0a931f))
* **tooling:** cook the engine's containers on a Mac only for trying ([#1061](https://github.com/Rawframe-Project/rawframe-engine/issues/1061)) ([164fd63](https://github.com/Rawframe-Project/rawframe-engine/commit/164fd63205a5a3d88741c284626b1c34a0ea284c))
* **world:** open a game whose scene is past 1 MiB ([#1093](https://github.com/Rawframe-Project/rawframe-engine/issues/1093)) ([f3f3088](https://github.com/Rawframe-Project/rawframe-engine/commit/f3f3088c20a4fdf21bd56ac8e4f3e3dec48be52b))
* **world:** refuse a second wind where a game is read ([#1226](https://github.com/Rawframe-Project/rawframe-engine/issues/1226)) ([3ee2cdc](https://github.com/Rawframe-Project/rawframe-engine/commit/3ee2cdc254f460a88dada86b38645847b76f8515))
* **world:** run a client's predicted systems in the server's order ([#1164](https://github.com/Rawframe-Project/rawframe-engine/issues/1164)) ([5d89e39](https://github.com/Rawframe-Project/rawframe-engine/commit/5d89e3955844288e39693530bb914227c71540dd))
* **world:** show nothing for a counter a prediction takes back ([#903](https://github.com/Rawframe-Project/rawframe-engine/issues/903)) ([dcb9e1b](https://github.com/Rawframe-Project/rawframe-engine/commit/dcb9e1b9ce19636b5959f8f2c2edcfc01c8557a9)), closes [#892](https://github.com/Rawframe-Project/rawframe-engine/issues/892)
* **world:** write a checkpoint over an older one on Windows ([#1218](https://github.com/Rawframe-Project/rawframe-engine/issues/1218)) ([d1e32d5](https://github.com/Rawframe-Project/rawframe-engine/commit/d1e32d50139520c6ea0fef1b6cea382aa621102c))


### Changed

* **animation:** write a move and an animated field only on change ([#1036](https://github.com/Rawframe-Project/rawframe-engine/issues/1036)) ([0118442](https://github.com/Rawframe-Project/rawframe-engine/commit/0118442da52dd13e6e1f63331340d07bbef6ffe0))
* **animation:** write an animator only when it changed ([#1017](https://github.com/Rawframe-Project/rawframe-engine/issues/1017)) ([b98a320](https://github.com/Rawframe-Project/rawframe-engine/commit/b98a3201b511fa277e6555c84407ffa59e1c8ebe))
* **base:** take digests with the processor's own instructions ([#1071](https://github.com/Rawframe-Project/rawframe-engine/issues/1071)) ([c5cb0f7](https://github.com/Rawframe-Project/rawframe-engine/commit/c5cb0f7ca47cf4b593d763dcd9688f5ec7245d6f))
* **content:** read a game's meshes and materials ahead of one another ([#1080](https://github.com/Rawframe-Project/rawframe-engine/issues/1080)) ([8eabbf1](https://github.com/Rawframe-Project/rawframe-engine/commit/8eabbf1bfd50089f860ea0937a03774ef9e6a46b))
* **cook:** cook once in daily work, and twice for a Build ([#1049](https://github.com/Rawframe-Project/rawframe-engine/issues/1049)) ([96bcf4d](https://github.com/Rawframe-Project/rawframe-engine/commit/96bcf4d2eb1d27ebbfd93d543d3606b074aa85b2))
* **cook:** cook sounds after the documents ([#1033](https://github.com/Rawframe-Project/rawframe-engine/issues/1033)) ([94c253e](https://github.com/Rawframe-Project/rawframe-engine/commit/94c253e15c3148f7a4b35ff0340886189510f61a))
* **cook:** keep a program while the scene it is linked with stays ([#1052](https://github.com/Rawframe-Project/rawframe-engine/issues/1052)) ([64e92a5](https://github.com/Rawframe-Project/rawframe-engine/commit/64e92a56e3b38c28740595b657d3b09184453482))
* **cook:** key an artifact by its importer, not by the tool ([#1038](https://github.com/Rawframe-Project/rawframe-engine/issues/1038)) ([9dc14c6](https://github.com/Rawframe-Project/rawframe-engine/commit/9dc14c64306674806dce6dac2676d6357d0d4b1d))
* **physics:** count a step's contacts in one pass ([#1086](https://github.com/Rawframe-Project/rawframe-engine/issues/1086)) ([3f96794](https://github.com/Rawframe-Project/rawframe-engine/commit/3f96794a4600dc9071b3d2cc4c8512a211063155))
* **physics:** let the poses of resting bodies sleep ([#1025](https://github.com/Rawframe-Project/rawframe-engine/issues/1025)) ([d1b79e2](https://github.com/Rawframe-Project/rawframe-engine/commit/d1b79e2b22410296269d99a09da90c5e2338e9bd))
* **physics:** share a step among the Host's workers ([#1224](https://github.com/Rawframe-Project/rawframe-engine/issues/1224)) ([194a8fe](https://github.com/Rawframe-Project/rawframe-engine/commit/194a8fef6b5dd72cb9a2c25800572001c3cd93c4))
* **render:** ask the graphics card for memory and for itself in time ([#1103](https://github.com/Rawframe-Project/rawframe-engine/issues/1103)) ([145d33d](https://github.com/Rawframe-Project/rawframe-engine/commit/145d33d3c4cb44941a924013ad3eb842c241f75a))
* **render:** cast into a cascade only what shades its part of the view ([#1098](https://github.com/Rawframe-Project/rawframe-engine/issues/1098)) ([a25b94a](https://github.com/Rawframe-Project/rawframe-engine/commit/a25b94afbbc9369df0bb1c629e0f72d4f1c9eacf))
* **render:** compile a program only as its models are drawn ([#1095](https://github.com/Rawframe-Project/rawframe-engine/issues/1095)) ([986259a](https://github.com/Rawframe-Project/rawframe-engine/commit/986259ac06cb5b471ed1eaf57ce81741c2ecdbf3))
* **render:** compile on all workers until the first whole picture ([#1104](https://github.com/Rawframe-Project/rawframe-engine/issues/1104)) ([1392e87](https://github.com/Rawframe-Project/rawframe-engine/commit/1392e87151da9f3294555dbc3cc9dbad232dac8a))
* **render:** draw a mirror only while its surface is seen ([#1202](https://github.com/Rawframe-Project/rawframe-engine/issues/1202)) ([5b94e7b](https://github.com/Rawframe-Project/rawframe-engine/commit/5b94e7bf9fd4e1e05c17b9b0863b04cc84b58c59))
* **render:** draw only the plants whose shadow is seen ([#1184](https://github.com/Rawframe-Project/rawframe-engine/issues/1184)) ([d63bed9](https://github.com/Rawframe-Project/rawframe-engine/commit/d63bed919967155d3f742de6294bc4dd527689fe))
* **render:** hand a frame over beside the next one's beginning ([#1170](https://github.com/Rawframe-Project/rawframe-engine/issues/1170)) ([89ed2b6](https://github.com/Rawframe-Project/rawframe-engine/commit/89ed2b67207b1c48f2e719f3c13f633f2ae416db))
* **render:** hold a caster's box against what a shadow sees ([#1069](https://github.com/Rawframe-Project/rawframe-engine/issues/1069)) ([d6309c1](https://github.com/Rawframe-Project/rawframe-engine/commit/d6309c17bbab1f5ebef1a02650d57d6e2482ef34))
* **render:** keep a lamp's squares while nothing in them moved ([#1234](https://github.com/Rawframe-Project/rawframe-engine/issues/1234)) ([49d0481](https://github.com/Rawframe-Project/rawframe-engine/commit/49d0481731a9037aae18ea0e5637bdad25e57060))
* **render:** keep meshes in a few large buffers ([#1056](https://github.com/Rawframe-Project/rawframe-engine/issues/1056)) ([2979c57](https://github.com/Rawframe-Project/rawframe-engine/commit/2979c57a88e50af54d8af35ecba24d87d9cd08f7))
* **render:** light a pixel only by the lamps that show there ([#1251](https://github.com/Rawframe-Project/rawframe-engine/issues/1251)) ([c04f828](https://github.com/Rawframe-Project/rawframe-engine/commit/c04f828c1b4c2bb5b70eb6a44c9f5423e1d1fd97))
* **render:** measure a forest's chunks once for an eye, not once a view ([#1160](https://github.com/Rawframe-Project/rawframe-engine/issues/1160)) ([10d4474](https://github.com/Rawframe-Project/rawframe-engine/commit/10d447443c0843aa513b41d3f2567066b9f4b5e4))
* **render:** name a lamp only in the clusters it reaches ([#1241](https://github.com/Rawframe-Project/rawframe-engine/issues/1241)) ([225324b](https://github.com/Rawframe-Project/rawframe-engine/commit/225324b44ae47043a00218016d340f6ab388b731))
* **render:** place a frame's draws without copying each ([#879](https://github.com/Rawframe-Project/rawframe-engine/issues/879)) ([0137adc](https://github.com/Rawframe-Project/rawframe-engine/commit/0137adc2a17bb2dca7c96388a261f06fbbc8b19a))
* **render:** place the models in half the time ([#867](https://github.com/Rawframe-Project/rawframe-engine/issues/867)) ([e506c3f](https://github.com/Rawframe-Project/rawframe-engine/commit/e506c3ffa0924d058cd200cd3ff8b0306be1c126))
* **render:** play a headset's particles once for both eyes ([#968](https://github.com/Rawframe-Project/rawframe-engine/issues/968)) ([25a32ad](https://github.com/Rawframe-Project/rawframe-engine/commit/25a32ad0a46b4442b8772bd2540a98723ee75c94))
* **render:** read a room's places once for a pixel's two ways ([#1146](https://github.com/Rawframe-Project/rawframe-engine/issues/1146)) ([35ab213](https://github.com/Rawframe-Project/rawframe-engine/commit/35ab2138beefae30d1ebcd59fdf9d5cda5e59acb))
* **render:** run a frame's copies in one row with its passes ([#1180](https://github.com/Rawframe-Project/rawframe-engine/issues/1180)) ([374cf72](https://github.com/Rawframe-Project/rawframe-engine/commit/374cf7252f81225b2a463411e9a773b4362c90b7))
* **render:** work a plant's wind out once, where it is placed ([#1186](https://github.com/Rawframe-Project/rawframe-engine/issues/1186)) ([f70e4f6](https://github.com/Rawframe-Project/rawframe-engine/commit/f70e4f6faaadaf84906845ab123c70032ebb3b2a)), closes [#1175](https://github.com/Rawframe-Project/rawframe-engine/issues/1175)
* **replication:** ask of an entity again only if its answer can change ([#1079](https://github.com/Rawframe-Project/rawframe-engine/issues/1079)) ([c938caa](https://github.com/Rawframe-Project/rawframe-engine/commit/c938caae922278ec622eb18bef5c8d708205fa7e))
* **replication:** leave what rests alone as a client shows it ([#1066](https://github.com/Rawframe-Project/rawframe-engine/issues/1066)) ([a7efc57](https://github.com/Rawframe-Project/rawframe-engine/commit/a7efc57adec2d62e80307237b7b27876e72c5a3d))
* **replication:** visit only the rows that changed in a publish ([#1073](https://github.com/Rawframe-Project/rawframe-engine/issues/1073)) ([2ace020](https://github.com/Rawframe-Project/rawframe-engine/commit/2ace0205d7df3b3dddfd5b811460ae5606438ce4))
* **world:** let a read leave what it reads asleep ([#1003](https://github.com/Rawframe-Project/rawframe-engine/issues/1003)) ([6d8596e](https://github.com/Rawframe-Project/rawframe-engine/commit/6d8596ec9e5d146a3fca439424bdf008d900fb89))
* **world:** read a game once, and share it among the workers ([#1094](https://github.com/Rawframe-Project/rawframe-engine/issues/1094)) ([b29d063](https://github.com/Rawframe-Project/rawframe-engine/commit/b29d0639dd461c92f47c8e49f5c5491ff2af9b61))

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
