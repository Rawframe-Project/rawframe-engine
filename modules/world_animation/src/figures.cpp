#include "rawframe/world_animation/figures.h"

#include "figures_state.h"

namespace rawframe::world_animation {

std::size_t Poser::pose(const animation::GraphInstance& instance, PosedFor to, bool rooted, animation::Pose& into) {
    evaluator_.evaluate(instance, local_, to.subset);
    if (rooted) {
        animation::removeRootMotion(instance.graph(), local_);
    }
    // The graph's stages, on the pose where the entity is; a server runs only
    // the simulation's.
    const std::size_t kStages = evaluator_.modify(instance, local_, to.simulationOnly);
    animation::toModelSpace(instance.graph().parents(), local_, into);
    return kStages;
}

Figures::Figures() : state_(std::make_unique<FiguresState>()) {
}
Figures::~Figures() = default;
Figures::Figures(Figures&&) noexcept = default;
Figures& Figures::operator=(Figures&&) noexcept = default;

void Figures::take(const AnimationQueries& animation) {
    animation.lend(*state_);
}

ShownPose Figures::shown(world::EntityHandle entity) const noexcept {
    const auto kFound = state_->figures.find(entity);
    if (kFound == state_->figures.end()) {
        return {};
    }
    FiguresState::Figure& figure = kFound->second;
    const double kShare = state_->share.value_or(1);
    const animation::Pose* const kBefore =
        kShare < 1 && figure.between ? &state_->posed(figure, *figure.before) : nullptr;
    return {.last = &state_->posed(figure, figure.last), .before = kBefore, .share = kBefore != nullptr ? kShare : 1};
}

std::span<const base::Bits128> Figures::bones(world::EntityHandle entity) const noexcept {
    const auto kFound = state_->figures.find(entity);
    return kFound == state_->figures.end() ? std::span<const base::Bits128>{}
                                           : kFound->second.last.instance.graph().bones();
}

} // namespace rawframe::world_animation
