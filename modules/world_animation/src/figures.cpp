#include "rawframe/world_animation/figures.h"

#include "figures_state.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <span>
#include <utility>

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

namespace {

/// How many ticks past the end of a way it is foretold what a figure plays, for the
/// step that is seen after it: down to 20 frames a second at 60 ticks.
constexpr std::uint64_t kPast = 3;

/// How much sharper than before a way bends that is taken for a corner.
constexpr double kSudden = 3;

/// For how many ways at the most a figure keeps to a length after a longer one failed.
constexpr std::uint32_t kWariest = 8;

/// How sharply three poses, `first` and `second` ticks apart, bend: of all bones the
/// most, a point `reach` from each turned and scaled along with it.
double bendOf(const animation::Pose& was,
              const animation::Pose& begin,
              const animation::Pose& end,
              double first,
              double second,
              double reach) {
    double most = 0;
    for (std::size_t bone = 0; bone < end.bones.size(); ++bone) {
        const animation::Transform& kWas = was.bones[bone];
        const animation::Transform& kBegin = begin.bones[bone];
        const animation::Transform& kEnd = end.bones[bone];
        double moved = 0;
        for (std::size_t axis = 0; axis < 3; ++axis) {
            const double kThrown = ((kEnd.translation.at(axis) - kBegin.translation.at(axis)) / second) -
                                   ((kBegin.translation.at(axis) - kWas.translation.at(axis)) / first);
            moved += kThrown * kThrown;
        }
        // Each turn by its nearer sign to the middle one.
        double alongWas = 0;
        double alongEnd = 0;
        for (std::size_t each = 0; each < 4; ++each) {
            alongWas += kWas.rotation.at(each) * kBegin.rotation.at(each);
            alongEnd += kEnd.rotation.at(each) * kBegin.rotation.at(each);
        }
        double turned = 0;
        for (std::size_t each = 0; each < 4; ++each) {
            const double kMiddle = kBegin.rotation.at(each);
            const double kThrown =
                (((alongEnd < 0 ? -kEnd.rotation.at(each) : kEnd.rotation.at(each)) - kMiddle) / second) -
                ((kMiddle - (alongWas < 0 ? -kWas.rotation.at(each) : kWas.rotation.at(each))) / first);
            turned += kThrown * kThrown;
        }
        double grown = 0;
        for (std::size_t axis = 0; axis < 3; ++axis) {
            grown = std::max(grown,
                             std::abs(((kEnd.scale.at(axis) - kBegin.scale.at(axis)) / second) -
                                      ((kBegin.scale.at(axis) - kWas.scale.at(axis)) / first)));
        }
        most = std::max(most, std::sqrt(moved) + (reach * ((2 * std::sqrt(turned)) + grown)));
    }
    return most / ((first + second) / 2);
}

/// How far apart two points lie, each three numbers.
double apart(const double* one, const double* other) {
    double square = 0;
    for (std::size_t axis = 0; axis < 3; ++axis) {
        square += (one[axis] - other[axis]) * (one[axis] - other[axis]);
    }
    return std::sqrt(square);
}

/// Each stage's goal, pole and weight, as the instance's parameters have them.
void goalsOf(const animation::GraphInstance& instance, std::vector<double>& into) {
    into.clear();
    const auto kRead = [&](const animation::CompiledGraph::Stage::Number& number) {
        into.push_back(number.parameter.has_value() ? instance.get(*number.parameter)[0] : number.literal);
    };
    for (const animation::CompiledGraph::Stage& stage : instance.graph().stages()) {
        std::ranges::for_each(stage.goal, kRead);
        std::ranges::for_each(stage.pole.value_or(std::array<animation::CompiledGraph::Stage::Number, 3>{}), kRead);
        kRead(stage.weight);
    }
}

} // namespace

std::optional<animation::GraphInstance> FiguresState::foretell(const Figure& figure, std::uint64_t ticks, Way& way) {
    way.known = step;
    way.graph = &figure.last.instance.graph();
    goalsOf(figure.last.instance, way.goals);
    way.foretold.clear();
    animation::GraphInstance played = figure.last.instance;
    std::optional<animation::GraphInstance> there;
    for (std::uint64_t at = 0; at < ticks + kPast; ++at) {
        if (at == ticks) {
            there = played;
        }
        unheard.clear();
        if (!played.advance(tick, unheard)) {
            return std::nullopt;
        }
        for (std::size_t each = 0; each < played.graph().steps().size(); ++each) {
            way.foretold.push_back(played.weight(each));
            way.foretold.push_back(played.playhead(each));
        }
    }
    return there;
}

