#pragma once

// What a physics query cast back in time takes,
// in either dimension: the moment, and which bodies are taken back to it.

#include "rawframe/world/entity.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace rawframe::physics {

/// The compensation_history_memory_max: the bytes one physics World
/// may keep of poses for casting back in time, at its body capacity times its
/// history ticks.
inline constexpr std::size_t kMaximumCompensationHistoryBytes = std::size_t{64} << 20U;

/// The bytes a history of `ticks` poses of `poseBytes` each for `bodies`
/// bodies takes at most.
[[nodiscard]] constexpr std::size_t
compensationHistoryBytes(std::uint32_t bodies, std::uint32_t ticks, std::size_t poseBytes) noexcept {
    return std::size_t{bodies} * ticks * poseBytes;
}

/// Which bodies a query cast back in time takes back, and how far (the
/// victim gate); one it gives no tick is tried where it is now.
class RewindGate {
public:
    RewindGate() = default;
    RewindGate(const RewindGate&) = delete;
    RewindGate& operator=(const RewindGate&) = delete;
    virtual ~RewindGate() = default;

    /// The earliest tick `entity`'s body may be taken back to: a moment
    /// before it is taken back to that tick's pose exactly, which is what a
    /// client shows of an entity before its first two states.
    [[nodiscard]] virtual std::optional<std::uint64_t> since(world::EntityHandle entity) const noexcept = 0;

    /// A moment of an entity's own, where the one who saw it was shown it
    /// further behind than the others.
    struct Own {
        std::uint64_t base = 0;
        std::uint16_t fraction = 0;
        std::uint32_t ticks = 1;
    };
    [[nodiscard]] virtual std::optional<Own> own(world::EntityHandle) const noexcept {
        return std::nullopt;
    }
};

/// A moment to cast back to: `fraction` 65536ths of the way from the pose
/// committed at tick `base` to the one `ticks` later, as a client shows it
/// between two states, and what is taken back to it (every body without a
/// gate).
struct Moment {
    std::uint64_t base = 0;
    std::uint16_t fraction = 0;
    std::uint32_t ticks = 1;
    const RewindGate* gate = nullptr;
    /// The player who saw it, whom their own client shows ahead of the states
    /// it was sent; none where no player did.
    world::EntityHandle viewer{};
};

/// The poses a moment lies between in a history: the tick of the earlier, the
/// ticks to the later, and how far along the way. A moment before the oldest
/// kept is at that one, and one on the way to a tick that is not over is at
/// the earlier, as a client shows the newest state it has.
struct Between {
    std::uint64_t from = 0;
    std::uint32_t ticks = 1;
    double along = 0;
    bool clamped = false;
};

[[nodiscard]] constexpr Between
between(const Moment& moment, std::uint64_t lastTick, std::uint32_t historyTicks) noexcept {
    const std::uint64_t kOldest = lastTick + 1 >= historyTicks ? lastTick + 1 - historyTicks : 0;
    const std::uint64_t kFrom = std::clamp(moment.base, kOldest, lastTick);
    const bool kKept = kFrom == moment.base && (moment.fraction == 0 || moment.ticks <= lastTick - kFrom);
    return {.from = kFrom, .ticks = moment.ticks, .along = kKept ? moment.fraction / 65536.0 : 0, .clamped = !kKept};
}

/// When a body's entity jumped (world::Jumps), as far back as its poses are
/// kept: on the way from one state to another a client shows what jumped where
/// it was, until the moment it is there.
class JumpsKept {
public:
    /// The entity's count after the step of `tick`, nought without one.
    void tell(std::uint64_t tick, std::uint32_t count, std::uint32_t historyTicks) {
        if (count_.has_value() && *count_ != count) {
            at_.push_back(tick);
        }
        count_ = count;
        std::erase_if(at_, [&](std::uint64_t each) {
            return each + historyTicks <= tick;
        });
    }
    /// Whether it jumped after `from` and within the `ticks` that follow.
    [[nodiscard]] bool within(std::uint64_t from, std::uint32_t ticks) const noexcept {
        return std::ranges::any_of(at_, [&](std::uint64_t each) {
            return each > from && each - from <= ticks;
        });
    }

private:
    std::optional<std::uint32_t> count_;
    std::vector<std::uint64_t> at_;
};

/// An entity's poses after each of the last steps.
template <typename Pose> struct PosesKept {
    /// By tick modulo the history's length.
    std::vector<Pose> poses;
    /// The first tick of the unbroken trail.
    std::optional<std::uint64_t> since;
    JumpsKept jumps;

    /// It is at `pose` after the step of `tick`, its count of jumps `count`.
    void tell(std::uint64_t tick, const Pose& pose, std::uint32_t count, std::uint32_t historyTicks) {
        poses.resize(historyTicks);
        poses[tick % historyTicks] = pose;
        since = since.value_or(tick);
        jumps.tell(tick, count, historyTicks);
    }
};

/// Where a moment takes an entity back to; without a pose it is taken for where
/// it is, `discontinuous` if that is for want of a trail back to then.
template <typename Pose> struct PoseThen {
    std::optional<Pose> pose;
    bool discontinuous = false;
};

/// Where `entity`, of `kept` poses, was at `moment`, which is `common`ly between
/// two of them: on the way from the one to the other as a client blends two states
/// (`blended`), and at the earlier if it jumped meanwhile. The moment's gate may
/// hold it to a later tick, or keep it where it is.
template <typename Pose>
[[nodiscard]] PoseThen<Pose> poseThen(const PosesKept<Pose>& kept,
                                      world::EntityHandle entity,
                                      const Moment& moment,
                                      const Between& common,
                                      std::uint64_t lastTick) noexcept {
    const std::optional<std::uint64_t> kSince =
        moment.gate == nullptr ? std::optional<std::uint64_t>{0} : moment.gate->since(entity);
    if (!kSince.has_value() || *kSince >= lastTick) {
        return {};
    }
    const std::optional<RewindGate::Own> kOwn = moment.gate == nullptr ? std::nullopt : moment.gate->own(entity);
    const Between kBetween = kOwn.has_value()
                                 ? between({.base = kOwn->base, .fraction = kOwn->fraction, .ticks = kOwn->ticks},
                                           lastTick,
                                           static_cast<std::uint32_t>(kept.poses.size()))
                                 : common;
    const std::uint64_t kTick = std::max(kBetween.from, *kSince);
    if (!kept.since.has_value() || *kept.since > kTick) {
        return {.discontinuous = true};
    }
    const Pose& from = kept.poses[kTick % kept.poses.size()];
    if (kBetween.along == 0 || kTick != kBetween.from || kept.jumps.within(kBetween.from, kBetween.ticks)) {
        return {.pose = from};
    }
    return {.pose = blended(from, kept.poses[(kTick + kBetween.ticks) % kept.poses.size()], kBetween.along)};
}

} // namespace rawframe::physics
