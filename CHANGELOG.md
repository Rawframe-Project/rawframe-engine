# Changelog

All notable changes to this project are recorded here, grouped as Added, Changed, Fixed, Removed and Security. The project uses [Semantic Versioning](https://semver.org/). Before 1.0.0, any release may change the API, the file formats and the wire protocol.

## [0.10.0](https://github.com/Rawframe-Project/rawframe-engine/compare/v0.9.0...v0.10.0) (2026-12-04)


### ⚠ BREAKING CHANGES

* **ui:** rawframe.ui.Node's spare is now editInput, so Kest code naming spare no longer compiles and checkpoints of games with UI nodes taken before this are refused.
* **deps:** shader containers are format 3; navmesh tile fingerprints and paths change, so a client and a server must be on the same build; and a Windows-packaged Studio refuses to cook a game's own material until Maul RHI's tool pins move.
* **physics:** a body row is one field wider, so the schema fingerprint of a game with bodies changes: a checkpoint of such a game taken before this is refused on restore, a scene authored against the old body layout is refused until migrated with `rawframe-author migrate`, and a client and a server must be on the same build.

### Added

* **audio:** a distance curve a sound draws point by point ([#595](https://github.com/Rawframe-Project/rawframe-engine/issues/595)) ([562dd01](https://github.com/Rawframe-Project/rawframe-engine/commit/562dd01b39fe942d326c3dda1d60ad1d707d8246))
* **audio:** an emission cone and Doppler for spatial sounds ([#605](https://github.com/Rawframe-Project/rawframe-engine/issues/605)) ([ff707de](https://github.com/Rawframe-Project/rawframe-engine/commit/ff707de1dbaaa7e73d8117bad89b36aa48be37ea))
* **audio:** follow the default output device and play on a chosen one ([#535](https://github.com/Rawframe-Project/rawframe-engine/issues/535)) ([a6fcbd2](https://github.com/Rawframe-Project/rawframe-engine/commit/a6fcbd2f505fb4811a7fafe4a2af54f26b8c6d17))
* **authoring:** answer a preview in the same process without a socket ([#577](https://github.com/Rawframe-Project/rawframe-engine/issues/577)) ([c5b269c](https://github.com/Rawframe-Project/rawframe-engine/commit/c5b269cfabd07f8f355715c48403ee6159e7b0d6))
* **cook:** cook textures to ASTC 4x4 or ETC2 for a phone's target ([#597](https://github.com/Rawframe-Project/rawframe-engine/issues/597)) ([9d8a5a5](https://github.com/Rawframe-Project/rawframe-engine/commit/9d8a5a58fbf9a3062790e4da9e6727ae408c4a4d))
* **input:** ask a phone's on-screen keyboard for the field that edits ([#619](https://github.com/Rawframe-Project/rawframe-engine/issues/619)) ([0ae19fc](https://github.com/Rawframe-Project/rawframe-engine/commit/0ae19fc8e310b6efb14291a0d6aa656de13d6814))
* **input:** cursor modes, shapes and images from present systems ([#552](https://github.com/Rawframe-Project/rawframe-engine/issues/552)) ([35cf051](https://github.com/Rawframe-Project/rawframe-engine/commit/35cf05159835cc393e1ada1a07be742f99d220ea))
* **kest:** lifespans and timers the engine counts ([#323](https://github.com/Rawframe-Project/rawframe-engine/issues/323)) ([d749843](https://github.com/Rawframe-Project/rawframe-engine/commit/d7498439ba0a796418780cf65c5d37530290ee5f))
* **kest:** log records from a game's systems ([#402](https://github.com/Rawframe-Project/rawframe-engine/issues/402)) ([f6ebffc](https://github.com/Rawframe-Project/rawframe-engine/commit/f6ebffcf678cbe3855c82a8cf980b2bbb7dd4ef6))
* **kest:** weighted choice, shuffle and shape sampling in random ([#322](https://github.com/Rawframe-Project/rawframe-engine/issues/322)) ([63c9a3e](https://github.com/Rawframe-Project/rawframe-engine/commit/63c9a3ed80a609ef4e027b5dbc93349f7be51d57))
* **navigation:** grid and waypoint paths for tile and graph games ([#610](https://github.com/Rawframe-Project/rawframe-engine/issues/610)) ([2f8a7e7](https://github.com/Rawframe-Project/rawframe-engine/commit/2f8a7e7ab8286082ee9ecf48e62978044c9ad454))
* **physics:** a contact dominance on 2D and 3D bodies ([c3339bc](https://github.com/Rawframe-Project/rawframe-engine/commit/c3339bcd3b7c7d2bacdb007aa41ce1636c325fde))
* **physics:** a spring on the 2D slider ([#567](https://github.com/Rawframe-Project/rawframe-engine/issues/567)) ([511071e](https://github.com/Rawframe-Project/rawframe-engine/commit/511071e2fb509f5890f54eb29586fb0f9c90b57d))
* **physics:** characters climb steps, ride platforms, push and crouch ([#399](https://github.com/Rawframe-Project/rawframe-engine/issues/399)) ([bed8a86](https://github.com/Rawframe-Project/rawframe-engine/commit/bed8a86eb59e1a2e1236b3ceedd8714565e95de3))
* **physics:** constant forces and align drives ([#407](https://github.com/Rawframe-Project/rawframe-engine/issues/407)) ([e8029da](https://github.com/Rawframe-Project/rawframe-engine/commit/e8029da895a15781b49d6c7288712a14ab162106))
* **physics:** distance, wheel, pulley and gear joints, with springs ([#410](https://github.com/Rawframe-Project/rawframe-engine/issues/410)) ([8b8aa47](https://github.com/Rawframe-Project/rawframe-engine/commit/8b8aa4788b88130746e299fbb6e8d6da385d2f0f))
* **physics:** springs on the generic 3D joint ([#585](https://github.com/Rawframe-Project/rawframe-engine/issues/585)) ([2037359](https://github.com/Rawframe-Project/rawframe-engine/commit/2037359a39660a6e256beac93298417a57d0798f))
* **render:** ask for last run's effect pipelines while a game loads ([#549](https://github.com/Rawframe-Project/rawframe-engine/issues/549)) ([dee1774](https://github.com/Rawframe-Project/rawframe-engine/commit/dee177454dbd44b298a86ceed2563d7f3b233865))
* **render:** draw an editor's preview placed in a part of the frame ([#570](https://github.com/Rawframe-Project/rawframe-engine/issues/570)) ([a4781f8](https://github.com/Rawframe-Project/rawframe-engine/commit/a4781f853f76703039bbc23742f6a672ef68e50e))
* **render:** draw debug layers over a running game ([#532](https://github.com/Rawframe-Project/rawframe-engine/issues/532)) ([d87525f](https://github.com/Rawframe-Project/rawframe-engine/commit/d87525ffcc338df7987d6f7f8f0632122db83cb9))
* **render:** draw shapes from present systems to debug a game ([#409](https://github.com/Rawframe-Project/rawframe-engine/issues/409)) ([fe808b2](https://github.com/Rawframe-Project/rawframe-engine/commit/fe808b2eaaf601bcf9375b963ab97af093acf314))
* **render:** keep the driver's pipeline cache between runs ([#544](https://github.com/Rawframe-Project/rawframe-engine/issues/544)) ([b9ab44f](https://github.com/Rawframe-Project/rawframe-engine/commit/b9ab44f165195ca5ebd2a0be45df8945624bde2e))
* **render:** share a frame's picture with another device in turns ([#607](https://github.com/Rawframe-Project/rawframe-engine/issues/607)) ([f4b5d66](https://github.com/Rawframe-Project/rawframe-engine/commit/f4b5d66b7109ef0ef95204ba445355d057a2896d))
* **render:** share an offscreen client's picture through a ring ([#614](https://github.com/Rawframe-Project/rawframe-engine/issues/614)) ([78a153f](https://github.com/Rawframe-Project/rawframe-engine/commit/78a153f9802c966b8eacd8f522e4e2217e72f3be))
* **render:** take ASTC and ETC2 textures where the device samples them ([#591](https://github.com/Rawframe-Project/rawframe-engine/issues/591)) ([b9b2a99](https://github.com/Rawframe-Project/rawframe-engine/commit/b9b2a99b48569a72fcf0cc9e48441007b48f3336))
* **replication:** draw the player's pose between its last two ticks ([#571](https://github.com/Rawframe-Project/rawframe-engine/issues/571)) ([cc5291e](https://github.com/Rawframe-Project/rawframe-engine/commit/cc5291eadcbf77b1e91ee66981d6251048b0c319))
* **replication:** lend an editor's World as a client's where it is kept ([#568](https://github.com/Rawframe-Project/rawframe-engine/issues/568)) ([0565ce5](https://github.com/Rawframe-Project/rawframe-engine/commit/0565ce5e53ad27ea0d9034e11c48db7b0463114a))
* **replication:** let what nothing wrote sleep between publishes ([#554](https://github.com/Rawframe-Project/rawframe-engine/issues/554)) ([4a9dd69](https://github.com/Rawframe-Project/rawframe-engine/commit/4a9dd696bdb0ac192ac99aa6c5cd3e89bfb07c18))
* **replication:** send game messages to all, to watchers or to holders ([#543](https://github.com/Rawframe-Project/rawframe-engine/issues/543)) ([7ebc46f](https://github.com/Rawframe-Project/rawframe-engine/commit/7ebc46fb9da9d3ea43b6a48e1743747160beeb28))
* **replication:** send messages and commands unreliably, or ordered ([#551](https://github.com/Rawframe-Project/rawframe-engine/issues/551)) ([43a1dcc](https://github.com/Rawframe-Project/rawframe-engine/commit/43a1dcc898b30e5bce7912dabe6e5ea91eccf88c))
* **studio:** draw the edited scene in Studio's own frame ([#574](https://github.com/Rawframe-Project/rawframe-engine/issues/574)) ([1b69fad](https://github.com/Rawframe-Project/rawframe-engine/commit/1b69fad2261b47dfa65ab6df5b03dce6af510548))
* **studio:** edit a scene in Studio with no programs to play it ([#582](https://github.com/Rawframe-Project/rawframe-engine/issues/582)) ([72aada4](https://github.com/Rawframe-Project/rawframe-engine/commit/72aada48a2cd520f19c02a7af118b43018f6e90a))
* **studio:** measure the edit viewport's pace on lavapipe ([#584](https://github.com/Rawframe-Project/rawframe-engine/issues/584)) ([5d07db0](https://github.com/Rawframe-Project/rawframe-engine/commit/5d07db0c959472904792962be0a2eda47c6c0c19))
* **tooling:** take a handle a child process holds ([#609](https://github.com/Rawframe-Project/rawframe-engine/issues/609)) ([73ca23b](https://github.com/Rawframe-Project/rawframe-engine/commit/73ca23b3e6a408ef06aeac3847c61ea2cbd2bc13))
* **ui:** a field takes what its editInput says, clear of the keyboard ([#603](https://github.com/Rawframe-Project/rawframe-engine/issues/603)) ([e3135a5](https://github.com/Rawframe-Project/rawframe-engine/commit/e3135a5123241850ea303b4526681eb654de17f1))
* **ui:** fade a node and its subtree by its transparency ([#412](https://github.com/Rawframe-Project/rawframe-engine/issues/412)) ([d698791](https://github.com/Rawframe-Project/rawframe-engine/commit/d698791d6f473eb1c534ecc35dbea363eeefad66))
* **ui:** let a root reach past the safe area; present systems read it ([#401](https://github.com/Rawframe-Project/rawframe-engine/issues/401)) ([9f65151](https://github.com/Rawframe-Project/rawframe-engine/commit/9f651515d9f3a2d20b4b3bbe186770a5122865b9))
* **ui:** node size bounds, aspect ratio, and wrapped lines ([#398](https://github.com/Rawframe-Project/rawframe-engine/issues/398)) ([b866460](https://github.com/Rawframe-Project/rawframe-engine/commit/b866460e380e83f722ac08fd090a000eb13ff013))
* **world:** systems learn which components came and went ([#413](https://github.com/Rawframe-Project/rawframe-engine/issues/413)) ([deab566](https://github.com/Rawframe-Project/rawframe-engine/commit/deab56619275fd5ed6ef1f27d04f139c160b3947))
* **world:** typed message queues between a server's systems ([#400](https://github.com/Rawframe-Project/rawframe-engine/issues/400)) ([65dfe8a](https://github.com/Rawframe-Project/rawframe-engine/commit/65dfe8a64a93ebf3e8bbe00ae8c81d778e402509))


### Fixed

* **audio:** a teleport is not a Doppler shift ([#616](https://github.com/Rawframe-Project/rawframe-engine/issues/616)) ([fc0392b](https://github.com/Rawframe-Project/rawframe-engine/commit/fc0392b65aecc9f941fa93d8eaa8d5ec864911fb))
* **audio:** keep the sound when the default refuses beside it ([#589](https://github.com/Rawframe-Project/rawframe-engine/issues/589)) ([cd7dd8f](https://github.com/Rawframe-Project/rawframe-engine/commit/cd7dd8f364ca03b1ca2ced388e218d743ecf40f9))
* **audio:** name the curve test's loop apart from its point builder ([#613](https://github.com/Rawframe-Project/rawframe-engine/issues/613)) ([d03b661](https://github.com/Rawframe-Project/rawframe-engine/commit/d03b6616746d672eca21eb971a9515e053bdb790))
* **audio:** pass over a chosen output device that refuses ([#546](https://github.com/Rawframe-Project/rawframe-engine/issues/546)) ([7b1dc4c](https://github.com/Rawframe-Project/rawframe-engine/commit/7b1dc4c95d7796aacc299e5ae0a7fa3211021329))
* **audio:** try a refusing output device beside the stream that plays ([#580](https://github.com/Rawframe-Project/rawframe-engine/issues/580)) ([8ff07ef](https://github.com/Rawframe-Project/rawframe-engine/commit/8ff07ef5c33e9b2b563af5e4fa84af7f8f1aee77))
* **authoring:** wait on a precise timer between looks on Windows ([#576](https://github.com/Rawframe-Project/rawframe-engine/issues/576)) ([157fb35](https://github.com/Rawframe-Project/rawframe-engine/commit/157fb35a933a827c525862ee36b74579e3727ef6))
* **base:** compute simulation math with the engine's own functions ([#583](https://github.com/Rawframe-Project/rawframe-engine/issues/583)) ([3d9f039](https://github.com/Rawframe-Project/rawframe-engine/commit/3d9f039799afefbcd76920a97efb448cc81867f8))
* **build:** check the Windows Perl before building OpenSSL ([#547](https://github.com/Rawframe-Project/rawframe-engine/issues/547)) ([7c2183a](https://github.com/Rawframe-Project/rawframe-engine/commit/7c2183adaef7698c3e806bdc4e3145b4fe00585f))
* **build:** embed the Kest library again when a module is removed ([#404](https://github.com/Rawframe-Project/rawframe-engine/issues/404)) ([8e0e318](https://github.com/Rawframe-Project/rawframe-engine/commit/8e0e3182d1fcae330ae4dfdc1edacb716ce58e67))
* **check:** allow the v0.9.0 release squash's footer ([#243](https://github.com/Rawframe-Project/rawframe-engine/issues/243)) ([75e2327](https://github.com/Rawframe-Project/rawframe-engine/commit/75e23279eef638016a907e9c567edef2f8b34087))
* **check:** build the web closure in the pr tier ([#560](https://github.com/Rawframe-Project/rawframe-engine/issues/560)) ([fc25c90](https://github.com/Rawframe-Project/rawframe-engine/commit/fc25c906c9eadefbed9d8d9ed3d194759d2ca8bf))
* **check:** find the SDK's shader tools where macOS installs them ([#611](https://github.com/Rawframe-Project/rawframe-engine/issues/611)) ([376370d](https://github.com/Rawframe-Project/rawframe-engine/commit/376370d02af5867113f40bae3a7a05b76f48b9bc))
* **check:** require shader tools only where they are their pins ([#622](https://github.com/Rawframe-Project/rawframe-engine/issues/622)) ([c5fa339](https://github.com/Rawframe-Project/rawframe-engine/commit/c5fa339a1e6546e25ddf770e195d86f184c91599))
* **host:** wait between iterations on a precise timer on Windows ([#565](https://github.com/Rawframe-Project/rawframe-engine/issues/565)) ([129334b](https://github.com/Rawframe-Project/rawframe-engine/commit/129334bc0069f345212f7bffdb242734d4279588))
* **input:** say a cursor image needs an exact texture ([#569](https://github.com/Rawframe-Project/rawframe-engine/issues/569)) ([33a8e8f](https://github.com/Rawframe-Project/rawframe-engine/commit/33a8e8f3edf0b60c291ced28f98b79dcb321efe3))
* **kest:** count a player's timers while predicting ([#405](https://github.com/Rawframe-Project/rawframe-engine/issues/405)) ([c9b9456](https://github.com/Rawframe-Project/rawframe-engine/commit/c9b945603547bd82079dc7efc64f91c9fbe0feb0))
* **navigation:** say so when a waypoint graph is refused whole ([#618](https://github.com/Rawframe-Project/rawframe-engine/issues/618)) ([60cd013](https://github.com/Rawframe-Project/rawframe-engine/commit/60cd01311b3989d64862b5a360e1d4faeb56209f))
* **render:** expect a driver's own pipeline cache only from Vulkan ([#588](https://github.com/Rawframe-Project/rawframe-engine/issues/588)) ([edb5047](https://github.com/Rawframe-Project/rawframe-engine/commit/edb50472d9ae9248638451c168e005f715cc774a))
* **render:** keep the pipeline cache's records to builds with files ([#557](https://github.com/Rawframe-Project/rawframe-engine/issues/557)) ([774433e](https://github.com/Rawframe-Project/rawframe-engine/commit/774433e8df3ca7e56a76382b3c0037bd9a1cceff))
* **render:** let a test ask for the software rasterizer by render.device ([#599](https://github.com/Rawframe-Project/rawframe-engine/issues/599)) ([35098cc](https://github.com/Rawframe-Project/rawframe-engine/commit/35098cc2367cbce9ce539072229f71850695c6fb))
* **render:** show Studio's viewport at its own pixels, evenly paced ([#559](https://github.com/Rawframe-Project/rawframe-engine/issues/559)) ([c30bc90](https://github.com/Rawframe-Project/rawframe-engine/commit/c30bc902b97f2b58817bd9453022e5e9e2ae77b4))
* **studio:** give the viewport client Studio's own transfer room ([#562](https://github.com/Rawframe-Project/rawframe-engine/issues/562)) ([d97638b](https://github.com/Rawframe-Project/rawframe-engine/commit/d97638ba10ec2a53cd5f7aaae4072f2fb2ae96ca))
* **studio:** write turns and sizes with the engine's own functions ([#590](https://github.com/Rawframe-Project/rawframe-engine/issues/590)) ([e82c9ca](https://github.com/Rawframe-Project/rawframe-engine/commit/e82c9ca20801ccf611b6f5ae98409ed97a1d8451))
* **tooling:** play a game's own description and draw for local players ([#406](https://github.com/Rawframe-Project/rawframe-engine/issues/406)) ([c8fa2bd](https://github.com/Rawframe-Project/rawframe-engine/commit/c8fa2bdd8554a78c315475918cbdca84d444bfae))
* **tooling:** refuse a push while tracked files differ from HEAD ([#241](https://github.com/Rawframe-Project/rawframe-engine/issues/241)) ([618e200](https://github.com/Rawframe-Project/rawframe-engine/commit/618e200653421ea2f81e18728fdf728b66d2bc69))
* **world:** choose nothing when weights total past 64 bits ([#397](https://github.com/Rawframe-Project/rawframe-engine/issues/397)) ([69faabb](https://github.com/Rawframe-Project/rawframe-engine/commit/69faabb09632788a1a13bed45efd64f635ac7546))


### Changed

* **check:** share the pr tier's jobs by each tree's measured work ([#598](https://github.com/Rawframe-Project/rawframe-engine/issues/598)) ([9f6cca5](https://github.com/Rawframe-Project/rawframe-engine/commit/9f6cca588a1377276407e9e07aa8e238222fa322))
* **physics:** read attachment parents through a const World ([#581](https://github.com/Rawframe-Project/rawframe-engine/issues/581)) ([6ce4b97](https://github.com/Rawframe-Project/rawframe-engine/commit/6ce4b97a2cf6ca15e86611f73568ce9a6d11b45a))
* **render:** count a read-back picture's colors in one pass ([#564](https://github.com/Rawframe-Project/rawframe-engine/issues/564)) ([50a7f17](https://github.com/Rawframe-Project/rawframe-engine/commit/50a7f176611fbef02206578c5970c59538dac774))


### Build

* **deps:** move Maul UI to 1.3.9 with Window, Unicode, RHI and Tween ([#592](https://github.com/Rawframe-Project/rawframe-engine/issues/592)) ([0f288ad](https://github.com/Rawframe-Project/rawframe-engine/commit/0f288ad34a92bebe78c12168885f446a5e45158d))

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
