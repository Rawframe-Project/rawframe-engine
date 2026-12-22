#pragma once

// What a client's World shows growing: the covers its entities name, and
// the splines those keep clear of, each worked out again only when its
// points move.

#include "rawframe/cover/cover.h"
#include "rawframe/cover/placement.h"
#include "rawframe/render_scene/scene.h"
#include "rawframe/result/result.h"
#include "rawframe/schema/registry.h"
#include "rawframe/spline/spline.h"
#include "rawframe/world/column_query.h"
#include "rawframe/world/world.h"

#include <array>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace rawframe::render_scene {

/// A path across the ground (x, z) as few straight pieces, none of its
/// points further than five centimeters from them, and none of the pieces
/// for more than 64 of its points.
[[nodiscard]] std::vector<std::array<double, 2>> straightened(const std::vector<spline::Point>& path);

class CoverFeed {
public:
    [[nodiscard]] static result::Result<CoverFeed> create(const schema::SchemaRegistry& registry,
                                                          const SceneSettings& settings);

    /// The covers `world` shows and the splines it has now.
    void extract(world::World& world);
    /// Those covers for `frame`, each document once and as thick as the
    /// thickest entity shows it, their materials' places as `materials` has
    /// them; of what they keep clear of, what reaches where they grow round
    /// the frame's eye, the nearest first. What the game has not and what is
    /// past `limits` is counted in the frame.
    void
    into(const std::map<std::uint64_t, std::uint32_t>& materials, const SceneLimits& limits, SceneFrame& frame) const;

private:
    /// A point as an entity gives it: two of one index in their entities'
    /// order, as `GameSplines` takes them.
    struct Bend {
        std::uint32_t index = 0;
        world::EntityHandle entity;
        spline::Point at{};

        friend bool operator==(const Bend&, const Bend&) = default;
    };
    /// A spline's points next to one another, and the lines they make.
    struct Path {
        std::vector<Bend> points;
        std::vector<std::vector<std::array<double, 2>>> lines;
    };

    std::map<std::uint64_t, std::shared_ptr<const cover::Cover>> documents_;
    std::vector<world::ColumnQuery> covers_;
    std::vector<world::ColumnQuery> points_;
    /// The game's components that make an entity a spline, by name.
    std::vector<std::pair<std::string, schema::ComponentRuntimeId>> splines_;
    std::map<world::EntityHandle, Path> paths_;
    /// The component each path's entity is a spline by, by its place.
    std::map<world::EntityHandle, std::vector<std::size_t>> named_;
    std::vector<Cover> shown_;
};

} // namespace rawframe::render_scene
