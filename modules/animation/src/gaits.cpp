#include "gaits.h"

#include "graph_parts.h"
#include "rawframe/animation/errors.h"
#include "root_motion.h"
#include "text.h"

#include <algorithm>
#include <cmath>
#include <set>
#include <string_view>

namespace rawframe::animation {

namespace {

using Gait = CompiledGraph::Gait;
using Step = CompiledGraph::Step;

/// How long the stretch after the mark at `at` is.
double stretch(const Gait& gait, double duration, std::size_t at) noexcept {
    return at + 1 < gait.marks.size() ? gait.marks[at + 1] - gait.marks[at]
                                      : gait.marks.front() + duration - gait.marks.back();
}

/// The path the root goes in the whole of a clip, in parts short enough for a turn.
double pathOf(const Step& step, const RootMotionSource& rootMotion, const Pose& bind) {
    constexpr int kParts = 64;
    const Clip& clip = step.clip->clip();
    const RootTracks kTracks{.translation =
                                 step.rootTranslation.has_value() ? &clip.tracks[*step.rootTranslation] : nullptr,
                             .rotation = step.rootRotation.has_value() ? &clip.tracks[*step.rootRotation] : nullptr};
    const double kPart = clip.duration / kParts;
    double path = 0;
    for (int part = 0; part < kParts; ++part) {
        const double kFrom = part * kPart;
        const double kTo = part + 1 < kParts || clip.loop != Loop::Loop ? kFrom + kPart : 0.0;
        const Transform kMove = motionOver(clip, kTracks, rootMotion, bind.bones.front(), kFrom, kPart, kTo);
        path +=
            std::sqrt((kMove.translation[0] * kMove.translation[0]) + (kMove.translation[1] * kMove.translation[1]) +
                      (kMove.translation[2] * kMove.translation[2]));
    }
    return path;
}

/// The least part that `names` is a repetition of.
std::size_t cycleOf(const std::vector<std::string_view>& names) {
    for (std::size_t length = 1; length < names.size(); ++length) {
        bool repeats = names.size() % length == 0;
        for (std::size_t at = length; at < names.size() && repeats; ++at) {
            repeats = names[at] == names[at - length];
        }
        if (repeats) {
            return length;
        }
    }
    return names.size();
}

std::unexpected<result::Error> outOfStep(const Step& step, std::string_view why) {
    return atNode(
        result::fail(result::ErrorClass::InvalidArgument, kAnimationDomain, code(AnimationError::BindingInvalid), why)
            .error(),
        step.node);
}

} // namespace

double placeOf(const Gait& gait, double duration, double time) noexcept {
    if (gait.once) {
        const double kIn = std::clamp(time, 0.0, duration);
        const auto kPassed = std::ranges::upper_bound(gait.marks, kIn) - gait.marks.begin();
        const auto kFrom = static_cast<std::size_t>(
            std::clamp<std::ptrdiff_t>(kPassed - 1, 0, static_cast<std::ptrdiff_t>(gait.marks.size()) - 2));
        const double kLong = stretch(gait, duration, kFrom);
        return static_cast<double>(kFrom) + (kLong > 0.0 ? (kIn - gait.marks[kFrom]) / kLong : 1.0);
    }
    const double kSince = time - gait.marks.front();
    const double kRounds = std::floor(kSince / duration);
    const double kWithin = kSince - (kRounds * duration) + gait.marks.front();
    const auto kNext = std::ranges::upper_bound(gait.marks, kWithin);
    const auto kAt = static_cast<std::size_t>(std::max<std::ptrdiff_t>(kNext - gait.marks.begin(), 1) - 1);
    return (kRounds * static_cast<double>(gait.marks.size())) + static_cast<double>(kAt) +
           ((kWithin - gait.marks[kAt]) / stretch(gait, duration, kAt));
}

double timeAt(const Gait& gait, double duration, double place) noexcept {
    if (gait.once) {
        const double kIn = std::clamp(place, 0.0, static_cast<double>(gait.marks.size() - 1));
        const auto kFrom = std::min(static_cast<std::size_t>(kIn), gait.marks.size() - 2);
        return gait.marks[kFrom] + ((kIn - static_cast<double>(kFrom)) * stretch(gait, duration, kFrom));
    }
    const auto kMarks = static_cast<double>(gait.marks.size());
    const double kRounds = std::floor(place / kMarks);
    const double kWithin = std::clamp(place - (kRounds * kMarks), 0.0, kMarks);
    const auto kAt = std::min(static_cast<std::size_t>(kWithin), gait.marks.size() - 1);
    return (kRounds * duration) + gait.marks[kAt] +
           ((kWithin - static_cast<double>(kAt)) * stretch(gait, duration, kAt));
}

result::Status fallIn(std::vector<Step>& steps,
                      std::size_t group,
                      const std::optional<RootMotionSource>& rootMotion,
                      const Pose& bind) {
    std::vector<std::size_t> members;
    std::vector<std::size_t> marked;
    for (std::size_t at = 0; at < steps.size(); ++at) {
        if (steps[at].syncedBy == group) {
            members.push_back(at);
            if (!steps[at].clip->clip().syncMarkers.empty()) {
                marked.push_back(at);
            }
        }
    }
    const std::optional<std::size_t> kLeader =
        steps[group].leader.has_value() ? std::optional{steps[group].inputs[*steps[group].leader]} : std::nullopt;
    // A declared leader that follows another node has its feet by that one's markers.
    if (!marked.empty() && (!kLeader.has_value() || steps[*kLeader].syncedBy == group)) {
        std::set<std::string_view> shared;
        for (const SyncMarker& marker : steps[marked.front()].clip->clip().syncMarkers) {
            shared.insert(marker.name);
        }
        for (const std::size_t kMember : marked) {
            std::erase_if(shared, [&](std::string_view name) {
                return !std::ranges::contains(steps[kMember].clip->clip().syncMarkers, name, &SyncMarker::name);
            });
        }
        if (shared.empty()) {
            return outOfStep(steps[group], "clips blended in phase that have sync markers share one");
        }
        std::vector<std::string_view> cycle;
        const bool kOnce = steps[marked.front()].loop == Loop::Clamp;
        for (const std::size_t kMember : marked) {
            if ((steps[kMember].loop == Loop::Clamp) != kOnce) {
                return outOfStep(steps[kMember],
                                 "clips blended in phase by sync markers all go round or all play once");
            }
            const Clip& clip = steps[kMember].clip->clip();
            std::vector<std::string_view> names;
            Gait gait;
            for (const SyncMarker& marker : clip.syncMarkers) {
                if (shared.contains(marker.name)) {
                    names.push_back(marker.name);
                    gait.marks.push_back(marker.time);
                }
            }
            if (cycle.empty()) {
                cycle.assign(names.begin(),
                             names.begin() + static_cast<std::ptrdiff_t>(kOnce ? names.size() : cycleOf(names)));
            }
            // Turned until it begins where the cycle does, but for one that does not go round.
            bool fits = kOnce && names == cycle;
            for (std::size_t turn = 0; turn < cycle.size() && !fits && !kOnce; ++turn) {
                fits = names.size() % cycle.size() == 0;
                for (std::size_t at = 0; at < names.size() && fits; ++at) {
                    fits = names[at] == cycle[at % cycle.size()];
                }
                if (!fits) {
                    std::ranges::rotate(names, names.begin() + 1);
                    std::ranges::rotate(gait.marks, gait.marks.begin() + 1);
                    gait.marks.back() += clip.duration;
                }
            }
            if (!fits) {
                return outOfStep(steps[kMember], "clips blended in phase have their shared sync markers in one order");
            }
            for (std::size_t at = 0; at + (kOnce ? 1 : 0) < gait.marks.size(); ++at) {
                if (!(stretch(gait, clip.duration, at) > 0)) {
                    return outOfStep(steps[kMember], "a clip's shared sync markers lie apart");
                }
            }
            gait.cycles = names.size() / cycle.size();
            gait.once = kOnce;
            if (kOnce) {
                gait.marks.insert(gait.marks.begin(), 0.0);
                gait.marks.push_back(clip.duration);
            }
            steps[kMember].gait = std::move(gait);
        }
        for (const std::size_t kMember : members) {
            if (steps[kMember].clip->clip().syncMarkers.empty()) {
                if (kLeader == kMember) {
                    return outOfStep(steps[kMember], "a declared phase leader has the sync markers its followers have");
                }
                steps[kMember].syncedBy.reset();
            }
        }
    }
    for (const std::size_t kMember : members) {
        if (steps[kMember].syncedBy == group && rootMotion.has_value() && !steps[kMember].delta) {
            Gait& gait = steps[kMember].gait;
            gait.stride = pathOf(steps[kMember], *rootMotion, bind) / static_cast<double>(gait.cycles);
        }
    }
    return {};
}

} // namespace rawframe::animation
