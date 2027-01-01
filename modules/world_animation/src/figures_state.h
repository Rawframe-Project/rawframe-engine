#pragma once

// What `Figures` holds of a World's figures, which the World's animation lends it.

#include "rawframe/animation/instance.h"
#include "rawframe/world/entity.h"
#include "rawframe/world_animation/figures.h"

#include <array>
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
    /// The pose `instance` stands in, without the root's motion where
    /// the entity takes it (`rooted`); how many stages turned bones of it. It is left not to
    /// stand, since most are drawn on the way to the next.
    std::size_t pose(const animation::GraphInstance& instance, PosedFor to, bool rooted, animation::Pose& into);
    /// The fields the instance's clips animate.
    void properties(const animation::GraphInstance& instance, std::vector<std::optional<double>>& values) {
        evaluator_.evaluateProperties(instance, values);
    }

private:
    animation::PoseEvaluator evaluator_;
};

struct FiguresState {
    /// A figure at a step: what its pose is made from, and the pose once asked for.
    struct At {
        animation::GraphInstance instance;
        bool rooted = false;
        animation::Pose pose;
        bool posed = false;
    };
    /// A way a small figure goes between two poses, in ticks since the World's first.
    struct Way {
        double from = 0;
        double to = 0;
        /// How long the way before it took, and the pose that one began at.
        double before = 0;
        animation::Pose was;
        animation::Pose begin;
        animation::Pose end;
        /// How sharply it bends: how far a point of it is thrown off its straight way
        /// within a tick, twice.
        double bend = 0;
        /// A pose made for too long a way is lost. After one, for so many ways, none is
        /// longer than what was found then; and for how many after the next.
        std::uint32_t wary = 0;
        std::uint32_t warier = 2;
        std::uint64_t held = 0;
        /// The error it was made for, the least that was asked for while it lasts, and
        /// whether it is the first.
        double error = 0;
        double asked = 0;
        bool first = true;
        /// What the figure is foretold to play at each step from the one after `known`, in
        /// `graph`: each of its steps' weight and playhead.
        std::uint64_t known = 0;
        const animation::CompiledGraph* graph = nullptr;
        std::vector<double> foretold;
        /// What its stages reached for and looked at at `known`, and by what weight, as
        /// the game's parameters had them: seven numbers a stage.
        std::vector<double> goals;
    };
    struct Figure {
        At last;
        /// The step before's, kept past its use for its room; whether it stands.
        std::optional<At> before;
        bool between = false;
        std::unique_ptr<Way> way;
        /// Empty but for a server's.
        std::vector<std::uint8_t> subset;
    };

    std::map<world::EntityHandle, Figure> figures;
    /// Whose they are, alive as long as it is held here, and of which of its steps.
    std::shared_ptr<const std::uint64_t> of;
    std::uint64_t step = 0;
    bool simulationOnly = false;
    std::optional<double> share;
    /// How long a tick is, in seconds.
    double tick = 0;
    std::uint64_t made = 0;
    std::vector<animation::GraphEvent> unheard;
    std::vector<double> goals;
    std::array<std::vector<std::array<float, 12>>, 3> stands;
    Poser poser;

    const animation::Pose& posed(const Figure& figure, At& at) {
        if (!at.posed) {
            poser.pose(at.instance, {.subset = figure.subset, .simulationOnly = simulationOnly}, at.rooted, at.pose);
            at.posed = true;
            ++made;
        }
        return at.pose;
    }
    /// What the figure comes to `ticks` after its last step, if its parameters stay as
    /// they are, telling `way` what it plays until then and a little longer; none where
    /// its graph does not play on.
    std::optional<animation::GraphInstance> foretell(const Figure& figure, std::uint64_t ticks, Way& way);
    /// Whether the last step played what the figure's way foretold: no blow began, no run,
    /// no stop. False too where the step lies past all that was foretold.
    [[nodiscard]] bool asForetold(const Figure& figure, const Nearly& to);
    /// Whether what the figure's stages reach for and look at is, within the error, where
    /// it was when its way was made.
    [[nodiscard]] bool goalsStay(const Figure& figure, const Nearly& to);
    /// The figure as `shown` has it.
    [[nodiscard]] ShownPose asItIs(Figure& figure);
    /// Ends a way at the step before the last, if it would go on.
    void cutShort(Way& way) const;
    /// Leads the figure on from where its way ends, or from the step before's.
    bool leadOn(world::EntityHandle entity, Figure& figure, const Nearly& to, double now);
};

} // namespace rawframe::world_animation
