<h1 align="center">Rawframe Engine</h1>

<p align="center"><b>A game engine where every game is multiplayer.</b><br>
2D and 3D. A server that decides, clients that predict, bots that test.<br>
A game is code and text files, made from a terminal, an editor or an agent.</p>

<p align="center">
<a href="https://github.com/Rawframe-Project/rawframe-engine/actions/workflows/ci.yml"><img src="https://github.com/Rawframe-Project/rawframe-engine/actions/workflows/ci.yml/badge.svg" alt="CI"></a>
<a href="https://github.com/Rawframe-Project/rawframe-engine/releases"><img src="https://img.shields.io/github/v/release/Rawframe-Project/rawframe-engine?color=ff7a1a" alt="Release"></a>
<a href="LICENSE"><img src="https://img.shields.io/badge/license-source--available-565d65" alt="License: source-available"></a>
<a href="https://scorecard.dev/viewer/?uri=github.com/Rawframe-Project/rawframe-engine"><img src="https://api.scorecard.dev/projects/github.com/Rawframe-Project/rawframe-engine/badge" alt="OpenSSF Scorecard"></a>
</p>

<p align="center"><img src="docs/media/hangar.avif" width="100%" alt="A steel ball swings through a brick wall in a hangar. The bricks fall in a cloud of dust."></p>

<p align="center">212 bricks, simulated on the server and filmed from a player's screen, with the player's bandwidth <a href="#when-a-lot-moves-at-once">set for it</a>.</p>

<p align="center"><a href="#quick-start">Quick start</a> · <a href="#a-whole-multiplayer-game">A whole game</a> · <a href="#multiplayer-line-by-line">Multiplayer</a> · <a href="#gameplay">Gameplay</a> · <a href="#picture-and-sound">Picture and sound</a> · <a href="#mods">Mods</a> · <a href="#made-from-a-terminal-an-editor-or-an-agent">Tools</a> · <a href="docs/README.md">Documentation</a></p>

Most engines add multiplayer later. Here there is no single-player mode to add it to: one person playing alone is a server with one player. A game that works on your machine already works online.

| | |
|---|---|
| **The server decides** | It runs the game. A client sends its input and draws what it is told. |
| **You feel no lag** | A client runs its own player ahead of the server, and is put right when they differ. Two lines turn it on. |
| **Shots hit what you saw** | The server casts a shot back to the moment on the shooter's screen. |
| **The same bits everywhere** | A World ticks at a fixed rate and gives the same result on every platform and compiler. |
| **2D and 3D as equals** | Sprites and tilemaps, or physically based light and shadow. Physics, navigation, animation, UI and sound for both. |
| **Safe with mods** | A mod's code runs in a sandbox on a fuel budget. An endless loop costs the mod its turn, not the server its tick. |

<p align="center"><img src="docs/media/city.avif" width="100%" alt="A pixel art city at night. Players with names over their heads run and jump across the rooftops and shoot at each other."></p>

<p align="center">Rooftops, in 2D: a server and its players, filmed from one player's screen. Pixel art by <a href="https://ansimuz.itch.io">ansimuz</a>.</p>

## A whole multiplayer game