bool FiguresState::goalsStay(const Figure& figure, const Nearly& to) {
    const Way& way = *figure.way;
    goalsOf(figure.last.instance, goals);
    if (goals == way.goals) {
        return true;
    }
    const std::span<const animation::CompiledGraph::Stage> kStages = figure.last.instance.graph().stages();
    for (std::size_t each = 0; each < kStages.size(); ++each) {
        const auto kMoved = [&](std::size_t first) {
            const std::size_t kAt = (each * 7) + first;
            return apart(&goals[kAt], &way.goals[kAt]);
        };
        // A limb goes as far as its goal does. What looks turns by the angle the goal went,
        // and all that hangs on it with it, as far off as the figure is wide.
        double far = std::max(kMoved(0), kMoved(3));
        if (kStages[each].lookAt) {
            const animation::Transform& kBone = way.end.bones[kStages[each].bones[0].value];
            const double kAway = apart(&goals[each * 7], kBone.translation.data());
            far = far > 0 ? far * 4 * to.reach / kAway : 0;
        }
        if (!(far <= to.error) ||
            std::abs(goals[(each * 7) + 6] - way.goals[(each * 7) + 6]) * 4 * to.reach > to.error) {
            return false;
        }
    }
    return true;
}

bool FiguresState::asForetold(const Figure& figure, const Nearly& to) {
    const Way& way = *figure.way;
    // Nothing is told of one that goes from step to step.
    if (step == way.known || way.foretold.empty()) {
        return true;
    }
    const animation::GraphInstance& kPlayed = figure.last.instance;
    const std::size_t kSteps = kPlayed.graph().steps().size();
    const std::size_t kAt = (step - way.known - 1) * 2 * kSteps;
    if (&kPlayed.graph() != way.graph || way.foretold.size() < kAt + (2 * kSteps) || !goalsStay(figure, to)) {
        return false;
    }
    // Of two clips, a limb is taken to lie as far apart as the figure is wide: four
    // reaches. A playhead half a tick off is in another clip's time, or at another speed.
    const double kWeight = to.reach > 0 ? to.error / (4 * to.reach) : 1;
    const std::span<const double> kForetold = std::span{way.foretold}.subspan(kAt, 2 * kSteps);
    for (std::size_t each = 0; each < kSteps; ++each) {
        if (std::abs(kPlayed.weight(each) - kForetold[2 * each]) > kWeight ||
            std::abs(kPlayed.playhead(each) - kForetold[(2 * each) + 1]) > tick / 2) {
            return false;
        }
    }
    return true;
}

void FiguresState::cutShort(Way& way) const {
    const double kUntil = static_cast<double>(step) - 1;
    if (kUntil > way.to) {
        // It came between the way's end and that step: it begins anew.
        way.to = -std::numeric_limits<double>::infinity();
    } else if (kUntil <= way.from) {
        way.to = way.from;
    } else if (kUntil < way.to) {
        const ShownPose kShown{
            .last = &way.end, .before = &way.begin, .share = (kUntil - way.from) / (way.to - way.from)};
        animation::Pose stood;
        stood.bones.reserve(way.end.bones.size());
        for (std::size_t bone = 0; bone < way.end.bones.size(); ++bone) {
            stood.bones.push_back(kShown.bone(bone));
        }
        way.end = std::move(stood);
        way.to = kUntil;
    }
    // Nothing is known of how it goes on.
    way.bend = std::numeric_limits<double>::infinity();
    way.first = false;
    way.known = step;
}

bool FiguresState::leadOn(world::EntityHandle entity, Figure& figure, const Nearly& to, double now) {
    const auto kLast = static_cast<double>(step);
    const auto kMost = static_cast<std::uint64_t>(to.seconds / tick);
    if (figure.way == nullptr) {
        figure.way = std::make_unique<Way>();
        figure.way->to = -1;
    }
    Way& way = *figure.way;
    // Far behind, as one that was not seen a while: it begins anew, a tick long.
    if (now - way.to >= static_cast<double>(kMost) ||
        way.end.bones.size() != figure.last.instance.graph().bones().size()) {
        way.begin = posed(figure, *figure.before);
        way.end = posed(figure, figure.last);
        way.from = kLast - 1;
        way.to = kLast;
        way.first = true;
        way.error = to.error;
        way.asked = to.error;
        return foretell(figure, 0, way).has_value();
    }
    const double kError = std::min(way.asked, to.error);
    const auto kFor = [&](double bend) {
        // A curve gone straight for so long is off by an eighth of its bend by the
        // square of that.
        const double kLong = bend > 0 ? std::sqrt(8 * kError / bend) : static_cast<double>(kMost);
        return std::max<std::uint64_t>(1, static_cast<std::uint64_t>(std::min(kLong, static_cast<double>(kMost))));
    };
    // The first after it began is of any length, by the figure, for its own beat.
    std::uint64_t ticks = way.first ? 1 + ((entity.slot * std::uint64_t{0x9E3779B1}) >> 7U) % kMost : kFor(way.bend);
    // At least to the last step, which is the earliest there is to play on from.
    const auto kLeast = static_cast<std::uint64_t>(std::max(1.0, kLast - way.to));
    if (way.wary > 0) {
        --way.wary;
        ticks = std::min(ticks, way.held);
    }
    ticks = std::max(ticks, kLeast);
    const std::uint64_t kTried = ticks;
    // One cut short where it began goes on from there.
    if (way.to > way.from) {
        std::swap(way.was, way.begin);
        std::swap(way.begin, way.end);
        way.before = way.to - way.from;
        way.from = way.to;
    }
    way.first = false;
    way.error = kError;
    way.asked = to.error;
    if (ticks == 1 && way.wary > 0 && way.from == kLast - 1) {
        // From one step to the next, and no longer way to follow: as `shown` has it.
        way.to = kLast;
        way.end = posed(figure, figure.last);
        way.known = step;
        way.foretold.clear();
        return true;
    }
    const double kBend = way.bend;
    while (true) {
        way.to = way.from + static_cast<double>(ticks);
        const auto kThere = foretell(figure, static_cast<std::uint64_t>(way.to - kLast), way);
        if (!kThere.has_value()) {
            figure.way = nullptr;
            return false;
        }
        poser.pose(*kThere, {.subset = figure.subset, .simulationOnly = simulationOnly}, figure.last.rooted, way.end);
        ++made;
        way.bend = bendOf(way.was, way.begin, way.end, way.before, static_cast<double>(ticks), to.reach);
        // One that bends more than the last foretold goes a shorter way: where by much,
        // as a foot that turns back at once, it may be a corner, off by four times as
        // much as a curve.
        const auto kLong = static_cast<double>(ticks);
        const double kCorner = way.bend > kSudden * kBend ? 4 : 1;
        if (ticks == kLeast || kCorner * way.bend * kLong * kLong / 8 <= kError) {
            break;
        }
        ticks = std::max(kLeast, std::min(ticks - 1, kFor(way.bend)));
    }
    if (ticks < kTried) {
        way.held = ticks;
        way.wary = way.warier;
        way.warier = std::min(way.warier * 2, kWariest);
    } else if (ticks > way.held) {
        way.warier = 2;
    }
    return true;
}

