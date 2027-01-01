# Multiplayer

Every Rawframe game is played through an authoritative server, also when one person plays it alone: the same game runs embedded, on loopback or on a dedicated server with the same meaning. This page covers what a game declares to be played over a network. How it works is in [networking](../internals/networking.md) and [prediction](../internals/prediction.md).

## Players and input

```
replicate starter.mover starter.ground
player starter.stick starter.mover
input starter.stick
actions starter.actions
sample sample.kest sample
```

Each connected player gets an entity with the `player` components. The client's sample function fills the `input` component from the player's actions each tick; the server writes it into the player's entity, and the game's systems read it like any other component. The server decides everything; a client only sends its input and commands.

Only `replicate` components reach clients. A client mirrors them in its own World and draws that mirror; what it draws (models, sprites, cameras) are presentation components its present systems write, which never reach the server.

What a client is told of an entity is what it has: a component the server takes off is taken off there too, and one given back comes with its value. Shown with `interpolate`, it goes at the moment that is shown, with everything else of that tick. The player's own predicted one goes as the server's state arrives, and what was predicted since is played again without it. So a present system may go by a tag (`with shield`). Do not take off and give back a component to say that something happened: a client that missed the ticks between sees no change. Send a message for that.

A component's value goes in one datagram, so it takes at most 1,057 bytes on the wire, and no more than a publish holds: 1,049 at 60 ticks a second and the default `replication.egress_bytes_per_second`, less at a higher rate. A server does not start with a larger one and names it. The engine's clients ask for datagrams of 1,100 bytes. A client of your own may ask for less, down to 43 bytes more than your largest component takes; below that the server refuses it and says which component it would never get.

## Responding at once: prediction

Without prediction a player sees their own actions a round trip late. To have a client respond at once:

```
predict starter.mover
system starter.move simulation move read starter.stick write starter.mover predicted
```

A predicting client runs the `predicted` systems over its own player, from its own input, ahead of the server, and compares with the server's state when it arrives. When they differ the player goes back to the server's values and the later inputs are simulated again. For that to be rare:

