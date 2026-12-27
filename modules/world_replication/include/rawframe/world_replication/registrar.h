#pragma once

#include "rawframe/composition/registrar.h"

#include <cstdint>

namespace rawframe::world_replication {

/// Contributes two World-scoped participants. Each needs the World runtime's
/// Simulation or the game's plan, and a transport; without its switch key it
/// does nothing.
///
/// `rawframe.replication.server` listens, admits players, and adds the
/// replication systems to the World:
///
///   replication.endpoint             where to listen; without it, nothing
///   replication.maximum_connections  admitted at once (64)
///   replication.state_rate           state publishes per connection a
///                                    second, at most the tick rate; 0,
///                                    every tick (0)
///   replication.egress_bytes_per_second
///                                    state bytes per connection (65536)
///   replication.compensated_lag_ms   the most of a player's lag a shot cast
///                                    back in time makes up for (250)
///   replication.interest             false sends every entity to every
///                                    connection, whatever the game's
///                                    interest, as an editor's World does
///                                     (true)
///
/// Who starts a server and its own player's client gives both one secret, of
/// `network::kOwnPlayerBytes`, in the environment variable
/// `RAWFRAME_OWN_PLAYER` (`process::kOwnPlayerVariable`). That player's state
/// crosses no network, and is not held to `egress_bytes_per_second`; and the
/// server is theirs, as a client with `bots.player` is: where the machine is
/// too slow it plays slower and never ends for it
/// (`world_runtime::Simulation::playedHere`).
///
/// `rawframe.replication.bots` plays headless clients against a server,
/// each with its own mirror World, steering its player at random:
///
///   bots.count        how many; 0 or none, nothing (0)
///   bots.player       one more client, first, playing the process's own
///                     player from the devices its host lends (false)
///   bots.endpoint     the server's endpoint (arena)
///   bots.seed         (0)
///   bots.predict      predict each bot's player when the game declares
///                     prediction (true)
///   bots.interpolate  show remote entities between states when the game
///                     declares interpolation (true)
///   bots.retries      how often a bot refused as unavailable asks again,
///                     at most 1000 (10)
///   bots.retry_ms     how long after such a refusal it asks (1000)
void registerParticipants(composition::ParticipantRegistrar& registrar) noexcept;

/// Contributes `rawframe.replication.local_view`, in place of the two above:
/// the World runtime's own World lent as `kClientWorlds`, one client with
/// no player, so what draws a client's World draws it where it is kept. An
/// editor's World, never a played game's: a played game is decided by a
/// server, so it refuses to start without `world.edited = true`.
void registerLocalView(composition::ParticipantRegistrar& registrar) noexcept;

inline constexpr std::uint8_t kScopes = composition::scopeBit(composition::LifetimeScope::World);

} // namespace rawframe::world_replication
