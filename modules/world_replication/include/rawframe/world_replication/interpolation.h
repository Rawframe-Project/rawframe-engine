#pragma once

// Snapshot interpolation: a client shows remote
// entities as they were a little in the past, between two states it has
// received, rather than jumping to each state as it arrives. An entity is
// shown as of one moment: the server sends what changed of it together, so a
// component a state leaves out is as it was, and holds its value until the
// entity's last state before the one it changes in. The moment shown
// is a fixed number of ticks behind the newest tick the server is estimated
// to have run; the estimate follows the least delayed state datagrams of the
// last two seconds, so jitter moves it little.
//
// A state that had to wait for room says how long it did. Its entity moved all
// the while, and by the time it comes the moment shown is past where it set out
// from: that entity alone is then shown further behind, from there on and
// evenly, as far as its states come late, and comes back to the others' moment
// a little faster than time goes once they are on time again.
//
// What jumped (`world::Jumps`, where it is among the components shown so) is
// never shown on its way: interpolation holds it where it was until the moment
// it is there, and tick blending shows it there at once.
//
// Tick blending: the client's own player, which interpolation leaves out,
// changes tick by tick as predicted or heard; it is shown a tick late,
// between its last two states by a clock that runs evenly, and
// what did not change in the newer as it is by then. A
// client given tick blending and no interpolation blends every entity so;
// the client the bots participant builds pairs the two. It is
// presentation only: prediction keeps its own state, and nothing is read
// back from what is shown.

#include "rawframe/execution/time.h"
#include "rawframe/schema/stable_id.h"

#include <cstdint>
#include <vector>

namespace rawframe::world_replication {

struct InterpolationSettings {
    /// Components interpolated on every entity but the client's own. Their
    /// floating-point fields are interpolated; every other field shows the
    /// earlier state's value.
    std::vector<schema::ComponentTypeId> interpolated;
    /// Where "now" comes from; it must outlive the client.
    const execution::MonotonicSource* clock = nullptr;
    /// Ticks the moment shown is drawn to stay behind the server's estimated
    /// tick.
    std::uint32_t delay = 6;
    /// An entity's states further apart than this are a jump, not movement:
    /// the earlier value is shown until this many ticks before the later,
    /// and only then do the two blend.
    std::uint32_t maximumSpan = 12;
    /// States kept per entity and component.
    std::uint32_t samples = 64;
};

struct TickBlendSettings {
    /// Components blended, the same the game interpolates. Their
    /// floating-point fields are blended; every other field shows the
    /// newer value's.
    std::vector<schema::ComponentTypeId> blended;
    /// Where "now" comes from; it must outlive the client.
    const execution::MonotonicSource* clock = nullptr;
    /// Where an entity's last two states are further apart than this many
    /// ticks, its values blend over the last tick alone: what rested starts moving a tick late, and what jumped
    /// far is not slid towards for long. A predicted value a correction
    /// changed, and the first, are shown at once.
    std::uint32_t maximumSpan = 12;
};

struct InterpolationStatistics {
    /// Values shown between two states.
    std::uint64_t blended = 0;
    /// Values shown as the newest state, the moment being past it: once as
    /// it comes to rest, and again where something else wrote among its rows.
    std::uint64_t newest = 0;
    /// Values shown between two states of an entity that was further behind
    /// than the others, as its states came late.
    std::uint64_t late = 0;
    /// Values tick blending showed between their last two ticks.
    std::uint64_t tickBlended = 0;
    /// Values it showed at once: a correction, or the first.
    std::uint64_t tickJumps = 0;
};

} // namespace rawframe::world_replication
