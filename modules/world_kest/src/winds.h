#pragma once

// The wind a game's rules ask for: a system gathers the World's
// `rawframe.model` Wind and WindSources as each tick begins, and the
// `Wind.at` door answers from them. A server, a predicting client and a
// presenting one each gather from their own World.

#include "rawframe/kest/doors.h"
#include "rawframe/schema/registry.h"
#include "rawframe/wind/wind.h"
#include "rawframe/world/column_query.h"
#include "rawframe/world/schedule.h"
#include "rawframe/world_kest/game.h"
#include "rawframe/world_runtime/simulation.h"

#include <memory>
#include <optional>
#include <string_view>
#include <vector>

namespace rawframe::world_kest {

/// The system that gathers the wind, as the tick begins.
inline constexpr std::string_view kWindSystem = "rawframe.wind.gather";

class GameWinds final : public world_runtime::SystemContributor {
public:
    /// None for a game that has neither a wind nor a source.
    [[nodiscard]] static std::unique_ptr<GameWinds> of(const GameDescription& game);

    GameWinds() noexcept;
    GameWinds(const GameWinds&) = delete;
    GameWinds& operator=(const GameWinds&) = delete;
    ~GameWinds() override;

    /// A component that `registry` lacks, as a predicting client's may,
    /// blows nothing.
    [[nodiscard]] result::Status declareSystems(const schema::SchemaRegistry& registry,
                                                std::vector<world::SystemDeclaration>& systems) noexcept override;

    void gather(world::World& world);

    [[nodiscard]] const wind::Field& field() const noexcept;

private:
    std::optional<schema::ComponentTypeId> windId_;
    std::vector<schema::ComponentTypeId> sourceIds_;
    std::optional<world::ColumnQuery> wind_;
    std::vector<world::ColumnQuery> sources_;
    std::optional<schema::ComponentRuntimeId> pose_;
    std::optional<schema::ComponentRuntimeId> velocity_;
    std::vector<schema::ComponentRuntimeId> reads_;
    std::unique_ptr<world::System> system_;
    std::vector<wind::Placed> placed_;
    wind::Field field_;
};

/// Adds `Wind.at(x, y, z)`, answered from `winds`, and nought for null. Safe
/// for untrusted code: it reads, and only the World's wind.
[[nodiscard]] result::Status addWindDoors(kest::DoorTable& doors, const GameWinds* winds);

} // namespace rawframe::world_kest
