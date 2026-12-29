#pragma once

// A game's systems as its server runs them: the declarations KestSystems
// takes, and every door its program finds there. The server makes them to
// run, and the cook to know that they would (`checkProgram`).

#include "analyses.h"
#include "animation_doors.h"
#include "command_doors.h"
#include "effect_doors.h"
#include "message_doors.h"
#include "mod_services.h"
#include "navigation.h"
#include "physics_doors.h"
#include "queue_doors.h"
#include "rawframe/kest/doors.h"
#include "rawframe/result/result.h"
#include "rawframe/world_kest/game.h"
#include "rawframe/world_kest/kest_systems.h"
#include "rawframe/world_kest/log_doors.h"
#include "sequences.h"
#include "splines.h"
#include "waypoints.h"
#include "winds.h"

#include <cstddef>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace rawframe::world_kest {

/// The systems and components of a game, by the types `program` gives them.
/// What it hands out views itself and `game`, so both outlive its readers.
class ServerSystems {
public:
    ServerSystems() noexcept = default;

    ServerSystems(const ServerSystems&) = delete;
    ServerSystems& operator=(const ServerSystems&) = delete;

    /// Plans every system of `game` but those `replaced` names, whose
    /// function is a mod's; `layouts` are its components', in their order.
    void plan(const GameDescription& game,
              const kest::Program& program,
              std::span<const kest::TypeLayout> layouts,
              std::span<const std::string> replaced);

    [[nodiscard]] std::span<const KestSystemDeclaration> systems() const noexcept {
        return systems_;
    }
    [[nodiscard]] std::span<const KestComponent> components() const noexcept {
        return components_;
    }

private:
    std::vector<std::vector<KestColumn>> columns_;
    std::vector<std::vector<std::string_view>> after_;
    std::vector<std::vector<std::string_view>> before_;
    std::vector<std::vector<std::string_view>> streams_;
    std::vector<std::vector<schema::ComponentTypeId>> lookups_;
    std::vector<std::vector<KestScan>> scans_;
    std::vector<std::vector<KestLifecycleTerm>> lifecycle_;
    /// Each Kest component's entity fields, which its declaration views.
    std::vector<std::vector<std::size_t>> entityOffsets_;
    std::vector<KestSystemDeclaration> systems_;
    std::vector<KestComponent> components_;
};

/// What the doors of a server's program speak to; each outlives every
/// machine started with them.
struct ServerDoors {
    ModServices& mods;
    EffectDoors& effects;
    MessageDoors& messages;
    CommandDoors& commands;
    QueueDoors& queues;
    GameLog& log;
    const AnimationDoorContext* animation = nullptr;
    const PhysicsDoorContext* physics = nullptr;
    /// Null where the game has none: the door is there, and says so.
    const GameSplines* splines = nullptr;
    const GameSequences* sequences = nullptr;
    const GameAnalyses* analyses = nullptr;
    GameNavmesh* navmesh = nullptr;
    GameGrids* grids = nullptr;
    GameWaypoints* waypoints = nullptr;
    const GameWinds* winds = nullptr;
};

/// Adds every door a server holds for `game`'s program beside those of its
/// components, which KestSystems adds.
[[nodiscard]] result::Status addServerDoors(kest::DoorTable& doors, const GameDescription& game, const ServerDoors& to);

} // namespace rawframe::world_kest
