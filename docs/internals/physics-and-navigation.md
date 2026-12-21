# Physics and navigation

Physics is simulation: it runs on the server, steps on the World's tick, and gives the same bits on every machine. The modules are `physics` (what 2D and 3D share), `physics2d` over Maul2D, `physics3d` over Maul3D, and `navigation` over Maul Nav. Each library's types stay behind its module.

## Contents

- [Two dimensions and three](#two-dimensions-and-three)
- [The step](#the-step)
- [Collision](#collision)
- [Characters, joints and attachments](#characters-joints-and-attachments)
- [Queries](#queries)
- [Navigation](#navigation)

## Two dimensions and three

2D and 3D are equal and separate: a game's `physics2d` or `physics3d` line (one at most) gives its World one physics world, the engine's physics components (`rawframe.physics2d.body`, `.pose`, `.velocity`, `.impulse`, `.contact` and the 3D equivalents) and one step system. A 2D game carries no 3D cost. What both share is the vocabulary in `physics`: motion kinds (static, kinematic, dynamic; sleep is a state, never a fourth motion), the collision document, joint axes and the ground state of a character.

## The step

One system per World, `rawframe.physics2d.step` or `rawframe.physics3d.step`, steps in the simulation phase:

1. Bodies follow their entities, in entity order: an entity that gained the body components gets a body, one that lost them loses it, and a changed body component makes the body again.
2. What gameplay wrote since the last step goes in. A pose that is not what the last step wrote is a teleport, which makes the body again there, so a body put somewhere carries nothing of where it was. A velocity is a new velocity; an impulse is applied and cleared.
3. Joints follow their entities as bodies do. Constant forces (`force`) are applied to their dynamic bodies for this step, and align drives (`align`) are made, aimed or taken away to match their components: each is a motor joint pulling its body toward a kinematic anchor that sits at the target, so the spring is solved with the bodies and stays stable however stiff.
4. Every character, in entity order, takes the stance it wants as far as there is room, finds how far it can move along the velocity gameplay wants (climbing a step on the way) and is given the velocity that takes it there, and pushes the light dynamic bodies that stopped it; then the world steps once, with the game's substeps, and each character standing on a body that moved is carried with the point it stands on.
5. Contacts are written from the step's contact and overlap streams, and every body's pose and velocity are written back.
6. Attached entities are put at their parent's pose and offset, parents before children.

The 2D step takes ticks of one microsecond to ten seconds, the lengths Maul2D steps; at any other tick rate it fails before it changes anything. A kinematic target too far to reach within Maul2D's speed limit in one tick is cleared and not carried out, and the statistics count only the targets carried out.

Gameplay that pushes bodies runs `before` the step; gameplay that reads where they went runs `after`. Nothing in the step depends on addresses, hash order or time, so a predicting client that makes its player's body again where the server says steps exactly as the server did ([prediction.md](prediction.md)).

## Collision

A game has one collision document (`collision` lines): classes, each with a name and a durable identity, a rule between pairs of classes (`collide`, `trigger` or `ignore`), and the rule for every pair not listed. It becomes the libraries' category and mask bits: a solid meets another class's solid where the rule is `collide`, and its sensors where the rule is not `ignore`. Bodies may be shapes, meshes the cook made (`mesh` lines, including blockouts and terrain) or a tilemap's tiles. A body's `dominance` settles who pushes whom between dynamic bodies without game code running per contact: in a contact, the higher side is not pushed by the lower, so a vehicle or a character's body drives through light crates rather than being shoved by them; static and kinematic bodies outrank every dynamic one, and joints are unaffected.

## Characters, joints and attachments

A character controller moves a body along the velocity a game wants, slides along what it meets, and reports its ground state: on a surface no steeper than it may stand on, or pressed against one too steep. A surface too steep to stand on is a wall: sliding along it never turns a wish that does not rise into one that does. A grounded character climbs a step no taller than its `stepHeight` in the same move, and its ground is then the tread a ray just past its front finds, since a capsule resting on a step's edge touches only the edge's slanted normal. It rides what it stands on: after the step it is swept along by how far the point under it moved, without that carry entering the velocity gameplay reads back. With a mass it pushes dynamic bodies up to a set multiple of it, giving each the speed it was stopped short by, less as the body is heavier. Its stance resizes the capsule with its feet in place, shrinking at once and growing only into room. Everything it keeps is in its component (its ground, its stance), never in the physics world, so a predicting client that puts a state back moves it exactly as the server did; the engine's controller is built on the libraries' mover kits rather than Maul3D's own character, which keeps that state inside the library and sees every shape. Joints hold each axis of their frame free, limited or locked, or are of another kind: a distance joint (a rope, a rod, a spring), a wheel on a suspension spring, a pulley over two fixed points, or a gear coupling two spins. A gear holds nothing but the coupling, so both its bodies must turn on hinges to one common frame (Maul3D's mounting contract); it adds no reaction to that frame. Springs act where the libraries have them: the distance joint, the wheel's suspension, in 2D the hinge and the slider, each pulling back toward where it was made, and in 3D the generic joint: each linear axis not locked toward `springLength` along it, and one angular axis (the limited one, a hinge's free one, or a ball's twist about the joint's axis) back to the joint frames meeting, as Maul3D lets one angular axis carry a spring. An attachment puts a child entity at its parent's pose and offset, after the step, and a kinematic body may follow an animated bone.

## Queries

Rays, sweeps and overlaps are doors of `rawframe.physics2d` and `rawframe.physics3d`, read against the last step. A lag-compensated query (`castRayAt`) casts back to the moment a player saw, against the poses the physics world kept for that many ticks, rewinding only what that player's connection had been sent. The bytes a World may keep of past poses are bounded.

## Navigation

A game's `navigation` line (with `physics3d`) has the server bake one navmesh for one agent (radius, height, step, slope and cell) from the static bodies, which `physics3d` gives as triangles, tile by tile, and bake again only the tiles whose bodies change. The same geometry and settings give the same bytes everywhere; the navmesh's fingerprint, a hash of every tile's bytes in place order, is a golden value. Navmeshes are baked in memory and never stored, so a new Maul Nav simply bakes its own.

Programs ask the way with `navigation.next`. Each search is bounded by Maul Nav's query limits, the polygons it visits and the length of the path it finds; the navigation line's `nodes` and `length` set them, 8192 and 1000 m as Maul Nav's defaults unless given, and one query context of that size serves every search. A game's `area` lines name kinds of ground: each static body with a `rawframe.navigation.surface` has its triangles baked as that area (Maul Nav's per-triangle areas), a body whose area changes is baked again, an entity with a `rawframe.navigation.volume` gives the ground in its box that area or closes it (Maul Nav's bake volumes, the box turned about +Y alone and taken in entity order, the last holding a cell winning, a volume made, moved or removed baking again the ground it covered and covers), and every path weighs each area's cost a meter and entering cost through Maul Nav's query filter; `navigation.nextWithin` also leaves out the areas a walker may not use. A tilemap is also a grid, made on its first asking on the server: each cell one of Maul Nav's areas (closed for a solid tile, one for each cost a `cost` line gives, the rest walkable at one a meter), searched by `mnavQuery_FindGridPath` on four or eight neighbours for `navigation.gridNext`. A client answers no way, as for the navmesh. A game with a `waypoints` line places waypoints, each with an identity of its choosing, and roads between two identities; the `rawframe.navigation.waypoints` system gathers them in World order each tick and gives Maul Nav the graph when it changed (`mnavGraph_Set`), a road's cost a meter as an area, and every road touching a closed waypoint in an area the filter leaves out. `navigation.graphNext` answers from that graph with `mnavQuery_FindGraphPath`, on the server. Agents with the `rawframe.navigation.agent` component steer round each other: the `rawframe.navigation.avoid` system, before the 3D step, turns the velocity a game set into the nearest one that keeps clear of the other agents (ORCA). The same agents give the same velocities in any order, on every target.
