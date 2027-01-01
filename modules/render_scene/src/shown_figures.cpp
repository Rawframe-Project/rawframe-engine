#include "shown_figures.h"

#include <algorithm>
#include <utility>

namespace rawframe::render_scene {

namespace {

/// A presented time may step back by this much as its clock is set right, and no time
/// passes until it is where it was; further back, it is another time of the World.
constexpr double kWoundBack = 1;
/// A figure no picture showed for so long is forgotten.
constexpr double kForgotten = 2;

} // namespace

void ShownFigures::take(const world_animation::AnimationQueries& animation, double seconds) {
    figures_.take(animation);
    if (seconds < now_ - kWoundBack) {
        hung_.clear();
        now_ = seconds;
    }
    now_ = std::max(now_, seconds);
    std::erase_if(hung_, [this](const auto& each) {
        return now_ - each.second.at.value_or(now_) > kForgotten;
    });
}

void ShownFigures::leave() noexcept {
    figures_.leave();
    hung_.clear();
    sets_.clear();
}

world_animation::ShownPose ShownFigures::shown(world::EntityHandle entity) const noexcept {
    return figures_.shown(entity);
}

world_animation::ShownPose ShownFigures::nearly(world::EntityHandle entity,
                                                const world_animation::Nearly& to) const noexcept {
    return figures_.nearly(entity, to);
}

std::span<const base::Bits128> ShownFigures::bones(world::EntityHandle entity) const noexcept {
    return figures_.bones(entity);
}

void ShownFigures::hang(world::EntityHandle entity,
                        const world_animation::Standing& standing,
                        double weight,
                        animation::Pose& shown) const {
    const animation::GraphInstance* const kPlays = figures_.playing(entity);
    if (kPlays == nullptr || !kPlays->graph().hung().has_value() || !(standing.scale > 0)) {
        return;
    }
    const animation::CompiledGraph::Hung& springs = *kPlays->graph().hung();
    auto found = hung_.find(entity);
    if (found != hung_.end() && found->second.springs != springs.springs) {
        hung_.erase(found);
        found = hung_.end();
    }
    if (found == hung_.end()) {
        auto set = sets_.find(springs.springs);
        if (set == sets_.end()) {
            set = sets_.emplace(springs.springs, springs::SpringSet::make(kPlays->graph()).value_or(nullptr)).first;
        }
        if (set->second == nullptr) {
            return;
        }
        found = hung_
                    .emplace(entity,
                             Hung{.springs = springs.springs,
                                  .swing = springs::Swing{set->second},
                                  .at = std::nullopt,
                                  .shown = {}})
                    .first;
    }
    Hung& hung = found->second;
    if (hung.at == now_) {
        shown = hung.shown;
        return;
    }
    // In the model's own measure, which the springs' numbers are in.
    springs::Around around{
        .position = standing.position, .rotation = standing.rotation, .wind = standing.wind, .jumps = standing.jumps};
    for (std::size_t axis = 0; axis < 3; ++axis) {
        around.position[axis] /= standing.scale;
        around.wind[axis] /= standing.scale;
    }
    const double kWeight =
        springs.weight.parameter.has_value() ? kPlays->get(*springs.weight.parameter)[0] : springs.weight.literal;
    hung.swing.hang(around, now_ - hung.at.value_or(now_), weight * std::clamp(kWeight, 0.0, 1.0), shown);
    hung.at = now_;
    hung.shown = shown;
}

} // namespace rawframe::render_scene