- a predicted system must give exactly the server's result: no clock, no presentation state, no World random stream;
- what the player meets of other entities is listed with `nearby` (a physics game lists its body components);
- the player should not move dynamic bodies, which are not predicted;
- a static body of the level stays where it is for as long as the level is played. A client steps its player among the level as it was loaded, so a wall whose body the server takes off, moves or destroys is still run into there until the server puts the player right ([#1291](https://github.com/Rawframe-Project/rawframe-engine/issues/1291)). Give a door or a wall that goes a kinematic body.

Effects that should be felt at once, such as a jump's sound, are `effect <name> predicted` lines emitted by a predicted system; `confirmed_only` waits for the server.

## Others, smoothly

`interpolate` components of other entities are shown between received states, slightly in the past, rather than jumping as each arrives. The player's own are drawn a tick late between its last two ticks, so it moves smoothly when frames come faster than ticks; a correction or a respawn shows at once. An entity that a system puts somewhere else is not slid there if that system says so with `world.jumped(entity)`, in a game with `rawframe.world.jumps` on its `replicate` and `interpolate` lines; without it, it is seen passing through everything between. Physics games usually interpolate their body poses. Where more moves at once than `replication.egress_bytes_per_second` holds, each entity's states come later: such an entity is shown further behind, as far as its states need, and still evenly. The server's log then says `connection_behind`, with the components that wait. Every number is blended as a number, an angle too: a yaw that goes from 3.1 to -3.1 is shown on its way through nought, looking behind it. Let an angle go on past a half turn, or send the direction itself as numbers.

## Riding in something

A player and the train it sits in are shown at two moments: the player's own a tick late, the train as any other entity, some ticks behind. At 18 m/s that puts a seat a meter or two beside the coach. So say that the player rides, with `Attach3D` of `rawframe.physics3d` (or `Attach2D`): the train as its `parent`, and the seat's place and turn in the train's axes.

```
replicate rawframe.physics3d.pose rawframe.physics3d.attach rawframe.world.jumps
interpolate rawframe.physics3d.pose rawframe.physics3d.attach rawframe.world.jumps
```

The server then moves whoever rides, and each client shows them in their seat by the pose the train is shown at, in every frame: the player, the camera and the listener on it, and what is attached to the player in turn. To let them out, take the component off, or name the player itself as the `parent`. Whoever is let out, or gets another seat, is there as the tick ends; a system after the physics step in that same tick still finds them in the old seat, and one of the `commit` phase finds them there.

Getting into or out of something that moves, the player goes between the two moments within 150 ms; nothing is heard to change its pitch for it. Where it stands, there is no difference. One who gets in or out somewhere else, by a portal or a camera's cut, would be seen flying there: say `world.jumped(player)` in the same tick, and they are there at once.

- **What rides has no body.** The server leaves one with a `Body3D` to the physics. A client knows of the body only if `rawframe.physics3d.body` is on the `replicate` line too, and else shows it in the seat.
- **A shot from a moving seat starts ahead of the camera.** The server casts from where the shooter is now, and the camera is where the train was shown: at 18 m/s a meter or two apart. `poseAt` makes up for it: see [Shooting what you saw](#shooting-what-you-saw).

## What hangs on something else

The parts of a train, the lamps on a coach, the hat on a head: attach them with the same `Attach3D` or `Attach2D`, rather than write each one's pose in a system of your own. With the pose and the attachment both on the `replicate` line, the server sends the pose of the carrier alone, and each client works out those of all that hangs on it, where the server has them to the last bit. A train of seven vehicles and 253 parts takes 17 KB a second so, and would take some 600 KB otherwise, ten times what a player is sent by default.

- **Chains cost nothing more:** a lamp on a coach on a train, up to 32 links.
- **A pose that a system of yours writes over the attachment's** is sent like any other, for as long as it is another. So is that of a part whose carrier a player is not told of.
- **An attachment that changes** is sent each time it does. A wheel turned by its attachment in every tick is; turn it on the client, by how far the train went.
- **The player's own pose** is always sent, since it is predicted.

## Shooting what you saw

With `input <component> perceived`, each command records the moment its player saw, and `castRayAt` in `rawframe.physics2d` or `rawframe.physics3d` casts back to it: a shot hits what the shooter saw, only among what the shooter's client had been sent. An opponent that respawned or went through a portal is hit where the shooter still saw it, if the game says its jumps as above. A server makes up for at most 250 ms of a player's lag so (`replication.compensated_lag_ms`). So nobody is hit where they stood longer ago than that and the six ticks others are shown behind: 350 ms at 60 ticks. That holds too for what is shown further behind since its states come late; one shown later still is hit where it was that long ago.

**Who shoots from a vehicle** is ahead of what they saw by as far as it went meanwhile. `poseAt` of the same module says where they were shown: in their seat, in the vehicle where that was then. Put the eye there, and turn the aim by that pose too if the player aims in the seat's axes. On foot it gives the pose back as it is, so one line serves both:

```
let eye = physics3d.poseAt(entities[i], poses[i], seen[i])
let hit = physics3d.castRayAt(eye.x, eye.y + 1.6, eye.z, aim.x, aim.y, aim.z, seen[i])
```

A vehicle without a `Body3D`, as a train that a script leads, is known so only from when somebody rides in it.

## Sending less

- `interest <component> <x> <y> within <meters>` sends each connection only what lies near its player. Under an interest on `rawframe.physics2d.pose` or `rawframe.physics3d.pose`, a body is near while any of its shape is, so a large floor or a long wall is sent to a player at its edge.
- `own <component>` sends a component only to the player who holds it. Give what has such components one that everybody gets too: a joining player's loading waits up to five seconds for an entity of which nothing is sent to them.
- `mapped <count>` raises how many entities one connection may hold, for a game whose every client sees a large World.

## Messages and commands

- A **message** (`message <name> <Kest type>`) is a guaranteed value a server system sends, delivered after the tick commits: to one player with `Messages.<name>(to, value)`, to every player with `MessagesToAll.<name>(value)`, or to every player whose connection holds an entity in its interest, and that entity's own player, with `MessagesSeeing.<name>(entity, value)`. A line ending `holders <component>` adds `MessagesHolding.<name>(value)`, to every player whose entity holds that component, a team's tag for example. Each connection reached gets one record, and whom a message reaches is worked out when it goes out, after the tick.
- A **command** (`command <name> <Kest type>`) is a value a player's client sends the server with `Commands.<name>(value)`, which the server's systems read on the next tick, with its sender. Commands are untrusted and checked: at most 1,024 bytes, eight sent a tick, and one of the wrong kind or size, or whose value is misshapen, is refused and strikes the connection. A command's type may hold numbers, truths, optionals of these, and structs and fixed arrays of them all. A game with a command that holds anything else does not load: give each flag of a set a truth of its own, since the server cannot tell which of a set's bits have names, and send an enum's case as a number.

Both are guaranteed: in order, and never lost on the way while the connection lasts. Of one connection's commands a server takes 32 a tick, and more of them wait as far as there is room, as said below. A value that is stale a moment later, such as where a player aims, need not use up the guaranteed lane's bounds: a line ending `unreliable` (before any `holders`) sends each in a datagram of its own, which may be lost and is never repeated, and each is taken at most once; `unreliable_ordered` also drops one that arrives older than the newest of its kind already taken, so the newest wins. Such a value is at most 1,024 bytes. Commands sent this way are checked as the others are, and one that comes the way its line does not say strikes its connection.

Neither may hold an entity: an entity names something in one World only.

**Numbers from a client are finite.** An input or a command with one that is not, such as a direction divided by a length of nought, is refused whole and strikes the connection. A sample function that makes one fails in that tick and says so in the log: an input begins from nought again, and the command is not sent. A finite number can still be enormous, such as 1e38, whose square is not finite: a system holds what a client sent within the bounds it needs before it reckons with it.

**One connection's frames in a turn are bounded.** A server reads at most 1,024 frames and guaranteed commands of one connection each time round, of guaranteed commands at most half as many, the rest of which wait unstruck. 1,024 is more than two seconds of a client that sends eight commands sixty times a second. What is past that is read in the next turn, and the connection is struck; the eighth strike within ten seconds ends it. Of the commands read, a server takes 32 of one connection a tick. Guaranteed ones past that wait their turn, in order, up to 1,024 or 256 KiB of them. What finds no room is not read, and waits with the client that sends it, unstruck. So a server that stands still, as one that loads, keeps its players and their commands: some 640 KiB of each, which is half a minute at 300 bytes a tick. Those run in order at 32 a tick, and new ones wait behind them: half a minute of eight small commands a tick takes some eight seconds. What a player means only for the moment belongs on an `unreliable` line, which keeps none of it. Past that the client gives up after two seconds and leaves. While the World itself stands for more than a second, as in a paused game, what finds no room is lost instead, and the log says so once for a player by `commands_lost`. In local play, where nothing can hold the client back, it is lost as well, and a client that loses some in every tick for a second is disconnected. Unreliable ones past it are dropped.

## Admission

An `admission <function>` line asks a Kest function of the program about each client the server would admit; a game without one admits every client the engine does. The rule has the session and the ticket the client sent, and nothing of the World: it runs outside a tick, so one that asks the engine for something (`world.tick()`, a component's `count`) fails, and the client is refused. Whoever knocks has it asked, so keep it short: all of its calls together get a twentieth of the server's time, and those for one address a quarter of that. Past it a client is told `Unavailable` and asks again a second later. A game without a rule can be filled by [whoever joins often enough](dedicated-server.md#who-may-keep-others-out).

## Testing with bots

`rawframe-arena` plays a server and headless bots in one process over a simulated network: `network.loopback.latency_ms`, `.jitter_ms`, `.loss_ppm`, `.duplicate_ppm` and `.seed` add one-way latency, jitter, loss and duplication, seeded so a run delivers the same way again (a QUIC link takes the same settings under `network.quic`); `rawframe-bots` plays bots against a dedicated server over QUIC. Both log what the server and each bot saw, which is how the engine's own tests check a game.
