# The World

A World is one authoritative ECS domain: entities, their components, and the systems that change them, ticked at a fixed rate. The modules are `schema`, `world`, `world_runtime`, `world_snapshot` and `world_save`.

## Contents

- [Components and the registry](#components-and-the-registry)
- [Entities](#entities)
- [Storage and queries](#storage-and-queries)
- [Systems, the schedule and barriers](#systems-the-schedule-and-barriers)
- [What came and went](#what-came-and-went)
- [Ticks](#ticks)
- [Checkpoints](#checkpoints)
- [Saves](#saves)

## Components and the registry

A component type has a stable 128-bit identity (a game's `component` line gives it as a UUID) and a layout. The registry is built once from every type a World will hold, validated, frozen and shared; each World binds one explicitly, and there is no global registry. Within a frozen registry each type gets a dense runtime index, assigned in ascending order of stable identity, so the same types always give the same indices. A runtime index is never durable: it means nothing outside its registry.

Components are plain data. A component may hold an entity, which a checkpoint and a save write as a reference rather than as numbers; a game says which fields do with `entity` lines.

## Entities

An `EntityHandle` is a 32-bit slot and a 32-bit generation, valid only in the World that issued it. Generation 0 is never live, so the default handle is null. A destroyed entity's handle is stale at once, and so is every copy. Handles are never persisted, replicated or handed to Kest as numbers: replication maps entities to its own `NetEntityId`, checkpoints to their own entity ids, and saves to persistent identities.

An entity that must be found again across saves opts into a persistent identity, `rawframe.world.persistent`, as ordinary component data. An entity a scene brings is named from the scene's identity and its own id there, so the same level spawned again gives the same identities; an entity made while the World runs draws one from the World's random stream for it.

## Storage and queries

Components are stored by archetype: entities with the same set of component types share columns. A query names terms (`read`, `write`, `with`, `without`) and visits every entity whose archetype has all the required ones and none of the excluded. Iteration is in archetype creation order, then row order, both of which follow from the World's history alone, so the same history always iterates the same way. Matching archetypes are cached; only archetypes made since a query's last run are examined. Each archetype counts the rows that came or went, and each of its columns the times it was handed out to be written; a column query gives each chunk the sum as its version, so a reader that saw the same version before knows nothing changed there (replication's dormancy). The counts never reach simulation state.

## Systems, the schedule and barriers

A system declares the components it reads and writes, the systems of its phase it runs before or after, and the random streams it draws from. The schedule compiles those declarations into an order; two systems that conflict on a component never run as if unordered. The World's phases are fixed and closed:

`begin_tick`, `apply_inputs`, `pre_simulation`, `simulation`, `post_simulation`, `commit`, `replication`, `end_tick`.

While systems run, the World's structure is locked. Creating and destroying entities, and inserting and removing components, are recorded into the system's command buffer and applied at a barrier. Recording never allocates: a buffer's capacity is reserved up front, and recording past it fails with `resource_exhausted`. A component value may name an entity created earlier in the same buffer; the barrier replaces it with the real handle. A system that returns an error has the commands it recorded that tick discarded and the error reported; the other systems still run.

Kest systems never write the World directly: they stage changes through the same buffers ([kest.md](kest.md)).

## What came and went

The World's lifecycle records the components entities gain and lose and the entities destroyed, for the readers that watch them, in the order the structure changed. A system's commands are recorded at the barrier that applies them. A removal keeps the component's last value, for plain data, and a destruction records each component it removes before the destruction itself. Nothing is recorded that no reader watches.

Each reader, a system by its identity, has a cursor and reads every change once from it. It marks them read when its run succeeds, and a change every reader has read is let go. The lifecycle holds at most 8,192 changes and 256 KiB of removed values, and has at most 64 readers. Past those bounds the oldest changes are dropped and counted, so a reader that never runs costs a bounded amount. It is World state, and a checkpoint carries it in one chunk: entities by their places, nought for one no longer live, and only the changes of the components the checkpoint carries.

## Ticks

A tick is a 64-bit count, never derived from accumulated seconds and never skipped. The tick rate is an exact fraction, ticks per seconds. Ticks owed accumulate from monotonic time; at most a set number run in one Host iteration, and the rest is debt, measured and never folded into a larger step. Time a World stands still on purpose (paused, or held at a debugger's breakpoint) is not owed. See [runtime.md](runtime.md#the-host) for what an overloaded World does.

`world_runtime` holds the running World for the other participants: the simulation, its players, picking, the profile of its last ticks, and the replacement of the World between ticks after a restore. A participant that keeps entity handles watches the World's replacement count and lets them go when it changes.

## Queues

A World holds message queues (`rawframe/world/queues.h`): typed values in the order written, each with the tick it was written in and its place in its queue, kept the ticks the queue says and dropped at the start of the tick after. Each reader, a system by identity, has a cursor: the first place it has not read. A queue's bounds are fixed when it is declared: its value's bytes, its ticks, the most it holds, and so the most it can come to, which a checkpoint chunk always fits. `world_kest` declares a game's queues, stages what a run writes, and lets it join the queue only when the run succeeds, as a run's commands and writes are kept.

## Checkpoints

A checkpoint is a complete, canonical, integrity-checked artifact of one committed World: a header, the entity directory, component rows by type in row groups, the World's random streams, the mods it ran with, each of its message queues, its lifecycle, how it holds its entities, the states kept beside it, a manifest, and a completion footer, with SHA-256 over every chunk and the whole. What it holds is the World's projection: the components that persist and their fields, each written field by field in a declared order, never as memory, so padding and layout never reach an artifact.

How a World holds its entities decides what comes next: which slot a new entity gets, and in what order systems walk them. A checkpoint carries it (`world::WorldStructure`): each entity's slot, the free slots in the order they are reused, and every table in the order it was made, with its rows. A restored World so numbers and walks its entities as the original would, and steps on as it does. Generations are not carried: each slot starts at its first one, and what named an entity that is gone names none. Two tables that differ only in components the projection leaves out are one in a restored World, where the first of them was.

Something that steps with the World can have state that no component says, as a physics solver does. It gives the Simulation a `StatePart` (`rawframe/world_snapshot/part.h`), and a checkpoint has that part's bytes in chunks of its own, under the part's identity. They name entities by their places, as rows do. A part's state that does not fit beside the World is left out, and one of another version or setup is left aside when it is read; the log says so (`checkpoint_part_left_out`, `checkpoint_part_left_aside`), and what steps then starts from the components alone. Generation 1 had neither states nor the entities' slots and order. It is read as before, and its World numbers its entities from the first slot on.

Restore reads a checkpoint into an empty candidate World built off to the side and publishes it in one exchange between ticks; it cannot fail once published. A checkpoint of another game, schema or profile, one past its limits, or one with a reference to nothing it holds is refused with a typed error, and the running World is untouched.

## Saves

A save is the game's curated record, not the World's: a game declares a save document as the components it keeps of its persistent entities (`save` lines), and a player's save as what each player keeps. Capture reads exactly that projection into canonical bytes. Reading checks every byte before anything happens; applying stages the result into the running World through one command buffer at a barrier, completely or not at all. A save written under an older declaration of the same document is migrated as it is read, by field name, without game code; of a component declared since, it says nothing, and an entity keeps its own.

A field that names an entity which is gone is saved as none, as in a checkpoint. So is one that names a live entity without a persistent identity, a player say, with the record `save_reference_unnamed` once for each field: a save refused for it would leave the World unkept for as long as a player is named. What a save names and neither it nor the World holds as it is applied becomes none there, with the record `save_reference_gone`: something without a saved component, or in a player's case something of another World. A reference never costs anybody the rest.

A save holds at most 65,536 entities and 64 MiB. Past four fifths of either the log warns (`save_near_limit`), and past the limit the World is not kept, with an error each time that says what it came to, while its players still are.

Where saves are kept is a store's business: a store keeps bytes under a slot name, never truncates, and never destroys the save before it until the new one is whole. A World's slot is held from before it is read until the process ends, so of two servers one is refused instead of writing back what it read over what the other kept since; players' slots are not, since servers with Worlds of their own may share them. Where the directory cannot tell who holds it, the server starts and logs `save_not_held`. A player who joins before their last save is written is given it from the queue, and one whose save does not apply is not kept until they join with one that does (`player_save_not_kept`). Stores block, so they run on a blocking-I/O worker or the Host thread. The operator chooses the directory, the slot and how often (`save.*`).
