# Running a server

`rawframe-server` runs a game's authoritative World and serves players over QUIC, and browsers over WebTransport. It links no rendering, window, UI or audio code, so it runs on a machine without a GPU or a display. An exported folder's `server/` holds one with its configuration.

```sh
rawframe-server --config server.conf
```

## Configuration

The configuration is `key = value` lines; `#` starts a comment, and relative paths are under the file's own directory. `--set <key>=<value>`, as often as you like, says one in place of the file, which stays as it is. Nothing is read from the environment. What the game [sets for itself](game-description.md#settings-of-the-games-own) counts where neither names it. A malformed line, a value out of range or a repeated key stops the server before it starts, saying why.

| Setting | Meaning |
|---|---|
| `kest.game` | The game description, in development. |
| `content.root`, `content.manifest` | Cooked content to read the game from. |
| `content.library` | An installed library, whose active Composition the server plays. |
| `world.tick_rate` | Ticks a second. A game with 2D physics takes 1 to 1,000,000, one with 3D physics 1 to 10,000; the physics step fails at any other rate. Players are heard at any rate; the engine's tests hold 10, 20 and 60 ticks a second. A tick is also how long an input may wait for the next one, so at 10 ticks a second a player feels up to a tenth of a second more than at 60. [What it does to physics](#tick-rate-and-physics). |
| `world.maximum_ticks_per_iteration`, `world.degraded_ms`, `world.debt_limit_ms`, `world.overload_ms` | How far behind the World may fall: it catches up at most so many ticks an iteration, is degraded (admission closed) so far behind, and overloaded past the debt limit or after degrading so long, which ends it. A server started along with its own player's game, as an exported game's launcher and Studio's Play do, is never overloaded: it plays slower. |
| `replication.endpoint` | Where players connect; replication is off without it. |
| `replication.maximum_connections`, `replication.state_rate`, `replication.egress_bytes_per_second` | How many players, how often each is sent state, and how many bytes a second. One who keeps sending more commands than the server takes has it hold up to 1.1 MiB for them, beside what the World needs: some 70 MiB for 64 such players, 4.5 GB for 4,096. The setting is the most for what a player knows already, and not a promise; what is new to them goes at the rate of the row below, beside it: a player has at most two seconds of it under way that their client has not said it received, and never more than 192 KiB, which is what a client surely holds between two of its reads. So on a large setting the way to the player is the bound, not the setting: some 5.9 MB a second where an answer takes two of 60 ticks, 1.9 MB where it takes a tenth of a second, 190 KB where it takes a second. The player who started the server along with their game, as an exported game's launcher and Studio's Play do, is not held to it, since their state crosses no network; over a slower link played on purpose they are. Where what changes is more than a player can be sent, their values wait, and once some have waited longer than others are shown behind (six ticks) for a second, the log says `connection_behind`, and not again before it was well for thirty: with how much waits, how much one sending holds, and the components with the most of it. It says which of two causes it has. Where the setting is too small, send less or raise it; where the player's answers come too slowly for it, their link is the bound, and only sending less helps. While a player is not yet sent all of the World, for thirty seconds at most, this is left out. |
| `replication.join_bytes_per_second` | How fast players are sent the things that are new to them, all players together and beside the setting above: the whole World as they join, and in play what the game makes and, with an [interest](multiplayer.md), what they come upon. 4,000,000 by default, nought to 1,073,741,824. What stands nowhere goes first (the light, the rules), then the nearest to the player. Each is sent it only as fast as their own link answers, beginning with 16 KB, so a player on a slow line is not flooded, and this setting is for the server's line alone: 4,000,000 bytes are 32 Mbit a second for as long as anything new waits. For what your line has to carry, add the setting above for each player and this one once. **On a home's line,** set about half of what it sends: 600,000 where it uploads 10 Mbit a second. Players share it in turn. What is lost on the way goes again as fast. Nought sends it out of each player's setting above, in no order. A join that takes longer than ten seconds is in the log as `connection_joins_slowly`, with how much is left. |
| `replication.compensated_lag_ms` | How much of a player's lag a shot cast back in time (`castRayAt`) makes up for, in milliseconds, 0 to 1,000; 250 by default. An honest player gets no more than their round trip as the server measures it by their client's answers; a changed client can answer late and look further off, and against that only this setting holds. One that answers unevenly on purpose gains up to six ticks (100 ms at 60 a second) below it, so a strict game sets it that much lower. The six ticks by which a client shows others behind come on top. **Lower,** and players on slow links miss what they see: at 250 an honest player's shots land up to a round trip of some 200 ms, above 220 more and more fall short, and at 300 they have to aim ahead with every shot. **Higher,** and those who are shot at are hit longer after they took cover. At 250 and 60 ticks a second a shot goes back at most some 350 ms from when its command arrived, and as that may wait for its tick, up to some 520 ms from when it is played, more where a body jumped; at 1,000 it is well over a second. What a command waits past 100 ms is not made up for, so in the second after a hitch, when a client runs further ahead, a shot may be cast one to three ticks later than its player saw. A game with a far audience raises it; one where cover decides lowers it. |
| `replication.mapping_bytes_per_publish` | How many bytes of entity declarations and retirements a player is sent each time it is sent state, 64 bytes to 128 KiB; 16 KiB by default. Entities removed together cost a few bytes; a removal scattered over many more is told over several publishes, and until told, a player still shows them where they were last sent. |
| `replication.mappings_per_publish` | How many entities a player is told of each time it is sent state, its own first, 1 to 16,384; 4,096 by default. Its client makes an entity for each at once, about a microsecond each on a desktop processor, so a join in view of more is told over several publishes; a game for phones may want fewer. |
| `network.quic.self_signed`, `network.quic.fingerprint_file`, `network.quic.renew_ms` | A certificate the server makes as it starts, the file it writes its fingerprint to for clients to pin, and how soon it renews. |
| `network.quic.certificate_file`, `network.quic.private_key_file` | A certificate for the host's name instead. |
| `network.quic.webtransport` | Listen for browsers too. |
| `network.quic.idle_timeout_ms`, `network.quic.keep_alive_ms` | Connection timing. |
| `network.quic.processors` | How many processors QUIC may use: one by default, nought for all the process has. One carried 600 players of the crowd sample, whose simulation was late long before; more of them took up to a third more processor time and sent nothing sooner. Raise it where a server with many players keeps one processor busy with its network alone while its ticks have time left. |
| `kest.fuel_per_system`, `kest.heap_bytes` | Each system's steps a tick, and the program's heap. |
| `kest.reload_every` | Reload the program and scenes when their sources change. |
| `kest.log_level`, `kest.log_mute` | The least level of the game's own log records written (`debug`, `info`, `warning` or `error`), and the systems whose records are left out, apart by spaces. |
| `save.directory`, `save.slot`, `save.every_seconds`, `save.expected`, `save.namespace` | Where and how often the game's save is kept, the World's under `save.slot` (`world` by default). See [Saves](#saves) and [Several servers](#several-servers). |
| `tooling.endpoint`, `tooling.token_file`, `tooling.grants` | A tooling endpoint for inspecting and debugging the running game. |
| `host.iteration_rate`, `host.maximum_iterations` | How often the Host iterates, and a bound for test runs. |
| `host.drain_ms`, `host.shutdown_budget_ms` | How long a stop may wait for players, and for the server to stop. |
| `diagnostics.minimum_severity` | The least severe record logged. |

## Tick rate and physics

A physics step is one tick long, worked out in the `substeps` of the game's [physics line](game-description.md#physics-and-navigation), 4 unless it says otherwise. Fewer ticks a second therefore make each part longer, and stacks and joints hold less well. A server at 30 ticks a second with `substeps 8` works in parts as long as one at 60 with 4, 240 a second. The two still do not play out the same: input, the game's systems and contacts that begin wait for the next tick.

`substeps` is in the game's description and not in the server's configuration, so change the two together.

What a game adds up once a tick itself goes by the rate too. A character that jumps at the speed of the formula and loses a tick's gravity in each tick after it goes too high, the more so the longer a tick is: 1.26 m in place of 1.20 at 60 ticks a second, 1.38 m at 20. Take half a tick's gravity off the jump, and it is 1.20 m at both.

A program cannot ask for the rate, so it holds it as a constant of its own: change `TICKS` with `world.tick_rate`. At the top of the program:

```kest
import rawframe.physics3d
import std.math

const TICKS: f64 = 60.0   // the server's world.tick_rate
const GRAVITY: f64 = 20.0 // meters a second, a second
const HEIGHT: f64 = 1.2   // of the jump, in meters
```

And in the system that moves the characters, for each of them, where `jumps` is whether its player asks for a jump:

```kest
let grounded = characters[i].ground == physics3d.GROUNDED
let rise = velocities[i].y - f32(GRAVITY / TICKS)
if grounded {
    rise = 0.0
}
if grounded && jumps {
    rise = f32(math.sqrt(2.0 * GRAVITY * HEIGHT) - GRAVITY / TICKS / 2.0)
}
velocities[i].y = rise
```

## Saves

**When they are kept:** a player's as they leave, and the World's and those of everybody playing every `save.every_seconds`, ten seconds after somebody left, and as the server stops. It is 300 without the setting, and 0 keeps a player only as they leave and the World only at the stop.

**After a hard end,** a crash or a power cut, the server goes on from the last keep, so at most that many seconds of play are lost. All that is kept in one turn is of one tick. Two gaps stay, in which what a player took from the World or put into it can be there twice or not at all:

- The server ended between the writes of one turn.
- A player left after the World's last keep. Theirs is newer than the World's then, which follows within ten seconds.

**When a save cannot be read,** because another program holds it or the network share or disk it is on is gone for a while, nothing is lost that was kept:

- Who joins meanwhile is turned away until it can be read, since they would begin anew. A client asks again each second for ten seconds. The log says `player_save_unread` and names the file or the directory, once for each player.
- **If it stays so,** that player is turned away each time until you act. See to it that the server may read the file, or put a copy from before in its place. To have them begin anew, move the file out of the directory and keep it. None of this needs the server to stop.
- Everybody who plays, and the World, are kept again once the directory is back.
- The server makes `save.directory` as it starts, if it is not there, and never later. If it cannot, it does not start.
- **Start the server after the disk its saves are on,** and name a folder on that disk, not the place where it is mounted. Before the disk is there, the server finds an empty place and takes everybody for new.
- **Once there are saves, set `save.expected = true`.** A server that finds none in the directory then does not start, so it cannot happen. Without it the log warns with `save_directory_empty`.

**How much a World's save holds:** 65,536 entities and 64 MiB. Past four fifths of either the log warns with `save_near_limit`. Past the limit the World is no longer kept, with an error each time that says what it came to, and the players still are.

## Several servers

**Each server that keeps its World needs a slot of its own.** Servers may share one `save.directory`, so that a player finds their own save on each. For a game that saves its World as well, give each server its own `save.slot`: all have `world` otherwise, and one server at a time plays by a slot. A second one is refused as it starts, before it reads the save, and ends with exit code 69.

- **Starting anew,** also from a checkpoint, with the slot of a server that still runs: the new one is refused until the old one has ended, so what starts it tries again until then.
- **How they tell:** a server holds an empty file, `<slot>.lock`, beside the World's save. It may stay there: the system lets go of it when the server ends, however it ends.
- **Where the directory cannot tell,** as on a share without locks, the server starts and logs `save_not_held` with the system's reason. Two servers of one slot then write over one another.

## Who may keep others out

**A server is not filled by connections that say nothing.** Who connects proves their address first, which costs the server next to nothing. While there is room, everybody gets a place. When there is none, the newest takes the place of the oldest connection whose player is not in the game yet, from the address that has most of those. So a school, an internet café or a relay needs no setting: all of its players come in, and nobody who is in the game loses their place. An IPv6 customer counts as one, however many addresses they have.

Two things this does not stop, and the game or its host has to:

- **Whoever joins as a player.** A changed client, or a bot, that says what a player's says is admitted as often as there are places. A game that is worth filling up needs an [admission rule](multiplayer.md#admission) that knows its players, by a ticket for one.
- **Very many addresses at once,** about as many as the server has places. That takes a relay or a filter in front of it.

## Logs and stopping

The server logs newline-delimited JSON on standard output: one record a line with a code and fields. At its stop it logs summaries, among them `tick_summary` with its tick count and tick durations (p50, p95, p99 and maximum).

SIGINT or SIGTERM (a console's control events on Windows) starts an orderly stop: the server stops admitting players, drains the connections it serves up to `host.drain_ms`, then stops. Its exit code says why it ended in a portable category: a clean stop, invoked wrongly, a bad setting, content that did not verify, and the others in `rawframe/host/host.h`. A stop is clean only if nothing failed: a tick that fails while the server drains still ends it with 70.

## Inspecting a running server

With a tooling endpoint configured, `rawframe-author connect <endpoint> <pin file> <token file>` reads the World as it runs: its status, its entities a page at a time, and any entity's components by field name. It prints each reply. What the endpoint says unasked is not printed, and at most 64 MiB of it is kept, the oldest lines let go. A record that gets no reply ends it with the reason: the endpoint kept silent, closed, sent a line past 4 MiB, or the record could not be sent. [Debugging Kest](debugging-kest.md) attaches a debugger to the same endpoint.
