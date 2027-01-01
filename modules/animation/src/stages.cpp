// Modifier stages: two-bone IK and look-at on the pose a graph made, solved by Maul
// Anim, so every machine turns the same bones the same way.

#include "rawframe/animation/instance.h"
#include "rawframe/base/assert.h"
#include "rig.h"

#include <algorithm>
#include <cmath>
#include <maul-anim/ik.h>

namespace rawframe::animation {

namespace {

bool finite(const maniVec3& each) noexcept {
    return std::isfinite(each.x) && std::isfinite(each.y) && std::isfinite(each.z);
}

} // namespace

std::size_t PoseEvaluator::modify(const GraphInstance& instance, Pose& local, bool simulationOnly) {
    const CompiledGraph& graph = instance.graph();
    RAWFRAME_CHECK(local.size() == graph.bindPose().size(), "a pose of the graph's skeleton");
    const auto kValue = [&instance](const CompiledGraph::Stage::Number& number) {
        return number.parameter.has_value() ? instance.get(*number.parameter)[0] : number.literal;
    };
    const auto kPlace = [&kValue](const std::array<CompiledGraph::Stage::Number, 3>& numbers) {
        return maniVec3{.x = static_cast<float>(kValue(numbers[0])),
                        .y = static_cast<float>(kValue(numbers[1])),
                        .z = static_cast<float>(kValue(numbers[2]))};
    };
    std::size_t run = 0;
    // Each stage sees what the ones before it made.
    for (const CompiledGraph::Stage& stage : graph.stages()) {
        const double kWeight = std::clamp(kValue(stage.weight), 0.0, 1.0);
        if ((simulationOnly && stage.relevance != Relevance::Simulation) || !(kWeight > 0.0)) {
            continue;
        }
        const maniVec3 kGoal = kPlace(stage.goal);
        if (!finite(kGoal)) {
            continue;
        }
        maniPose* const kPose = Posing::theirs(local);
        const PoseSkeleton& rig = *Posing::rig(local);
        const maniSkeleton* const kSkeleton = &rig.skeleton;
        if (stage.lookAt) {
            maniAimSolve aim{};
            aim.bones[0] = rig.places[stage.bones[0].value];
            aim.shares[0] = 1;
            aim.count = 1;
            aim.goal = kGoal;
            aim.forward = {.x = static_cast<float>(stage.axis[0]),
                           .y = static_cast<float>(stage.axis[1]),
                           .z = static_cast<float>(stage.axis[2])};
            aim.weight = static_cast<float>(kWeight);
            must(maniPose_SolveAim(kPose, kSkeleton, &aim, nullptr));
            ++run;
            continue;
        }
        const auto [kTip, kMid, kRoot] = stage.bones;
        maniTwoBoneSolve solve{};
        solve.start = rig.places[kRoot.value];
        solve.middle = rig.places[kMid.value];
        solve.end = rig.places[kTip.value];
        solve.goal = kGoal;
        solve.soften = 1;
        solve.weight = static_cast<float>(kWeight);
        if (stage.pole.has_value()) {
            // A place, where the library takes the way there.
            const maniVec3 kPole = kPlace(*stage.pole);
            local.stand();
            const std::array<double, 3> kFrom = local.standing(kRoot.value).translation;
            const maniVec3 kToward{.x = kPole.x - static_cast<float>(kFrom[0]),
                                   .y = kPole.y - static_cast<float>(kFrom[1]),
                                   .z = kPole.z - static_cast<float>(kFrom[2])};
            solve.pole = finite(kToward) ? kToward : maniVec3{};
        }
        must(maniPose_SolveTwoBone(kPose, kSkeleton, &solve, nullptr));
        ++run;
    }
    return run;
}

} // namespace rawframe::animation
