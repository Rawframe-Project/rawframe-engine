# Gameplay in Kest

A game's behavior is Kest: component types are Kest structs, and systems are Kest functions the World calls each tick. This page shows how they meet the engine. [Kest's own documentation](https://github.com/Rawframe-Project/kest) covers the language.

## Components

A component is a plain Kest struct, named by a `component` line with a durable identity:

```kest
struct Mover {
    x: f64
    z: f64
}
```

```
component 0ddf8849-b458-4e59-a943-cf645990ec84 starter.mover Mover
```

`rawframe-author component starter.mover Mover` writes such a line with an identity of its own; copy it into the description. The identity is what saves and scenes know the component by, so it stays when the name changes, and a copied line needs a new one.

The engine's own components (physics bodies, models, sprites, cameras, sounds, UI nodes) have Kest types in its library modules: `rawframe.physics2d`, `rawframe.physics3d`, `rawframe.model`, `rawframe.canvas`, `rawframe.sound`, `rawframe.ui` and the others. A game names them with `component` lines of its own, under its own names, as the starter does with `component ... starter.lamp rawframe.model.PointLight`.

## Systems

A system takes the number of matched entities and one array per column, in the order its `system` line lists them:

```kest
fn move(count: i32, sticks: [controls.Stick], movers: [Mover]) {
    let i = 0
    while i < count {
        movers[i].x = movers[i].x + f64(sticks[i].x) * SPEED
        i = i + 1
    }
}
```

```
system starter.move simulation move read starter.stick write starter.mover
```

It runs once for each group of entities that hold the same components. A system that names no column and no `with`, `without` or `entities` runs once a tick, with a count of nought: a spawner, a round's clock, a wave. A `read` column is the World's value; a `write` column is a copy that replaces the World's only when the system succeeds that tick, so a system that fails or runs out of fuel changes nothing. It is run again in the next tick, for as long as the game runs, and [the log says so](troubleshooting.md#something-in-the-game-never-happens). Systems order themselves with `before` and `after`; gameplay that moves physics bodies runs `before rawframe.physics2d.step` (or `physics3d`), and gameplay that reads where they went runs after.

## Doors

A door is an engine function a program calls through an `extern fn` its library module declares. The cook refuses a program that asks for a door no server has, and names the door.

A component's doors are declared by the game itself, under its type's own name, a library's type too: `extern fn Clock.count() -> i32` and `extern fn Clock.get(entity: world.Entity) -> clock.Clock` for a component of type `rawframe.clock.Clock`. Where two components' types go by one name, neither has doors, and a program that asks for one is refused: give one of them a type of the game's own. A type of the game's own keeps its name before a library's.

| What | Doors |
|---|---|
| Entities | `world.create()`, `world.destroy(entity)`, `world.tick()`; `world.jumped(entity)` in the system that puts an entity somewhere instead of letting it go there, as for a respawn or a portal, in a game that names `rawframe.world.jumps` on its `replicate` and `interpolate` lines (a camera that goes with it cuts there, however near: nothing of the picture before is blended in, and the exposure is set anew; the count is the entity's own, so a rider's camera is cut by its vehicle's jump only past 10 m, where distance alone cuts); for each component type, `<Type>.insert(entity, value)` and `<Type>.remove(entity)`. |
| Other entities | With `lookup <component>` on the system's line: `<Type>.get(entity)`, `<Type>.has(entity)`, `<Type>.count()` and `<Type>.entity(index)`. |
| Randomness | With `random <stream>` on the line: `random.below(stream, bound)`, `random.below64`, `random.unit(stream)`, `random.weighted(stream, weights)` (a place picked in proportion to its weight), `random.shuffle(stream, values)`, and points evenly spread `onCircle`, `inDisk`, `onSphere` and `inTriangle`, the stream by its place in the line's list. |
| Prefabs | `scene.spawn(identity)` spawns a `prefab` line's scene whole. |
| Players | `replication.player()`: on a client, its own player. |
| Queues | `Queue.<name>(value)` in a system that `writes` it; `QueuedCount.<name>()` and `Queued.<name>(index)` in one that `reads` it. |
| Messages | `Messages.<name>(to, value)`, `MessagesToAll.<name>(value)`, `MessagesSeeing.<name>(entity, value)` and, with `holders`, `MessagesHolding.<name>(value)` on the server; `ReceivedCount.<name>()` and `Received.<name>(index)` in a client's present systems. |
| Commands | `Commands.<name>(value)` in a client's sample function; `CommandCount.<name>()`, `Command.<name>(index)` and `CommandFrom.<name>(index)` in the server's systems on the next tick. |
| Effects | `Effects.<name>(entity)` from a predicted system with `emits <name>`. |
| Physics | Rays, sweeps and overlaps in `rawframe.physics2d` and `rawframe.physics3d`, and `castRayAt` cast back to the moment a player saw, from where `poseAt` says they were shown. A 3D hit on a mesh or a terrain says in `material` which of the game's materials it met, by the identity of its `material` line, so a step on grass can sound of grass. On any other shape it is nought: ask the entity. `castShape` sweeps a box, a capsule or another shape turned as a pose says, so a door asks whether it can close. It names itself in the probe's `without`, or it is the first body it meets, and a class, or sensors are met too; `overlapShape` says who stands where a wall is to be built; `castRayEach` tells every body along a ray, for a shot that goes through more than one, and `castShapeEach` every one a sweep passes, as a sword's swing does. A body with a `Contact2D` or `Contact3D` is told how many bodies went into it or out of it in the last step; `entered` and `exited` give each of them by its index, so a sensor misses nobody when three pass at once. How deep a river is takes two rays. Give its mesh a static body with `sensor=true`, which stops nothing, and a collision class of its own: `castRayAmong` that class straight down meets its level, and `castRay` from just under that level meets the bed. A lift, a door or another kinematic body is moved by its `Target2D` or `Target3D`, written each tick with `set` true: it pushes and carries what it meets. A pose written instead is a teleport, which carries nothing. A body with an `AirDrag2D` or `AirDrag3D` feels the wind and the air it falls through. |
| Wind | `wind.at(x, y, z)` in `rawframe.wind`: how the air moves there, in meters a second, by the World's `Wind` and the `WindSource`s near it, as the tick began. A game declares one component of type `Wind` at the most. A source moves as fast as its `rawframe.physics3d.velocity` says, or in a 2D game its `rawframe.physics2d.velocity`; there `z` is 0 and a source's forward is its pose's +x. Gusts and wakes are drawn only, and it leaves them out. A client that predicts with it lists those components, and the sources' pose and velocity, with `nearby`; it hears of a change late, and the server corrects it. |
| Navigation | `navigation.next(fromX, fromY, fromZ, toX, toY, toZ)` asks the next step of the way across the navmesh, weighing the game's `area` costs; `navigation.flow(fromX, fromY, fromZ, toX, toY, toZ)` the same by a flow field the server builds once toward `to` and keeps for every later asking until the ground is baked again, so a crowd going to one place shares one search (eight goals a tick at most, past which it finds no way); `navigation.nextWithin(..., usable)` the same as `next` keeping to the areas `usable` names (bit n for area n, plain ground bit 1), and `navigation.area(name)` an area's number; a program that spawns, moves or removes an entity with a `navigation.Volume` marks or closes the ground in its box, baked again on the server; agents steer round an entity with a `navigation.Obstacle` (a circle, or a box turned about +Y, moving at its 3D velocity), and an agent's `navigation.AvoidLayers` names the groups it belongs to and those whose agents and obstacles it passes through; `navigation.gridNext(tilemap, fromX, fromY, toX, toY, diagonal)` the next turn of the cheapest way across a tilemap's cells, in the map's meters from its top-left corner, on eight neighbours or four (a search visits at most 8,192 cells), and `navigation.gridFlow(...)` the next cell by a flow field the server builds once toward the goal's cell and keeps (four goals a tick at most, on maps of at most 65,536 cells). A tilemap's `cost <per meter> <tiles...>` lines, a thousandth to a thousand a meter, make tiles dearer or cheaper to cross; a solid tile closes its cell. In a game with a `waypoints` line, `navigation.graphNext(from, to)` gives the next waypoint of the cheapest way across the waypoints and roads the game placed, by the identities it gave them. |
| Logging | `log.debug(message)`, `log.info`, `log.warning`, `log.error` and `log.about(level, entity, message)` in `rawframe.log`; `std.io`'s `print` and `write`. |

A whole number that does not fit its type stops the system: `+`, `-` and `*` past either end, `u32` ones below nought too, and a conversion such as `u8(300)`. So a count that may go below nought asks first, as `if left > u32(0)`. A sum that means to wrap, such as a hash, says so with `wrapping.add` and `wrapping.mul` of `std.wrapping`.

Creating, destroying, inserting and removing take effect at the next barrier, after the system ends: a system never sees its own structural changes in the same run.

## What came and went

A system that sets something up when a component appears, or cleans up when one goes, names it on its line instead of scanning for it every tick:

```
system shop.restock simulation restock write shop.till added shop.stall removed shop.stall destroyed
```

After its columns and scans, its function takes, for each term in line order:

- `added`: `count: i32` and `entities: [world.Entity]`, the entities that gained the component.
- `removed`: `count: i32`, `values: [T]` (each component's last value) and `entities: [world.Entity]`, the entities that lost it, by removal or destruction. Its component is plain data.
- `destroyed`: `count: i32` and `entities: [world.Entity]`.

Each holds what happened since the system's last successful run, oldest first. A change made by a system's commands counts at the barrier after it, so a system in the same phase sees it the next tick. A run that fails is given the same changes again. A system's first run is given every current holder as added, so the game's starting entities count too. An entity named in `added` may since have lost the component, and one in `removed` or `destroyed` may no longer exist. The arrays are read-only copies, so untrusted code may read them. A predicted system takes no lifecycle term.

## Randomness

Never use a clock or the platform for anything that decides gameplay. Draw from a World random stream the system declares: the same seed and inputs give the same draws on every machine, so a server, a checkpoint restore and a predicting client agree. A predicted system may not draw from a World stream.

## Timers

Declare a component of `rawframe.timer`'s types and the engine counts it, in ticks, before the simulation phase of every tick the World runs:

- **`Lifespan`** (`ticks`): the entity lasts that many more ticks and is destroyed at the end of the last. A query finds what is pending; removing the component cancels it.
- **`Timer`** (`left`, `period`, `fired`): `fired` is true on the tick `left` reaches nought, for the simulation phase's systems, and the count starts again from `period`, or stops without one. `timer.after(ticks)` and `timer.every(ticks)` make one.

The counts are component data, so a checkpoint keeps them and a paused World does not count. A predicting client counts its player's timers each predicted tick as the server does, so a predicted system that reads `fired` sees it on the server's tick.

## The hour of the day

`rawframe.clock` tells the hour of a World's day. Declare a component of its type `Clock`, replicate it, and set it on the server:

```
clocks[i] = clock.set(6.0, clock.lasting(u64(36000)), world.tick())
```

That is six in the morning, of a day that lasts 36,000 ticks (ten minutes at 60 a second). Any system, a client's present systems too, then asks for the hour with `clock.now(clocks[i], world.tick())`: from nought, and below 24.

- **Pace:** the hours that pass a tick. Nought stands still, and below nought runs back. `clock.turned(value, pace, tick)` changes the pace from the hour shown at that tick, so nothing jumps.
- **Cost:** the hour is worked out from the tick, so a running clock changes nothing and is not sent again. A checkpoint keeps it, and a paused World's clock stands.
- **Precision:** within a second of the day for 2^47 ticks after it was set, for a day of a minute or longer at 60 ticks a second.
- **Between ticks:** the hour is that of a whole tick, which is fine enough for light.

`clock.sun(hour, noon, rises)` gives the way the sun's light travels, for a sun that rises at six, stands `noon` radians high at twelve and sets at eighteen; `rises` is the yaw of a camera that looks at the sunrise. A present system writes it to the client's sun, with colors of the game's own:

```
fn shine(count: i32, clocks: [clock.Clock], suns: [model.Sun]) {
    let i = 0
    while i < count {
        let light = clock.sun(clock.now(clocks[i], world.tick()), 0.9, 0.0)
        suns[i].directionX = light.directionX
        suns[i].directionY = light.directionY
        suns[i].directionZ = light.directionZ
        suns[i].illuminance = 100000.0 * math.max(-light.directionY, 0.0)
        suns[i].color = u32(0xfff2e0ff)
        i = i + 1
    }
}
```

## Queues

A `queue` line declares values one system hands others in the same World, in the order written: a hit a score system, a sound system and a quest system each want to hear of. A system whose line says `writes hits` writes one with `Queue.hits(value)`; what it writes joins the queue when its run succeeds, so a system that `reads hits` and runs after it reads the value that tick, and one that runs before it reads it the next. Each reader reads every value once, oldest first, with `QueuedCount.hits()` and `Queued.hits(index)`, and has read them when its run succeeds; a run that fails reads them again. A value is kept the ticks its `lasts` says, then dropped whether read or not, so `lasts 2` lets a reader before the writer see each one. A queue holds at most `holds` values at once; a write past that fails the system for the tick. Queues are World state, kept by checkpoints, and a value holds no entity. A predicted system neither writes nor reads one.

## Limits

Each system has a fuel budget per tick (`kest.fuel_per_system`) and the program a heap (`kest.heap_bytes`). A system that exhausts its fuel is stopped for the tick, between any two lines, and changes nothing of the World, commands it gave before included; only the random streams it drew from have moved on. The server logs it and goes on.

## On clients

- **Present systems** (`present` lines) run on a client that draws, over its mirror of the server's World, and write only presentation components: where a sprite or model is drawn, what a camera looks at, which sounds an emitter plays. They never reach the server. There `world.tick()` is the server's tick the client is shown, a little behind the newest with interpolation: what is worked out from it agrees for every player, whenever they joined. It is not a count of runs: two runs may read the same tick, or skip some. It never goes back while the player stays admitted. It is nought until the World's first state is heard, so an admitted player can read nought for some frames. A player admitted again reads the new session's tick, which is lower if the server started again. To count a system's runs, keep a count in a presentation component.
- **Frame systems** (`frame` lines) are present systems that run in every frame drawn, where a present system runs once a game tick. On a screen of 144 frames a second at 60 ticks, more than half of the frames have no present system's run. Places that replicate are blended for each frame, so a camera that a present system aims at one steps while everything else glides. Rules of thumb:
  - What follows something seen, as a camera, belongs in a frame system. So does what must stand in the same picture as a jump, as what is shown or hidden by where the eye is: a present system may run a frame or two after the jump is seen. What happens once, or is counted, belongs in a present system: a frame system that plays a sound, sends a command, emits an effect, reads messages, asks for the cursor, draws for debugging, or creates, destroys, inserts or removes is refused, and changes nothing in that frame.
  - They run in the order of their lines, after the frame's present systems. Write first what moves and last the camera.
  - `rawframe.frame` gives the time. `frame.seconds()` is what passed since the frame before, at most 0.25 however long the game halted: multiply every speed by it. `frame.tick()` is the moment shown, as `world.tick()` with its fraction. It is the moment other entities are shown at, so a camera on the client's own player goes by that player's pose.
  - What hangs on a figure's limb, a sword in a hand, belongs in a frame system: `Animation.bone` gives it the bone as it is drawn, between two ticks. A present system gets the tick's own.
  - What turns or slides on something else, a wheel, a rod, a propeller, takes a `model.Turned` on its entity, written in a frame system from what the client already knows, as how far a train has run. The entity itself hangs on its carrier by an `Attach3D` that never changes. So nothing of the turning is sent, and it is even at any frame rate. The server knows nothing of it: a hit or a query meets the entity unturned, and what hangs on the entity does not turn with it.
  - A present system does not read what a frame system wrote to decide anything: how often it was written hangs on the screen.
- **The sample function** (`sample` line) turns the player's actions into their input component each tick, and may send commands. It reads actions through `rawframe.input` (`input.x(action)`, `input.y(action)` and the others), by the action's identity in the action set.

## Logging

A system writes records for whoever runs the game, never for its players, through `rawframe.log`:

```
import rawframe.log

log.info("a round began")
log.about(log.WARNING, entity, "fell out of the level")
```

Each is a record in the process's diagnostics, coded `game_log`, with the system that wrote it, the tick and the text; `log.about` also names the entity. `std.io`'s `print` writes an info record a line. A server writes them in its log; a client that draws writes its present systems' records in its own; a predicting client writes none, since the server writes the same once.

Records are bounded so a loop cannot flood the log: a message keeps its first 1024 bytes, a system's run writes at most 32, and a record repeating the one before it is counted rather than written again. What a run held back is told in one `game_log_held` warning when it ends. A run that fails keeps what it wrote before failing. `kest.log_level` (`debug`, `info`, `warning` or `error`; `info` by default) is the least level written, and `kest.log_mute` names systems, apart by spaces, whose records are left out. Logging writes outside the World, so untrusted code may not call it.

## Changing code while it runs

A server with `kest.reload_every` reloads the program when its sources change, between ticks, keeping the World. A program whose component types changed shape is refused, and the old one keeps running.