Every player is a ball. The balls shove a pile of crates about. This is all of it: a program in [Kest](https://github.com/Rawframe-Project/kest), and a description that says what the server runs, what goes over the network and what a client draws.

**`starter.kest`**

```kest
module starter

import controls
import rawframe.model
import rawframe.physics3d
import rawframe.random

// Server: a player arrives with every field at nought and becomes a ball.
fn join(count: i32, bodies: [physics3d.Body3D], poses: [physics3d.Pose3D]) {
    for i in 0..count {
        if bodies[i].width == 0.0 {
            bodies[i].motion = physics3d.DYNAMIC
            bodies[i].shape = physics3d.SPHERE
            bodies[i].width = 0.6
            bodies[i].density = 3.0
            bodies[i].friction = 0.9
            poses[i] = physics3d.Pose3D(random.unit(0) * 10.0 - 5.0, 2.0, 7.0, 0.0, 0.0, 0.0, 1.0)
        }
    }
}

// Server: the stick rolls the ball, and the ball shoves the crates.
fn roll(count: i32, sticks: [controls.Stick], impulses: [physics3d.Impulse3D]) {
    for i in 0..count {
        impulses[i].x = sticks[i].x * 1.2
        impulses[i].z = sticks[i].z * 1.2
    }
}

// Client: every body drawn as the shape it has.
fn dress(count: i32, bodies: [physics3d.Body3D], looks: [model.Model]) {
    for i in 0..count {
        let b = bodies[i]
        looks[i] = model.Model(model.BOX, b.width, b.height, b.depth, 0xb8bcc4ff, u64(0), 0.0)
        if b.shape == physics3d.SPHERE {
            looks[i] = model.Model(model.SPHERE, b.width, b.width, b.width, 0xff7a1aff, u64(0), 0.0)
        }
    }
}

// Client: a camera and a sun.
fn frame(count: i32, views: [model.Camera], suns: [model.Sun]) {
    for i in 0..count {
        views[i] = model.Camera(0.0, 9.0, 15.0, 0.0, -0.5, 1.0, 0.1, 14.0, model.AGX, model.FIXED, 0.0)
        suns[i] = model.Sun(-0.4, -1.0, -0.5, 60000.0, 0xfff2e0ff, 0.01, 128000.0)
    }
}
```

**`shove.game`**

```text
program starter.kest
physics3d gravity 0 -9.81 0

component 32833106-536e-45df-80b2-d002cc92d33d shove.stick controls.Stick
component f08db22f-d293-456a-b170-fab23d90fbac shove.look rawframe.model.Model
component f3faa8e8-79ea-4723-8ad5-cfbc1d74bd1c shove.view rawframe.model.Camera
component 3ce1268c-9c80-42e3-bfec-3fee8ed2305d shove.sun rawframe.model.Sun

# The server's systems.
system shove.join simulation join write rawframe.physics3d.body write rawframe.physics3d.pose with shove.stick random places before rawframe.physics3d.step
system shove.roll simulation roll read shove.stick write rawframe.physics3d.impulse after shove.join before rawframe.physics3d.step

# What the World starts with: a floor, and a pile of six crates.
spawn 1 rawframe.physics3d.body motion=0 shape=1 width=12 height=0.5 depth=12 friction=0.8 rawframe.physics3d.pose y=-0.5 rawframe.physics3d.velocity
spawn 1 rawframe.physics3d.body motion=2 shape=1 width=0.5 height=0.5 depth=0.5 density=1 friction=0.6 rawframe.physics3d.pose x=-1.1 y=0.5 rawframe.physics3d.velocity
spawn 1 rawframe.physics3d.body motion=2 shape=1 width=0.5 height=0.5 depth=0.5 density=1 friction=0.6 rawframe.physics3d.pose x=0 y=0.5 rawframe.physics3d.velocity
spawn 1 rawframe.physics3d.body motion=2 shape=1 width=0.5 height=0.5 depth=0.5 density=1 friction=0.6 rawframe.physics3d.pose x=1.1 y=0.5 rawframe.physics3d.velocity
spawn 1 rawframe.physics3d.body motion=2 shape=1 width=0.5 height=0.5 depth=0.5 density=1 friction=0.6 rawframe.physics3d.pose x=-0.55 y=1.5 rawframe.physics3d.velocity
spawn 1 rawframe.physics3d.body motion=2 shape=1 width=0.5 height=0.5 depth=0.5 density=1 friction=0.6 rawframe.physics3d.pose x=0.55 y=1.5 rawframe.physics3d.velocity
spawn 1 rawframe.physics3d.body motion=2 shape=1 width=0.5 height=0.5 depth=0.5 density=1 friction=0.6 rawframe.physics3d.pose x=0 y=2.5 rawframe.physics3d.velocity

# The network: what clients are sent, what a player is made of, what a player sends.
replicate rawframe.physics3d.body rawframe.physics3d.pose
interpolate rawframe.physics3d.pose
player shove.stick rawframe.physics3d.body rawframe.physics3d.pose rawframe.physics3d.velocity rawframe.physics3d.impulse
input shove.stick
actions starter.actions
sample sample.kest sample

# What a client draws. No server carries any of it.
presentation shove.look on rawframe.physics3d.body
present shove.dress dress read rawframe.physics3d.body write shove.look
presentation shove.view shove.sun on player
present shove.frame frame write shove.view write shove.sun
```

There is no socket in it, no message format and no "is this the server?". Four lines are the whole network: `replicate`, `interpolate`, `player` and `input`.

<details>
<summary><b>Make it yourself</b></summary>
<br>

```sh
rawframe-author new templates/starter-3d games/shove
```

The template brings the project file, the key bindings (`starter.actions`) and the function that reads them (`sample.kest`). Replace `starter.kest` and `shove.game` with the two files above.

</details>

## Multiplayer, line by line

<p align="center"><img src="docs/media/network.svg" width="100%" alt="A player's input goes to the server, which runs the game and sends each client the state near it. The client runs its own player ahead and shows the others slightly in the past."></p>

<p align="center"><img src="docs/media/duo.avif" width="100%" alt="Two screens side by side. On the left a steel ball swings into a brick wall; on the right, behind the wall, the same ball breaks through and the same bricks fall."></p>

<p align="center">One server, two players, one on each side of the wall. Both see the same bricks fall in the same places.</p>

What a game says, and what the engine does for it:

| The game says | The engine does |
|---|---|
| `replicate game.health` | Sends changes to every client that can see the entity. |
| `predict rawframe.physics3d.pose` | Runs the player ahead of the server from their own input, compares, and replays where they differ. |
| `interpolate rawframe.physics3d.pose` | Shows the others smoothly between two states. |
| `interest rawframe.physics3d.pose x z within 30` | Sends each player only what is within 30 meters. |
| `own game.purse` | Sends it to nobody but its owner. |
| `input game.trigger perceived` | Remembers what the player saw with each command. |
| `message`, `command` | A value to a player, or from one: in order and never lost, or `unreliable` when only the newest counts. |
| `save player runner game.score` | Keeps it until the player comes back. |

### Feel no lag

The player's own character answers at once, however far the server is. The `predicted` system runs on both sides. This is how [Runners](games/runners), the 2D sample, does it:

```text
predict rawframe.physics2d.body rawframe.physics2d.pose rawframe.physics2d.velocity rawframe.physics2d.character runners.stick
effect jump predicted sound 57164ad59d5b6a23 felt thump 0.4 60 90
```

The second line is the jump's sound and the thump in the gamepad. The player hears and feels it in the same tick, and only once, even when the jump is simulated again.

### Hit what you saw

<p align="center"><img src="docs/media/aim.avif" width="100%" alt="Red barrels cross the sights twice, side by side. On the left every shot misses; on the right every shot hits and the barrel tumbles away."></p>

<p align="center">The same shots on the same line, 40 ms each way. On the left they are cast where the barrel is now, on the right where the shooter saw it.</p>

<p align="center"><img src="docs/media/lag.svg" width="100%" alt="On the shooter's screen the target is over the crosshair. On the server it has moved on. The server casts the shot back to the moment the shooter saw, and it hits."></p>

On the shooter's screen the others are always a little in the past. `castRayAt` takes that moment and casts the shot there.

```kest
fn shoot(count: i32, sticks: [Trigger], poses: [physics3d.Pose3D], seen: [replication.Perception]) {
    for i in 0..count {
        if sticks[i].fire {
            let aim = sticks[i]
            let hit = physics3d.castRayAt(poses[i].x, poses[i].y, poses[i].z, aim.x * 60.0, 0.0, aim.z * 60.0, seen[i])
            if hit.hit && Health.has(hit.entity) {
                Wound.insert(hit.entity, Wound(25))
            }
        }
    }
}
```

```text
input game.trigger perceived
system game.shoot simulation shoot read game.trigger read rawframe.physics3d.pose read rawframe.replication.perception lookup game.health before rawframe.physics3d.step
```

A server makes up for at most 250 ms of lag, so a bad line gains nobody more than that. It does not yet make up for the way of a shooter who rides in something fast.

### More of it

<details>
<summary><b>Tell a player they were hit</b></summary>
<br>

A message goes to one player, to all, to those who see an entity, or to a team.

```kest
fn hurt(count: i32, healths: [Health], wounds: [Wound], players: [world.Entity]) {
    for i in 0..count {
        healths[i].left = healths[i].left - wounds[i].damage
        Messages.hit(players[i], Hit(wounds[i].damage))
        Wound.remove(players[i])
    }
}
```

```text
message hit Hit
system game.hurt simulation hurt write game.health read game.wound entities after game.shoot
```

</details>

<details>
<summary><b>Buy something: a command the server checks</b></summary>
<br>

A client asks and the server decides. The purse goes to its owner alone, so nobody can read what the others have.

```kest
fn buy(count: i32, purses: [Purse], players: [world.Entity]) {
    for c in 0..CommandCount.buy() {
        let wanted = Command.buy(c)
        for i in 0..count {
            if players[i] == CommandFrom.buy(c) && purses[i].coins >= PRICE {
                purses[i].coins = purses[i].coins - PRICE
                purses[i].item = wanted.item
            }
        }
    }
}
```

```text
command buy Buy
replicate game.purse
own game.purse
system game.buy simulation buy write game.purse entities
```

</details>

<details>
<summary><b>Ride in a moving train</b></summary>
<br>

Everybody sees the rider in the seat, at any speed: the player, their camera and what they carry are placed by the train that is drawn. Who rides has no body of their own.

```kest
fn board(count: i32, tickets: [Ticket], riders: [world.Entity]) {
    for i in 0..count {
        Attach3D.insert(riders[i], physics3d.Attach3D(tickets[i].train, 0.6, 1.1, -2.0, 0.0, 0.0, 0.0, 1.0))
        Ticket.remove(riders[i])
    }
}
```

```text
replicate rawframe.physics3d.attach rawframe.world.jumps
interpolate rawframe.physics3d.attach rawframe.world.jumps
system game.board simulation board read game.ticket entities before rawframe.physics3d.step
```

</details>

<details>
<summary><b>Test on a bad line, with bots</b></summary>
<br>

One process plays the server and any number of bots over a simulated network. The losses are seeded, so a run loses the same packets again. As `badline.conf` at the repository's root:

```text
world.tick_rate = 60
kest.game = games/runners/runners.game
network.loopback.latency_ms = 80
network.loopback.jitter_ms = 15
network.loopback.loss_ppm = 20000
network.loopback.seed = 7
replication.endpoint = arena
bots.count = 16
bots.endpoint = arena
host.maximum_iterations = 6000
```

```sh
rawframe-arena --config badline.conf
```

</details>

### When a lot moves at once

A server sends each player at most 64 KB of changes a second unless told otherwise. That is plenty for players and their shots. It is too little for a wall of 212 bricks falling down: positions then arrive late, and things stop and jump on the player's screen. Give such a game more:

```text
replication.egress_bytes_per_second = 2000000
```

The film at the top of this page is recorded with this line. The [server guide](docs/user/dedicated-server.md) says what else bounds it, such as the player's own connection.

## Gameplay

A component is a struct and a system is a function over many of them at once. The program can be changed while the server runs: with `kest.reload_every`, a saved file is live a moment later, and the World goes on.

<p align="center"><img src="docs/media/livecode.avif" width="100%" alt="Code on the left, a running game on the right. A number in the code changes from 1 to 7, and the players fire seven bolts at once."></p>

<p align="center">One number changes and is saved. The server never stops, and nobody leaves the game.</p>

<p align="center"><img src="docs/media/blast.avif" width="100%" alt="Light breaks through the joints of a brick wall, then the wall bursts outward in front of a ball of fire."></p>

<p align="center">An explosion behind the wall. The code for one is just below.</p>

<details open>
<summary><b>An explosion</b></summary>
<br>

Everything within four meters is thrown outward.

```kest
fn blast(count: i32, bombs: [Bomb], poses: [physics3d.Pose3D], entities: [world.Entity]) {
    for i in 0..count {
        let at = poses[i]
        let near = physics3d.overlapSphere(0, at.x, at.y, at.z, RADIUS, 0)
        for n in 0..i32(near.count) {
            let body = physics3d.overlapSphere(0, at.x, at.y, at.z, RADIUS, u32(n)).entity
            if Crate.has(body) {
                let to = Pose3D.get(body)
                let push = vec3(f32(to.x - at.x), 1.0, f32(to.z - at.z)) * bombs[i].force
                Impulse3D.insert(body, physics3d.Impulse3D(push.x, push.y, push.z, 0.0, 0.0, 0.0))
            }
        }
        world.destroy(entities[i])
    }
}
```

```text
system game.blast simulation blast read game.bomb read rawframe.physics3d.pose entities lookup game.crate lookup rawframe.physics3d.pose before rawframe.physics3d.step
```

</details>

<details>
<summary><b>Waves of enemies</b></summary>
<br>

The engine counts a <code>Timer</code>, and a prefab is a scene the program places whole.

```kest
fn wave(count: i32, timers: [timer.Timer], waves: [Wave]) {
    for i in 0..count {
        if timers[i].fired {
            waves[i].number = waves[i].number + 1
            for n in 0..waves[i].number {
                scene.spawn(GOBLIN)
            }
        }
    }
}
```

```text
prefab 5d1f0c2b9e4a7731 goblin.scene
spawn 1 game.wave game.timer left=600 period=600
system game.wave simulation wave read game.timer write game.wave
```

</details>

<details>
<summary><b>A guard who walks, looks and walks on</b></summary>
<br>

A routine that waits. Where it waits is a value in the guard, so a save, a checkpoint and a client all know where it stands.

```kest
fn beat(g: Guard) -> Guard resumes g.at {
    while true {
        g.pace = 1.4
        g.left = 240
        while g.left > 0 {
            g.left -= 1
            wait Walking
        }
        g.pace = 0.0
        g.left = 120
        while g.left > 0 {
            g.left -= 1
            wait Looking
        }
    }
    return g
}
```

</details>

<details>
<summary><b>A hunter who finds the way</b></summary>
<br>

The server bakes the navmesh from the level, and bakes it again where a wall is put up.

```kest
fn chase(count: i32, hunters: [Hunter], poses: [physics3d.Pose3D], speeds: [physics3d.Velocity3D]) {
    for i in 0..count {
        if !Pose3D.has(hunters[i].prey) {
            continue
        }
        let prey = Pose3D.get(hunters[i].prey)
        let way = navigation.next(poses[i].x, poses[i].y, poses[i].z, prey.x, prey.y, prey.z)
        if let toward = vec.direction(vec2(f32(way.x - poses[i].x), f32(way.z - poses[i].z))) {
            speeds[i].x = toward.x * 3.5
            speeds[i].z = toward.y * 3.5
        }
    }
}
```

```text
navigation radius 0.35 height 1.8 step 0.3 slope 30 cell 0.2
entity game.hunter prey
system game.chase simulation chase read game.hunter read rawframe.physics3d.pose write rawframe.physics3d.velocity lookup rawframe.physics3d.pose before rawframe.navigation.avoid
```

</details>

<details>
<summary><b>Day and night</b></summary>
<br>

The hour comes from the tick, so every player has the same sunset and nothing is sent for it.

```kest
fn dawn(count: i32, clocks: [clock.Clock]) {
    for i in 0..count {
        if clocks[i].pace == 0.0 {
            clocks[i] = clock.set(6.0, clock.lasting(36000), world.tick())   // a day of ten minutes
        }
    }
}

fn shine(count: i32, clocks: [clock.Clock], suns: [model.Sun]) {
    for i in 0..count {
        let light = clock.sun(clock.now(clocks[i], world.tick()), 0.9, 0.0)
        suns[i] = model.Sun(light.directionX, light.directionY, light.directionZ,
                            100000.0 * math.max(-light.directionY, 0.0), 0xfff2e0ff, 0.01, 128000.0)
    }
}
```

```text
spawn 1 game.clock
replicate game.clock
system game.dawn simulation dawn write game.clock
presentation game.sun on game.clock
present game.shine shine read game.clock write game.sun
```

</details>

<details>
<summary><b>React to what appeared</b></summary>
<br>

A system can name what it waits for, instead of looking for it every tick.

```kest
fn restock(count: i32, tills: [Till], opened: i32, stalls: [world.Entity]) {
    for i in 0..count {
        tills[i].coins = tills[i].coins + 10 * opened
    }
}
```

```text
system game.restock simulation restock write game.till added game.stall
```

</details>

<details>
<summary><b>Save the World, and each player</b></summary>
<br>

From [Runners](games/runners): the hall's age is kept between runs of the server, and each player's score between visits.

```text
save hall runners.age
save player runner runners.score
```

</details>

## Picture and sound

<p align="center"><img src="docs/media/lights.avif" width="100%" alt="The same moment of the falling wall twice, with a line between: dark corners and flat lamps on the left, a lit hangar on the right."></p>

<p align="center">The same moment with reflected light, ambient occlusion, lamp shadows, reflections, bloom and lens blur off, and on.</p>

<p align="center"><img src="docs/media/day.avif" width="100%" alt="An empty hangar from dawn to night: sunlight comes in through the gate, crosses the floor and goes, and the lamps come up."></p>

<p align="center">A day in the hangar: the sun crosses the floor, and the lamps come up at night.</p>

A client's own systems write what is drawn, and no server carries any of it: a dedicated server runs without a GPU or a display. The picture has physically based materials, a sun with cascaded shadows, soft lamps, reflection probes and mirrors, water that light goes into, fog, clouds, decals, particles, bloom, depth of field and motion blur.

<details open>
<summary><b>A lens: exposure, reflections, bloom, blur</b></summary>
<br>

Each effect is a component on the player. Leave one out and it costs nothing.

```kest
fn lens(count: i32, meters: [model.AutoExposure], hidden: [model.AmbientOcclusion], blooms: [model.Bloom],
        mirrors: [model.ScreenSpaceReflections], blurs: [model.DepthOfField], smears: [model.MotionBlur]) {
    for i in 0..count {
        meters[i] = model.AutoExposure(4.0, 15.0, 3.0, 1.0, 0.0, 0.1, 0.9, 0.0, 0.0, 0.0, 0.0)
        hidden[i] = model.AmbientOcclusion(0.8, 1.0)
        blooms[i] = model.Bloom(0.04, 0.0)
        mirrors[i] = model.ScreenSpaceReflections(12.0)
        blurs[i] = model.DepthOfField(8.0, 2.8)
        smears[i] = model.MotionBlur(0.5)
    }
}
```

```text
presentation game.meter game.hidden game.bloom game.mirrors game.blur game.smear on player
present game.lens lens write game.meter write game.hidden write game.bloom write game.mirrors write game.blur write game.smear
```

</details>

<details>
<summary><b>Sparks where things hit</b></summary>
<br>

The server counts what a crate begins to touch, and a client throws 24 particles for each step up.

```kest
fn strike(count: i32, contacts: [physics3d.Contact3D], hits: [Hits]) {
    for i in 0..count {
        hits[i].count = hits[i].count + contacts[i].began
    }
}

fn sparks(count: i32, hits: [Hits], fires: [model.ParticleEmitter]) {
    for i in 0..count {
        fires[i] = model.ParticleEmitter(u64(0), 0.0, 0.6, 5.0, 1.0, 0.05, 0.03, 0.0, 0xffc060ff, 0xff401000,
                                         0.0, -9.8, 0.0, 0.5, 0.5, hits[i].count, 24, 7, 0.4, 0, 0, 0.06)
    }
}
```

```text
replicate game.hits
system game.strike simulation strike read rawframe.physics3d.contact write game.hits after rawframe.physics3d.step
presentation game.sparks on game.crate
present game.sparks sparks read game.hits write game.sparks
```

</details>

<details>
<summary><b>A health bar</b></summary>
<br>

UI is made of components as well. Screen readers, gamepads and touch work with all of it.

```kest
fn hud(count: i32, healths: [Health], bars: [ui.Node]) {
    for i in 0..count {
        bars[i].widthOffset = 2.4 * f32(healths[i].left)
        bars[i].heightOffset = 14.0
        bars[i].margin = 24.0
        bars[i].radius = 3.0
        bars[i].fill = 0xff7a1aff
    }
}
```

```text
presentation game.bar on player
present game.hud hud read game.health write game.bar
```

</details>

<details>
<summary><b>Words in every language</b></summary>
<br>

From [Tycoon](games/tycoon). A translation knows which source text it was made from, so an old one is found.

```json
"hud.coins": {
  "message": "{$coins :integer} of {$goal :integer} coins",
  "description": "The owner's coins and the coins that win a round, shown in the HUD."
},
```

```json
"hud.coins": {
  "message": "{$coins :integer} / {$goal :integer} altın",
  "sourceHash": "72d930c8a529f8db"
},
```

</details>

<details>
<summary><b>Music that changes on the bar</b></summary>
<br>

The chase begins on the next bar, and the calm comes back when the chase's clip has ended.

```json
"transitions": [
  { "from": "calm", "to": "chase", "on": "bar", "fadeOut": 0.5 },
  { "to": "calm", "on": "end", "fadeIn": 1 }
]
```

`sound.beatAt` tells a rule on the server which beat a tick is on, so a game can be played to the music.

</details>

<details>
<summary><b>Split screen</b></summary>
<br>

<p align="center"><img src="docs/media/split.avif" width="100%" alt="Two players of the rooftop game on one screen, one above the other, each seen by a camera of their own."></p>

<p align="center">Two players on one screen, and four more in the same game.</p>

```text
layout 2 0 0 1 0.5 0 0.5 1 0.5
layout 4 0 0 0.5 0.5 0.5 0 0.5 0.5 0 0.5 0.5 0.5 0.5 0.5 0.5 0.5
```

Two players one over the other, four in quarters. Each is a player of the server like any other.

</details>

## Mods

<p align="center"><img src="docs/media/mod.avif" width="100%" alt="Two copies of the rooftop game. On the left players jump as usual; on the right they float high above the roofs."></p>

<p align="center">Rooftops as it is, and with a small mod that makes gravity weaker.</p>

A game names the places where it can be changed. A mod fills one, with code that runs on a machine of its own. This one makes every hit in Runners sting twice, and it is the whole mod:

```kest
// Runners' own shapes, field for field: the World holds runners' values, and
// the engine checks that these are laid out the same.
struct Score {
    shots: i32
    hits: i32
    cooldown: i32
    taken: i32
}

struct Hit {
    shots: i32
}

// Each runner hit this tick counts it once more than runners does.
fn sting(count: i32, hits: [Hit], scores: [Score]) {
    let i = 0
    while i < count {
        scores[i].taken = scores[i].taken + 1
        i = i + 1
    }
}
```

```text
target rawframe/runners
modapi 1
program sting.kest
handle hits sting
```

And this is all the game had to say to allow it:

```text
mods open
modapi runners 1
extension hits event runners.hit after runners.hurt write runners.score multi
```

A handler that fails or never ends is stopped by its fuel and changes nothing. A mod reaches only what the point lends it: no files, no network, no other part of the game. Every mod is signed.

## Made from a terminal, an editor or an agent

<p align="center"><img src="docs/media/studio.avif" width="100%" alt="Studio with the hangar playing in its viewport. Red and blue barrels appear one by one in a stack, and then the lamps change color."></p>

<p align="center">The hangar playing in Studio, while another author edits its scene from a terminal. The requests, shortened below it, show up in the running game.</p>

A scene, a material, a UI, a key binding: every part of a game is a text file with one canonical form, so it diffs, merges and reviews like code. Every change is a typed operation with undo, and there are three ways to make one.

**A script** asks `rawframe-author`:

```json
{ "formatVersion": 1, "kind": "authoring.request", "batch": "atomic", "operations": [
  { "operation": "scene.create_entity", "entity": "6a1f5c2e-0b7d-4e3a-9c41-5d2e8f7a1b30", "name": "crate", "place": 0 }
] }
```

```sh
rawframe-author apply games/mygame/mygame.game games/mygame/level.scene request.json
```

**An agent** gets the same operations as MCP tools:

```sh
claude mcp add rawframe -- rawframe-author mcp games/mygame/mygame.game
```

**Studio** is the editor: a viewport, an inspector, material graphs, animation timelines, a profiler, and Play with one to four clients. Several people can work in one session. It has no powers of its own, so nothing in a game exists only in the editor.

## Quick start

On Linux with CMake 3.28, Ninja, ccache, GCC 14 and Clang 20, and the development packages listed in [development setup](docs/operations/development.md#toolchain):

```sh
git clone https://github.com/Rawframe-Project/rawframe-engine.git
cd rawframe-engine
cmake --preset clang-development
cmake --build out/clang-development
tree=out/clang-development
"$tree/hosts/export/rawframe-export" games/runners /tmp/runners \
  --cook "$tree/hosts/cook/rawframe-cook" --build "$tree/hosts/build/rawframe-build" \
  --server "$tree/hosts/dedicated_server/rawframe-server" \
  --client "$tree/hosts/client/rawframe-client" --play "$tree/launcher/play/rawframe-play"
/tmp/runners/runners
```

That exports Runners into a folder with its own server and client, and plays it. [Getting started](docs/user/getting-started.md) goes on to make a game of your own.

**Give it to players.** The same tool makes a website, an Android package or an application for the iOS simulator, each with its dedicated server. Those need the web or the phone client built first, which the lines above do not: [Exporting](docs/user/exporting.md) says how.

## Games to read

| Game | What to look for in it |
|---|---|
| [Runners](games/runners) | A 2D platformer with prediction, shots cast back in time, split screen, saves and four mods |
| [Plaza](games/plaza) | Characters, a gate on a hinge, animated strollers, a monitor that shows another camera |
| [Gale](games/gale) | Ships that float by the water they displace, and fire broadsides |
| [Shore](games/shore) | Clear water: stones, a post and a crate standing in it |
| [Tycoon](games/tycoon) | Stalls, customers who find their way, commands, and a UI in two languages |
| [Quarry](games/quarry) | Ground to dig in, and a [mod](games/quarry-canyon) that cuts a canyon through it |
| [Reach](games/reach) | Hands and a headset |
| [Lighting](games/lighting) | Lamps, materials and a baked reflection probe |
| [Crates](games/crates), [Ledges](games/ledges) | 2D physics |
| [Crowd](games/crowd) | 10,000 entities and 64 players |

## The budgets it is held to

Checked every night by [`tools/bench.sh`](docs/operations/benchmarks.md) and its neighbors. A change that breaks one fails.

| What | Held to |
|---|---|
| A server tick of each benchmark game with 64 bots, Crowd's 10,000 entities among them | 5 ms at p50, 8.33 ms at p95, 12.5 ms at p99 |
| Crowd's server over QUIC, 64 players | 512 MiB of memory at the peak, 1.5 CPUs on average |
| A script that never ends | Stopped within 8 ms |
| The web client's download | 4 MiB, compressed with Brotli |
| The web client's start: compile, instantiate, begin the game | 250 ms |

## Platforms

| Platform | Clients | Drawing |
|---|---|---|
| Linux (x86-64, arm64) | desktop, headsets | Vulkan |
| Windows | desktop | Direct3D 12 |
| macOS | desktop | Metal |
| Web | any browser with WebGPU and WebTransport | WebGPU |
| Android | phones | Vulkan |
| iOS | the simulator | Metal |

On x86-64 every program but the smallest tools needs a processor with AVX2 and FMA. The dedicated server runs on Linux, Windows and macOS without a GPU or a display. Linux on x86-64 is checked on every change, and the web on every change to `main`. Linux on arm64, Windows, macOS and Android, in an emulator, are checked every night, and iOS on request.

## What it stands on

The parts are libraries of their own, in C, that work without the engine:

[Kest](https://github.com/Rawframe-Project/kest) the language · [Maul2D](https://github.com/Rawframe-Project/maul2d) and [Maul3D](https://github.com/Rawframe-Project/maul3d) physics · [RHI](https://github.com/Rawframe-Project/maul-rhi) the GPU · [Window](https://github.com/Rawframe-Project/maul-window) · [UI](https://github.com/Rawframe-Project/maul-ui) · [Audio](https://github.com/Rawframe-Project/maul-audio) · [Nav](https://github.com/Rawframe-Project/maul-nav) · [VFX](https://github.com/Rawframe-Project/maul-vfx) · [Tween](https://github.com/Rawframe-Project/maul-tween) · [Unicode](https://github.com/Rawframe-Project/maul-unicode)

## Status

The engine is at 0.x. Every release may change the API, the file formats and the wire protocol; there is no stability promise before 1.0.

## Documentation

- [Making games](docs/README.md#making-games): getting started, the game description, Kest, multiplayer, exporting.
- [How it works](docs/internals/overview.md) and [how to develop it](docs/operations/development.md).
- [Changelog](CHANGELOG.md).

## Contributing

Issues are welcome; pull requests are not accepted. See [CONTRIBUTING.md](CONTRIBUTING.md). The engine is developed by its maintainers with AI coding agents, directed and reviewed by them; see the [AI policy](https://github.com/Rawframe-Project/.github/blob/main/AI_POLICY.md).

## License

Source-available under the Rawframe Source-Available License; see [LICENSE](LICENSE). It is not an open source license. Vendored libraries under `third_party/` keep their own licenses. The models, textures and pixel art in the clips are CC0; [their sources](docs/media/sources.md) are listed. "Rawframe", "Kest" and "Maul" are trademarks; see the [trademark policy](https://github.com/Rawframe-Project/.github/blob/main/TRADEMARK.md).
