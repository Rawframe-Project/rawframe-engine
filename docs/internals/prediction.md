# Prediction and lag compensation

A client sees its own player respond at once, and a player's shot hits what that player saw, while the server stays the only authority. Both live in `world_replication`, with the rewinding queries in the physics modules.

## Contents

- [Prediction](#prediction)
- [Effects](#effects)
- [Checksums](#checksums)
- [Lag compensation](#lag-compensation)
- [Traps](#traps)

## Prediction

A game lists the player components a client predicts (`predict`), and marks the systems that run on predicting clients too (`predicted`). A predicting client runs those systems over its own player alone, from its own input, ahead of the server: each step writes the input into the input component, where the player has it, then runs every predicted system in schedule order, numbered with the tick the server will run it at, so a system that reads the tick reads the same.

When the server's state for an input tick arrives, the client compares what it predicted with it, bit for bit. Equal, the prediction is confirmed. Unequal, the player goes back to the server's values and every later input is simulated again. There is no correction message: corrections are the ordinary state records, and the dedicated server predicts nothing.

The client keeps a bounded window of predicted ticks. At the cap it stops predicting further ahead until the server catches up; it never extrapolates. The server paces each client's input lead with a signal of its own, so a client is ahead by about its latency and no more.

Other entities are not predicted. `nearby` components of the entities a client mirrors are handed to the predictor, as last heard, before prediction starts and before every resimulation, so the player's steps meet them (a game with physics lists its body components); they change what a client predicts, never what it compares.

## Effects

A predicted system may emit presentation effects (`effect` lines, `emits` on the system): a jump's sound, a hit's spark. An effect's identity is its kind, the system that emitted it, its place among the system's emissions, and the input tick, so an exact resimulation emits the same identities. A `predicted` effect is delivered at once and once, however many times resimulation emits it, and cancelled once if a resimulation no longer does; a `confirmed_only` effect is delivered only when the server's state confirms its tick, and never taken back. The server keeps nothing of either.

## Checksums

A client sends a checksum of its player's whole predicted scope for a confirmed tick, and the server checksums the same scope at the same tick with a pinned algorithm. A component the player does not have counts there as one of no bytes, so a tag that is there and one that is gone give the same checksum; the comparison with the state itself tells them apart. A mismatch is a real divergence, logged as `prediction_divergence` with no automatic response: it means the client and server simulated the same inputs differently, which is a determinism bug ([determinism.md](determinism.md)). A rollback rate alarm reports a client resimulating more than it should. [Debugging](../operations/debugging.md#prediction-divergence) covers the development captures and the divergence drill.

## Lag compensation

For a game whose input is `perceived`, each command carries the moment its client showed: the server tick it was showing, and how far towards the next. The server writes it into the player's `rawframe.replication.perception` component with each command it applies. It clamps each claim to within a skew of what that connection's claims have lagged so far, so a client cannot pick another moment for each shot; and from the first claim on it goes no further back than the ticks a client shows others behind and the connection's round trip, at most 250 ms of it unless the operator says otherwise. The round trip is the least that any of the client's acknowledgements took in the last second (`RoundTrip`): one that answers now and then late gains nothing, one that answers nothing it is sent counts as near, and one that acknowledges what never went out is refused. That measure is still the client's own word: one that answers everything late looks far off, and against it only the operator's setting holds.

The claim is measured from when the command arrived, and the shot is cast in the tick the command names. What the command waited for that tick past 100 ms (or the four ticks a client may be ahead, where those are longer) is not made up for: the moment moves forward by as much, or a client could name far ticks and shoot at who took cover meanwhile. An honest client comes there in the second after a hitch, when it runs up to nine ticks ahead, and then shoots one to three ticks later than it saw. While a server makes up ticks it owed, up to four an iteration, a wait is measured up to three ticks short.

A lag-compensated query (`physics2d.castRayAt` and its 3D sibling) rewinds bodies to that moment, as `Interpolation` showed them: on the straight way between the two states the client had around it, by its own acknowledgements, and at the earlier of them where the entity jumped between (`world::Jumps`). An entity shown further behind than the others, since its states had to wait for room, is taken back to its own moment. The client works that out from what the records say of their waits (`late_states.h`), and an entity whose pose it has by what that hangs on counts that one's waits as its own (`Hangers`). The server runs the same two over the datagrams it sends each connection, leaves out what the client did not answer for, and so has the same moments; where an attachment was lost, for the round trip until it hears of that, it may have others. It never goes further back than the ticks others are shown behind and 250 ms, or what the operator says. At most two states lost in a row are passed over so: in a longer gap all count as come, since the acknowledgements are the client's own word and leaving some out would else take every body back as far. A body put elsewhere keeps the trail of where it was. It rewinds only what that connection was actually sent at the time: the server keeps, for 1,024 ticks, when each connection was first sent each entity, and an entity the connection had not been sent then is not hit. `poseAt` tells where one entity was shown at that moment, for the eye of a shooter who rides: their seat of now in what carries them where that was then. A cast cannot do this by itself, since it does not know what its origin and its way were made of.

## Traps

- A predicted system may write no replicated component that is not predicted, and may draw from no World random stream: the client has neither.
- A predicted system must give bit-identical results on client and server. Anything it reads that differs (wall time, presentation state, a component the client does not have) makes every tick a misprediction.
- Bodies other than the player are not predicted. A player whose steps move dynamic bodies mispredicts every such step and is corrected by the server, so a game that wants exact prediction keeps the player from moving them.
