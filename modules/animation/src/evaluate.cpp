#include "rawframe/animation/instance.h"
#include "rawframe/base/assert.h"
#include "root_motion.h"
#include "rotation.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace rawframe::animation {

namespace {

/// A layer of differences added onto `pose` by `weight`, times the bone's in
/// `mask` where it has one: each offset scaled, each turn slerped from none and
/// turned on after the pose's own, each factor eased from one.
void addLayer(const Pose& layer,
              double whole,
              Pose& pose,
              std::span<const std::uint8_t> only,
              const std::vector<double>* mask = nullptr) {
    constexpr std::array<double, 4> kNone{0.0, 0.0, 0.0, 1.0};
    for (std::size_t bone = 0; bone < pose.size(); ++bone) {
        if (!only.empty() && only[bone] == 0) {
            continue;
        }
        const double weight = mask != nullptr ? whole * (*mask)[bone] : whole;
        const Transform difference = layer.bone(bone);
        Transform made = pose.bone(bone);
        for (std::size_t each = 0; each < 3; ++each) {
            made.translation[each] += weight * difference.translation[each];
            made.scale[each] *= 1.0 + (weight * (difference.scale[each] - 1.0));
        }
        made.rotation = normalized(multiplied(made.rotation, slerp(kNone, difference.rotation, weight)));
        pose.set(bone, made);
    }
}

} // namespace

void PoseEvaluator::evaluate(const GraphInstance& instance, Pose& pose, std::span<const std::uint8_t> only) {
    const CompiledGraph& graph = instance.graph();
    RAWFRAME_CHECK(only.empty() || only.size() == graph.bindPose().size(), "a subset of the graph's skeleton");
    const std::span<const CompiledGraph::Step> kSteps = graph.steps();
    poses_.resize(kSteps.size());
    for (std::size_t at = 0; at < kSteps.size(); ++at) {
        const CompiledGraph::Step& step = kSteps[at];
        Pose& made = poses_[at];
        made = step.delta ? graph.unchangedPose() : graph.bindPose();
        if (instance.weights_[at] == 0.0) {
            continue;
        }
        if (step.clip.has_value()) {
            step.clip->sample(instance.playheads_[at], made, only);
            continue;
        }
        if (step.additive) {
            made = poses_[step.inputs.front()];
            for (std::size_t input = 1; input < step.inputs.size(); ++input) {
                const double kWeight = instance.shares_[at][input];
                if (kWeight > 0.0) {
                    addLayer(poses_[step.inputs[input]], kWeight, made, only);
                }
            }
            continue;
        }
        taken_.clear();
        for (const std::size_t kInput : step.inputs) {
            taken_.push_back(&poses_[kInput]);
        }
        GraphInstance::Overlay overlay;
        if (step.oneShot.has_value()) {
            overlay = instance.overlayOf(at);
            const GraphInstance::ShotState& state = instance.shots_[at];
            if (!state.playing.has_value()) {
                made = *taken_.front();
                continue;
            }
            const bool kAdded = step.oneShot->added;
            taken_ = {taken_.front(), taken_[*state.playing]};
            if (state.over.has_value()) {
                over_ = kAdded ? graph.unchangedPose() : graph.bindPose();
                kSteps[state.over->first].clip->sample(state.over->second, over_, only);
                taken_.push_back(&over_);
            } else {
                overlay.over = 0.0;
            }
            if (kAdded) {
                made = *taken_.front();
                for (std::size_t each = 1; each < taken_.size(); ++each) {
                    addLayer(*taken_[each], each == 1 ? overlay.shot : overlay.over, made, only, step.mask.get());
                }
                continue;
            }
        }
        // Weighted sums; each rotation first turned into the hemisphere of
        // the first, as q and -q are one rotation, then made unit. A mask
        // shares each bone by its weight instead.
        std::vector<double> shares = instance.shares_[at];
        for (std::size_t each = 0; step.machine.has_value() && each < step.inputs.size(); ++each) {
            const GraphInstance::MachineState& state = instance.machines_[at];
            if (state.move.has_value() && state.held[each].share > 0.0) {
                // Of what it was before it began anew, what was seen then.
                taken_.push_back(state.held[each].pose.get());
                shares.push_back(state.held[each].share * state.left);
                shares[each] = std::max(0.0, shares[each] - shares.back());
            }
        }
        for (std::size_t bone = 0; bone < made.size(); ++bone) {
            if (!only.empty() && only[bone] == 0) {
                continue;
            }
            if (step.oneShot.has_value()) {
                const double kShown = step.mask != nullptr ? (*step.mask)[bone] : 1.0;
                shares = {1.0 - ((overlay.shot + overlay.over) * kShown), overlay.shot * kShown, overlay.over * kShown};
            } else if (step.mask != nullptr) {
                shares = {(*step.mask)[bone], 1.0 - (*step.mask)[bone]};
            }
            Transform sum{.translation = {}, .rotation = {0.0, 0.0, 0.0, 0.0}, .scale = {0.0, 0.0, 0.0}};
            std::optional<std::array<double, 4>> first;
            for (std::size_t input = 0; input < taken_.size(); ++input) {
                const double kShare = shares[input];
                if (kShare == 0.0) {
                    continue;
                }
                const Transform from = taken_[input]->bone(bone);
                if (!first.has_value()) {
                    first = from.rotation;
                }
                const double kDot = (from.rotation[0] * (*first)[0]) + (from.rotation[1] * (*first)[1]) +
                                    (from.rotation[2] * (*first)[2]) + (from.rotation[3] * (*first)[3]);
                const double kSign = kDot < 0.0 ? -kShare : kShare;
                for (std::size_t each = 0; each < 3; ++each) {
                    sum.translation[each] += kShare * from.translation[each];
                    sum.scale[each] += kShare * from.scale[each];
                }
                for (std::size_t each = 0; each < 4; ++each) {
                    sum.rotation[each] += kSign * from.rotation[each];
                }
            }
            sum.rotation = normalized(sum.rotation);
            made.set(bone, sum);
        }
    }
    pose = poses_.back();
}

