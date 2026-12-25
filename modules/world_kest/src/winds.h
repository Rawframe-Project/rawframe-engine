#pragma once

// The wind a game's rules ask for: a system gathers the World's
// `rawframe.model` Wind and WindSources as each tick begins, and the
// `Wind.at` door answers from them. A server, a predicting client and a
// presenting one each gather from their own World.

#include "rawframe/diagnostics/emitter.h"
#include "rawframe/kest/doors.h"
#include "rawframe/schema/registry.h"
#include "rawframe/wind/wind.h"
#include "rawframe/world/column_query.h"
#include "rawframe/world/schedule.h"
#include "rawframe/world_kest/game.h"
#include "rawframe/world_runtime/simulation.h"

#include <cstddef>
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

    /// A source is where its entity's Pose3D or Pose2D says, and goes as fast
    /// as its Velocity3D or Velocity2D says, whoever writes that. In two
    /// dimensions its forward is the pose's own +x. One that would drag air along and has none drags nothing, which
    /// is told once, of the first, as `wind_source_without_velocity`.
    void gather(world::World& world, diagnostics::Emitter& emitter);

    /// The air as the last gathering found it, the same object for as long as
    /// anyone holds it.
    [[nodiscard]] const std::shared_ptr<const wind::Field>& field() const noexcept;
    /// How many sources that is.
    [[nodiscard]] std::size_t sources() const noexcept;

private:
    /// Where a source is, and how fast it goes; false where nothing says so.
    [[nodiscard]] bool place(const world::World& world, world::EntityHandle entity, wind::Placed& placed) const;
    [[nodiscard]] bool move(const world::World& world, world::EntityHandle entity, wind::Placed& placed) const;

    std::optional<schema::ComponentTypeId> windId_;
    std::vector<schema::ComponentTypeId> sourceIds_;
    std::optional<world::ColumnQuery> wind_;
    std::vector<world::ColumnQuery> sources_;
    std::optional<schema::ComponentRuntimeId> pose_;
    std::optional<schema::ComponentRuntimeId> velocity_;
    /// The same in a World of two dimensions.
    std::optional<schema::ComponentRuntimeId> flatPose_;
    std::optional<schema::ComponentRuntimeId> flatVelocity_;
    std::vector<schema::ComponentRuntimeId> reads_;
    std::unique_ptr<world::System> system_;
    std::vector<wind::Placed> placed_;
    std::shared_ptr<wind::Field> made_ = std::make_shared<wind::Field>();
    std::shared_ptr<const wind::Field> field_ = made_;
    bool told_ = false;
};

/// Adds `Wind.at(x, y, z)`, answered from `winds`, and nought for null. Safe
/// for untrusted code: it reads, and only the World's wind, and it charges the
/// program for the sources it looks through.
[[nodiscard]] result::Status addWindDoors(kest::DoorTable& doors, const GameWinds* winds);

} // namespace rawframe::world_kest
