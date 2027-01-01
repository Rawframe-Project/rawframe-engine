# Exporting

`rawframe-export` makes a game into something players run: a native folder, a website, or a phone package, each with its dedicated server. It cooks the game, packs it into a signed Build, installs it, and copies the programs beside it, writing `export.receipt` with every file's SHA-256. How it works is in [packaging](../internals/packaging.md).

```sh
rawframe-export <game directory> <output directory> [options]
```

The game is `<directory name>.game` unless `--game` names it. The tools (`rawframe-cook`, `rawframe-build`, `rawframe-server`, `rawframe-client`, `rawframe-play`) are found beside `rawframe-export` unless `--tools <directory>` or `--cook`, `--build`, `--server`, `--client` and `--play` name them. The programs a player gets come from `player/` beside the tools where the package has it: the shipping build, without what serves development alone. The output directory must not exist or be empty.

**Before you give a game away,** look at where its programs come from. Those of a Studio package are ready. From a build tree of your own, build a shipping preset (`clang-shipping`, `windows-shipping`) and name its programs with `--server`, `--client` and `--play`. A development program on Linux or a Mac holds the folders it was built in: run `strip -S` on those three programs before you export, not on the export, whose receipt lists each file's SHA-256.

**What your players need:** on an x86-64 computer, Windows, Linux or a server alike, a processor with AVX2 and FMA. Say it where you offer the game. A player whose processor lacks them is told so in their language as they start the game.

## A native folder

The default. Running the folder's launcher, named after the game, starts the game's server on this machine's loopback and, beside it, a client that shows its loading screen until the server listens and then joins it, pinned to the certificate the server makes. When either ends with an error, a box of the system's tells the player so in their language, and where its log is, if they started the game with no terminal to read (`play.says` in `play.conf`; a Linux without zenity or kdialog shows a plain box). Where the client has told the player itself, as when no graphics card can be used, the launcher adds no second one. Each start takes a port nothing holds; `--port` names one instead, and a game whose server keeps a save (`save.directory`) stays on the one in `server.conf` and `client.conf`, so two servers never write one save. A game runs once at a time from its folder, where its settings and logs lie: a second start brings the first one's window forward on Windows, and says that the game is running elsewhere. To play two at once, copy the folder, and give the copy of a game with a save another port in both files. `--title` sets the title of the window, or of a web export's page, and `--icon <image>` its icon (else the game's own `icon.png`).

## Signing

Without a key, the export makes one for this export alone and deletes its secret once the Build is signed. To sign as a publisher, make a key once and keep its secret:

```sh
rawframe-build key <publisher> <directory>     # writes <kid>.key, the secret, and <publisher>.keys
rawframe-export games/mygame out/mygame --key <directory>/<kid>.key --publisher <publisher>
```

The folder's library pins the publisher's key set; the client plays only Builds signed by it.

## The web

```sh
rawframe-export games/mygame out/mygame-web --target web
```

The folder holds `web/`, a static site, and `server/`, its dedicated server. Serve `web/` as it is from any static file server, and run on the same host:

```sh
server/rawframe-server --config server/server.conf
```

It listens for browsers over WebTransport on every address at the port, and writes the fingerprint of the certificate it makes into `web/`, where the page reads it. A browser trusts such a certificate for at most fourteen days, so the server makes a new one a day before its own ends and writes the new fingerprint: a page loaded after that pins the new one, while players already in keep playing. To use a certificate for the host's name instead, set `network.quic.certificate_file` and `network.quic.private_key_file` in place of `network.quic.self_signed`, and drop `network.quic.fingerprint_file`.

The web client and its page files are found under `<tools>/web/` unless named (`--web-client`, `--maul-window`, `--maul-rhi`, `--maul-ui`, `--page`).

## Android and iOS

- `--target android --address <host>` packs the game for Android: `android/game/` is what the client's package carries, pinned to a server identity made once, and `server/` the server a phone reaches at `--address`. With `--android-client <librawframe_client.so> --packager tools/android_apk.sh` the export makes the package itself; with `--android-keystore` and `--android-key-alias` it signs a release package, reading the keystore's password from `RAWFRAME_ANDROID_KEYSTORE_PASSWORD`.
- `--target ios --address <host>` does the same for iOS; with `--ios-client <rawframe-client.app>` it makes the application, for the simulator.

## Licenses

Every export has a `LICENSES.txt`, and a website, a phone's package and the folder of their server hold it too. It says that the game was built with Rawframe, which [the engine's license](../../LICENSE) asks of every game given to players, and has the license text of each library in the programs exported. The `README.txt` of a native folder says the first as well.

**On a phone and on the web your game says it itself,** in its credits or its menu, with the line "Built with Rawframe" and the address: the license asks that players can see it, and they see no file inside a package or on a server.

