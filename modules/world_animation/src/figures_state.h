#pragma once

// What `Figures` holds of a World's figures, which the World's animation lends it.

#include "rawframe/animation/instance.h"
#include "rawframe/world/entity.h"
#include "rawframe/world_animation/figures.h"

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <vector>

namespace rawframe::world_animation {

/// Which poses a World's figures are given: a dedicated server's only what its
/// simulation needs.
struct PosedFor {
    std::span<const std::uint8_t> subset;
    bool simulationOnly = false;
};

/// Makes poses from instances, for one thread.
class Poser {
public:
    /// The pose `instance` stands in, in model space, without the root's motion where
    /// the entity takes it (`rooted`); how many stages turned bones of it.
    std::size_t pose(const animation::GraphInstance& instance, PosedFor to, bool rooted, animation::Pose& into);
    /// The fields the instance's clips animate.
    void properties(const animation::GraphInstance& instance, std::vector<std::optional<double>>& values) {
        evaluator_.evaluateProperties(instance, values);
    }

private:
    animation::PoseEvaluator evaluator_;
    animation::Pose local_;
};

struct FiguresState {
    /// A figure at a step: what its pose is made from, and the pose once asked for.
    struct At {
        animation::GraphInstance instance;
        bool rooted = false;
        animation::Pose pose;
        bool posed = false;
    };
    struct Figure {
        At last;
        /// The step before's, kept past its use for its room; whether it stands.
        std::optional<At> before;
        bool between = false;
        /// Empty but for a server's.
        std::vector<std::uint8_t> subset;
    };

    std::map<world::EntityHandle, Figure> figures;
    /// Whose they are, alive as long as it is held here, and of which of its steps.
    std::shared_ptr<const std::uint64_t> of;
    std::uint64_t step = 0;
    bool simulationOnly = false;
    std::optional<double> share;
    Poser poser;

    const animation::Pose& posed(const Figure& figure, At& at) {
        if (!at.posed) {
            poser.pose(at.instance, {.subset = figure.subset, .simulationOnly = simulationOnly}, at.rooted, at.pose);
            at.posed = true;
        }
        return at.pose;
    }
};

} // namespace rawframe::world_animation
