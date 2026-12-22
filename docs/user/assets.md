# Assets

Pictures, meshes, sounds, fonts and documents live as ordinary files beside the game description. Each has a sidecar, and the cook turns them into what a game reads. How it works is in [content](../internals/content.md).

## Sidecars

Every source file has a sidecar, `<file>.rfmeta`, naming the resource it becomes and the importer that makes it:

```json
{
  "schema": 1,
  "resourceId": "2cf4e6afa86830492ee14a9e8067986a",
  "importer": "rawframe.texture",
  "settings": { "exact": true }
}
```

The resource's identity stays the same when the file is renamed or moved, so nothing that names it breaks. A file that holds several things (the meshes and materials of a glTF, the clips of an animation) maps each to a resource of its own; `rawframe-cook --map <sources> [<source>]` gives every unmapped one a new identity and writes the sidecar. Never copy a sidecar to a new file without giving it a new identity: two sidecars claiming one resource are an error.

## Kinds

| Source | Importer | Becomes |
|---|---|---|
| PNG, JPEG, BMP, TGA, Radiance `.hdr` | `rawframe.texture` | A texture in linear light, kept exact (`exact`) or block-compressed for the cook's target (below), with its smaller levels |
| glTF (`.gltf`, `.glb`) | `rawframe.mesh` | Meshes, with skins; `rawframe-animation from-gltf` writes its animations as documents |
| WAVE, Ogg Vorbis, MP3 | `rawframe.audio` | A short-form clip or Opus, as the sidecar's `tier` says |
| TrueType, OpenType | `rawframe.font` | The font, rebuilt by the OpenType Sanitizer; WOFF is refused |
| `*.rfmaterial` | `rawframe.material` | A material ([materials](../internals/materials.md)) |
| `*.rfanim` | `rawframe.animation` | A skeleton, clip, graph or mask |
| `*.scene` | `rawframe.scene` | A scene |
| `*.terrain` | `rawframe.terrain` | A ground ([terrains](#terrains)), drawn and collided with as a mesh |
| blockouts, tilemaps, scatters, sequences | their own importers | Meshes, tiles, placements and timelines |
| `*.strings`, `*.translations` | `rawframe.text` | String tables and translations |
| `kest.project` and its `.kest` sources | `rawframe.kest` | The compiled program |
| `*.game` | `rawframe.game` | The game, with everything it names |

A material that needs a shader of its own is compiled through the shader toolchain (see [development setup](../operations/development.md#toolchain)); without it, that material is refused and everything else cooks.

## Terrains

A terrain document is a ground as text: heights on a grid, how much of each layer covers it, and the cells it leaves open. The game's `mesh` line names it like any mesh.

```
terrain 2
grid 4 3
cell 2
beside east valley.terrain
layer grass a1e844c906888b94
layer rock d42b8d7ca0f22201
heights
0 0 0.5 1
0 0.25 1 1.5
0 0.5 1.5 2
weights rock
00004080
000080ff
000080ff
holes
001
000
```

| Line | Meaning |
|---|---|
| `grid <columns> <rows>` | The samples along +X and along +Z, 2 to 255 each way. The first sample is at the entity's origin. |
| `cell <m>` | The meters between samples, 0.001 to 100; one unless given. |
| `beside <west\|east\|north\|south> <file>` | The terrain that goes on past that side (west is -X, north is -Z), beside this one. The cook refuses two edges that differ in length, or in height by more than a millimeter, and lights both sides of the seam alike. The two may have cells of different sizes. |
| `layer <name> <16 hex digits>` | A layer and the game's material it is drawn with, at most 16. |
| `heights` | A row of heights in meters for each row of samples, to the millimeter, within 10 km. |
| `weights <layer>` | How much of each sample the layer covers, two hex digits a sample, `ff` for all of it. For any layer but the first, in the layers' order; the first covers what the others leave. |
| `holes` | A row of digits for each row of cells: `1` leaves the cell open, `0` is ground. |

Today a cell is drawn with the one layer that covers most of it; the weights are not blended in the picture yet. A ground larger than one grid is several terrains side by side, each on an entity of its own.

A document that begins `terrain 1` is no longer read. Its `layers` part named one layer a cell; write `terrain 2`, and a `weights` part for each layer but the first in its place.

## Cooking

```sh
rawframe-cook [--target <profile>] <game directory> <output> [<cache>]
```

The target profile says what the artifacts run on, and a texture not kept exact is block-compressed for it:

| Target | Texture block form |
|---|---|
| `any` (the default), `desktop`, `web` | BC7 |
| `android`, `ios` | ASTC 4x4 |
| `android-etc2`, for phones without ASTC | ETC2 with EAC alpha |

`rawframe-export` cooks for its own target: `android` and `ios` for a phone, `web` for a browser, `desktop` otherwise. A device that cannot sample a texture's form draws it as nothing and says so (`scene_texture_refused`).

The cook reads every sidecar under the directory, runs each source's importer, and writes the artifacts, a `content.manifest` and a `cook.receipt` into the output, only when nothing failed. Each source is cooked twice and the results compared, so a cook that is not reproducible is caught. The cache keeps what earlier cooks made: an unchanged source, with every file it read unchanged, is not cooked again. A stopped cook publishes nothing.

Each source that fails is one line on the error output: `rawframe-cook: <file>: <place>: <why>`. The place is the field in a sidecar (`$.settings.color`), or the entity by its id, the component and the field in a scene (`entities[<id>].game.body.height`), and the reason says what was expected (`write 1, not 1.0`). A game whose program does not compile names the first diagnostic with its file, line and column (`game/` is the directory of the description), and everything the compiler said follows, indented.

You rarely run the cook yourself: `rawframe-export` cooks, and in development a server or client reads sources directly from the game directory. A recooked texture or sound reaches a running game at its new revision.

## Naming assets in a game

The game description names each asset by a 16-digit identity components use for it (`texture <id> <file>`, `mesh <id> <file>`, `sound <id> <file>`; see [the game description](game-description.md#assets)), and a component field holds that identity. A `field <component> <field> asset <kind>` line tells editors and agents which kind of asset the field holds.
