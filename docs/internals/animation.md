# Animation

Skeletal and property animation as deterministic simulation, played on the server where gameplay reads it and on clients where it is shown. The modules are `animation` (documents, sampling, graphs and their evaluation), `world_animation` (animators in the World), `springs` (what hangs on a drawn figure) and `animation_import` (glTF skins and animations into documents).

## Documents

Animation is authored as text documents in one canonical form each, the `.rfanim` family, which the cook keeps as resources the runtime reads as it would the source:

- a **skeleton**: an ordered bone hierarchy, each bone with a stable target identity and a bind pose;
- a **clip**: tracks of keys over a duration, with events and sync markers; property tracks and flipbooks are discrete tracks;
- a **graph**: the one animation authority, a DAG of nodes on the shared graph grammar ([materials.md](materials.md#graph-documents)), driven by typed parameters: clips, blends, blend spaces with phase sync, additive layers, state machines with transitions, masks, two-bone IK and look-at stages, and root motion;
- a **variant**: a graph with other clips, a source alone: it is cooked into the graph it makes;
- a **mask**: which bones of a skeleton a part of a graph owns;
- **springs**: the chains of a skeleton that lag behind it, drawn and never simulated.

A graph names its clips, and a clip its skeleton, by resource identity. `rawframe-animation from-gltf` writes a glTF's skin and animations as documents.

Every document is read and written within named limits (`SkeletonLimits`, `ClipLimits`, `GraphLimits`), past which it is refused as over its limit. A clip's keys are bounded twice: 65,536 on a track and 4,194,304 in the whole clip. The whole-clip bound matters because glTF lets any number of channels share a sampler, so a source of a few hundred kilobytes can name every track's keys at once. A key takes 112 bytes, so a clip at the limit takes 448 MiB, within the gigabyte the importers' shipped limits hold an import to (a mesh at the mesh importer's limits peaked at 725 MB in a sanitizer build). That still holds 300 tracks, 100 bones moved, turned and scaled, at 60 keys a second for 3.9 minutes. The importer counts keys as it reads them, so it refuses a source before building past either bound.

## Evaluation

Sampling is pure and deterministic: the same clip, time and advance give the same pose and events on every machine, with no platform trigonometry in them.

**Maul Anim makes the poses.** The engine keeps what is time and place, in doubles: playheads, weights, machines, events, root motion and the fields clips animate. What is a pose is the library's, in single precision and with the same bits on every platform, compiler and backend: a clip's samples, the blend of them, limbs that reach and heads that look, where each bone stands, and a skin's matrices. `animation::Pose` is that pose from the clip to the skin. No step between makes another form of it, and no header outside the module shows the library. Its bones are in the skeleton's order, though the library works limb by limb. It uses AVX2 on x86-64 and NEON on arm64; on a processor without AVX2 a graph is refused (`ProcessorUnsupported`).

- **A clip is sampled as it is bound to its skeleton:** at the even rate its keys lie on, or so many times that rate that no bone turns by more than 16 degrees from one sample to the next. Between two samples the library turns a bone the straight way and not along the arc, which at that angle is 0.1 mm off at a meter from the joint. A fixed rate would not do: 30 samples a second of a run keyed 24 times cut its corners by 52 mm at the foot. A track with curves gets at least 120 samples a second. One that steps has none: it is played from its keys, so that a hand that flips is never seen half way. Keys on no even rate get 240, and a clip has 2,097,152 samples of bones at the most, so a long one has fewer a second.
- **The samples are compressed,** so that a point a meter from a bone, such as the tip of what a hand holds, moves by 0.1 mm at the most. Seven real clips of a person take 183 KB so, where their keys took 961 KB and plain samples take 3,060. Sampling them costs a third more than plain samples with those clips, and three times as much where every bone turns all the time: 0.6 ms for a thousand poses of 66 bones, where plain ones take 0.2. The keys of a clip's bones are let go of once it is bound, but for the tracks that step; the root's stay, since root motion is taken from them.
- **A pose stands** once it is worked out where each bone is in the model, which is half of what it costs. Most are only blended into the picture between two of them, so `stand` is called for what somebody asks of.
- **Between two poses** each bone turns on its own joint, so a limb keeps its length.

A graph is compiled once against its skeleton and clips and shared by every entity that plays it; each entity keeps its own instance, advanced then posed. An instance goes on in another compiled graph where the two are the same but for their clips, which a digest of each says.

## In the World

An entity with a `rawframe.animation.animator` component plays the graph of the game's animator it names (`animator` lines). The game's parameter component, one field for each of the graph's parameters, sets them each step. One system, `rawframe.animation.step`, plays every animator once per tick in the simulation phase, in entity order, and tells each entity how many events it fired; a program may ask the step for a transition. Programs read bones and events through the `Animation.bone` and `Animation.event` doors, so a sword follows its bone and a footstep plays its sound. An event that lasts is a state of the instance, in while its clip counts and its playhead is in it; its begin and end are told where that changes, and `Animation.during` reads it as it stands.

A step moves on what a figure is: its time, transitions, events, root motion and the fields its clips animate. That is so on every tick, on a server and a client alike, whether or not anyone looks. Its pose is made from that when something first asks for it after the step, once: a program for a bone, drawing for the figure, the digest for the summary at a stop and in tests. A question therefore writes, and only the thread that steps the World may ask. So a figure nobody asks about costs next to nothing, and one asked about late stands exactly as if it had been posed all along.

A dedicated server poses only what gameplay needs: an animator's `subset` names a mask whose bones, with every bone above them, are all the server poses, so its hitboxes cost only what they read. Root motion moves the entity through a `RootMotion` component, and kinematic bodies may follow an animated bone.

## On clients

A client poses the animators it mirrors for drawing; skinned meshes are posed by a compute pass on the device. It steps them once a presented tick, and draws each between its last two poses, by how far the frame is from that tick to the next (`WorldAnimation::show`): limbs go on evenly at any frame rate, a tick late, while events and transitions come at their ticks. A figure less than 64 lines tall in the picture is posed less often (`Figures::nearly`): its graph is played one to four ticks ahead, no longer than a fifteenth of a second, and it goes to the pose found there, right within about half a line. How far ahead goes by how sharply it moves, and a step that plays another thing than was foretold, as a blow does, or whose goal to reach for or look at has moved, ends the way. Only drawing asks so: what a program reads, the events, root motion and the digest never depend on it. A frame system that asks for a bone is told the one that is drawn; a present system, the tick's. Presentation animation (a sprite sheet's frames, a look that is only shown) runs in present systems over the client's mirror and never reaches the server.

A graph's springs (`rawframe/springs@1`) are hung on that pose last, in the picture alone: the `springs` module keeps how each figure's hang (`Swing`), moves them on by the presented time and writes them over the pose the palettes are made of. The World has no part in it, so a rollback, a restored World and a server know nothing of them. Maul Anim moves them, and is given only the bones the chains, colliders and centers need. Every scene that shows a World asks one `ShownFigures`, which hangs a figure once a picture, so both eyes of a headset see one mane. They fade in from 64 lines tall to 128, above where a figure is posed at every picture.