void removeRootMotion(const CompiledGraph& graph, Pose& local) {
    const std::optional<RootMotionSource>& source = graph.rootMotion();
    if (!source.has_value()) {
        return;
    }
    RAWFRAME_CHECK(local.size() == graph.bindPose().size(), "a pose of the graph's skeleton");
    const Transform bind = graph.bindPose().bone(0);
    Transform root = local.bone(0);
    for (std::size_t axis = 0; axis < 3; ++axis) {
        if (source->translation[axis]) {
            root.translation[axis] = bind.translation[axis];
        }
    }
    root.rotation = normalized(multiplied(inverted(twistOf(*source, root.rotation, bind.rotation)), root.rotation));
    local.set(0, root);
}

void PoseEvaluator::evaluateProperties(const GraphInstance& instance, std::vector<std::optional<double>>& values) {
    const CompiledGraph& graph = instance.graph();
    const std::span<const CompiledGraph::Property> kProperties = graph.properties();
    values.assign(kProperties.size(), std::nullopt);
    // Each float field's weighed sum and total weight; each discrete one's
    // value and the weight it came with.
    std::vector<std::pair<double, double>>& sums = sums_;
    sums.assign(kProperties.size(), {0.0, 0.0});
    const std::span<const CompiledGraph::Step> kSteps = graph.steps();
    for (std::size_t at = 0; at < kSteps.size(); ++at) {
        const double kWeight = instance.weights_[at];
        if (!(kWeight > 0.0)) {
            continue;
        }
        if (kSteps[at].propertyTracks == nullptr) {
            continue;
        }
        for (const auto& [kTrack, kProperty] : *kSteps[at].propertyTracks) {
            const Clip& clip = kSteps[at].clip->clip();
            const double kValue = sampleTrack(clip, clip.tracks[kTrack], instance.playheads_[at])[0];
            auto& [sum, total] = sums[kProperty];
            if (kProperties[kProperty].channel == Channel::Discrete) {
                if (kWeight > total) {
                    sum = kValue;
                    total = kWeight;
                }
                continue;
            }
            sum += kWeight * kValue;
            total += kWeight;
        }
    }
    for (std::size_t at = 0; at < kProperties.size(); ++at) {
        const auto [kSum, kTotal] = sums[at];
        if (kTotal > 0.0) {
            values[at] = kProperties[at].channel == Channel::Discrete ? kSum : kSum / kTotal;
        }
    }
}

} // namespace rawframe::animation
