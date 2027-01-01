#pragma once

// The handlers of a game's taken mods.

#include "rawframe/kest/machine.h"
#include "rawframe/kest/program.h"
#include "rawframe/result/result.h"
#include "rawframe/world_kest/game.h"
#include "rawframe/world_kest/game_files.h"
#include "rawframe/world_kest/kest_systems.h"
#include "rawframe/world_kest/mod_fuel.h"

#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace rawframe::world_kest {

/// What one mod takes of a tick, whatever it is asked for in it.
struct ModTickLimits {
    std::uint64_t fuel = 0;
    /// What all mods with a program take together: each has an even part of
    /// it, if that is less.
    std::uint64_t all = 0;
    /// Ticks in a row it may spend it all before it is put aside; nought for
    /// any number.
    std::uint32_t mostSpent = 0;
};

/// Each taken mod's program on a machine of its own, under Kest's untrusted
/// profile with `limits`, a heap of nought being one that goes by its steps
/// (`modHeapBytes`), offered the standard math alone; each handler a
/// system of it that runs right after the point's game system, over the
/// entities holding the event's component, which it reads, and the
/// components the point lets it write, in that order; each provider a
/// function of it taking `values: [T]`. Refused (`ModRefused`, naming
/// the mod) for a program that does not compile, a handler that is not a
/// function of it taking those columns, a provider not shaped so, or a Kest
/// type of a component shaped otherwise than the game's own (`layouts`, in
/// the order of `game.components`). Each program's handlers and providers
/// take `tickLimits` together, and what they have of them is added to `fuel`.
/// Their runs are timed in `timing`, if any, with the game's own.
[[nodiscard]] result::Result<std::vector<std::unique_ptr<KestSystems>>>
modHandlers(const GameDescription& game,
            std::span<const kest::TypeLayout> layouts,
            const GameFiles& files,
            const kest::MachineLimits& limits,
            const ModTickLimits& tickLimits,
            ModFuelPart& fuel,
            KestTiming* timing = nullptr);

} // namespace rawframe::world_kest
