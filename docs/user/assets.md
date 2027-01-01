# Assets

Pictures, meshes, sounds, fonts and documents live as ordinary files beside the game description. Each has a sidecar, and the cook turns them into what a game reads. A text file may end its lines with LF or CRLF, as your version control gives them: the game is the same, and players with either can play together. How it works is in [content](../internals/content.md).

## Sidecars

Every source file has a sidecar, `<file>.rfmeta`, naming the resource it becomes and the importer that makes it:

```json
{
  "schema": 1,
  "resourceId": "2cf4e6afa86830492ee14a9e8067986a",
  "importer": "rawframe.texture",
  "settings": {
    "exact": true
  }
}
```

A sidecar has one written form, as above: two spaces a level, a field or a list's entry a line. Any other is refused.

The resource's identity stays the same when the file is renamed or moved, so nothing that names it breaks. A file that holds several things (the meshes and materials of a glTF, the clips of an animation) maps each to a resource of its own; `rawframe-cook --map <sources> [<source>]` gives every unmapped one a new identity and writes the sidecar. Never copy a sidecar to a new file without giving it a new identity: two sidecars claiming one resource are an error.

## Kinds

| Source | Importer | Becomes |
|---|---|---|
| PNG, JPEG, BMP, TGA, Radiance `.hdr` | `rawframe.texture` | A texture in linear light, kept exact (`exact`) or block-compressed for the cook's target (below), with its smaller levels |
| glTF (`.gltf`, `.glb`) | `rawframe.mesh` | [Meshes](#meshes), with skins; `rawframe-animation from-gltf` writes its animations as documents |
| HRTF sets (`.maudhrtf`) | `rawframe.hrtf` | What [headphones](audio.md#headphones) hear a place by, as it is |
| WAVE, Ogg Vorbis, MP3 | `rawframe.audio` | A short-form clip or Opus, as the sidecar's `tier` says, and with `"analyze": true`, its `tempo` stated or not, its analysis, the subasset `analysis/sound` ([audio](audio.md#beats-and-loudness)) |
| TrueType, OpenType | `rawframe.font` | The font, rebuilt by the OpenType Sanitizer; WOFF is refused |
| `*.rfmaterial` | `rawframe.material` | A material ([materials](../internals/materials.md)) |
| `*.rfanim` | `rawframe.animation` | A skeleton, clip, graph or mask |
| `*.scene` | `rawframe.scene` | A scene |
| `*.terrain` | `rawframe.terrain` | A ground ([terrains](#terrains)), drawn as a mesh and collided with as a height field of the same triangles |
| `*.rfvfx` | `rawframe.vfx` | A [visual effect](#visual-effects): emitters of particles played together |
| `*.cover` | `rawframe.cover` | What grows on the grounds ([covers](#covers)), checked and kept as written |
| `*.volume` | `rawframe.light_volume` | A room lit by place ([light volumes](#light-volumes)): what each place in it sees past the glTFs it names |
| blockouts, tilemaps, scatters, sequences | their own importers | Meshes, tiles, placements and timelines |
| `*.strings`, `*.translations` | `rawframe.text` | String tables and translations |
| `kest.project` and its `.kest` sources | `rawframe.kest` | The compiled program |
| `*.game` | `rawframe.game` | The game, with everything it names |

A material that needs a shader of its own is compiled through the shader toolchain (see [development setup](../operations/development.md#toolchain)); without it, that material is refused and everything else cooks.

A material samples a texture by the 16 digits of the game's `texture`, `rendertexture` or `groundtexture` line, or a picture inside a model by the first 16 digits of the resource that the model's sidecar gives it. The cook refuses a game with a material whose texture none of its lines brings, and says every such material and texture.

## Meshes

A glTF's default scene cooks into one mesh, a part a primitive. It keeps positions, `NORMAL` and `TEXCOORD_0` where every primitive has them (without normals the faces give them), one skin of four bones a vertex, and `COLOR_0`; a primitive without `COLOR_0` beside one that has it is white.

A glTF is refused, with an error that names the reason, if its text is not JSON or has more than 128 objects and arrays inside one another, if a node has more than 1023 nodes above it, or if the indices of a sparse accessor do not rise. One file may have at most 2^30 indices. Its images may take at most four times the bytes of its buffers and of the images' own files, and the values that its animations read at most four times the bytes of its buffers. Up to 64 MiB of either is always taken.

A glTF gives `COLOR_0` in linear light. The cook keeps it as sRGB bytes, as a color picker shows a color, so a picked one comes back exactly and dark ones do not band; opacity is kept as it is. Every material of the mesh is multiplied by it, in linear light, and by its opacity where it blends or is masked; a graph reads it with the model's own color in a `rawframe/vertex_color@1` node. Numbers that are no color, such as masks, wetness or bending, belong in values of their own instead: in `COLOR_0` they stay in place but get coarser towards 1, in steps of almost a hundredth.

Up to two attributes of the glTF's own, four numbers a vertex, come along when the sidecar names them. The first named is the mesh's first set of values, the second its second, and a primitive without one that is named is refused:

```json
  "settings": {
    "values": [
      "_LIGHT",
      "_WIND"
    ]
  }
```

A material's graph reads a set in a `rawframe/vertex_values@1` node: its four numbers as `values`, or the first three as a `color` in linear light, of the first set, or of the second with `"set": 1`. It works where a pixel is colored and where a vertex is moved. A mesh without the set gives noughts, so one material can serve both.

Each number is kept as a 16-bit float: exact to about one part in two thousand, 65,504 at most.

A `rawframe/from_vertex@1` node works its input out once a vertex and hands it to the pixels: a float, a vector or a color, evenly between a triangle's vertices, or the same all over it with `"flat": true`. Use it where a pixel wants something of its whole model, such as where it stands (`rawframe/transform@1` from the `object` space): a material whose pixels read the model's space themselves has 48 bytes a vertex handed there, which costs most on a phone or a Mac and with many small triangles, as grass has. A material has four numbers each way. The input is worked out for the vertex as the mesh has it, before the material moves it. A normal handed on so is no longer of unit length between the vertices, and is not turned about on the back of a two-sided face: normalize it, and turn it yourself, or read `rawframe/world_normal@1` at the pixel.

A face is seen from its front alone, the side its corners go round counterclockwise. What is seen from both sides, as a leaf, a cloth or a sheet of paper, says so in its material: `"double_sided": true` in the `states` of a `*.rfmaterial`, or `doubleSided` in the glTF. A model without a material is seen from the front: give it one to show its backs. A model with a negative scale is mirrored and shows the same faces as before; a single joint of a skin with one is not told, and shows the inside of its part. Shadows are cast by both sides of every face.

A mesh of 128 triangles or more and without a skin is also cut into pieces of up to 2,048 triangles, each with coarser ones for where it is small on the picture. Only the pieces in view are drawn, so a hill or a coach may be one large mesh. The coarser ones keep to the mesh's surface, colors and texture, and pieces and parts that meet keep the same edge. Collision uses the whole mesh. `"levels": false` in the sidecar's settings leaves the coarser ones out, for a mesh that they spoil. One that lies closely over another, such as lettering on a curved wall, can sink into it by less than a pixel and be gone. A mesh whose material moves its vertices is always drawn whole, near and far.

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
| `beside <west\|east\|north\|south> <file>` | The terrain that goes on past that side (west is -X, north is -Z), beside this one. Each of the two names the other. The cook refuses one that is not named back, and two edges that differ in length, or in height by more than a millimeter. Both sides of a seam are lit alike, and so are all the terrains that meet at a corner. The two may have cells of different sizes. |
| `layer <name> <16 hex digits>` | A layer and the game's material it is drawn with, at most 16. A name is at most 64 bytes. |
| `heights` | A row of heights in meters for each row of samples, to the millimeter, within 10 km. |
| `weights <layer>` | How much of each sample the layer covers, two hex digits a sample, `ff` for all of it. For any layer but the first, in the layers' order; the first covers what the others leave. |
| `holes` | A row of digits for each row of cells: `1` leaves the cell open, `0` is ground. |

A static body of shape Mesh that names the terrain collides with the same ground that is drawn, holes included.

Under a low sun its hills shade the land kilometers off, past the reach of the sun's other shadows, without a setting. A terrain on an entity that is turned or scaled is shaded so, but shades nothing.

Today a cell is drawn with the one layer that covers most of it; the weights are not blended in the picture yet. A ground larger than one grid is several terrains side by side, each on an entity of its own.

A grid of heights holds no sheer cut: between two samples the ground slopes. Where one is needed, as round a tunnel's mouth, leave the cells open with `holes` and set a mesh in them.

A document that begins `terrain 1` is no longer read. To write it again:

1. Begin it with `terrain 2`, and leave out its `layers` part. That part gave each cell a layer, by its place among the `layer` lines.
2. Write a `weights` part for each layer but the first, in their order. It has a row for each row of `heights`, so one more than `layers` had, and two digits for each height, so one pair more a row.
3. In it, write `ff` at each corner of every cell that had the layer, and `00` everywhere else. The cell in a row's place `c` has its corners at the pairs `c` and `c + 1`, in its own row and the next.
4. Where cells of two such layers share a corner, only one of them can have `ff` there: the weights of one sample are at most `ff` together.

With two layers the borders stay where they were, but for a cell of the first layer between two of the second's, which can change hands. With more, look at the borders again.

## Covers

A cover document says what grows on a game's terrains without being anyone's entity: crops, grass, flowers. A client grows it around its camera from the terrains' heights and weights; the server and the simulation never see it, so nothing a game decides can hang on it. The game's `cover` line names it, and an entity's `rawframe.model.Cover` shows it.

```
cover 1
seed 7
ring 0.32 13 17.5
ring 0.64 43 52
clear game.road 3.55
kind wheat
on wheat 1 0.76 0.92
on stubble 0.6 0.14 0.2
bare 0.52 0.8
draw 0 b0c3f1a2d4e59687 a1e844c906888b94
draw 1 77aa1c02be4d9f35 a1e844c906888b94
```

| Line | Meaning |
|---|---|
| `seed <whole number>` | Another seed, another field. |
| `ring <m> <m> <m>` | At most one clump grows in a square cell of the first number's side. Between the other two, meters from the camera, the ring thins out and the next takes over; past the last nothing grows. 1 to 4 rings, near to far, each to at most 256 cells away, and a kind is drawn in each. |
| `clear <component> <m>` | Nothing grows within that many meters, more than none, of a spline whose entity has this component of the game's. At most 8. The component and the game's `rawframe.spline.Point` have to be replicated, or the game is refused. A closed spline is clear along its points, not from the last back to the first: a client may not have them all. Give it a last point where the first is. |
| `kind <name>` | Begins one thing that grows, at most 16. The lines below are its own. |
| `on <layer> <share> <least m> <most m>` | It grows on this layer, in this share (past 0, up to 1) of the cells where the ground is only that layer, between so high and so high. Layers go by their names in the terrain documents. At most 16 a kind, and 64 for all kinds together. |
| `bare <rise over run> <rise over run>` | It thins out from the first steepness and is gone at the second. |
| `drift <m> <from> <to>` | It gathers in patches about so many meters wide: a smooth noise from nought to one, none below the first number and all of it above the second. |
| `wide <least> <most>` | How many times as wide as its meshes a clump is, at random between the two, 0.01 to 10. Without it a clump is as wide as it is high beside the highest of its layer. |
| `draw <ring> <mesh> <material>` | What a clump of it is drawn as in a ring, counted from nought, by the identities of the game's `mesh` and `material` lines. The game must have both, and the material must not blend. At most 4 a ring, drawn together, and 64 for all kinds; without one, the ring has none of it. |

A mesh stands a meter high with its foot at its origin, and is drawn as high as the clump. Its width is as modelled for the highest clump of a layer and narrower for lower ones, or what the kind's `wide` says. Clumps receive shadows and cast none. Their material bends them in the wind, or turns blades to the camera, through its `position_offset`. A clump is left out of view by its height and a cell of its ring round its foot, so a mesh wider than that may go at the edge of the picture.

A frame shows at most 8 covers, one two entities show only once, on the 64 terrains in reach that are nearest, and keeps them clear of the 1,024 straight pieces of splines nearest the camera. It draws at most 262,144 meshes of clumps, the nearest. What does not fit is left out and counted (`covers_over_limit`, `cleared_over_limit`, `coverGroundsLeftOut`, `clumpsLeftOut`).

## Stands

A stand document puts many things of a few kinds at given places without making them entities: the trees of a wood, stones, reeds along a shore. A client draws each with a mesh for its distance. The game's `stand` line names it, and an entity's `rawframe.model.Stand` shows it, at the entity's place.

```
stand 1
kind oak 14 6.5
level 52 6 b0c3f1a2d4e59687 a1e844c906888b94
level 174 16 77aa1c02be4d9f35 a1e844c906888b94
shadow 200 77aa1c02be4d9f35 a1e844c906888b94
outline 660 5b6c7d8e9fa0b1c2 e53c9e8db1a33302
solid 0.4 9
plant oak 12.5 0.25 -340
plant oak -3 0.1 -352 90 1.2 1.1 e0ffd0
```

| Line | Meaning |
|---|---|
| `kind <name> <height m> <reach m>` | Begins one kind, at most 64: how high its mesh stands and how far it reaches from its foot, at a plant's size of one. A plant is drawn, and casts its shadow, where a sphere of that reach and height about it may be seen or shade what is seen; so where a material bends it further than its mesh reaches, as a strong wind does, say the reach it has when bent. |
| `level <to m> <margin m> <mesh> <material>` | What a plant of the kind is drawn as up to that distance in a view 60 degrees high and of 1,080 lines, and as much further as a longer lens shows it larger or more lines show it finer, up to twice as far for the lines. The last distance, where the plant ends, goes by the lens alone. It is named by the identities of the game's `mesh` and `material` lines. Over the margin before it, the next level takes over in a pattern of pixels. The game must have both, and the material must not blend. Near to far, at most 4 a kind, and 192 for all kinds together; past the last, the plant is not drawn. |
| `shadow <to m> <mesh> <material>` | What the kind casts the sun's shadow by where that shadow falls up to that distance from the camera, in place of what the eye sees: near to far, at most 4 a kind. Each of the sun's maps takes the first that reaches as far as the map does, or the last there is, for all plants up to the last one's distance. A tree far off may shade the ground before the eye by a low sun, so where the shadow falls says the shape, and not where the plant stands. A solid material costs much less than one cut out of a picture, as leaves often are, and far shadows show no leaves. A level's own mesh and material may stand here too. The kind's height and reach count for it as well: what stands out past them may be missing at a map's edge. The wind moves it only as its own material bends it, so one with a plain material, or whose mesh lacks what that material reads of its vertices, stands still beneath a swaying tree. Without such a line the kind casts none. |
| `outline <to m> <mesh> <material>` | The same with a flat shape in the plane of X and Y, which is turned about the vertical square to the sun whatever the plant's own turn: a few triangles for the farthest shadows. |
| `solid <radius m> <height m>` | What of a plant stops others, at its size of one: an upright post with a round top, or a dome where it is lower than its radius, as a boulder is. A radius to 20 meters. Without it one passes through the kind. |
| `plant <kind> <x> <y> <z> [<turn>] [<height>] [<width>] [<color>]` | One plant, after all the kinds: its foot in meters from the entity, its turn about +Y in degrees, from 0 to below 360, its height and width as times of its mesh's (0.01 to 15), and six hex digits its color is multiplied by. At most 1,048,576. |

A view shows at most 8 stands, an entity each; the rest are left out and counted (`stands_over_limit`).

What is `solid` stops nothing until an entity has a body of it: a static `rawframe.physics3d.Body3D` of shape `MESH`, whose `Mesh3D` names the stand's file, beside the `Stand` that shows it. All its plants are then one body, on the server and on a client that predicts. A ray, a character and a contact meet each where it is drawn, and name the entity. The entity's turn is left out, as in the picture. A game's stands may have 65,536 solid plants together, within 10 km of the entity. Each takes some 6 KB of memory in every World, twice where a client predicts beside a server, and 10,000 of them add half a millisecond to a tick. Paths found by navigation do not go round them yet.

## Light volumes

A light volume lights a room by what each place in it sees of the sky: bright by the window, dim at the back, whatever the hour. Its document names the box and what stands in and round it, and the cook works out the rest by itself, as it does a texture. The game's `volume` line names it, and an entity's `rawframe.model.LightVolume` shows it at the entity's pose, so a coach takes its light along as it drives.

```
volume 1
box 1.4 1.2 9.6
apart 0.5
mesh coach.glb
mesh chair.glb 0.6 -1.1 -3 90
sheet curtain.glb 1.3 0 2
clear window_glass 0.85
```

| Line | Meaning |
|---|---|
| `box <x m> <y m> <z m>` | Half the sides of the box, along the entity's axes. |
| `apart <m>` | How far from one another its places may stand. Half a meter suits a room, and keeps the light of the next room out through a wall of nine centimeters; two meters do not. A volume has at most 32,768 places. |
| `mesh <glTF> [<x> <y> <z> [<turn>]]` | What keeps light out: a glTF by its path from the document, where it stands in the box and its turn about +Y in degrees. At most 256. Name the room's own walls, and what stands before its windows for good. |
| `sheet <glTF> [<x> <y> <z> [<turn>]]` | The same for a mesh without thickness that is seen from both sides, as a curtain or a partition of one sheet. In a `mesh`, the back of a face means the inside of a wall, and places there are left out; a place close behind a wall of one sheet gives the room before it nothing, so a tunnel takes no sky through its lining. Its faces must look into the room. There a back counts within the way across a cell of places. A place is left out whole, however far the backs are, where they fill a quarter of what it sees: give a facade close before a window that shows its back as a `sheet`. A curtain given as a `mesh` can take the light of the room behind it. A material the glTF itself says is double sided needs no `sheet`; the cook does not know one that only the game's material makes so. |
| `clear <material> <share>` | A material of theirs, by its name in the glTF, lets that share of the light through. Every other one lets none. At most 64. A name that none of the meshes has fails the cook. |

With a `rawframe.model.ReflectionProbe` on the same entity, the walls give back what the probe's picture shows of them. Without one they give nothing back, and the box is the volume's own. A room inside another's box takes its light from the places of that room it stands among: a coach goes dark in a tunnel, from the end that is in it. A place outside a wall that has two sides is held back by its distance alone, so a coach or a floor close behind such a wall can take a little of its light where the places stand far `apart`: half a meter keeps nine centimeters of wall shut, two meters do not. A box that ends at the walls has no such places.

Only sky and ground come in through a volume. The sun's own beam and lamps light the room as they light everything, but the light they throw from wall to wall is only what the probe's picture holds. What moves, as a door does, is not in it: name in the document what is there for good.

A game played from its sources has no worked out volume: the room is lit as without one, and the log says so once (`scene_light_volume_uncooked`). A frame lights at most 32,768 places, of the rooms nearest the camera; the other rooms are lit as without a volume and counted (`light_volumes_over_limit`). A changed wall is worked out again when the game is next cooked, and only for the volumes that name it.

## Cooking

```sh
rawframe-cook [--target <profile>] [--jobs <count>] [--all] [--once] <game directory> <output> [<cache>]
```

The target profile says what the artifacts run on, and a texture not kept exact is block-compressed for it:

| Target | Texture block form |
|---|---|
| `any` (the default), `desktop`, `web` | BC7 |
| `android`, `ios` | ASTC 4x4 |
| `android-etc2`, for phones without ASTC | ETC2 with EAC alpha |

A picture whose width or height is no multiple of four stays uncompressed on every target, since a device takes no other in blocks. It is drawn as smoothly as a compressed one and takes four times the memory, so give large pictures sides that are: the cook names each that takes a megabyte more for it, a model's own too, and the nearest sides that would not.

`rawframe-export` cooks for its own target: `android` and `ios` for a phone, `web` for a browser, `desktop` otherwise. A device that cannot sample a texture's form, or cannot make the texture, draws white in its place, and the log names it once (`scene_texture_refused`, `canvas_texture_refused`, `ui_texture_refused`).

The cook reads every sidecar under the directory, runs each source's importer, and writes the artifacts, a `content.manifest` and a `cook.receipt` into the output, only when nothing failed. Last of all it looks whether every file that the manifest names is there: those deleted meanwhile are one failure that counts them, no receipt is written, and the next cook puts them back. Each source is cooked twice and the results compared, so a cook that is not reproducible is caught. `--once` cooks each once, which takes about half the time where much has changed, a shader above all: for daily work, as Studio does when it cooks to play. `rawframe-build` packs nothing from such a cook, nor from what Studio or `rawframe-author` cooked; run `rawframe-cook` on the folder without `--once`, and it cooks once more only what was never compared. The cache keeps what earlier cooks made: an unchanged source, with every file it read unchanged, is not cooked again. Several games and several engine versions can share one cache, also at the same time. It is held to 8 GB: what was used longest ago goes first.

The cook works on several sources at once: as many as the machine has processors, at most eight, or as `--jobs` says. What it writes is the same for any number. A material with a shader of its own starts two compilers, so eight jobs may run sixteen at once: on a small machine say fewer. A stopped cook publishes nothing.

Textures, meshes, materials, light volumes and sounds take the most time and come last. If anything else fails, the cook ends before them, since it would publish nothing, and says how many it left. `--all` cooks them nevertheless, so the next cook finds them in the cache.

Each source that fails is one line on the error output, as soon as it is known: `rawframe-cook: <file>: <place>: <why>`. The place is the field in a sidecar (`$.settings.color`), or the entity by its id, the component and the field in a scene (`entities[<id>].game.body.height`), and the reason says what was expected (`write 1, not 1.0`). A game whose program does not compile names the first diagnostic with its file, line and column (`game/` is the directory of the description), and everything the compiler said follows, indented.

A cook that changes something deletes from its output what neither it nor the cook before it made, once it has lain there for an hour. So a server that runs for days from a cook's output (`content.root`) may miss a file after two more cooks into it: give it a copy of its own. A client reads a mesh again when it needs one it let go of, so one that plays from an output you cook into meanwhile wants `content.recooked = true` or `content.reload_every`: it then keeps all its meshes in memory. Studio sets this for the games it plays.

You rarely run the cook yourself: `rawframe-export` cooks, and in development a server or client reads sources directly from the game directory. A recooked texture or sound reaches a running game at its new revision.

## Visual effects

A visual effect, `*.rfvfx`, is a JSON document of emitters of particles that play together. An entity plays one with the component `rawframe.model.Vfx`, whose `vfx` names it. Its `given` says how many of the document's first four parameters the entity gives a value, in `first` to `fourth`; the others keep the document's, so an entity that says nothing plays the effect as it is written. An effect whose emitters all have a last loop plays through once, until `restarts` goes up; setting it back plays nothing. A view plays the 64 nearest whose capacities fit in its particles, 65,536 with one player and a quarter of that with four, so an effect of more than 16,384 is not seen in split screen by four. An effect is cosmetic: each client simulates its own. In a scene, light falls on a particle whose material is lit. All that one entity's effect has in the air is lit as one body: its particles hide the sky from one another, the sun comes through it by how thick it is where you look, its material's normal texture gives each particle its folds where it stands alone (in a thicker smoke light washes them out, and what shows is its outline), and it casts a soft shadow on what the sun would light behind it, the nearest eight effects of a view. Against the sun its thin places shine and its thick ones do not; with the sun behind you it is the thick ones that are bright. A lit particle's color is what one opaque particle alone gives back: where the body is thinner it keeps more of the light, and where it is thicker less, as soot and dust take some at every turn the light makes. So a slightly grey smoke has bright edges and a dark middle, and only pure white steam is as light all through. White (`ffffff`) takes nothing, however thick, as clean steam does; a material's color is the same however many lie behind one another. Leaves, stones and debris are no smoke: give them a material with a masked blend and a cutoff above 0, and the sun falls on each as on a matte model, with its color and its folds: bright with the sun behind you and dark against it, however many there are. Smoke with such a material is cut out and lit the same way, so no sun comes through it. They take no light from the smoke of their effect, do not shift its light, and cast no shadow. Brighter than white, a color keeps its hue and takes no more than white of that hue would. For smoke, `fdfdfd` is the exhaust of an average steam engine, all but white; `f8f8f8` that of one fired hard; and `e9e9e9` to `bcbcbc` black smoke. The first two are reckoned from the soot of coal-fired locomotives (Bond and others 2007, *Global Biogeochemical Cycles* 21, doi:10.1029/2006GB002840) and good to a factor of three in it; the last are by eye. Four effects at a time have a thickness of their own; from the fifth on two share one, and look thicker where they overlap. What is hidden counts too: dust half under the ground is lit as if all of it were seen. Hiding light is worked out each frame within a budget of the view's, given out by how large an effect looks: its distance over how far its document lets it reach. First each gets a coarse cover, the largest first, then finer ones go out with what is left, and at most 8 bodies cast a shadow. A finer cover that was lost comes back only once there has been room for it for two seconds, so bursts that come and go do not switch a plume to and fro. An effect counts with all it may hold, its emitters' capacities together, so give an emitter no more than it needs: about two effects of 600 fit at the finest, or six coarser, and one of more than some 9,000 never does. One left without takes the sky's light as if its particles stood apart, and casts no shadow. The log says so once (`particles_unshaded`), and the summary counts them (`particleEffectsUnshaded`). An entity's single `ParticleEmitter` is lit too, by its thickness as an effect is, without hiding the sky or casting a shadow. The World's wind blows `game_wind`.

```json
{
  "kind": "particles.vfx",
  "formatVersion": 1,
  "parameters": [
    {
      "name": "throttle",
      "value": 1
    }
  ],
  "emitters": [
    {
      "name": "steam",
      "capacity": 512,
      "rate": 40,
      "rateParameter": "throttle",
      "lifetime": {
        "minimum": 4,
        "maximum": 6
      },
      "speed": 6
    }
  ]
}
```

It is written in one form: fields in the order below, and a field at its default left out. Lengths are in meters, times in seconds, angles in radians, and colors eight hex digits, `rrggbbaa`, as a color picker shows them. Places and ways are in the effect's own space, which its entity places and turns.

A value a particle draws (`lifetime`, `speed`, `size`, `angle`, `turn`) is a number, or `minimum` and `maximum` it is drawn between, which `parameter` multiplies by one of the effect's parameters. A rate, a force's `strength` and a color's `brightness` are one number for all the particles, times `rateParameter`, `strengthParameter` and `brightnessParameter`.

A color's light is times its `brightness`, up to 1,000, which leaves its opacity alone. At 1, the default, `ffffff` is white. Above 1 it is brighter than white, so a spark or a flame blooms. With `brightnessParameter` it is also times what a parameter is when the particle is born, which the particle keeps: a fire that dies, or a chimney whose smoke goes dark as the engine works harder. On a lit particle that is soot, which darkens the thick places and leaves the thin edges bright ([below](#the-color-of-smoke)). A value below 0 is not taken, for whatever else the parameter turns either, and the one before stays. The limit of 1,000 is the file's; while it plays the parameter may go past it.

An effect has up to 13 parameters and 16 emitters, whose capacities together are at most 65,536, as many particles as a view draws. With `warmup`, up to 30 seconds, it starts as if it had played that long already, so a chimney smokes from the first frame. Where its entity has a velocity (`rawframe.physics3d.velocity`, on a canvas `rawframe.physics2d.velocity`), it has come that way, straight and as fast: a train that is there when a player joins has its smoke behind it and not in a column. An entity that is moved without one has to be given it. One faster than 100 meters a second counts as having jumped there, and warms up in one place. An effect that is started again warms up again, over what it still has in the air. All of that is played in the frame it starts in, so the seconds times the capacities may be at most 65,536: 512 particles for the whole 30 seconds, 65,536 for one. An emitter's fields:

| Fields | What they say |
|---|---|
| `name`, `material`, `capacity`, `attached` | Its name in the effect; the game's material, by its 16-digit identity; the most particles alive at once; and whether they move with the effect once born |
| `rate`, `rateOverLoop`, `ratePerMeter`, `stretch`, `rateOverStretch`, `rateParameter` | Particles a second, and what multiplies them over each loop of `duration`; particles for each meter the effect goes, and what multiplies them over each `stretch` of its way, in meters: the two come together, and the first stretch begins where the effect starts, or starts over; and a parameter that multiplies both. The two that multiply are keys of a `time`, the share of the loop or the stretch gone, which rises from 0 to 1, and a `value`. An engine's exhaust beats with its wheels that way, alike at every speed up to 100 m/s and however many frames a second are drawn; a faster move is a jump, along which nothing is born |
| `bursts` | Particles at once: `time` in the loop, `minimum`, `maximum`, how many times in all (`cycles`, 0 for as long as it runs), `interval` between them |
| `from` | Born of another emitter's particles: `emitter`, `event` (`birth`, `death`, `collision`), `minimum`, `maximum`, `inherit`, `color` |
| `delay`, `duration`, `loops` | When it starts, the length of a loop (left out: without end), and how many (left out: for ever) |
| `lifetime`, `shape` | How long a particle lives, required; and where it is born: `kind` (`point`, `line`, `circle`, `sphere`, `hemisphere`, `box`, `cone`), `at`, `radius` (left out for a cone from a point), `length`, `half` (half its sides), `angle` (how far a cone's side leans from its axis, half its opening), `depth` (how far in from its surface, 1 for anywhere in it) |
| `heading`, `way`, `spread`, `speed`, `inherit` | Which way it sets off (`way`, `surface`, `outward`), within `spread` of the way, how fast (without a `speed` it goes no way, and the rest is left out), and its share of the effect's own velocity, for particles that are not `attached` |
| `gravity`, `drag`, `forces` | Its acceleration in the World's axes, its drag a second, and up to eight forces: `wind`, `game_wind`, `attractor`, `vortex`, `turbulence`. A turbulence's eddies stand in the air, or go at its `vector`, in meters a second: give it the wind's to have them carried along. One with a `reach` fades to nothing that far from `at` |
| `collision` | `bounce`, `friction`, `lifeLoss`, `radius`, and up to eight `colliders`: `plane`, `sphere`, `box` |
| `size`, `sizeOverLife` | Its size, and what multiplies it over its life, as keys of a `time`, which rises from 0 to 1, and a `value` |
| `color`, `brightness`, `brightnessParameter`, `colorOverLife` | Its color, that color's brightness and the parameter it is times, and what multiplies them over its life, as keys of a `time`, a `color` and a `brightness` |
| `angle`, `turn`, `flipbook`, `streak` | Its angle and how fast it turns; its material's `columns` and `rows`, and how many `cycles` it runs through them in its life (0: it keeps one cell, drawn at random); and the seconds of its past drawn as a streak |
| `wear` | What the air eats of its particles as they age: `from` (0) at birth and `to` (1) at death, 1 being all of it, the share of its life `after` which it begins to grow (0; 1 for never), and `scale`, how large its largest billows are, in meters. Not for a streak |
| `subsurfaceWeight` | The share of the light on one side of a leaf that comes out of the other (0), so it glows against the sun; as a material's `subsurface_weight` with a `subsurface_scatter_anisotropy` of 1. For a material with an alpha cutoff; steam and smoke take none of it |
| `thickness` | How thick a whole puff of smoke or steam is: how often light is turned on its way through its middle, 0.1 to 100 (5.3). A puff hides as much as that much of it does, and is lit by the same number: the thicker, the darker its heart against the sun, the brighter with the sun behind you, and the firmer its rim ([below](#how-thick-a-puff-is)) |

Smoke that ends by `colorOverLife` alone thins evenly and keeps its texture's hard rim, so the last puffs of a trail hang in the air as lumps. With `wear` the rim and the thin places go first, neighbours tear together, and the trail comes apart; `colorOverLife` then keeps its opacity to the end. Without `after` the air eats from birth on, and a dense plume is thin and pale long before its end: give it a `from` of about 0.3, with which a puff is born a little smaller and with an uneven outline, and let the rest begin after a third of its life. A `scale` far above the size of a puff wears it away evenly, and one far below it leaves crumbs. A `from` above `to` goes the other way: torn at birth, a puff closes as it ages. The body of the effect is shaded for what is left, so a worn trail casts a fainter shadow; an emitter that hands its color on (`from` with `"color": true` in another) is shaded as if nothing were worn.

### How thick a puff is

**The opacity of lit smoke is how much of a whole puff there is, and not how much of the picture it covers:** at the usual `thickness` of 5.3, an opacity of 0.5 hides 93 of 100 of what is behind it. An opacity could not say how much smoke there is: a puff that light crosses in 5 turns and one that takes 20 both hide everything, and yet the second is far darker against the sun. `thickness` says it, and the rest follows: a puff of 0.4 hides a third of what is behind it, one of 2 nearly nine tenths, and half of a puff of 10 is the same as a whole one of 5.

- **Smoke is what a lit material without an alpha cutoff is drawn on,** and whatever has `wear`. Everything else is a picture, which covers as its opacity says and has no thickness: a spark or a flame of an unlit material or of none, a leaf or a stone, whose material has an alpha cutoff, and a streak of any material. A leaf or a stone in the smoke of its own effect lies in the smoke's shade and leaves the smoke as it is. A material of no opacity that only shines hides nothing, and shines straight by its particles' opacity. With `wear` its rim goes by `thickness` too, and at a `thickness` of 1 it shines at 63 of 100 at most.
- **For smoke that should hide as much as a picture** of opacity `a` does, write `-ln(1 - a) / 5.3` at the usual `thickness`: 0.13 for 0.5. Leave 1 as it is.
- **For smoke that is thin from the start,** write a smaller `thickness` and leave the opacity at 1.
- **A fade that looks even** falls fast first and slowly then, the more so the thicker the puff is ([below](#an-even-fade)). Better still, let `wear` eat it.
- **Puffs before each other add up.** The numbers below are for all of the smoke the eye looks through. Where it goes through four puffs, each has a quarter.
- **With `wear`** a thick puff hides nearly everything up to close by its rim while the air eats it smaller, and grows thin only toward its end. Shaped by its texture's alpha, it ends softly there, over some 6 hundredths of its radius at the usual `thickness`.
- **Fine shapes in the texture do not last under `wear`.** An opaque streak is not drawn at all where it is narrower than 1/16 of its picture at a wear of 0, 1/10 at 0.35 and 1/4 at 1, and a wider one loses some of its rim; of a flipbook, one cell is the picture. For wisps and threads draw the streaks wider, let `to` end at less wear, or leave `wear` out and end them by `colorOverLife`.

Of drops of water, the thickness is 1.5 times the grams of water in a cubic meter, times the width of the smoke in meters, over the drops' radius in micrometers. The numbers here are reckoned from the amounts beside them, which are assumed and not measured:

| Seen through | `thickness`, in all | Reckoned from |
|---|---|---|
| Steam at a chimney or a kettle | 10 to 20 | 6 g of water a cubic meter, 5 m wide, drops of 4 micrometers: 11 |
| Smoke of a wood or coal fire | 2 to 8 | 1 g of smoke a cubic meter, a meter wide, 4 square meters hidden by a gram: 4 |
| Dust behind a wheel | 0.3 to 3 | 5 g a cubic meter, 3 m wide, grains of 10 micrometers and 2.6 times as heavy as water: 0.9 |
| Mist and fog | 0.2 to 2 | 0.2 g of water a cubic meter, 10 m wide, drops of 8 micrometers: 0.4 |

The shadow such a body casts on the ground does not know its thickness yet.

#### By what light

A lit particle takes the sun's light with its shadows, the sky's and the rooms', and that of the point and spot lights: a fire's glow lies on its smoke, and a lamp in a tunnel on an engine's steam. It takes as many of them as a surface there. A light with `shadows` lights a puff only where it reaches it past the models, as it does a surface; one without lights the smoke behind a wall too, as far as its `range`.

#### An even fade

Straight from 1 to 0, a puff of the usual thickness stays dense for most of its life and goes in its last tenth; a thin one fades evenly by a nearly straight line. For a whole puff that goes evenly, `colorOverLife` has an opacity of 1 at the start, 0 at the end, and between them:

| `thickness` | At a quarter | At half | At three quarters |
|---|---|---|---|
| 0.4 | 0.71 | 0.45 | 0.22 |
| 1 | 0.64 | 0.38 | 0.17 |
| 2 | 0.52 | 0.28 | 0.12 |
| 5.3 | 0.26 | 0.13 | 0.05 |
| 12 | 0.12 | 0.06 | 0.02 |

For any share `s` of what the whole puff hides, the opacity is `-ln(1 - s * (1 - exp(-t))) / t` at a `thickness` of `t`.

### The color of smoke

White steam gives back all the light that meets it. Soot takes a little at every turn the light makes, so a trace of it hardly shows at a thin edge and darkens a thick heart, which grows browner too, since soot takes more of the blue than of the red. Of a lit particle, give the `color` by the share of light its grains scatter:

| Scattered | `color` | Such as |
|---|---|---|
| 1 | `ffffff` | Steam, mist |
| 0.99 | `f6f6f4` | Steam with a trace of soot, a clean fire |
| 0.98 | `f1f0ee` | |
| 0.95 | `e3e1dc` | Steam and smoke of a coal fire worked hard |
| 0.9 | `cfcbc4` | |
| 0.8 | `ada79c` | Thick black smoke |

The colors are worked out from light followed through a plume with grains of 0.99, 0.97, 0.9, 0.8 and 0.76; what a fire's smoke scatters is an estimate. `brightnessParameter` darkens all three channels alike, so a smoke that clears with it keeps the tint of its `color`.

## Naming assets in a game

The game description names each asset by a 16-digit identity components use for it (`texture <id> <file>`, `mesh <id> <file>`, `sound <id> <file>`; see [the game description](game-description.md#assets)), and a component field holds that identity. A `field <component> <field> asset <kind>` line tells editors and agents which kind of asset the field holds.
