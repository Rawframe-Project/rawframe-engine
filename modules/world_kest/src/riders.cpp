#include "riders.h"

#include "rawframe/physics/attached.h"

#include <algorithm>
#include <cmath>
#include <span>
#include <utility>

namespace rawframe::world_kest {

namespace {

using physics2d::Pose2D;
using physics3d::Pose3D;

[[nodiscard]] double between(double from, double to, double share) noexcept {
    return from + ((to - from) * share);
}

/// A turn on its way from one to another, whose lengths may be nought for
/// none; what reads a pose makes it unit.
template <std::size_t Count>
[[nodiscard]] std::array<float, Count>
turnBetween(std::array<float, Count> from, std::array<float, Count> to, double share, bool eitherWay) noexcept {
    double along = 0;
    for (auto* const kEach : {&from, &to}) {
        double length = 0;
        for (const float kPart : *kEach) {
            length += double{kPart} * kPart;
        }
        if (!(length > 0)) {
            *kEach = {};
            (*kEach)[Count == 4 ? 3 : 0] = 1;
        }
    }
    for (std::size_t at = 0; at < Count; ++at) {
        along += double{from[at]} * to[at];
    }
    // A quaternion and its negative are one turn: the shorter way.
    const double kTo = eitherWay && along < 0 ? -1 : 1;
    std::array<float, Count> made{};
    double length = 0;
    for (std::size_t at = 0; at < Count; ++at) {
        const double kPart = between(from[at], kTo * to[at], share);
        made[at] = static_cast<float>(kPart);
        length += kPart * kPart;
    }
    // Half a turn apart they cancel out half way: there it is the nearer one.
    return length > 1e-6 ? made : share < 0.5 ? from : to;
}

[[nodiscard]] Pose3D between(const Pose3D& from, const Pose3D& to, double share) noexcept {
    const std::array<float, 4> kTurn =
        turnBetween<4>({from.qx, from.qy, from.qz, from.qw}, {to.qx, to.qy, to.qz, to.qw}, share, /*eitherWay=*/true);
    return Pose3D{.x = between(from.x, to.x, share),
                  .y = between(from.y, to.y, share),
                  .z = between(from.z, to.z, share),
                  .qx = kTurn[0],
                  .qy = kTurn[1],
                  .qz = kTurn[2],
                  .qw = kTurn[3]};
}

[[nodiscard]] Pose2D between(const Pose2D& from, const Pose2D& to, double share) noexcept {
    const std::array<float, 2> kTurn = turnBetween<2>({from.c, from.s}, {to.c, to.s}, share, /*eitherWay=*/false);
    return Pose2D{.x = between(from.x, to.x, share), .y = between(from.y, to.y, share), .c = kTurn[0], .s = kTurn[1]};
}

[[nodiscard]] std::array<double, 3> way(const Pose3D& from, const Pose3D& to) noexcept {
    return {to.x - from.x, to.y - from.y, to.z - from.z};
}

[[nodiscard]] std::array<double, 3> way(const Pose2D& from, const Pose2D& to) noexcept {
    return {to.x - from.x, to.y - from.y, 0};
}

/// Sets out and arrives without a jerk.
[[nodiscard]] double eased(double gone) noexcept {
    return gone * gone * (3 - (2 * gone));
}

} // namespace

template <typename Attach, typename Pose, typename Body>
result::Result<RidersOf<Attach, Pose, Body>>
RidersOf<Attach, Pose, Body>::resolve(const schema::SchemaRegistry& registry) {
    RidersOf made;
    RAWFRAME_TRY_ASSIGN(made.query_, (world::Query<world::Read<Attach>, world::Read<Pose>>::resolve(registry)));
    RAWFRAME_TRY_ASSIGN(made.pose_, registry.find(Pose::kComponentTypeId));
    RAWFRAME_TRY_ASSIGN(made.body_, registry.find(Body::kComponentTypeId));
    if (registry.find(world::Jumps::kComponentTypeId).has_value()) {
        RAWFRAME_TRY_ASSIGN(made.jumps_, (world::Query<world::Read<world::Jumps>>::resolve(registry)));
    }
    return made;
}

template <typename Attach, typename Pose, typename Body>
void RidersOf<Attach, Pose, Body>::carry(world::World& world,
                                         world_replication::ShownInstead& instead,
                                         float seconds,
                                         ShownRiders& shown) {
    instead.putBack(world);
    // Read through a const World: what rests is not written, and stays asleep.
    const world::World& kReading = std::as_const(world);
    const auto kPoseOf = [&](world::EntityHandle entity) {
        return entity.isNull() ? nullptr : static_cast<const Pose*>(kReading.getErased(entity, pose_));
    };
    for (auto& [entity, ride] : rides_) {
        ride.rides = false;
    }
    query_->forEach(world, [&](world::EntityHandle entity, const Attach& attach, const Pose& /*pose*/) {
        if (attach.parent != entity && kPoseOf(attach.parent) != nullptr &&
            kReading.getErased(entity, body_) == nullptr) {
            Ride& ride = rides_[entity];
            ride.attach = attach;
            ride.rides = true;
        }
    });
    std::swap(counted_, before_);
    counted_.clear();
    if (jumps_.has_value()) {
        jumps_->forEach(world, [&](world::EntityHandle entity, const world::Jumps& jumps) {
            counted_.emplace_back(entity, jumps.count);
        });
        std::ranges::sort(counted_);
    }
    // The count comes with an entity's first jump.
    const auto kJumped = [&](world::EntityHandle entity) {
        const auto kNow = std::ranges::lower_bound(counted_, entity, {}, &Counted::first);
        return kNow != counted_.end() && kNow->first == entity && !std::ranges::binary_search(before_, *kNow);
    };
    const auto kTell = [&](world::EntityHandle entity, const std::array<double, 3>& shift) {
        if (shift != std::array<double, 3>{}) {
            shown.shifts.push_back(
                {.world = &world,
                 .entity = entity,
                 .by = {static_cast<float>(shift[0]), static_cast<float>(shift[1]), static_cast<float>(shift[2])}});
        }
    };
    rows_.clear();
    const double kStep = std::isfinite(seconds) ? std::max(double{seconds}, 0.0) / kBoardingSeconds : 0;
    for (auto at = rides_.begin(); at != rides_.end();) {
        Ride& ride = at->second;
        const double kGone = ride.gone;
        const double kGoes = kJumped(at->first) ? 1 : kStep;
        ride.gone = std::clamp(kGone + (ride.rides ? kGoes : -kGoes), 0.0, 1.0);
        ride.shift = {};
        // Out since the last frame, whose last bit was told then; or what it was
        // in is gone, and it is at its own place at once.
        const bool kThere = kPoseOf(at->first) != nullptr;
        const bool kLost = !ride.rides && kPoseOf(ride.attach.parent) == nullptr;
        if (!kThere || kLost || (!ride.rides && kGone == 0)) {
            if (kThere && kLost) {
                kTell(at->first, {-ride.aside[0], -ride.aside[1], -ride.aside[2]});
            }
            at = rides_.erase(at);
            continue;
        }
        rows_.push_back(Row{.entity = at->first, .ride = &ride, .gone = kGone});
        ++at;
    }
    physics::parentsFirst(rows_, [](const Row& row) {
        return row.ride->attach.parent;
    });
    for (const Row& row : rows_) {
        Ride& ride = *row.ride;
        const Pose* const kParent = kPoseOf(ride.attach.parent);
        if (row.depth == physics::kAttachedInARing || kParent == nullptr) {
            ride.aside = {};
            continue;
        }
        const Pose kOwn = *kPoseOf(row.entity);
        const Pose kSeat = placed(*kParent, ride.attach);
        const double kNow = eased(ride.gone);
        const Pose kShown = ride.gone == 1 ? kSeat : between(kOwn, kSeat, kNow);
        const double kMoved = kNow - eased(row.gone);
        const std::array<double, 3> kWay = way(kOwn, kSeat);
        const auto kUnder = rides_.find(ride.attach.parent);
        for (std::size_t axis = 0; axis < kWay.size(); ++axis) {
            ride.shift[axis] = (kWay[axis] * kMoved) + (kUnder != rides_.end() ? kUnder->second.shift[axis] : 0);
        }
        kTell(row.entity, ride.shift);
        ride.aside = way(kOwn, kShown);
        instead.show(world, row.entity, pose_, std::as_bytes(std::span{&kShown, 1}));
    }
    // Found by halves: everything that sounds asks for its own.
    std::ranges::sort(shown.shifts, before);
}

template class RidersOf<physics3d::Attach3D, physics3d::Pose3D, physics3d::Body3D>;
template class RidersOf<physics2d::Attach2D, physics2d::Pose2D, physics2d::Body2D>;

} // namespace rawframe::world_kest