A phone's folder made without the client (`--android-client`, `--ios-client`) lacks the texts of what the client holds. The export says so, and its `LICENSES.txt` names the file to add as you pack the client.

What the game brings itself is yours to list. Write each font, sound, model and piece of code you did not make into a text file, with the license it asks you to pass on, and name it in the game's description:

```
notices notices.txt
```

The export puts that text first, before the libraries. The set of measured ears a game offers on [headphones](audio.md#headphones) needs no line there: the export takes its license from the set itself.

## The picture

A native client reads its settings from `client.conf` beside it, and a phone's from `game/client.conf`. They stand over what the game [sets for itself](game-description.md#settings-of-the-games-own). These lines set how the 3D scene is drawn; a value out of range stops the client with a record naming it.

| Setting | Meaning |
|---|---|
| `scene.quality` | Which of their qualities the game's materials are drawn at: `low`, `medium`, or `high` (the default). |
| `scene.anti_aliasing`, `scene.msaa_samples` | `taa` (the default), `fxaa`, `msaa`, or `off`; multisampling takes 2 or 4 (the default) samples. What a rough `Mirror` shows is smoothest with `taa`. |
| `scene.shadow_cascades`, `scene.shadow_side`, `scene.shadow_distance` | The sun's shadows: 0 to 4 cascades (4), each 64 to 4,096 texels a side (1,024), reaching 1 to 10,000 meters (100) unless the game says how far (`rawframe.model.SunShadows`). |
| `scene.shadow_filter` | How shadow edges are filtered: `hardware`, `soft` (the default), or `contact_hardening`. |
| `scene.light_shadow_side` | The point and spot lights' shadow atlas: a power of two from 64 to 8,192 texels (2,048), or 0 for none. At 2,048 it holds 42 point lamps of the least detail; a larger one holds more, and finer ones. At most 64 lamps of a view cast. Past either, those that light the least of the picture cast no shadow. |
| `scene.render_scale_percent` | Each view drawn at this many hundredths of its pixels each way and scaled to fit, 25 to 100 (100). |
| `scene.render_scale_least_percent` | How far the scale may fall while the device cannot keep up, 25 to `scene.render_scale_percent` (the same, so it never falls); an exported game sets 50. |
| `scene.texture_budget_mib` | The megabytes the materials' textures may take in memory, 16 to 65,536 (1,024), and at most as many again for each picture the World names, as the sky's or a probe's; the graphics device holds as much as all of them. A texture past them is drawn white, and the client's log names it. A game exported for the web or a phone sets 256. |
| `scene.width`, `scene.height` | The picture's size until a window gives one, 1 to 65,536 pixels (1,280 by 720). |
| `scene.debug_channels` | Which channels of what the game's present systems draw with `rawframe.debug` are shown, bit n for channel n (all 32). Development builds only. |
| `scene.debug_layers` | Debug layers drawn over the running game, words apart by spaces: `colliders` (each 3D body's shape, colored by how it moves, and its hardest contact), `lights` (each light's reach), `grid` (the ground's grid about the camera). None by default; development builds only. |
| `scene.client` | In a process holding several clients, the one whose World is drawn; a game showing several local players by its layout names none. |
| `window.background` | What the window shows until the game's loading is drawn, some half a second: `#rrggbb`. The export writes the ground of the game's [loading picture](ui.md#a-loading-picture-of-the-games-own), so give that the color its picture has on average and the one goes over into the other. Without the line it is black. Wayland opens the window with the first picture, and on Android the application's theme decides. |
| `render.loading_screen` | Whether a plain screen with a bar covers the game until its first whole picture ([the page about it](ui.md#while-the-game-loads)): `true` (the default) or `false`. |
| `render.device` | What may draw: `hardware`, a graphics card alone; `any`, the processor too, where there is no graphics card or none that can show pictures in the window, as in a virtual machine or on a remote screen, a picture or two a second in a large game; `software`, the processor alone, also beside a card that cannot be used. An exported game has `any`. Where the processor draws without being asked for, the log's `device_ready` is a warning. |
| `render.adapter` | Which graphics card draws, on a machine with several: a part of its name, in capitals or not, such as `radeon` or `5080`. Without it, a card with memory of its own goes before one beside the processor, except where the player chose the other for the game in Windows' graphics settings: that choice counts. A game or a tool that must have one card whatever is set there names it with this line. All cards are looked at only where this line names one, which takes longer, or where the usual one does not start: the log's `device_ready` record names those that were found. A name that fits none is told there as `adapter_not_found`, and the game starts with the usual one. A card that does not start is told as `adapter_refused`, and the next one draws and never the processor. Of two cards with one name, the first is taken. A headset's runtime chooses for itself. |
| `render.unavailable_says` | Whether the client says in a box of the system's, in the player's language, that no graphics card could be used, or that the card stopped drawing, and ends. It names the card and tells apart whether its driver is too old, with the version and the site of the card's maker, whether that or the card is, whether another card is needed, or that the reason is not known. Of several cards it names the one that is mended the most easily. The log has every card that is left out, its driver and what it lacks (`false`; an exported game has `true`). |
| `render.unavailable_log` | The log's file, which that box names. An exported game names `client.log`. |
| `render.frames_in_flight` | How many frames the graphics device may have at a time, 1 or 2 (2). With 2 the next frame is made while the device still draws the last, so a busy processor and a busy device do not wait for each other; a picture is then seen up to one frame later when the device is the slower one. With 1 the delay is the least. A headset always has 1. |
| `host.drawing_beside` | Whether a frame is drawn on a thread of its own while the next tick runs (`true` where the processor runs three threads or more). More frames where the processor is the bound; there, a frame may show input a little later. A phone and a browser draw in one row whatever it says. |
| `render.submitting_beside` | Whether a finished frame is handed to the graphics device on a thread of its own while the next one is begun (`true` where the processor runs three threads or more). More frames where the processor is the bound; a frame is seen no later for it. A phone, a browser and a headset hand it over in one row whatever it says. |
| `timeline.file` | A file in which what each thread did last is written as the program ends, for finding what a slow frame waited for: [how to read it](../operations/debugging.md#what-a-frame-waited-for). Without it nothing is recorded. It holds the names of the engine's and the game's parts and times, and nothing of the machine or the player. |
| `timeline.seconds` | How many seconds before the end that file holds, 1 to 60 (5), with the stop itself after them. |
| `timeline.longer_than_ms` | Where a picture or a tick of the World takes longer than so many milliseconds, up to 60,000, what led to it is written at once beside that file, as `<name>-long-1` and so on: the first eight of a run, no two within `timeline.seconds`. Nought (the default) writes none. |
| `render.frame_transfer_mib` | The megabytes one frame may upload to the graphics device and read back from it, 16 (the default) to 256; what is past 16 of the uploads goes to the UI's images, and the device keeps as many again for each frame in flight. Studio and the client it shows in its viewport ask for 48, so the viewport's picture is drawn, read back and shown at the window's own pixels. `rawframe-bake` asks for 48 as well, which bakes a room's sides at up to 2560 by 1440. |
| `render.leave_out_parts` | Whether the game goes on without a part of its picture that fails on the player's graphics device, such as its bloom or a mirror (`false`; an exported game has `true`). The log names the part once, as `part_left_out`, and it is tried again after a minute, three times in all. With `false` the game ends, which shows the fault in a test. |
| `render.pipeline_cache` | A file where the graphics driver's compiled pipelines are kept from one run to the next, so the next builds them sooner; read as the device opens and written as the client ends. One damaged, past 64 MiB, or from another driver, graphics card or engine version is not used and is written anew. An exported native game keeps `pipelines.cache` beside the client. |
| `scene.pipeline_states` | A file where the effects the game's views wanted (ambient occlusion, bloom, multisampling and the others) are kept from one run to the next, so the next asks for their pipelines while the game loads rather than on the frame that first shows each. Written as the client ends; one that is not as the client writes it is not used and is written anew. An exported native game keeps `pipelines.states` beside the client. |

## Updates

A folder can follow a release channel, so players get new versions of the game without exporting again:

```sh
rawframe-build release <mirror> <composition record> <version> stable <key>   # publish a Release and point stable at it
rawframe-build point <mirror> <subject> stable <release> <key>                 # point a channel at another Release, for its engine's folders; an older one rolls back
rawframe-export games/mygame out/mygame --follow <origin> [--channel beta]
```

The launcher of a following folder runs `rawframe-install follow` before each play: it checks the channel, verifies every record against the publisher's pinned keys, refuses a replayed pointer, and installs the Release's Composition, fetching only the chunks it lacks. The origin is a mirror directory or an `http` or `https` URL; `--authorities <PEM file>` trusts other certificate authorities than the system's. Nothing an origin serves is trusted until it verifies.

**A new version of the engine needs a new export.** What a folder fetches is the game: its content, programs and settings. The server, the client and the launcher stay those it was exported with. So one channel holds a game for each engine version, and a folder goes on getting the newest that its own engine built. Where the channel has a game of a newer engine, the launcher tells the player to download the game again, once for each new version, and plays the one that is there. Give the new folder where players got the first.

Folders exported with 0.14.0 or before know the channel's first pointer alone, which stays with the engine that made it: they go on getting what that built. `rawframe-build point ... --everyone` moves it to a game of another engine, which they take and may not start.

Nothing clears a mirror. Whoever does it by hand keeps what every pointer under `channels/` names.
