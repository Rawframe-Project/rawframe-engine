# Mods

A game can let players' mods add content and behavior at points the game declares. A mod's code runs untrusted, on a Kest machine of its own with its own limits. How it works is in [Kest in the engine](../internals/kest.md#mods).

## What a game declares

```
mods curated
modapi mygame 2
approve someone/better-crates
extension crates data mygame.crate multi
extension crate_opened event mygame.opened after mygame.open write mygame.loot multi
extension pricing service mygame.price exclusive
extension spawn_rules replacement mygame.spawn exclusive
prefer pricing someone/economy
```

- `mods closed|curated|open`: no mods (the default), only the mods the game `approve`s, or any correctly signed mod that meets the Mod API.
- `modapi <namespace> <version>`: the game's Mod API, which mods are written against.
- `extension` lines declare points:
  - a **data** point takes values of one component, as scenes whose entities hold that component and nothing else, never executed;
  - an **event** point takes handlers, Kest functions run as systems right after the named game system, over the entities holding the event's component, writing only what the point lets them;
  - a **service** point takes one provider, a function the game calls through `Mods.<name>(value)`, which rewrites the value it is lent;
  - a **replacement** point lets one mod run its own function in place of a game system, over the same columns and in the same place; a predicted system is never replaceable.
- `multi` or `exclusive` says whether one or many mods may contribute; `required` makes a Composition invalid without one; `prefer` says which mod keeps an exclusive point when several claim it.

## What a mod is

A mod's description names its one target game, the Mod API versions it was written against, and what it contributes:

```
target someone/mygame
modapi >=2 <3
contribute crates crates.scene
program loot.kest
handle crate_opened opened
provide pricing price
```

A mod with code names one program, compiled from the `kest.project` beside it. It runs on its own machine under Kest's untrusted profile, with only doors marked safe for untrusted code, its own heap (`kest.mod_heap_bytes`) and fuel per handler (`kest.mod_fuel_per_handler`). The heap goes by the steps a mod has, 32 bytes for each, unless it is set: 512 KB for one mod alone, 64 KB for each of eight. A full heap is walked for a step for each 64 bytes, so a larger one than its steps can walk costs a mod a tick each time it fills. A handler that fails or runs out of fuel changes nothing. A player's machine compiles the program as the mod is loaded, and refuses one that asks for more than 64 MB or far more work than any game takes.

What a mod takes of a tick is bounded too, in steps of its program:

- **All mods with a program** have `kest.all_mods_fuel_per_tick` together, 16,000 steps, in even parts: with eight of them each has 2,000. So a mod that ran well beside two others can be refused beside eight. `mod_fuel`, logged at the start, has the number of mods and the part of each.
- **All handlers and services of one mod** share its part. Once it is spent, what is left of the mod does not run until the next tick.
- **Who runs the server may give more.** That one setting is enough. `kest.mod_fuel_per_tick`, the most of one mod, is the same number unless it is set, and so is `kest.mod_fuel_per_handler`, the most of one handler. A game cannot set them: what a mod may take of a machine is for its owner to say.
- A mod that spends its part in 60 ticks in a row (`kest.mod_spent_ticks`; 0 for never) is put aside: it runs no more, its services give the game's own values back, and what it made stays. A game's system that it replaced is the game's own again. It stays aside in checkpoints; a server started again from its save gives it a new chance. A checkpoint does not hold the heap of a mod's program, so a mod close to the limit of its heap may take a few steps more or fewer after a restore.

**What a step is worth:** a turn of a loop or a call is one, and so is about as much straight code as a turn of a loop may do. As an example, `quarry-canyon` shapes the whole land of quarry with 1,031 steps. How long the mods take on your own machine shows in `kest_summary`, which a server logs as it stops: the time that all Kest systems take of a tick, the mods' among them. Play once with the mods and once without, and compare.

**What the engine does for a mod** is paid in its steps too. A handler is called once for each group of entities with the same components, which takes one step and one more for each component it is lent. What it may write is copied, which takes one step for each 2 KiB. One that cannot pay for this is not called and takes the steps the mod has left, so a mod to which that happens tick after tick is put aside like one that runs out.

**A World that grows** can take a mod over its part. A turn of a loop is a step, so a handler that goes over its entities one by one gets through fewer than 16,000 of them in a tick where its mod is the only one, and fewer than 1,000 where there are sixteen. Two things help:

- **The mod spreads its work:** it takes a slice of its entities in each tick, and goes on with the next slice in the tick after.
- **Who runs the server gives more** where the World is large: `kest.all_mods_fuel_per_tick`.

The log warns in the first tick in which a handler is refused (`system_failed`), long before its mod is put aside. What a handler may write is copied whether it writes it or not, so let a point `write` no more than its mods need: `writtenBytesATick` of `mod_fuel` is what the handlers of one mod may write in a tick, in bytes.

A mod's own code has a fixed amount of work in each tick, and what it asks of the game counts too: a mod that runs past it is stopped, and one that does so again and again is put aside. It reaches no file and no network. It can still spoil the game it is for, by what the game lets it write and by the scenes it adds: run mods of people you trust.

The log names each handler (`system_failed`) and service (`mod_service_failed`) that was refused, with the steps the mod had, and a mod put aside (`mod_put_aside`). Run your mod on a server of your own before players do.

## Playing with mods

Mods are cooked with `rawframe-cook` and packed with `rawframe-build` like games. What Studio or `rawframe-author` cooked to play is not packed: it was cooked once, and a Build takes only what was cooked twice and compared. A Composition names the game's Build and the exact mods beside it (`rawframe-build compose ... --mod <mod root>`). Whether the game takes them is decided when the Composition is opened, under the game's policy. A checkpoint records the mods its World ran with.
