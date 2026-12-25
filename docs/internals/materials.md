# Materials

Materials are text documents: graphs in one shared grammar, cooked into what the renderers read. The modules are `graph` (the grammar), `material` (the material families and their compilers) and the cook's `rawframe.material` importer.

## Graph documents

Every graph family (surface, canvas and post-process materials, animation graphs) shares one grammar in one canonical form: a format version, the family's kind, nodes by id with a type, params and inputs, connections from node outputs, and presentation data an editor keeps (where a node sits) apart from meaning. Node and type ids have a fixed form; a connection to no node or round a cycle is refused; nodes, inputs and bytes are bounded. A graph has one canonical spelling, so the same meaning always gives the same bytes and diffs stay small.

## Families

- **Surface** materials (`surface`) end in one `rawframe/surface@1` node whose inputs are the Surface contract's parameters: base color, metalness, roughness, normal, emission, coat, anisotropy, transmission, subsurface and the rest, each a literal where unconnected and left out at its default. Optional declared states say how it is drawn: `shading` (`lit` or `unlit`), `blend` (`opaque`, `masked`, `translucent`), `alpha_cutoff`, `double_sided` and `thickness`.
  A leaf, a blade of grass or a sheet of paper lets light through: `geometry_thin_walled` with a `subsurface_weight` scatters that much of its diffuse light within it, in `subsurface_color`, and out by both sides, more by the far one as `subsurface_scatter_anisotropy` goes from minus one to one. The sun, lights and the sky behind it then show through, in its shadows too. It is OpenPBR's thin-walled subsurface; with an anisotropy of one it is glTF's `KHR_materials_diffuse_transmission`. Such a material is opaque or masked, and wants `double_sided`. A subsurface without thin walls is refused, since nothing draws one.
  Water is a surface one sees into: with `"thickness": "behind"` a transmitting material is as thick as the way through it to the opaque model behind, measured in each pixel, where a glass has the one `geometry_thickness` it says. `transmission_color` is what is left of white light after `transmission_depth` meters, and `transmission_scatter` the share a meter of the way sends back, so the bed goes over into the water's own color with the depth. Both are properties of a water that can be looked up; `games/shore` has a clear stream's and a lowland river's, with where the figures are from. The state wants a `transmission_weight` and neither `geometry_thickness` nor `geometry_thin_walled`. It costs a model without it nothing.
- **Canvas** materials (`canvas`) end in `rawframe/canvas@1`: a color, multiplied by the draw's own, and an emission added.
- **Post-process** materials (`post_process`) end in `rawframe/post_process@1`: a color blended by its alpha over the picture at the chain's insertion point.
- **Instances** name a base surface material and override its interface inputs, never its nodes. An instance cooks to its base's program and parameters of its own.

The node library is closed and versioned. Standard subgraphs (the functions in `modules/material/library/`, written by `tools/make_functions.py`) are graphs over the core nodes that any graph may call. An inline-Slang node holds code of its own, with the inputs and outputs its params declare.

`water_ripples` gives level water its normal and roughness from a tiling normal map, `ripples`, green up the image as glTF has it. `calm_slope` and `ruffled_slope` say how steep the ripples stand where the water is calm and where it is ruffled, and `ruffled_share` how much of the second there is: shares from 0 to 1, held there. None of them is the wind in meters a second; a material that follows a game's `Wind` makes the share from it. `flow` is the current in meters a second, `size` how many meters the smallest tile is across, and `time` the seconds of a `time` node whose period is a whole number of 600 seconds, or the ripples jump where it wraps.

## Time and wind

Two nodes read the presented World as a whole, in both stages, now and, for a moving vertex's motion vector, as it was a frame before:

- `rawframe/time@1` is its time in seconds, wrapped at a period of whole seconds where one is named.
- `rawframe/wind@1` is its wind (`rawframe.model`'s `Wind`): `velocity`, a `vec2` in meters a second along X and Z, and `drift`, how many meters the wind has carried things, a `vec2` that wraps at 4,096. Gusts are in the velocity already, a pattern that travels over the ground, and so is the air the World's `WindSource`s move there. `position` is the place asked about, the point's own where it is left out. Its way turns from place to place and from moment to moment, so a wave's phase is taken from the place, `drift` and the time and never from a place multiplied by the wind's direction: far from the origin a turn of a degree is a whole wave there. A stalk that bends as one asks at its root: the point (0, 0, 0) through a `transform` from `object` to `world`.

What the processor draws by the wind asks `render_scene::windAt`, and `airAt` for what sources move; `material.slang` has the same formulas. Particles ask `windAt` alone, since all effects feel one wind, the nearest one's. `AMaterialBendsToTheWindTheProcessorKnows` holds them together, so change both or neither. A change of the component's velocity or `gust` is eased on each client within about a second (`CarriedWind`); in an edited World it is taken at once.

Players share the wind the component names, and not always its gusts. Each client sums the drift from the presented time, and begins as if the wind had blown so since the World began. So everyone has the same gusts of a wind that never changed, and a player who joins after a change has others. The drift is never part of the simulation, and nothing a game decides may read it.

A `WindSource` is a capsule of moving air, which it drags along by its entity's `Velocity3D` (never by the change of its place, which a restored World and a tick run again do not know), and its wake a few more along the way its middle went, laid by the time and not by the distance, each with an age by which it weakens and widens (`MovedAir`). They lie in the World and are worked out anew each frame, so a camera's cut changes nothing near it, a source that jumps (`world::Jumps`) leaves its wake where it was, and a World without a source costs a comparison. A view sorts them into cells of 8 meters over the ground, up to 256 meters from the eye, and a point works out the sixteen its cell names at most, the strongest there, wherever the eye is (`packedAir`, `airAt`). A cell that has more counts each by how far it is over the strongest it leaves out, so one that falls out has faded by then, unless all seventeen are about as strong. A view keeps 256 stretches of air in all, the strongest and nearest, some thirty sources that move; past that the rest is left out at once, without a fade and by where the eye is. What found no room is among the frame's figures (`moved_air_left_out`). Where several blow at once the air goes no faster than the fastest of them. The rows lie behind the materials' in one buffer, which every stage that places a vertex or shades a pixel reads already. Air does not go round a wall. A wake is each client's own, as the gusts are: what a game decides on the server, a sail that draws or a torch that goes out, asks `rawframe.wind`'s `at`: the World's steady wind and what the sources blow and drag along where they are, never a wake or a gust. Its formula is the module `wind`'s, over which `airAt` lays ages and eddies, and it gives the same bits on every machine (`GameWinds`, gathered as each tick begins).

Nothing here may change at once: which end of a source leads, whether it stands, which stretches a cell names. `ASourceLedAnywhereChangesTheAirNoFasterThanItGoes` leads one along a path in steps of two lengths and holds the largest change of the air to half in half the time, which a choice made from one frame to the next is not.

## Blob and program materials

The cook compiles a surface material one of two ways:

- **Blob.** Most graphs fold into a compiled parameter blob, little-endian, that the scene's shaders read without the document. Drawing a blob material needs no shader of its own, so it costs no compile and runs on every backend at once.
- **Program.** A graph the blob cannot fold (a coat, anisotropy, moving vertices, the time or the wind, inline Slang, more texture logic than the blob holds) is written as Slang implementing the scene's `IMaterial` interface and linked with the scene's containers through the pinned shader toolchain, one container per backend, plus the shadow pass's. The first four textures it reads in the fragment stage take the scene's own material slots; the rest are bound in a table of the material's own, which only its containers declare. A program material that moves its vertices places them in every pass, the depth prepass and shadows included; one that transmits is drawn after the opaque models, reading a copy of what they made.

Without the shader toolchain, a program material is refused by the cook and everything else cooks as before. At run time nothing compiles a shader.

A program reads the scene's blocks and slots as they lay when it was linked. So it carries the digest of the scene's shaders it was linked with (`program_scene.digest`, which `tools/gen_shaders.py` writes), and a renderer built of others draws its models as if it had no program and says so once a run (`scene_programs_of_another_scene`): how many materials, and both digests. Cooking the game again with that engine's shaders mends it.

## Traps

- An unconnected input at its default is left out of the document; writing the default is refused, so a document has one form.
- A program material reads at most six textures in the fragment stage and eight in the vertex stage; one read in both counts in each. A device lets a stage bind sixteen; the scene's fragment stage binds ten of its own and declares its four material slots in every container, used or not, so the six fill those four first.
- A mesh's values (`rawframe/vertex_values@1`) go to the fragment stage only in containers of a graph that reads them there, two four-part inputs at most; the vertex stage reads them from the mesh's buffer.
- In the vertex stage a texture is sampled only at a level the graph names (`sample_texture_2d`'s `level`), or read by the texel (`texel_2d`): no pixel's size picks a level there. A normal map and a tangent are refused in it.
- A material input left unread by a fragment entry is dropped by Slang, which is why the check refuses fragment inputs that are never read.
