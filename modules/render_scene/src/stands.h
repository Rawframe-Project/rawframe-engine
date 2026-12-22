#pragma once

// The stands a client's World shows: which, and where each is.

#include "rawframe/render_scene/scene.h"
#include "rawframe/result/result.h"
#include "rawframe/schema/registry.h"
#include "rawframe/stand/packed.h"
#include "rawframe/world/column_query.h"
#include "rawframe/world/world.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <vector>

namespace rawframe::render_scene {

class StandFeed {
public:
    [[nodiscard]] static result::Result<StandFeed> create(const schema::SchemaRegistry& registry,
                                                          const SceneSettings& settings);

    /// The stands `world` shows, each where its entity's `pose` is.
    void extract(world::World& world, std::optional<schema::ComponentRuntimeId> pose);
    /// Those stands for `frame`, their materials' places as `materials` has
    /// them; what the game has not and what is past `limits` is counted in it.
    void
    into(const std::map<std::uint64_t, std::uint32_t>& materials, const SceneLimits& limits, SceneFrame& frame) const;

private:
    struct Shown {
        world::EntityHandle entity;
        std::uint64_t stand = 0;
        std::array<double, 3> position{};
    };

    std::map<std::uint64_t, std::shared_ptr<const stand::Packed>> documents_;
    std::vector<world::ColumnQuery> stands_;
    std::vector<Shown> shown_;
};

} // namespace rawframe::render_scene
