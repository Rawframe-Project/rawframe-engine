# Content

How authored sources become what a running game reads: identities, sidecars, the cook, the content store and the lifecycle of decoded assets. The modules are `content`, `cook` and the importers (`audio_import`, `texture_import`, `mesh_import`, `animation_import`, `font_import`), `assets`, `game_content` and `game_textures`. Packing cooked content into signed Builds is in [packaging.md](packaging.md).

## Contents

- [Identities](#identities)
- [Sidecars](#sidecars)
- [Cooking](#cooking)
- [Sources and the store](#sources-and-the-store)
- [Decoded assets](#decoded-assets)
- [Development and cooked play](#development-and-cooked-play)

## Identities

A **resource** is one logical piece of content, named by a 128-bit identity that is stable across renames, moves and new revisions of its bytes. Zero is no resource. Separately:

- its **type** says what it means (a texture, a mesh, a sound);
- its **representation** says how its bytes are read, as a lowercase dotted identifier such as `rawframe.audio.opus`;
- its **digest** (SHA-256) and length say which exact bytes.

None is interchangeable with another, or with a path. Code that resolves an authored name (a game's `scene` line, a scene's instance) goes through the name's sidecar to the resource; nothing at run time looks content up by path.

## Sidecars

Every source file has a sidecar beside it, `<source>.rfmeta`, a small JSON document naming the resource the source becomes, the importer that makes it, the importer's settings, and the map of subassets the source holds (the meshes of a glTF, the clips of an animation) to the resources they become:

```json
{ "schema": 1, "resourceId": "2cf4e6afa86830492ee14a9e8067986a", "importer": "rawframe.texture", "settings": { "exact": true } }
```

`rawframe-cook --map <sources>` gives every subasset a source holds and its sidecar does not map a new random identity, and writes the sidecar. A new game from a template gets fresh identities for every sidecar it copies.

## Cooking

`rawframe-cook [--target <profile>] [--jobs <count>] [--all] [--once] <sources> <output> [<cache>]` reads every sidecar under a directory and runs its importer, which reads the cook's target profile (`Reads::target`, in every cook key) where its output differs by device, which turns the source into immutable artifacts named by their digests. Each source is cooked twice and the two results compared: a cook of the same inputs must give the same bytes, and two that differ are an error. A cook asked for one (`--once`, `CookRequest::once`) compares only the first source of each importer; the programs of materials are built once there also, so such a cook does not look at the shader toolchain. What it made is in the cache, and its programs under `programs/` with the ending `.once`, as cooked once: a cook that asks for two makes each once more and compares it with that. Where they differ it makes a second of its own and goes by those two, since a tool outside the key (Python, the library dxc loads) may have changed in between, and says how many did. The receipt says `single_cook` where any artifact of it was never compared, and `rawframe-build` refuses it. Artifacts go to `objects/<digest>` under the output, and only when nothing failed does the cook publish `content.manifest`, naming each resource with its type, representation, length, digest and place, and `cook.receipt`, which proves the cook. Two sidecars claiming one resource are an error. Every file an importer reads besides its source is recorded with a digest of what it saw; the derived-data cache reuses an artifact only after verifying it and every read that made it, so an unchanged source is not cooked again. The cache's key holds a digest of what the importer is made of, not of the tool: its own file and the cook's frame, every module it includes and every library those link, by the build's own link graph, the lists the build made while configuring, and the compiler with its options. The build works it out (`cmake/importer_digests.cmake`), so an importer is never forgotten and nobody raises a version; any two builds with the same importer share what it cooked, and a change elsewhere in the engine cooks nothing anew. The digests are taken before anything they are of is compiled and once more before the cook tool is linked: a source saved in between, though it says the same again, stops the build, since the tool would hold other code than it says and hand what that cooks to every tree that shares the cache. A record that should not be there goes with its file: `keys/` in the cache has one for each artifact, named by the `key` a `cook.receipt` gives its source, and without that folder everything is cooked anew. An importer that includes the header of a module hangs on all that module links, so one that needs a name of a large module takes it from a smaller one. A material's program is kept apart, as it costs seconds of compilers: what the toolchain built is kept under `programs/` by its source, its bindings and the digest of every tool and of the scene it is linked with (`tools/gen_shaders.py --program-scene`: the shaders a program can import, no other, and the tools that make one) alone, and any build of the tool reuses it. That digest holds neither the Python that runs the toolchain nor, outside Studio's package, the library dxc loads. A program is built twice and compared before it is kept, never after, unless the cook was asked for one.

A cook that publishes a changed manifest deletes from `objects/` what neither that manifest nor the one before it names, so an output does not grow without end. The one before stays readable for a game that still runs from it. What a cook wrote or found there within the last hour stays too, since a second cook into the same output may be about to name it. Nothing is deleted where `objects/` is a link, or where the output is the cache as well.

Sources are cooked side by side (`CookRequest::atOnce`), so an importer holds no state of its own between two of them. What they came to is put in the order of the resources' identities, so the manifest, the receipt and the failures are the same for any number. The importers that take a source seconds (`Importer::slow`: textures, meshes, materials, light volumes, sounds) come after all others, and only if no other source was refused (`--all` cooks them anyway, for the cache); each failure is told as soon as it is known.

Importers, by name: `rawframe.cover` (a cover document, its text kept), `rawframe.light_volume` (a light volume's document and the glTFs it names, to what each place of its box sees), `rawframe.texture` (PNG, JPEG, BMP, TGA and Radiance pictures, in linear light, exact or block-compressed for the target: BC7 by bc7enc on a desktop, ASTC 4x4 by Arm's astc-encoder on a phone and ETC2 with EAC alpha by etcpak on a phone without ASTC, each built so its bytes are the same on every machine, into KTX 2.0), `rawframe.mesh` (glTF), `rawframe.audio` (WAVE, Ogg Vorbis and MP3 into the short-form tier or Opus), `rawframe.font` (TrueType and OpenType, rebuilt by the OpenType Sanitizer and kept only once the runtime's reader takes the result), `rawframe.material`, `rawframe.animation`, `rawframe.scene`, `rawframe.blockout`, `rawframe.terrain` (a mesh resource in the representation `rawframe.terrain`: heights, layer weights and holes, which the runtime makes its triangles from; the terrains named beside it are inputs, and an edge that does not meet its neighbor's fails the cook), `rawframe.tilemap`, `rawframe.scatter`, `rawframe.sequence`, `rawframe.vfx`, `rawframe.text` (string tables and translations), `rawframe.kest`, `rawframe.mod` and `rawframe.game`. The game importer cooks a game description with everything it names, so a process reads the game from content alone.

What makes a mesh (an importer, a blockout, a terrain, the engine's own shapes) fills a plain `mesh::Shape`, and `mesh::cooked` packs it into the form that is stored and drawn. A vertex is its position, 12 bytes, and its shading, 16: the normal and the tangent each folded onto a square of two 16-bit steps, and the coordinates as they are. Colors (4 bytes, sRGB with a straight alpha), two sets of four 16-bit floats (8 each) and a skin's influences (16) are streams of their own, there only where the mesh has them. Beside them the file holds what a renderer or a server would otherwise work out at each start: each part's box, sphere and texture density, and the box of what each joint moves. The file has room for morph targets and a second set of influences; until something draws them, a file with any is refused.

Cooking a glTF also cuts its mesh into pieces (`mesh_import::addPieces`). Each part is halved until no piece has more than 2,048 triangles; those are runs of the part's own triangles, in a new order. Over each two halves lies a piece that covers the same with at most half as many triangles, or three quarters where half would be too far off, over the same vertices, and over a whole part they go on for as long as each spares a quarter. So the pieces of a part are trees, kept as one list in which each comes before those beneath it and says how many they are: who draws them goes through the list once, one on where a piece is too coarse, and past all beneath it where it is drawn or out of sight. A mesh of fewer than 128 triangles is not cut: there is nothing to spare, and many of them are signs that lie a hair before a wall.

A coarser piece is made from the whole triangles it covers, with meshoptimizer's simplifier, to an error of a thousandth of its own extent and then twice as much each time, until it has few enough. Its edge is held wherever another piece of the part or another part meets it, so whichever pieces lie side by side, no gap opens. Each body that hangs together, a bird of a flock or a slate of a roof, is simplified by itself and none is left out; where none has a triangle to spare, as in a bundle of straw, no piece is made over them and they are drawn by the finest. A crease may be simplified across, and each face left has its own side's normal; a border of the paint, where the texture's place, a color or a value breaks, may not, since a triangle across it would show whatever lies between in the texture. The surface, the normals, the texture, the colors and the values count into the simplifier's error, which does not see a thin thing grow shorter within its own plane; so how far the mesh's vertices are from what is left is measured, and a body that would be further off than was asked stays finer. `Mesh::indices` stays the whole mesh, so what collides, is picked or is walked on never sees a coarser piece.

The cook is import tooling. It links the decoders of untrusted formats (glTF, MP3, Vorbis, fonts) and never enters a client or a server; a runtime reads only what a cook made. A material whose graph needs its own shader program is compiled through the pinned shader toolchain; without it such a material is refused and everything else cooks.

A stop request stops a cook before its next source and publishes nothing.

## Sources and the store

A **source** reads a validated locator's exact bytes and nothing else. There are three kinds, all built in `content` and nowhere else: a memory source, a directory source confined to its root, and a Build read chunk by chunk in its verification order. A locator is relative, `/`-separated, lowercase, with no empty, `.` or `..` segment.

The **catalog** combines every selected manifest into one immutable lookup of resources, each bound to the source that holds it, with a fingerprint of its meaning. The **store** is a Runtime's one catalog generation and its sources. A read returns bytes only once they are exactly the declared length with the declared digest, from the generation that resolved them. Reads run on the blocking-I/O executor; the store never reads synchronously or decodes.

## Decoded assets

`assets` owns the lifecycle of decoded forms; each asset family (textures, sounds, meshes) only decodes. Requests for one resource coalesce into one load, readiness is answered per requester, and a decoded form is held while anyone is interested and evicted in a deterministic order when a budget needs room. Handles carry a generation and fail with a typed error once what they named is gone. When the store publishes a new catalog, content is replaced in four phases, so a recooked texture or sound is drawn or heard at its new revision without a restart.

## Development and cooked play

In development a server or client reads a game from its source directory, finding each resource beside the description through its sidecar (`kest.game`). A cooked game is read from content alone (`content.root`, `content.manifest`), and an exported one from its library's active Composition (`content.library`). The same game runs the same way in all three.