Figures::Figures() : state_(std::make_unique<FiguresState>()) {
}
Figures::~Figures() = default;
Figures::Figures(Figures&&) noexcept = default;
Figures& Figures::operator=(Figures&&) noexcept = default;

void Figures::take(const AnimationQueries& animation) {
    animation.lend(*state_);
}

void Figures::leave() noexcept {
    state_->figures.clear();
    state_->of.reset();
}

ShownPose FiguresState::asItIs(Figure& figure) {
    const double kShare = share.value_or(1);
    const animation::Pose* const kBefore = kShare < 1 && figure.between ? &posed(figure, *figure.before) : nullptr;
    return {.last = &posed(figure, figure.last), .before = kBefore, .share = kBefore != nullptr ? kShare : 1};
}

ShownPose Figures::shown(world::EntityHandle entity) const noexcept {
    const auto kFound = state_->figures.find(entity);
    if (kFound == state_->figures.end()) {
        return {};
    }
    // Seen near, it needs its way no more, which is three poses.
    kFound->second.way = nullptr;
    return state_->asItIs(kFound->second);
}

ShownPose Figures::nearly(world::EntityHandle entity, const Nearly& to) const noexcept {
    const auto kFound = state_->figures.find(entity);
    // Nothing goes on where no frame lies between two steps, nor for one that just began.
    if (kFound == state_->figures.end()) {
        return {};
    }
    if (!kFound->second.between || !state_->share.has_value() || to.seconds < 2 * state_->tick) {
        return state_->asItIs(kFound->second);
    }
    FiguresState::Figure& figure = kFound->second;
    const double kNow = static_cast<double>(state_->step) - 1 + *state_->share;
    if (figure.way != nullptr && !state_->asForetold(figure, to)) {
        state_->cutShort(*figure.way);
    }
    if (figure.way != nullptr && kNow >= figure.way->from && kNow <= figure.way->to) {
        // Asked for nearer than it was made for, as by a lens that sees it larger, the
        // frame has it as it is, and the next way is made for that.
        figure.way->asked = std::min(figure.way->asked, to.error);
        if (to.error < figure.way->error / 2) {
            return state_->asItIs(kFound->second);
        }
    } else if (!state_->leadOn(entity, figure, to, kNow)) {
        return state_->asItIs(kFound->second);
    }
    const FiguresState::Way& way = *figure.way;
    return {.last = &way.end, .before = &way.begin, .share = (kNow - way.from) / (way.to - way.from)};
}

const animation::GraphInstance* Figures::playing(world::EntityHandle entity) const noexcept {
    const auto kFound = state_->figures.find(entity);
    return kFound == state_->figures.end() ? nullptr : &kFound->second.last.instance;
}

std::uint64_t Figures::posesMade() const noexcept {
    return state_->made;
}

std::span<const base::Bits128> Figures::bones(world::EntityHandle entity) const noexcept {
    const auto kFound = state_->figures.find(entity);
    return kFound == state_->figures.end() ? std::span<const base::Bits128>{}
                                           : kFound->second.last.instance.graph().bones();
}

} // namespace rawframe::world_animation
