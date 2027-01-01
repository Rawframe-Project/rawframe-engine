#include "rawframe/animation/instance.h"
#include "rawframe/base/assert.h"
#include "rig.h"
#include "root_motion.h"
#include "rotation.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace rawframe::animation {

namespace {

maniBlendLayer layerOf(const Pose& pose, double weight, const CompiledGraph::Shared<float>& bones = nullptr) {
    return {.pose = Posing::theirs(pose),
            .weight = weightOf(weight),
            .boneWeights = bones != nullptr ? bones->data() : nullptr};
}

} // namespace

void PoseEvaluator::evaluate(const GraphInstance& instance, Pose& pose, std::span<const std::uint8_t> only) {
    const CompiledGraph& graph = instance.graph();
    const Pose& bind = graph.bindPose();
    RAWFRAME_CHECK(only.empty() || only.size() == bind.size(), "a subset of the graph's skeleton");
    if (bind.size() == 0) {
        pose = bind;
        return;
    }
    only_.clear();
    for (std::uint32_t bone = 0; bone < only.size(); ++bone) {
        if (only[bone] != 0) {
            only_.push_back(Posing::rig(bind)->places[bone]);
        }
    }
    if (!only.empty() && only_.empty()) {
        pose = bind;
        return;
    }
    std::ranges::sort(only_);
    const maniSkeleton* const kSkeleton = &Posing::rig(bind)->skeleton;
    const std::span<const CompiledGraph::Step> kSteps = graph.steps();
    poses_.resize(std::max(poses_.size(), kSteps.size()));
    seen_.assign(kSteps.size(), nullptr);
    std::vector<maniBlendLayer> layers;
    for (std::size_t at = 0; at < kSteps.size(); ++at) {
        const CompiledGraph::Step& step = kSteps[at];
        if (instance.weights_[at] == 0.0) {
            continue;
        }
        Pose& made = at + 1 == kSteps.size() ? pose : poses_[at];
        const auto kMade = [&]() -> maniPose* {
            Posing::as(made, bind);
            seen_[at] = &made;
            return Posing::theirs(made);
        };
        if (step.clip.has_value()) {
            static_cast<void>(kMade());
            step.clip->sample(instance.playheads_[at], made, only_);
            continue;
        }
        layers.clear();
        if (step.additive) {
            for (std::size_t input = 1; input < step.inputs.size(); ++input) {
                const Pose* const kLayer = seen_[step.inputs[input]];
                if (kLayer != nullptr && instance.shares_[at][input] > 0.0) {
                    layers.push_back(layerOf(*kLayer, instance.shares_[at][input]));
                }
            }
            const Pose* const kBase = seen_[step.inputs.front()];
            if (layers.empty()) {
                seen_[at] = kBase;
                continue;
            }
            maniPose* const kPose = kMade();
            made = kBase != nullptr ? *kBase : bind;
            must(maniPose_AddLayers(kPose, kSkeleton, layers.data(), static_cast<std::uint32_t>(layers.size())));
            continue;
        }
        if (step.oneShot.has_value()) {
            // Nothing of it where a shot hides all of it.
            const Pose& base = seen_[step.inputs.front()] != nullptr ? *seen_[step.inputs.front()] : bind;
            const GraphInstance::ShotState& state = instance.shots_[at];
            if (!state.playing.has_value()) {
                seen_[at] = &base;
                continue;
            }
            GraphInstance::Overlay overlay = instance.overlayOf(at);
            if (state.over.has_value()) {
                Posing::as(over_, bind);
                kSteps[state.over->first].clip->sample(state.over->second, over_, only_);
            } else {
                overlay.over = 0.0;
            }
            const auto kShots = [&] {
                const Pose* const kShot = seen_[step.inputs[*state.playing]];
                if (kShot != nullptr && overlay.shot > 0.0) {
                    layers.push_back(layerOf(*kShot, overlay.shot, step.mask));
                }
                if (overlay.over > 0.0) {
                    layers.push_back(layerOf(over_, overlay.over, step.mask));
                }
            };
            if (step.oneShot->added) {
                maniPose* const kPose = kMade();
                made = base;
                kShots();
                must(maniPose_AddLayers(kPose, kSkeleton, layers.data(), static_cast<std::uint32_t>(layers.size())));
                continue;
            }
            // The base whole outside the mask, and within it by what the shots leave.
            const double kLeft = 1.0 - overlay.shot - overlay.over;
            if (step.mask != nullptr) {
                layers.push_back(layerOf(base, 1.0, step.unmasked));
            }
            if (kLeft > 0.0) {
                layers.push_back(layerOf(base, kLeft, step.mask));
            }
            kShots();
        } else if (step.mask != nullptr) {
            for (std::size_t side = 0; side < 2; ++side) {
                if (const Pose* const kSide = seen_[step.inputs[side]]; kSide != nullptr) {
                    layers.push_back(layerOf(*kSide, 1.0, side == 0 ? step.mask : step.unmasked));
                }
            }
        } else {
            const Pose* whole = nullptr;
            const bool kMoves = step.machine.has_value() && instance.machines_[at].move.has_value();
            for (std::size_t each = 0; each < step.inputs.size(); ++each) {
                double share = instance.shares_[at][each];
                if (kMoves && instance.machines_[at].held[each].share > 0.0) {
                    // Of what it was before it began anew, what was seen then.
                    const auto& held = instance.machines_[at].held[each];
                    const double kHeld = held.share * instance.machines_[at].left;
                    layers.push_back(layerOf(*held.pose, kHeld));
                    share = std::max(0.0, share - kHeld);
                }
                const Pose* const kSeen = seen_[step.inputs[each]];
                if (kSeen != nullptr && share > 0.0) {
                    layers.push_back(layerOf(*kSeen, share));
                    whole = kSeen;
                }
            }
            if (layers.size() == 1 && whole != nullptr) {
                // All of one, as a machine stands most of the time.
                seen_[at] = whole;
                continue;
            }
        }
        must(maniSkeleton_BlendPoses(
            kSkeleton, layers.data(), static_cast<std::uint32_t>(layers.size()), MANI_BLEND_THRESHOLD, kMade()));
    }
    if (seen_.back() != &pose) {
        pose = seen_.back() != nullptr ? *seen_.back() : bind;
    }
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
