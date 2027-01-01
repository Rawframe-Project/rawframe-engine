# Animation

Animation is part of the simulation: the server plays what gameplay reads (a sword's bone, a hitbox), and clients play what they show. How it works is in [animation internals](../internals/animation.md).

## Documents

Animation is authored as `.rfanim` documents, each with a sidecar:

- a **skeleton**: bones in order, each with a stable identity and a bind pose;
- a **clip**: tracks of keys over a duration, events and sync markers, and property tracks and flipbooks. Sync markers name the moments that clips blended in phase have in common, such as `left_down` and `right_down`: give them to each gait and to none that stands, and feet fall together whatever the clips' lengths;
- a **graph**: what plays, driven by typed parameters: clips, blends, blend spaces, additive layers, one-shots, state machines with transitions, masks, two-bone IK and look-at, and root motion;
- a **variant**: a graph with other clips;
- a **mask**: the bones a part of a graph owns.

A glTF's skin and animations become documents with:

```sh
rawframe-animation from-gltf <source.gltf | source.glb> <directory> [loop] [additive bind | additive first_frame]
```

It refuses with an error what it cannot take as it stands: a channel whose times do not rise from one key to the next, and one whose values do not have the shape it needs. A clip made to loop often has its last time twice; take one of the two keys out. The [bounds on a glTF](assets.md#meshes) hold here too, and a skeleton has at most 1024 bones.

## In a game

```
animator 51f0c0de00000001 walker.rfanim parameters game.gait
animator 51f0c0de00000002 archer.rfanim subset 5d0a7e3c91b24f68a0c3e7d1942b6f85
```

An entity with a `rawframe.animation.animator` component plays the graph its animator names. `parameters` names a component with one field for each of the graph's parameters, which set them every step: a `float` from an f32, an `int` from a u32 or from an enum that names a state (below), a `bool` from a bool, a `vec2` from `<name>.x` and `<name>.y`. One system, `rawframe.animation.step`, plays every animator once per tick in the simulation phase.

An event is a moment of its clip, or lasts from its `time` to its `until`, as a weapon's damage does:

```json
{ "event": "3c0de00000000001", "name": "hurts", "time": 0.25, "until": 0.5, "relevance": "simulation" }
```

One that lasts is told when it begins and when it ends (`AnimationEvent.edge`), and `Animation.during` says at any step whether an entity is in it. It ends too where its clip is blended out, started again, or left for another graph, so every begin has its one end. No end is told where a saved game or a checkpoint is loaded; `Animation.during` is right there too. In a looping clip its `until` may lie before its `time`: it lasts over the wrap.

A blend space (`rawframe/blend_space_1d@1`, `rawframe/blend_space_2d@1`) follows its parameter as if on a spring: it is nine tenths of the way to another place after `"ease"` seconds, 0.2 unless it says otherwise, and all of it after some two and a half times that. So a game sets the pace it wants in one step, and its figure passes through a walk on the way from standing to a run, its root motion gaining speed with it. A pace that rises by itself, as the speed of a body in physics does, is followed half of those seconds late, 0.1 s: give a smaller `"ease"` where such a pace is smooth already. Only the blend space takes its time: a transition's conditions see what the game set at once. A figure begins where its parameter is, and `"ease": 0` shows every change in the same step, for what is no pace, such as an aim that the game moves by itself.

A `rawframe/state_machine@1` moves by the conditions of its transitions. It may also be sent: its `target` names an `int` parameter, the state to be in.

```json
"params": {
  "entry": "away",
  "target": { "parameter": "6a00000000000009" },
  "transitions": [
```

The machine goes there by the fewest transitions and stays until the parameter names another state, or none. On the way the target stands for the transitions' parameter and event conditions, while `phase`, `finished` and `cooldown` still hold: a sword is drawn to its end before it is held. The target is a state and not a call, so it replicates as any field does, and one who joins later starts in it. Every state a figure can be in needs a way to each target the program names; the cook tells of a state that has no way out.

A program names the state by a case of an enum of its own, called as the state is:

```kest
enum Stance {
    nowhere
    away
    drawn
    held
}

struct Arms {
    stance: Stance
    at: u32
    ready: u32
}
```

`stance` is the parameter's field: set to `Stance.held`, the sword is drawn. Names are matched as the game is cooked and as it starts, so the order of the cases does not matter and a state added to the graph shifts nothing. The first case may be no state's name, and sends the machine nowhere. Any other that is no state's name is refused, with the names there are. A state without a case is no fault, and the cook tells of it. A state called as a word of Kest, such as `none`, cannot be a case.

A field may be a `u32` instead, the state's number from 1 in name order, with 0 for none. The cook cannot tell a wrong number, and a state added shifts those after it. `Animation.state` answers by that number:

```kest
const HELD: u32 = 3

fn watch(count: i32, arms: [Arms], entities: [world.Entity]) {
    let i = 0
    while i < count {
        arms[i].at = animation.state(entities[i], SWORD).state
        if arms[i].at == HELD {
            arms[i].ready = arms[i].ready + u32(1)
        }
        i = i + 1
    }
}
```

`SWORD` is the machine's node, a `u64`.

One graph serves every weapon a figure holds: a variant names the graph, by its path, and by the clip node the clip that node plays instead.

```json
{
  "formatVersion": 1,
  "kind": "animation.variant",
  "graph": "walker.rfanim",
  "clips": {
    "1f00000000000001": "52771075251e7361deaecf4939c72e56"
  }
}
```

An `animator` line names a variant as it names a graph. Between animators of one graph and its variants an entity goes on: its states, transitions and shots stay as they are, and each clip is as far through as it was. Changed to any other graph it starts anew. To start anew in the same graph, take the entity's Animator away for a step. The pose changes at once, so change it where the hands are out of sight or a draw hides it.

A clip that plays once over what runs, as an attack or a wave does, is a shot of a `rawframe/one_shot@1` node. The node takes a `base`, and any number of shots by name:

```json
"4f00000000000004": {
  "type": "rawframe/one_shot@1",
  "params": {
    "fadeIn": 0.1,
    "fadeOut": 0.2,
    "mask": "5d0a7e3c91b24f68a0c3e7d1942b6f85",
    "trigger": { "parameter": "6a00000000000001" },
    "which": { "parameter": "6a00000000000002" }
  },
  "inputs": {
    "base": { "node": "1f00000000000001", "output": "pose" },
    "kick": { "node": "2f00000000000002", "output": "pose" },
    "strike": { "node": "3f00000000000003", "output": "pose" }
  }
}
```

Each time `trigger` goes up, the shot `which` names plays from its start, by a case of an enum or by its number from 1 in name order, as a `target` does: here 1 is the kick and 2 the strike. So a program attacks by adding one to a field of its replicated component, and everyone sees it, but not who joins later. Where a client had it too early and the server takes it back for a while, the shot plays again once it comes. A `which` of 0 stops what plays. `Animation.shot` says what plays, by the same number, and how far it is.

A state machine beneath a shot goes on as if nothing covered it; the game is told only the events of what is seen. So a run hidden whole by a kick has no footsteps, and with a `mask`, under which its legs are seen, it has them.

Programs read a bone's place and the events a step fired through `Animation.bone` and `Animation.event`, and may ask for a transition. Root motion moves the entity through a `RootMotion` component, and a kinematic body may follow an animated bone.

`subset` names a mask: a dedicated server poses only those bones and every bone above them, so its hitboxes cost only what they read.

## Drawn

A client draws skinned meshes posed by the animators it mirrors, and runs presentation animation (a sprite sheet's frames, a look only shown) in present systems over its mirror; that never reaches the server.
