# Changelog

All notable changes to this project are recorded here, grouped as Added, Changed, Fixed, Removed and Security. The project uses [Semantic Versioning](https://semver.org/). Before 1.0.0, any release may change the API, the file formats and the wire protocol.

## [0.15.0](https://github.com/Rawframe-Project/rawframe-engine/compare/v0.14.0...v0.15.0) (2027-01-01)


### ⚠ BREAKING CHANGES

* **kest:** a mod's handlers and services share `kest.mod_fuel_per_tick` and all mods `kest.all_mods_fuel_per_tick`, and a mod that spends its part for `kest.mod_spent_ticks` ticks in a row no longer runs. Raise them for a mod that needs more; who raised `kest.mod_fuel_per_handler` above a million has to raise `kest.mod_fuel_per_tick` with it.
* **world:** a server no longer starts when its `save.directory` is not there and cannot be made. If yours stops with "the directory of the saves is not there", correct `save.directory`, or bring the disk or share back and start it again. Start a server after the disk its saves are on.
* **deps:** worlds with 2D physics give other results from the same start where bullets fly, where bodies move fast beside what stands, where water touches a shape, and below 240 substeps a second. A game has nothing to do; one that was tuned by eye for bullets or for fewer substeps is played once more.
* **render:** a scene with a cover of clouds is darker and greyer under them; a game that dims its sun or sky by hand there stops doing so.
* **replication:** guaranteed commands of one connection past 32 in a tick are taken in the ticks after it, and no longer dropped. A connection that goes on sending more than 32 a tick ends once it has found no room for some of them in every tick for a second.
* **launcher:** `rawframe-build release` and `point` no longer move a channel's own pointer to a game that another engine version built than the one it is at. Folders exported with this version get that game by their own pointer; `point ... --everyone` moves the channel's own too.
* **launcher:** a folder exported with this version takes only a game that its own engine version built, where one before took any. Who moves a game to a new engine exports it again and gives players the new folder.
* **animation:** a transition of a state machine that breaks off another goes on from the pose shown, so a figure's pose, its events by weight and its root motion change while it fades. A game whose graphs have no `interruption` sees nothing of it; no game has anything to do.
* **material:** cook every game with material programs again, since the scene its programs are linked with has changed. One cooked before still starts, but draws the models with such materials as if they had no program of their own, and warns once.
* **render:** cook every game with material programs again, since the scene its programs are linked with has changed. One cooked before still starts, but draws the models with such materials as if they had no program of their own, and warns once. A hand-written material program that reads the model's rows (`point.spaces`) in `evaluate` says `{"rows": true}` in the JSON beside it; without that they are nought there. Graphs say it themselves.
* **replication:** a command's type can no longer hold a set of flags, and a sample function that makes a number that is not finite fails for that tick. Give each flag of a command a truth of its own.
* **content:** a game's files are named by paths within its own directory that every system reads alike. A path from a root, one that leaves the directory by `..` or by a link, and one that is not UTF-8 or has a backslash, a colon, a control character, one of `<>"|?*`, a name Windows keeps or a part that ends in a space or a dot is refused, by the game, the cook and the tools. Move or rename the file and name it anew.
* **world:** a server with a `save.directory` and without `save.every_seconds` keeps its World and its players every 300 seconds, where it kept them only at the end. Who wants it as it was sets `save.every_seconds = 0`.
* **deps:** worlds with 3D physics that take fewer than 240 substeps a second give other results from the same start. A game has nothing to do, and one that takes 8 substeps at 30 ticks for a chain of thin links under a heavy load keeps them; client and server are of one version, as always.
* **render:** cook every game with material programs again, since the scene its programs are linked with has changed. One cooked before still starts, but draws the models with such materials as if they had no program of their own, and warns once.
* **physics:** a character that is carried passes over the body that carries it, where a fast lift dropped it before. A game has nothing to do; client and server are of one version, as always.
* **render:** `rawframe.model.Sun` has one more field, `above`. A game that makes one in Kest gives one more number (`0.0` for what it had, 128000.0 for the Earth's sun under clouds), scenes that hold one are brought over by `rawframe-author migrate <game description> <scene>`, and server and client must be of one build.
* **physics:** a 2D character stands up where nothing but its floor was in its way, and that kept some sizes down before. A game has nothing to do; client and server are of one version, as always.
* **animation:** An entity whose `Animator.graph` changes between two animators that play one graph, or copies of it with other clips, goes on where it was; it started anew before. A game that wants it to start anew takes the Animator away for a step and then adds it again.
* **deps:** worlds with 3D physics give other results from the same start. A 3D `bullet` body that a fast body strikes is met more often than before, and is more often pressed through what lies behind it.
* **physics:** a character that overlaps something as it moves is stopped by what it did not begin in, where it passed through before. A game has nothing to do; client and server are of one version, as always.
* **animation:** `Animation.state` gives the number of the state from 1, one more than before, and 0 where it found no machine. A program that compares it adds one: `const IDLE: u32 = 1`.
* **deps:** every visual effect is drawn from other random numbers. An effect that names a `seed`, in its emitter or its player, looks different: play it, and choose the seed again if it was picked by eye. One without a seed needs nothing.
* **physics:** `Contact2D.exited` now counts every body destroyed inside a sensor in one step, and tells a body that is put elsewhere out of one. A game that counted those itself has to stop.
* **cook:** a game whose actions document has an action that no context names does not cook. Name the action in the `actions` of one of the document's `contexts`, or take it out where nothing reads it.
* **physics:** `Contact3D.exited` now counts a body that is destroyed or put elsewhere while it is inside a sensor. A game that counted those itself has to stop.
* **content:** a cooked terrain is version 2, so a game with a terrain is to be cooked again.

### Added

* **animation:** let a clip's event last ([#1580](https://github.com/Rawframe-Project/rawframe-engine/issues/1580)) ([b5da9c3](https://github.com/Rawframe-Project/rawframe-engine/commit/b5da9c38fe88666f10e80b74802a294bef55fdac))
* **animation:** play a clip once over the graph ([#1589](https://github.com/Rawframe-Project/rawframe-engine/issues/1589)) ([0d4be6f](https://github.com/Rawframe-Project/rawframe-engine/commit/0d4be6f1e04ebf755e7dc0eec132d1aaf9985999))
* **animation:** play a graph with other clips ([#1615](https://github.com/Rawframe-Project/rawframe-engine/issues/1615)) ([b894021](https://github.com/Rawframe-Project/rawframe-engine/commit/b89402125f6dc60b62afd766af947d345b5ad934))
* **animation:** send a state machine to a state ([#1594](https://github.com/Rawframe-Project/rawframe-engine/issues/1594)) ([f873475](https://github.com/Rawframe-Project/rawframe-engine/commit/f873475588d0cd281c58ca8f199ae0eebbfa24c0))
* **audio:** cook a sound's beats and loudness for gameplay ([#1592](https://github.com/Rawframe-Project/rawframe-engine/issues/1592)) ([c7e716b](https://github.com/Rawframe-Project/rawframe-engine/commit/c7e716b00dda40200cbbeffb73b24b4c28e60c75))
* **host:** keep what led to a picture that took too long ([#1609](https://github.com/Rawframe-Project/rawframe-engine/issues/1609)) ([c10e305](https://github.com/Rawframe-Project/rawframe-engine/commit/c10e305dcf3909b774fc4ce2862e7081b09ebfdf))
* **kest:** bound what a mod takes of a tick ([#1713](https://github.com/Rawframe-Project/rawframe-engine/issues/1713)) ([abd1a3a](https://github.com/Rawframe-Project/rawframe-engine/commit/abd1a3a0bbc5ce6be2698585e15e8b6dffd3aab8))
* **launcher:** keep a game of another engine out of a folder ([#1682](https://github.com/Rawframe-Project/rawframe-engine/issues/1682)) ([34e1ac5](https://github.com/Rawframe-Project/rawframe-engine/commit/34e1ac5dcf18ad9b5e654e5739ed43df16614042))
* **launcher:** serve the folders of several engines by one channel ([#1692](https://github.com/Rawframe-Project/rawframe-engine/issues/1692)) ([7b7bc9b](https://github.com/Rawframe-Project/rawframe-engine/commit/7b7bc9b2e8d6f3f560c564d9de3c7972825d3967))
* **material:** work a value out once a vertex for the pixels ([#1559](https://github.com/Rawframe-Project/rawframe-engine/issues/1559)) ([0da043c](https://github.com/Rawframe-Project/rawframe-engine/commit/0da043ce350b4f7bb2d4bbff8e352c58e2a2d7b5))
* **physics:** tell every body that entered or left a sensor ([#1567](https://github.com/Rawframe-Project/rawframe-engine/issues/1567)) ([bf296f9](https://github.com/Rawframe-Project/rawframe-engine/commit/bf296f9ba00323c5eb61e89002f920d79b102d1a)), refs [#336](https://github.com/Rawframe-Project/rawframe-engine/issues/336)
* **render:** draw a window over the steam behind it ([#1560](https://github.com/Rawframe-Project/rawframe-engine/issues/1560)) ([72e3586](https://github.com/Rawframe-Project/rawframe-engine/commit/72e35863d8be06630e0cd26353225a2a0c09a825))
* **render:** let a client turn a model on top of its pose ([#1608](https://github.com/Rawframe-Project/rawframe-engine/issues/1608)) ([fa2e7d2](https://github.com/Rawframe-Project/rawframe-engine/commit/fa2e7d21468850083526d4c4e93006446152f1d7))
* **render:** light the clouds by the sun as high as they are ([#1564](https://github.com/Rawframe-Project/rawframe-engine/issues/1564)) ([4b3bdd1](https://github.com/Rawframe-Project/rawframe-engine/commit/4b3bdd16c9d6ad32f80747b67bcd058ca20a238f))
* **tooling:** tell what a timeline's frames waited for ([#1625](https://github.com/Rawframe-Project/rawframe-engine/issues/1625)) ([a817dd0](https://github.com/Rawframe-Project/rawframe-engine/commit/a817dd0d10eec217b1678662ed2bdbfa98878421))


### Fixed

* **animation:** break off a transition without a jump ([#1681](https://github.com/Rawframe-Project/rawframe-engine/issues/1681)) ([7a43f60](https://github.com/Rawframe-Project/rawframe-engine/commit/7a43f60dece7051c945865fd3dcc34484cdfa1d3))
* **animation:** read the plaza's documents where a device has them ([#1701](https://github.com/Rawframe-Project/rawframe-engine/issues/1701)) ([076790a](https://github.com/Rawframe-Project/rawframe-engine/commit/076790aebb005bc9484e1925aa1c9a3bfdfa8402))
* **content:** bound how often a glTF may name the same bytes ([#1591](https://github.com/Rawframe-Project/rawframe-engine/issues/1591)) ([a997771](https://github.com/Rawframe-Project/rawframe-engine/commit/a997771b655e3f68099e21d8ca1e95b3d3842172))
* **content:** hang no skirt across a hole of the ground next door ([#1566](https://github.com/Rawframe-Project/rawframe-engine/issues/1566)) ([996c699](https://github.com/Rawframe-Project/rawframe-engine/commit/996c6997a3c7a04e570a1f360dfad0a87a12f45f)), refs [#755](https://github.com/Rawframe-Project/rawframe-engine/issues/755)
* **content:** list no file of a game's that is a link out of it ([#1678](https://github.com/Rawframe-Project/rawframe-engine/issues/1678)) ([620b44d](https://github.com/Rawframe-Project/rawframe-engine/commit/620b44d2c1416fca572b7df0049845a890b6eb74))
* **content:** one rule for the paths a game's documents name ([#1624](https://github.com/Rawframe-Project/rawframe-engine/issues/1624)) ([a7b8a26](https://github.com/Rawframe-Project/rawframe-engine/commit/a7b8a26fe2ee17b6444bc9e878d295831e58ba4a))
* **content:** read an animation's sparse keys, and refuse what cannot be ([#1579](https://github.com/Rawframe-Project/rawframe-engine/issues/1579)) ([19a1b96](https://github.com/Rawframe-Project/rawframe-engine/commit/19a1b9605bff3de1db9d4770da1e853c7ff768c9))
* **content:** refuse a glTF that is not JSON, or stands too deep ([#1587](https://github.com/Rawframe-Project/rawframe-engine/issues/1587)) ([eaec26c](https://github.com/Rawframe-Project/rawframe-engine/commit/eaec26c4ae4e79fb0bf0032c2c41d6a4d2eddc39))
* **content:** refuse animation times that do not rise ([#1597](https://github.com/Rawframe-Project/rawframe-engine/issues/1597)) ([dad3304](https://github.com/Rawframe-Project/rawframe-engine/commit/dad330475f48db968d59a0d4fc1545eeba2f8b01))
* **cook:** build a program material whatever letters a name has ([#1662](https://github.com/Rawframe-Project/rawframe-engine/issues/1662)) ([ede3c15](https://github.com/Rawframe-Project/rawframe-engine/commit/ede3c15778cef4a758906f806580dc52c3511ad4))
* **cook:** refuse an action that no context names ([#1584](https://github.com/Rawframe-Project/rawframe-engine/issues/1584)) ([02a4ca1](https://github.com/Rawframe-Project/rawframe-engine/commit/02a4ca129f57dae39df8a3fad2bba501cf84754a))
* **deps:** move Kest to 0.29.2, Maul2D to 1.16.0, Maul RHI to 0.53.0 ([#1707](https://github.com/Rawframe-Project/rawframe-engine/issues/1707)) ([a987f72](https://github.com/Rawframe-Project/rawframe-engine/commit/a987f725616fdbc20dab664f2024b6d342e4c2b4))
* **deps:** move Maul RHI to 0.52.1 ([#1569](https://github.com/Rawframe-Project/rawframe-engine/issues/1569)) ([4b4acc9](https://github.com/Rawframe-Project/rawframe-engine/commit/4b4acc91df9e68f252e03d60ba8fbcdd23a4ad95))
* **deps:** move Maul UI to 1.5.0 and Kest to 0.28.0 ([#1583](https://github.com/Rawframe-Project/rawframe-engine/issues/1583)) ([aa3c51e](https://github.com/Rawframe-Project/rawframe-engine/commit/aa3c51ea7e6ca9df55c4f82f2a9fac856d32ae66))
* **deps:** move Maul UI to 1.6.0 ([#1677](https://github.com/Rawframe-Project/rawframe-engine/issues/1677)) ([7725740](https://github.com/Rawframe-Project/rawframe-engine/commit/7725740bb8651d0c4cc74772778e1f9ec6a0bcc2))
* **deps:** move Maul VFX to 0.28.1 ([#1595](https://github.com/Rawframe-Project/rawframe-engine/issues/1595)) ([4f9a92a](https://github.com/Rawframe-Project/rawframe-engine/commit/4f9a92aad421854a0e461df9971f101e38bc6f0f))
* **deps:** move Maul Window to 0.18.4 ([#1571](https://github.com/Rawframe-Project/rawframe-engine/issues/1571)) ([f232064](https://github.com/Rawframe-Project/rawframe-engine/commit/f232064e75bf70be2d052a10f7fdeb3f1faef71e))
* **deps:** move Maul Window to 0.18.5 ([#1622](https://github.com/Rawframe-Project/rawframe-engine/issues/1622)) ([e87adc8](https://github.com/Rawframe-Project/rawframe-engine/commit/e87adc8dd566296aa9285b9129f2ae981091384b))
* **deps:** move Maul3D to 1.17.1 ([#1617](https://github.com/Rawframe-Project/rawframe-engine/issues/1617)) ([cacc00f](https://github.com/Rawframe-Project/rawframe-engine/commit/cacc00f0fc2861be1af1e32f08eda19704e67613))
* **deps:** move Maul3D to 1.17.2 ([#1657](https://github.com/Rawframe-Project/rawframe-engine/issues/1657)) ([abfcd36](https://github.com/Rawframe-Project/rawframe-engine/commit/abfcd365795bab5d12a71ef8a5396a27e1a8143f))
* **input:** keep a held press with the context that saw it ([#1661](https://github.com/Rawframe-Project/rawframe-engine/issues/1661)) ([1d40254](https://github.com/Rawframe-Project/rawframe-engine/commit/1d40254fb81f9d2a3e95a74567c1a67e2319771f))
* **kest:** hold a server's message to the rule of a command's value ([#1690](https://github.com/Rawframe-Project/rawframe-engine/issues/1690)) ([b2bb268](https://github.com/Rawframe-Project/rawframe-engine/commit/b2bb26829453b9909bfe10cdb29917ce4e5e04f3))
* **physics:** hold a character on a lift however fast it goes ([#1634](https://github.com/Rawframe-Project/rawframe-engine/issues/1634)) ([9280f4b](https://github.com/Rawframe-Project/rawframe-engine/commit/9280f4b2f004d0a4d7c89b7f0d30eaf1fad0cb57))
* **physics:** hold a pressed character to the floor below it ([#1611](https://github.com/Rawframe-Project/rawframe-engine/issues/1611)) ([9fa5e99](https://github.com/Rawframe-Project/rawframe-engine/commit/9fa5e99e234e386336aa1388efe8c09246013717))
* **physics:** let a 2D character of any size stand up again ([#1642](https://github.com/Rawframe-Project/rawframe-engine/issues/1642)) ([bd9f411](https://github.com/Rawframe-Project/rawframe-engine/commit/bd9f41104725b86c98feadd3a6013bf3b2c8f8bd))
* **physics:** refuse a tick rate that 3D physics cannot step ([#1632](https://github.com/Rawframe-Project/rawframe-engine/issues/1632)) ([43d715a](https://github.com/Rawframe-Project/rawframe-engine/commit/43d715a04f2df3dc6fe4a8641729db2e1e81bc15))
* **physics:** tell a 3D sensor of a body removed inside it ([#1565](https://github.com/Rawframe-Project/rawframe-engine/issues/1565)) ([f4105d8](https://github.com/Rawframe-Project/rawframe-engine/commit/f4105d838e128d902157f7869eca9a0c554c6198)), refs [#1554](https://github.com/Rawframe-Project/rawframe-engine/issues/1554)
* **render:** hold the bed's pace where the water's bend nears the edge ([#1570](https://github.com/Rawframe-Project/rawframe-engine/issues/1570)) ([24a918d](https://github.com/Rawframe-Project/rawframe-engine/commit/24a918dc72b4ca4cc1cae306ee36a7e0048cfe4a))
* **render:** let a screen's reflection count only where it meets a face ([#1602](https://github.com/Rawframe-Project/rawframe-engine/issues/1602)) ([a5f5825](https://github.com/Rawframe-Project/rawframe-engine/commit/a5f58259d2324cbc301b113063b07da36ab36528))
* **render:** light a cover of clouds as measured, and the land under it ([#1649](https://github.com/Rawframe-Project/rawframe-engine/issues/1649)) ([b643c21](https://github.com/Rawframe-Project/rawframe-engine/commit/b643c217a9604062554f2df40582edd47d1a4f6b))
* **render:** name a view's rooms in slices of its own near distance ([#1588](https://github.com/Rawframe-Project/rawframe-engine/issues/1588)) ([bac7846](https://github.com/Rawframe-Project/rawframe-engine/commit/bac7846003f8500cacf872e640bb299a8c525fb9))
* **replication:** let a guaranteed command wait its turn ([#1691](https://github.com/Rawframe-Project/rawframe-engine/issues/1691)) ([a6665d1](https://github.com/Rawframe-Project/rawframe-engine/commit/a6665d1ea30dd5d56106e6efcfa5fe45ed8af99b))
* **replication:** refuse a misshapen value whole, bound a turn's frames ([#1672](https://github.com/Rawframe-Project/rawframe-engine/issues/1672)) ([dd10a64](https://github.com/Rawframe-Project/rawframe-engine/commit/dd10a64673796daf359ca9b358a26dbe7e198404))
* **window:** give a screen reader the window's name before it shows ([#1581](https://github.com/Rawframe-Project/rawframe-engine/issues/1581)) ([30d7853](https://github.com/Rawframe-Project/rawframe-engine/commit/30d7853194580bb33a18b54501f9919c87c257fb)), refs [#1553](https://github.com/Rawframe-Project/rawframe-engine/issues/1553)
* **window:** keep the on-screen keyboard at hand, by Maul Window 0.18.6 ([#1712](https://github.com/Rawframe-Project/rawframe-engine/issues/1712)) ([bd1ce07](https://github.com/Rawframe-Project/rawframe-engine/commit/bd1ce078383fe5911a6e15917a51b6b37d497b0c))
* **world:** keep each player's save where it was lost or refused ([#1655](https://github.com/Rawframe-Project/rawframe-engine/issues/1655)) ([72b8770](https://github.com/Rawframe-Project/rawframe-engine/commit/72b8770b95674005e9b4a4a4d3f48ff22f64da67))
* **world:** take a save directory that is gone for no empty one ([#1706](https://github.com/Rawframe-Project/rawframe-engine/issues/1706)) ([dfdfcd1](https://github.com/Rawframe-Project/rawframe-engine/commit/dfdfcd1f2636585c253ce7194e13fdeaec2328de))


### Changed

* **animation:** pose a figure three times faster ([#1599](https://github.com/Rawframe-Project/rawframe-engine/issues/1599)) ([eea72bc](https://github.com/Rawframe-Project/rawframe-engine/commit/eea72bcdcf768dad9db044cee70509e6d6506c9a))
* **animation:** pose a figure when something asks for it ([#1601](https://github.com/Rawframe-Project/rawframe-engine/issues/1601)) ([b2dbd12](https://github.com/Rawframe-Project/rawframe-engine/commit/b2dbd12697fb18a7b94c1e6708e3a7956f75d18b))
* **build:** inline in full in the Windows development build ([#1699](https://github.com/Rawframe-Project/rawframe-engine/issues/1699)) ([37ff6d6](https://github.com/Rawframe-Project/rawframe-engine/commit/37ff6d6d87e34c5df2263902492d227cb876a6e5))
* **composition:** choose the scene before anything waits for the device ([#1582](https://github.com/Rawframe-Project/rawframe-engine/issues/1582)) ([f5ae799](https://github.com/Rawframe-Project/rawframe-engine/commit/f5ae7991fd2d66e04ccea80c56444e8a0f81ac0f))
* **render:** hand a model's rows to its pixels only where read ([#1558](https://github.com/Rawframe-Project/rawframe-engine/issues/1558)) ([a684d14](https://github.com/Rawframe-Project/rawframe-engine/commit/a684d141066df3023770d519cb0ca7db9d5b6796))
* **render:** leave the models that name no mesh in the World ([#1679](https://github.com/Rawframe-Project/rawframe-engine/issues/1679)) ([9cf7945](https://github.com/Rawframe-Project/rawframe-engine/commit/9cf7945e9088eee34b741b5fe2effa1e9315e6fc)), refs [#786](https://github.com/Rawframe-Project/rawframe-engine/issues/786)
* **render:** plan what grows in about half the time ([#1568](https://github.com/Rawframe-Project/rawframe-engine/issues/1568)) ([e5550da](https://github.com/Rawframe-Project/rawframe-engine/commit/e5550da6b86906cc6be6cdb9ea5049d46115427b)), refs [#786](https://github.com/Rawframe-Project/rawframe-engine/issues/786)
* **render:** pose a small figure every few ticks ([#1641](https://github.com/Rawframe-Project/rawframe-engine/issues/1641)) ([062edbd](https://github.com/Rawframe-Project/rawframe-engine/commit/062edbde1d310b540d5d040effcdb6db06e5eef9))
* **render:** pose only the figures a frame shows ([#1607](https://github.com/Rawframe-Project/rawframe-engine/issues/1607)) ([c2cf332](https://github.com/Rawframe-Project/rawframe-engine/commit/c2cf332b4f298ceb4d150f428472992b6ca06df9))
* **web:** build OpenSSL for the page with what Ed25519 needs ([#1705](https://github.com/Rawframe-Project/rawframe-engine/issues/1705)) ([20f0eec](https://github.com/Rawframe-Project/rawframe-engine/commit/20f0eec889d47d625f158d5b915f2363498a9d89))
* **web:** leave the SPIR-V out of the page's module ([#1698](https://github.com/Rawframe-Project/rawframe-engine/issues/1698)) ([df3dacf](https://github.com/Rawframe-Project/rawframe-engine/commit/df3dacff095190cdf6e9fe2efab00e1320b52c73))

## [0.14.0](https://github.com/Rawframe-Project/rawframe-engine/compare/v0.13.0...v0.14.0) (2026-12-29)

This release is about sound, smoke and what is seen on a poor line. A mix follows a number of the game's, takes eight more effects and can be heard from all round on headphones. Large smoke costs less, and a room keeps its light within its walls. Where a server has more to send than a player's line holds, what comes late is shown evenly and no longer in leaps. The libraries under the network move to their current security releases.

**Security:** update every server that strangers reach, and the clients with it. This version has the current security releases of the two libraries that carry its connections, MsQuic 2.6.5 and OpenSSL 3.5.10 ([#1551](https://github.com/Rawframe-Project/rawframe-engine/pull/1551)). Those of 0.13.0 and before are behind them.

**Updating a game from 0.13.0:**

1. Cook the game again with this version's tools. Containers cooked before are refused, also those of a game's own materials.
2. If a material has shader code of its own, ask there for a value that may be no number before anything else is done with it: `isnan(v) ? 0.0 : v`, and never `v == v ? v : 0.0` or `max(v, 0.0)`. **Breaking** below has the rest.
3. Look again at 2D wheels and balls that were tuned by how they rolled, at particles that collide, and at worlds whose results you keep: physics gives other results from the same start.
4. If the server's log says `connection_behind` where it was silent, send less or raise `replication.egress_bytes_per_second`.
5. Build and export again, and update server and players together, as with every version.

### Added

- **Sound that follows the game:** a mixer document names `controls`. Each reads a field of the World and moves the level and pitch of buses and the values of their effects by curves, so a tunnel is heard as far as the train is in it. `sound.control` sets one that only the client knows ([#1541](https://github.com/Rawframe-Project/rawframe-engine/pull/1541)).
- **Seeing what is heard:** `sound.peak`, `sound.rms` and `sound.band` tell a client's present systems how loud a bus is and how loud each of its ten octave bands, so that a light pulses with the music ([#1552](https://github.com/Rawframe-Project/rawframe-engine/pull/1552)).
- **Eight more effects for a bus:** `chorus`, `flanger`, `phaser`, `tremolo`, `distortion`, `waveshaper`, `bitcrusher` and `pitch_shift` ([#1531](https://github.com/Rawframe-Project/rawframe-engine/pull/1531)).
- **Headphones:** a game may offer sound from above, below and behind for players who wear them, by `headphones` in its mixer document. The player turns it on, by `sound.headphones` or `audio.headphones`, and it is off until then ([#1525](https://github.com/Rawframe-Project/rawframe-engine/pull/1525)).
- **Rooms that keep their light:** `rawframe.model.Walls` beside a `ReflectionProbe` stops lamps at the sides of its box, and `rawframe.model.Crossing` lets a lamp in a window light both sides. `rawframe-bake` names the lamps that a box cuts off from what they would light ([#1470](https://github.com/Rawframe-Project/rawframe-engine/pull/1470)).
- **Shooting from a seat:** `poseAt` in `rawframe.physics2d` and `rawframe.physics3d` says where an entity was shown to who shoots, also one who rides in something ([#1514](https://github.com/Rawframe-Project/rawframe-engine/pull/1514)).
- **Leaves and stones in smoke** are shaded by the smoke of their effect ([#1493](https://github.com/Rawframe-Project/rawframe-engine/pull/1493)).
- **Cuts:** a camera whose entity counts a jump (`world.jumped`) begins its picture anew, however short the way was ([#1479](https://github.com/Rawframe-Project/rawframe-engine/pull/1479)).
- **Loading, read aloud:** a screen reader is told how far a game's loading is ([#1453](https://github.com/Rawframe-Project/rawframe-engine/pull/1453)).
- **What a slow frame waited for:** `timeline.file` writes what each thread did and waited for to a file that Perfetto opens ([#1540](https://github.com/Rawframe-Project/rawframe-engine/pull/1540)).

### Changed

- **Breaking:** cook every game again. The scene's shaders are new ([#1470](https://github.com/Rawframe-Project/rawframe-engine/pull/1470), [#1508](https://github.com/Rawframe-Project/rawframe-engine/pull/1508), [#1519](https://github.com/Rawframe-Project/rawframe-engine/pull/1519)), and containers cooked before are refused ([#1539](https://github.com/Rawframe-Project/rawframe-engine/pull/1539)). A game's own material programs now also say which tools and options made them, and those made by others than this version's are refused ([#1499](https://github.com/Rawframe-Project/rawframe-engine/pull/1499)).
- **Breaking:** on Direct3D 12 the shader code of a game's own materials has free float math, as on Metal. Ask by `isnan` or `isinf` before any comparison, `min` or `max` of a value that may be no number or endless, and never by `v != v`. Mark such a value `precise` where the shader works it out. Make random numbers from whole numbers and not from the last digits of a sine, which differ from card to card ([#1539](https://github.com/Rawframe-Project/rawframe-engine/pull/1539)).
- **Breaking:** what comes to a client late is shown further behind, by half a second at the most, and so moves evenly where it stood still and leaped. A shot still finds it where it was seen, within `replication.compensated_lag_ms`. `connection_behind` is logged once values wait for more than six ticks. A replicated component may take 1,057 bytes, one fewer than before, and a client of your own asks for datagrams of at least 43 bytes more than the largest component ([#1529](https://github.com/Rawframe-Project/rawframe-engine/pull/1529)).
- **Breaking:** a train is sent as one pose. What hangs on a carrier by `Attach3D` or `Attach2D` is placed by the client, to the bit where the server has it, so it holds together and costs less to send ([#1454](https://github.com/Rawframe-Project/rawframe-engine/pull/1454)).
- **Breaking:** 2D and 3D worlds give other results from the same start. In 3D what falls lands whole and does not sink in. In 2D contacts begin in time, and a `bullet` body jointed to a body no longer stops at that body's shapes: set `collideConnected` where it is to ([#1491](https://github.com/Rawframe-Project/rawframe-engine/pull/1491)). A 2D ball that rolls fast rolls on and does not stand still ([#1546](https://github.com/Rawframe-Project/rawframe-engine/pull/1546)).
- **Breaking:** who is let out of a vehicle or gets another seat is there at the end of that tick, and not of the next. A script that waited a tick for it need not ([#1507](https://github.com/Rawframe-Project/rawframe-engine/pull/1507)).
- **Breaking:** `castRayAt` with a `Perception` of tick 0 finds bodies where they are now. A changed client could say that it saw nothing and hit where people had stood a second before ([#1516](https://github.com/Rawframe-Project/rawframe-engine/pull/1516)).
- **Breaking:** a gamepad plays only a game whose window has the focus, or that a headset shows. Two clients on one screen that share the pads need `input.gamepads_unfocused = true` ([#1475](https://github.com/Rawframe-Project/rawframe-engine/pull/1475)).
- **Breaking:** particles that collide bounce to the same height at every frame rate, a little lower than before at 60 steps a second, and `friction` works by time ([#1496](https://github.com/Rawframe-Project/rawframe-engine/pull/1496)).
- **Breaking:** the lands that Quarry draws, and those of games that draw theirs as it does, come out as others from the same seed. A finished save stays as it was ([#1492](https://github.com/Rawframe-Project/rawframe-engine/pull/1492)).
- **Breaking, for a host of one's own that draws a scene:** `SceneFrames::meshes()` is `extents()`, and `SceneRenderer::expect` takes extents. A client that plays from an output somebody cooks into meanwhile sets `content.recooked` ([#1467](https://github.com/Rawframe-Project/rawframe-engine/pull/1467)).
- **Faster pictures:** smoke that fills the picture is drawn at half the side where that is worth it ([#1469](https://github.com/Rawframe-Project/rawframe-engine/pull/1469)), the haze asks each room once ([#1519](https://github.com/Rawframe-Project/rawframe-engine/pull/1519)), a pane's sun shadows reach no farther than it shows ([#1511](https://github.com/Rawframe-Project/rawframe-engine/pull/1511)), Direct3D 12's shaders have free float math ([#1539](https://github.com/Rawframe-Project/rawframe-engine/pull/1539)), and particles are played beside the rest of the scene's work ([#1501](https://github.com/Rawframe-Project/rawframe-engine/pull/1501), [#1477](https://github.com/Rawframe-Project/rawframe-engine/pull/1477)).
- **Less work and memory:** a mesh leaves the client's memory once the graphics card has it ([#1467](https://github.com/Rawframe-Project/rawframe-engine/pull/1467)). A window that is covered or minimized chooses nothing to draw ([#1500](https://github.com/Rawframe-Project/rawframe-engine/pull/1500)).
- **Faster cooks:** the steps of a material's program run side by side. One of Gale's took 3.9 s in place of 6.9 on four cores, for 0.8 to 1.5 GB of memory in place of 0.4 ([#1497](https://github.com/Rawframe-Project/rawframe-engine/pull/1497), [#1539](https://github.com/Rawframe-Project/rawframe-engine/pull/1539)).

### Fixed

- **Sound:**
  - A limiter lets nothing past its threshold. It hears 1.5 ms ahead for that, so the bus it stands on is that much later ([#1464](https://github.com/Rawframe-Project/rawframe-engine/pull/1464)).
  - Walls hide sounds at every device's rate, also below 32 kHz ([#1466](https://github.com/Rawframe-Project/rawframe-engine/pull/1466)).
  - A device that begins to refuse is left for the default until it takes the sound again ([#1527](https://github.com/Rawframe-Project/rawframe-engine/pull/1527)). A program that comes back finds the first device that does ([#1480](https://github.com/Rawframe-Project/rawframe-engine/pull/1480)).
  - A stop is never lost while no device is there, so no sound plays on for good ([#1474](https://github.com/Rawframe-Project/rawframe-engine/pull/1474)).
- **Rendering:**
  - Clear glass no longer shows a lamp as a white spot where something hides it ([#1508](https://github.com/Rawframe-Project/rawframe-engine/pull/1508)).
  - A lit surface keeps no color of what stood before it a moment ago, with `taa` ([#1512](https://github.com/Rawframe-Project/rawframe-engine/pull/1512)).
  - A camera that draws into a texture shows the reflections and decals of its rooms ([#1490](https://github.com/Rawframe-Project/rawframe-engine/pull/1490)).
  - Each view gets the same share of a frame's particles, so both eyes of a headset show the same smoke ([#1488](https://github.com/Rawframe-Project/rawframe-engine/pull/1488)).
  - A sprite's texture repeats where its region leaves it ([#1524](https://github.com/Rawframe-Project/rawframe-engine/pull/1524)).
- **Models:** a glTF that names more than its buffers hold is refused as it is cooked. Sparse vertex data over interleaved data is read rightly, where such a mesh came out wrong ([#1555](https://github.com/Rawframe-Project/rawframe-engine/pull/1555)).
- **Window:** the color of the loading goes where no loading covers the game ([#1465](https://github.com/Rawframe-Project/rawframe-engine/pull/1465)). On Windows a program that is told to stop does so while its window is dragged or a file dialog is open ([#1491](https://github.com/Rawframe-Project/rawframe-engine/pull/1491)).
- **Building the engine:** a fresh tree builds with Ninja 1.11.1 again ([#1518](https://github.com/Rawframe-Project/rawframe-engine/pull/1518)).

### Known limits

- **A body that is removed from the World while it stands in a 3D sensor** is not told as having left: `Contact3D.exited` stays 0. Count who is in a zone by `overlapping`, which is right. In 2D it is told ([#1554](https://github.com/Rawframe-Project/rawframe-engine/issues/1554)).
- **More moving at once than a player's budget holds** is shown up to half a second behind. Past that it still leaps. A larger `replication.egress_bytes_per_second` ends it where the player's line holds more ([#1528](https://github.com/Rawframe-Project/rawframe-engine/issues/1528)).
- **On a Mac's own screen** the engine's window has not been seen since 0.12.0 changed how pictures are handed over. What was built, tested and timed there ran without one.
- **On a Mac that nobody is logged in to,** a client that draws without a window waits for ever and says nothing ([#1269](https://github.com/Rawframe-Project/rawframe-engine/issues/1269)).
- **iOS** is built and played in the simulator only, which has no graphics device: what it draws was not seen, there or on a phone.
- **A narrow line** cannot be tried by a setting. The settings for trials delay and lose what is sent, and hold it to no number of bytes a second ([#1455](https://github.com/Rawframe-Project/rawframe-engine/issues/1455)).

### Libraries

Kest 0.27.0, Maul 2D 1.15.0 ([#1546](https://github.com/Rawframe-Project/rawframe-engine/pull/1546)), Maul 3D 1.16.0 and Maul Window 0.18.3 ([#1491](https://github.com/Rawframe-Project/rawframe-engine/pull/1491)), Maul Audio 0.11.0, Maul Nav 1.8.1, Maul RHI 0.52.0 ([#1539](https://github.com/Rawframe-Project/rawframe-engine/pull/1539)), Maul Tween 1.4.0, Maul Unicode 1.3.9, Maul UI 1.4.0, Maul VFX 0.27.0 ([#1496](https://github.com/Rawframe-Project/rawframe-engine/pull/1496)). MsQuic 2.6.5 and OpenSSL 3.5.10 ([#1551](https://github.com/Rawframe-Project/rawframe-engine/pull/1551)).

## [0.13.0](https://github.com/Rawframe-Project/rawframe-engine/compare/v0.12.0...v0.13.0) (2026-12-28)

This release is about how a game starts, joins and sounds. A game's server and client load side by side, a first picture waits only for the shaders it shows, and who joins a server is sent what stands near them first. Music changes on the beat and the bar, the loudest sounds have the voices, and nothing clicks where a sound begins or changes. Meshes are drawn by the pieces of them that are seen, and smoke holds together from every side. A game that fails tells its player why, in their language.

**Security:** update if you run a server that strangers reach, or if you run or open scripts you did not write: mods, a downloaded game, somebody else's project.

- Some scripts made Kest's compiler write past the end of its own lists, and the engine's limits on memory and work did not stop them. A mod, a game or a project could be made to do that to whoever compiles it: a server, a player, Studio or the cook. No program of the engine's games met it. Kest 0.27.0 ends it ([#1482](https://github.com/Rawframe-Project/rawframe-engine/pull/1482)).
- One machine could keep everybody out of a server by opening connections and saying nothing ([#1393](https://github.com/Rawframe-Project/rawframe-engine/pull/1393)).
- A mod could end the process that compiles it or keep it busy for hours ([#1338](https://github.com/Rawframe-Project/rawframe-engine/pull/1338)), and some sources still held it for seconds ([#1482](https://github.com/Rawframe-Project/rawframe-engine/pull/1482)). Both are over.
- Two small files of a game or a mod, each within every limit, could take many gigabytes of memory or seconds of a start: a clip looped by many nodes of a graph ([#1409](https://github.com/Rawframe-Project/rawframe-engine/pull/1409)), and nested state machines ([#1450](https://github.com/Rawframe-Project/rawframe-engine/pull/1450)).
- A changed client could fill a server's disk with warnings, some 200 MB a day ([#1358](https://github.com/Rawframe-Project/rawframe-engine/pull/1358)).

**Updating a game from 0.12.0:**

1. Cook the game again with this version's tools. Every mesh and every material's program has a new form.
2. Build and export it again, and give players the new export. Exports of 0.12.0 and before hold none of the license texts that the programs in them ask for, and place clouds and stars by code under a share-alike license. The new ones have the texts ([#1371](https://github.com/Rawframe-Project/rawframe-engine/pull/1371)) and none of that code ([#1395](https://github.com/Rawframe-Project/rawframe-engine/pull/1395)).
3. Look at the items marked **Breaking** below that touch your game: scripts that Kest now refuses, a `Grading` with a `temperature`, sounds with a `priority`, more than 64 sounds at once, sounds that an emitter cues, and smoke.
4. If you host at home, set `replication.join_bytes_per_second` to about half of what your line uploads.
5. Update server and players together, as with every version.

### Added

- **Music:** an `audio.music` document has clips with a tempo, stems, playlists and transitions that land on the beat, on the bar or at once, with a stinger between if you like. The `music` line plays it, `sound.music`, `sound.silence` and `sound.stem` change it, and `music.beatAt` tells a rule which beat a tick is on ([#723](https://github.com/Rawframe-Project/rawframe-engine/pull/723)). It fades out where the server is lost and begins anew when the player is back ([#1430](https://github.com/Rawframe-Project/rawframe-engine/pull/1430), [#1446](https://github.com/Rawframe-Project/rawframe-engine/pull/1446)).
- **Sounds:** a loop with `"begin": "anywhere"` starts at a place of its own in its wave, so that twelve wheels do not swell as one ([#1283](https://github.com/Rawframe-Project/rawframe-engine/pull/1283)). The log says when the mix passes full scale and is cut hard ([#1421](https://github.com/Rawframe-Project/rawframe-engine/pull/1421)), and which sounds went unheard for want of a voice ([#1449](https://github.com/Rawframe-Project/rawframe-engine/pull/1449)).
- **Physics questions:** `castShape`, `castShapeEach`, `castRayEach` and `overlapShape` in `rawframe.physics2d` and `rawframe.physics3d` ask with a box, a capsule or another shape, and tell everything they meet, the nearest first ([#1243](https://github.com/Rawframe-Project/rawframe-engine/pull/1243)).
- **A game's own settings:** `setting <key> <value>` in the game's description sets what the game needs of the engine: how it is lit and smoothed, the steps and heaps of its program, how often its state is sent. Whoever runs the server and whoever plays have the last word ([#1370](https://github.com/Rawframe-Project/rawframe-engine/pull/1370)), and the log says what differs ([#1394](https://github.com/Rawframe-Project/rawframe-engine/pull/1394)).
- **The player's language:** a game opens in the first language of its player's system that it has words in, and keeps the one the player chooses ([#1356](https://github.com/Rawframe-Project/rawframe-engine/pull/1356)).
- **Telling the player:** a game that cannot start or ends by a fault says so in a box of the system's, in twelve languages, on Windows, Linux and a Mac ([#1378](https://github.com/Rawframe-Project/rawframe-engine/pull/1378), [#1392](https://github.com/Rawframe-Project/rawframe-engine/pull/1392), [#1321](https://github.com/Rawframe-Project/rawframe-engine/pull/1321)). A graphics card that cannot be used is named with the reason: an old driver, or what the card lacks ([#1319](https://github.com/Rawframe-Project/rawframe-engine/pull/1319), [#1361](https://github.com/Rawframe-Project/rawframe-engine/pull/1361)).
- **The first moments:** a window opens in the color of the game's loading picture, where it was black. `window.background` sets it, and an export writes it ([#1461](https://github.com/Rawframe-Project/rawframe-engine/pull/1461)).
- **Riding along:** a player, a camera or a listener that is attached to something is shown in its seat, at the moment of what it rides in. The game puts `rawframe.physics3d.attach` or `rawframe.physics2d.attach` on its `replicate` line ([#1227](https://github.com/Rawframe-Project/rawframe-engine/pull/1227)).
- **Filming:** `host.step_rate` and `render.film` film a game step by step, every picture whole and none left out, however slow the machine ([#1401](https://github.com/Rawframe-Project/rawframe-engine/pull/1401)).
- **Rendering:** a model of the kind `model.HIDDEN` is hidden and still made ready for a view to come ([#1376](https://github.com/Rawframe-Project/rawframe-engine/pull/1376)). A coming view brings the pictures of its rooms too ([#1351](https://github.com/Rawframe-Project/rawframe-engine/pull/1351)). A far hill's shadow falls on lit particles ([#1307](https://github.com/Rawframe-Project/rawframe-engine/pull/1307)).
- **License texts:** an export holds `LICENSES.txt`, with the texts of all that its programs hold, and so does the server's folder of a web or phone export ([#1371](https://github.com/Rawframe-Project/rawframe-engine/pull/1371), [#1400](https://github.com/Rawframe-Project/rawframe-engine/pull/1400)).
- **Presentation lines:** `presentation <component>` without `on` names what a client's own systems insert ([#1308](https://github.com/Rawframe-Project/rawframe-engine/pull/1308)). A `sample` line works without `actions`, for a game played through its UI alone ([#1306](https://github.com/Rawframe-Project/rawframe-engine/pull/1306)), and a game without controls can be watched ([#1297](https://github.com/Rawframe-Project/rawframe-engine/pull/1297)).
- **What the log now says:** a joint that could not be made, with the field at fault ([#1302](https://github.com/Rawframe-Project/rawframe-engine/pull/1302)); a connection that falls behind, what waits and whether the budget or the line is too small ([#1435](https://github.com/Rawframe-Project/rawframe-engine/pull/1435)); which emitter a frame left out and why ([#1304](https://github.com/Rawframe-Project/rawframe-engine/pull/1304)); a frame in which nothing was drawn ([#1298](https://github.com/Rawframe-Project/rawframe-engine/pull/1298)).

### Changed

- **Breaking:** cook every game again. Cooked meshes are of version 4 ([#1323](https://github.com/Rawframe-Project/rawframe-engine/pull/1323)) and the scene's shaders are new ([#1277](https://github.com/Rawframe-Project/rawframe-engine/pull/1277), [#1280](https://github.com/Rawframe-Project/rawframe-engine/pull/1280), [#1315](https://github.com/Rawframe-Project/rawframe-engine/pull/1315), [#1404](https://github.com/Rawframe-Project/rawframe-engine/pull/1404)). An older mesh is refused, and an older material is drawn without its own program.
- **Breaking:** 64 sounds are heard at once, by `priority` and then by how loud they are at the listener, where the first to begin kept their voices. A `priority` counted only within its concurrency set and now ranks a sound against every other of the game. Look again at sounds that have one only to order their set; 0 leaves it to loudness ([#1449](https://github.com/Rawframe-Project/rawframe-engine/pull/1449)).
- **Breaking:** what an emitter's `cue` began goes with the emitter until it ends, and no longer stays where the cue was. Use an emitter again only when its sound has ended, or give a sound that is to stay an entity that stays ([#1397](https://github.com/Rawframe-Project/rawframe-engine/pull/1397)).
- **Breaking:** a `Grading`'s `temperature` is in hundreds of mireds, for light of so many kelvins `1.5375 - 10000 / kelvins`. For about the same white as before ([#1405](https://github.com/Rawframe-Project/rawframe-engine/pull/1405)):

  | Before | -1 | -0.65 | -0.3 | 0.25 | 0.5 | 1 |
  | --- | --- | --- | --- | --- | --- | --- |
  | Now | -1.40 | -0.90 | -0.42 | 0.19 | 0.39 | 0.84 |

- **Breaking:** metal and other surfaces reflect what is around them as strongly as they reflect a lamp, so rough metal is darker under the sky than it was ([#1404](https://github.com/Rawframe-Project/rawframe-engine/pull/1404)).
- **Breaking:** clouds, stars and gusts of wind lie in other places at the same settings, and worn smoke is torn elsewhere ([#1395](https://github.com/Rawframe-Project/rawframe-engine/pull/1395)). Smoke has softer outlines and no hard edges between its puffs ([#1258](https://github.com/Rawframe-Project/rawframe-engine/pull/1258), [#1290](https://github.com/Rawframe-Project/rawframe-engine/pull/1290), [#1326](https://github.com/Rawframe-Project/rawframe-engine/pull/1326), [#1368](https://github.com/Rawframe-Project/rawframe-engine/pull/1368), [#1381](https://github.com/Rawframe-Project/rawframe-engine/pull/1381)), and thin clouds fade out ([#1359](https://github.com/Rawframe-Project/rawframe-engine/pull/1359)).
- **Breaking:** whatever is new to a player goes at a rate of its own beside their budget, up to 4,000,000 bytes a second for all players together (`replication.join_bytes_per_second`), the nearest first. On one machine, a client without a picture that joined The Golden Line, with 50 ms there and back added, had answered for all 2,265 entities after 0.33 s and for those near the player after 0.15 s; before, it took four seconds with no delay at all ([#1445](https://github.com/Rawframe-Project/rawframe-engine/pull/1445)). The loading picture stands until they are there, ten seconds at the most ([#1423](https://github.com/Rawframe-Project/rawframe-engine/pull/1423)).
- **Breaking:** a component that the server takes off an entity goes on every client too. It stayed there before ([#1289](https://github.com/Rawframe-Project/rawframe-engine/pull/1289)).
- **Breaking:** a command is played in the tick it names, up to 32 ticks early, so fewer are lost after a hitch. The server's `inputsStale` is gone; `inputsHeld` and `inputsNeutral` count the ticks without a command ([#1316](https://github.com/Rawframe-Project/rawframe-engine/pull/1316)).
- **Breaking:** `render.device = any` no longer draws on the processor where a graphics card refuses: the player is told and the game ends. `render.device = software` draws on it as before ([#1319](https://github.com/Rawframe-Project/rawframe-engine/pull/1319)).
- **Breaking:** an exported game runs once at a time from its folder, and a second start brings its window forward. It plays on a free port unless it was exported with `--port` or its server keeps a save, and no longer writes `fingerprint` into its folder ([#1296](https://github.com/Rawframe-Project/rawframe-engine/pull/1296)).
- **Breaking:** 3D bodies on a plain ball joint or hinge move a little differently, and such a joint with a `breakForce` or `breakTorque` breaks at another load ([#1288](https://github.com/Rawframe-Project/rawframe-engine/pull/1288)). In 2D, capsules, segments and corners that meet end to end touch within 2 cm, and no longer up to 20 cm early or never ([#1345](https://github.com/Rawframe-Project/rawframe-engine/pull/1345)). A checkpoint of 0.12.0 still loads, and its bodies start from their components.
- **Breaking:** refused where it was let through before:
  - when cooking: a material that samples a texture no line of the game names ([#1360](https://github.com/Rawframe-Project/rawframe-engine/pull/1360)), a streamed sound that is not cooked as Opus ([#1295](https://github.com/Rawframe-Project/rawframe-engine/pull/1295)), a program that no server can start ([#1379](https://github.com/Rawframe-Project/rawframe-engine/pull/1379));
  - when loading: a `present` or `frame` system over a component that no client has ([#1308](https://github.com/Rawframe-Project/rawframe-engine/pull/1308));
  - at a server's start: a second server on the same save. Servers that share a `save.directory` each need a `save.slot` of their own ([#1340](https://github.com/Rawframe-Project/rawframe-engine/pull/1340));
  - at a client's start: `render.capture` or `render.stream` beside `render.read_every = 0` ([#1346](https://github.com/Rawframe-Project/rawframe-engine/pull/1346));
  - as a client joins: datagrams too small for one of the game's components ([#1382](https://github.com/Rawframe-Project/rawframe-engine/pull/1382));
  - in a World: a joint with a field that is no finite number ([#1293](https://github.com/Rawframe-Project/rawframe-engine/pull/1293), [#1302](https://github.com/Rawframe-Project/rawframe-engine/pull/1302)).
- **Breaking:** `overlapCircle` and `overlapSphere` cost a system 64 steps of its fuel for each shape they find ([#1243](https://github.com/Rawframe-Project/rawframe-engine/pull/1243)).
- **Breaking:** Kest refuses some programs that compiled before ([#1482](https://github.com/Rawframe-Project/rawframe-engine/pull/1482)):
  - `K0329`: a generic function that calls a name shared by a generic function and others with a value of its own type, where both spell their type name alike. Write the calling function for the types it is used with, or hand it the function. A new name for the generic runs the generic instead, which is another answer;
  - `K0378`: a generic function that asks for more than 256 copies of itself;
  - `K0502`: a program of more than 65,536 functions, or with values of more types than that.
- **Breaking:** a `match` with more than 33 arms in Kest runs one arm, the right one. It could run a second before, and nothing said so ([#1365](https://github.com/Rawframe-Project/rawframe-engine/pull/1365)). A `kest.project` that names its profile says `kest-det 14` now.
- **Exports:** `rawframe-export` stops where a program it lays out has no `.licenses.txt` beside it. If you name programs with `--server` or `--client`, copy those files too ([#1371](https://github.com/Rawframe-Project/rawframe-engine/pull/1371)).
- **Faster,** measured with The Golden Line at 1920 by 1080, each on one machine:
  - A first start with a driver that has not seen the game's shaders waits only for those its first picture shows. On an RTX 5080, beside other work, that picture was whole after 3.0 to 3.8 s instead of 8.3 to 9.3 with twelve threads, and after 7.9 to 9.8 instead of 14.9 to 16.6 with six ([#1373](https://github.com/Rawframe-Project/rawframe-engine/pull/1373)).
  - Shaders that only draw use quicker math on a Mac with Apple's own graphics, from macOS 15 on: 39 to 51 % less time a picture on an M5 Pro ([#1315](https://github.com/Rawframe-Project/rawframe-engine/pull/1315)). Its pictures overlap again too ([#1271](https://github.com/Rawframe-Project/rawframe-engine/pull/1271)).
  - A mesh is drawn by the pieces of it that are seen, each as fine as its distance asks: another 8 to 14 % less time a picture on the same M5 Pro ([#1323](https://github.com/Rawframe-Project/rawframe-engine/pull/1323)). It was not timed on other cards.
  - The server's process holds only what is solid of its meshes: 287 to 293 MB on Windows with nobody on it, where it held 744 to 749 ([#1448](https://github.com/Rawframe-Project/rawframe-engine/pull/1448), [#1451](https://github.com/Rawframe-Project/rawframe-engine/pull/1451)). The client holds no second copy of its ground, 183 MB less there, on a Radeon that shares the computer's memory ([#1463](https://github.com/Rawframe-Project/rawframe-engine/pull/1463)).
- **QUIC on Linux** uses one processor unless `network.quic.processors` says otherwise, as Windows and the Mac did all along. A large server wants more ([#1383](https://github.com/Rawframe-Project/rawframe-engine/pull/1383)).
- **A game that is played at home** goes slower on an overloaded computer, where it ended itself after 30 seconds ([#1337](https://github.com/Rawframe-Project/rawframe-engine/pull/1337)).
- **A picture's part that fails** costs that part and no longer the game ([#1244](https://github.com/Rawframe-Project/rawframe-engine/pull/1244)). Export again for it.

### Fixed

- **Sound:** no click where a loop begins in the middle of its wave, where an effect is bypassed, or where a sound goes behind a wall ([#1344](https://github.com/Rawframe-Project/rawframe-engine/pull/1344), [#1374](https://github.com/Rawframe-Project/rawframe-engine/pull/1374), [#1403](https://github.com/Rawframe-Project/rawframe-engine/pull/1403)). What hides a sound eases over a tenth of a second ([#1414](https://github.com/Rawframe-Project/rawframe-engine/pull/1414)), and a sound with `"occlusion": "volume"` fades as it goes behind an edge ([#1459](https://github.com/Rawframe-Project/rawframe-engine/pull/1459)). Sounds played at another pitch are clearer ([#1417](https://github.com/Rawframe-Project/rawframe-engine/pull/1417)), a respawn no longer bends their pitch ([#1422](https://github.com/Rawframe-Project/rawframe-engine/pull/1422)), and one broken sample no longer spoils an effect for good ([#1433](https://github.com/Rawframe-Project/rawframe-engine/pull/1433)). A sound that finds no room, or cannot be read, goes unheard alone ([#1285](https://github.com/Rawframe-Project/rawframe-engine/pull/1285)).
- **Windows' firewall** no longer asks at the first start of a game that is played alone ([#1428](https://github.com/Rawframe-Project/rawframe-engine/pull/1428)).
- **Smoke and effects:** an emitter that comes back into view is in full flow at once ([#1411](https://github.com/Rawframe-Project/rawframe-engine/pull/1411), [#1424](https://github.com/Rawframe-Project/rawframe-engine/pull/1424)), and an effect with `warmup` is warmed up along the way it goes ([#1264](https://github.com/Rawframe-Project/rawframe-engine/pull/1264)).
- **Rooms and lamps:** a room keeps its picture until its next one is there, and does not turn dark between ([#1334](https://github.com/Rawframe-Project/rawframe-engine/pull/1334)). A lamp's soft shade goes with what casts it ([#1355](https://github.com/Rawframe-Project/rawframe-engine/pull/1355)). The first picture has the right exposure ([#1276](https://github.com/Rawframe-Project/rawframe-engine/pull/1276)). A game that starts with a plane mirror in view, and in it a room that lies behind the eye, ends its loading: it could keep its loading picture for as long as it ran ([#1484](https://github.com/Rawframe-Project/rawframe-engine/pull/1484)).
- **Phones:** pictures inside a model are cooked in a form the phone reads. A phone without BC7 drew such models white ([#1375](https://github.com/Rawframe-Project/rawframe-engine/pull/1375)).
- **Servers:** a server that never ticked writes no save back over a newer one ([#1314](https://github.com/Rawframe-Project/rawframe-engine/pull/1314)). It stops within a second of players who went silent, without a false warning ([#1418](https://github.com/Rawframe-Project/rawframe-engine/pull/1418), [#1438](https://github.com/Rawframe-Project/rawframe-engine/pull/1438)). A game with an `admission` line starts whatever its program asks the engine for ([#1402](https://github.com/Rawframe-Project/rawframe-engine/pull/1402)).
- **Graphics cards:** a card whose driver refuses a small program that no game here needs opens all the same, as one GeForce RTX 2060 did not ([#1332](https://github.com/Rawframe-Project/rawframe-engine/pull/1332)). A device also asks for far fewer descriptors, so one whose driver allows few should open too ([#1468](https://github.com/Rawframe-Project/rawframe-engine/pull/1468)).
- **Players:** a change of a value that a client predicts goes twice, so a lost datagram costs one correction and not one for each state ([#1333](https://github.com/Rawframe-Project/rawframe-engine/pull/1333)).
- **Joints:** a joint that found no room, or whose bodies stood wrong for it, is made as soon as it can be ([#1310](https://github.com/Rawframe-Project/rawframe-engine/pull/1310)).
- **Cooking:** a cook without fitting shader tools says what is missing and stops ([#1284](https://github.com/Rawframe-Project/rawframe-engine/pull/1284), [#1294](https://github.com/Rawframe-Project/rawframe-engine/pull/1294)). It ends with an error where a file it names is gone ([#1366](https://github.com/Rawframe-Project/rawframe-engine/pull/1366), [#1377](https://github.com/Rawframe-Project/rawframe-engine/pull/1377)), and leaves nothing behind when it is killed ([#1352](https://github.com/Rawframe-Project/rawframe-engine/pull/1352)). A line that names a missing function is told with the system's name ([#1320](https://github.com/Rawframe-Project/rawframe-engine/pull/1320)).
- **Studio:** letting go of the mouse no longer changes something else than what was held, in the Hierarchy or a clip ([#1350](https://github.com/Rawframe-Project/rawframe-engine/pull/1350)). Studio is packaged whole on a Mac ([#1342](https://github.com/Rawframe-Project/rawframe-engine/pull/1342)). Tools no longer lose the link to a game that answers quickly, or the last record they sent ([#1287](https://github.com/Rawframe-Project/rawframe-engine/pull/1287), [#1357](https://github.com/Rawframe-Project/rawframe-engine/pull/1357)).
- **Screen readers** are given a game's UI once its loading is gone, so they name no button that takes no press yet ([#1429](https://github.com/Rawframe-Project/rawframe-engine/pull/1429)).

### Known limits

- **On a Mac's own screen** the engine's window has not been seen since 0.12.0 changed how pictures are handed over. What was built, tested and timed there ran without one. Resizing it, minimizing it and the whole screen are what to look at first, and the launcher's messages have not been opened there either ([#1378](https://github.com/Rawframe-Project/rawframe-engine/pull/1378)).
- **On a Mac that nobody is logged in to,** a client that draws without a window waits for ever and says nothing ([#1269](https://github.com/Rawframe-Project/rawframe-engine/issues/1269)).
- **iOS** is built and played in the simulator only, which has no graphics device: what it draws was not seen, there or on a phone.
- **What hangs on something else** is still sent part by part. A train of a few hundred parts takes more than a player's default budget, so its parts are shown at moments of their own. The log now says so. Raise `replication.egress_bytes_per_second` until a coming version sends the carrier alone.
- **A narrow line** cannot be tried by a setting. The settings for trials delay and lose what is sent, and hold it to no number of bytes a second ([#1455](https://github.com/Rawframe-Project/rawframe-engine/issues/1455)).

### Libraries

Kest 0.27.0 ([#1482](https://github.com/Rawframe-Project/rawframe-engine/pull/1482)), Maul 2D 1.13.2 ([#1452](https://github.com/Rawframe-Project/rawframe-engine/pull/1452)), Maul 3D 1.14.3 ([#1302](https://github.com/Rawframe-Project/rawframe-engine/pull/1302)), Maul Audio 0.11.0 ([#1459](https://github.com/Rawframe-Project/rawframe-engine/pull/1459)), Maul Nav 1.8.1 ([#1400](https://github.com/Rawframe-Project/rawframe-engine/pull/1400)), Maul RHI 0.51.2 ([#1468](https://github.com/Rawframe-Project/rawframe-engine/pull/1468)), Maul Tween 1.4.0 and Maul Unicode 1.3.9 ([#1439](https://github.com/Rawframe-Project/rawframe-engine/pull/1439)), Maul UI 1.4.0 ([#1349](https://github.com/Rawframe-Project/rawframe-engine/pull/1349)), Maul Window 0.18.1 ([#1461](https://github.com/Rawframe-Project/rawframe-engine/pull/1461)).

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
