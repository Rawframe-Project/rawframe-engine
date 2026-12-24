#include "rawframe/light_volume/sharing.h"

#include <algorithm>
#include <cmath>
#include <cstddef>

namespace rawframe::light_volume {

namespace {

/// `way` along the axes `axes`.
Vector3 along(const std::array<Vector3, 3>& axes, const Vector3& way) noexcept {
    Vector3 in{};
    for (std::size_t axis = 0; axis < 3; ++axis) {
        in.at(axis) = (axes.at(axis)[0] * way[0]) + (axes.at(axis)[1] * way[1]) + (axes.at(axis)[2] * way[2]);
    }
    return in;
}

Vector3 between(const Vector3& from, const Vector3& to) noexcept {
    return {to[0] - from[0], to[1] - from[1], to[2] - from[2]};
}

/// One from `high` on, nought up to `low`, and evenly between.
float risen(float value, float low, float high) noexcept {
    return std::clamp((value - low) / (high - low), 0.0F, 1.0F);
}

/// How far a box of half sides `half` reaches along each axis of a room, whose
/// axes have the box's as `sides`.
Vector3 reachOf(const std::array<Vector3, 3>& sides, const Vector3& half) noexcept {
    Vector3 reach{};
    for (std::size_t axis = 0; axis < 3; ++axis) {
        reach.at(axis) = (std::abs(sides[0].at(axis)) * half[0]) + (std::abs(sides[1].at(axis)) * half[1]) +
                         (std::abs(sides[2].at(axis)) * half[2]);
    }
    return reach;
}

std::array<Vector3, 3> sidesOf(const Box& thing, const Box& room) noexcept {
    return {along(room.axes, thing.axes[0]), along(room.axes, thing.axes[1]), along(room.axes, thing.axes[2])};
}

/// How much of what is `at` from the room's middle and reaches so far lies in
/// it.
float shareAt(const Vector3& at, const Vector3& reach, const Vector3& half) noexcept {
    float share = 1;
    for (std::size_t axis = 0; axis < 3; ++axis) {
        const float kFirst = std::max(at.at(axis) - reach.at(axis), -half.at(axis));
        const float kLast = std::min(at.at(axis) + reach.at(axis), half.at(axis));
        share *= std::max(kLast - kFirst, 0.0F) / std::max(2 * reach.at(axis), 1e-6F);
    }
    return share;
}

} // namespace

float shareIn(const Box& thing, const Box& room) noexcept {
    return shareAt(
        along(room.axes, between(room.middle, thing.middle)), reachOf(sidesOf(thing, room), thing.half), room.half);
}

float standsIn(const Box& inner, const Box& outer) noexcept {
    if (inner.priority > outer.priority) {
        return 1;
    }
    const Vector3 kAt = along(outer.axes, between(outer.middle, inner.middle));
    const Vector3 kReach = reachOf(sidesOf(inner, outer), inner.half);
    // How much of each side of the outer room the inner one takes up.
    Vector3 takes{};
    for (std::size_t axis = 0; axis < 3; ++axis) {
        const float kFirst = std::max(kAt.at(axis) - kReach.at(axis), -outer.half.at(axis));
        const float kLast = std::min(kAt.at(axis) + kReach.at(axis), outer.half.at(axis));
        takes.at(axis) = std::max(kLast - kFirst, 0.0F) / std::max(2 * outer.half.at(axis), 1e-6F);
    }
    std::ranges::sort(takes);
    // Beside it: as wide and as high, and each only a little way into the
    // other. A long train goes all the way through a short room, and one that
    // fills its tunnel still does not reach the walls.
    const float kAsWide = risen(takes[1], 0.85F, 0.95F);
    const float kWithin = risen(std::max(shareAt(kAt, kReach, outer.half), takes[0]), 0.3F, 0.5F);
    return 1 - (kAsWide * (1 - kWithin));
}

Sharing::Sharing(const Box& thing, std::span<const Box> rooms, std::size_t points)
    : rooms_(rooms.size()), flows_(points * (rooms.size() + 1) * (rooms.size() + 1), 0),
      reached_(points * (rooms.size() + 1), 0) {
    const std::size_t kSky = rooms_;
    // What stands in one room of a tunnel stands in its next as well.
    std::vector<float> stands((rooms_ + 1) * rooms_, 0);
    const auto kStands = [&](std::size_t from, std::size_t room) -> float& {
        return stands[(from * rooms_) + room];
    };
    const auto kBox = [&](std::size_t from) -> const Box& {
        return from == 0 ? thing : rooms[from - 1];
    };
    std::vector<bool> near(rooms_, false);
    for (std::size_t room = 0; room < rooms_; ++room) {
        near[room] = shareIn(thing, rooms[room]) > 0;
    }
    for (std::size_t from = 0; from <= rooms_; ++from) {
        for (std::size_t room = from; room < rooms_; ++room) {
            if (near[room] && (from == 0 || near[from - 1])) {
                kStands(from, room) = shareIn(kBox(from), rooms[room]) > 0 ? standsIn(kBox(from), rooms[room]) : 0;
            }
        }
        for (std::size_t each = from; each < rooms_; ++each) {
            for (std::size_t other = from; other < rooms_ && kStands(from, each) > 0; ++other) {
                if (near[other] && other != each && shareIn(rooms[each], rooms[other]) > 0) {
                    kStands(from, other) = std::max(kStands(from, other),
                                                    kStands(from, each) * (1 - standsIn(rooms[std::min(each, other)],
                                                                                        rooms[std::max(each, other)])));
                }
            }
        }
    }
    // A room of a tunnel among its neighbors stands in none.
    if (std::none_of(stands.begin(), stands.begin() + static_cast<std::ptrdiff_t>(rooms_), [](float share) {
            return share > 0;
        })) {
        for (std::size_t point = 0; point < points; ++point) {
            reached_[point * (rooms_ + 1)] = 1;
            flow(point, 0, kSky) = 1;
        }
        return;
    }
    const auto kLong = static_cast<std::size_t>(std::ranges::max_element(thing.half) - thing.half.begin());
    const float kStretch = 2 * thing.half.at(kLong) / static_cast<float>(points - 1);
    std::vector<Vector3> middles(rooms_);
    std::vector<std::array<Vector3, 3>> sides(rooms_);
    for (std::size_t room = 0; room < rooms_; ++room) {
        middles[room] = along(rooms[room].axes, between(rooms[room].middle, thing.middle));
        sides[room] = sidesOf(thing, rooms[room]);
    }
    // A part of a stretch, along the thing's axes. What lies across the edge of
    // a room is halved each way, twice at most, so that each small part is in a
    // room or is not, and two rooms do not both count the same half of it.
    struct Part {
        Vector3 at{};
        Vector3 half{};
        float weight = 0;
        int halved = 0;
    };
    std::vector<Part> parts;
    std::vector<float> held(rooms_, 0);
    std::vector<float> weights(rooms_ + 1, 0);
    for (std::size_t point = 0; point < points; ++point) {
        const float kOn = (static_cast<float>(point) * kStretch) - thing.half.at(kLong);
        const float kFrom = std::max(kOn - (kStretch / 2), -thing.half.at(kLong));
        const float kTo = std::min(kOn + (kStretch / 2), thing.half.at(kLong));
        Part whole{.half = thing.half, .weight = 1};
        whole.at.at(kLong) = (kFrom + kTo) / 2;
        whole.half.at(kLong) = (kTo - kFrom) / 2;
        parts.assign(1, whole);
        while (!parts.empty()) {
            const Part kPart = parts.back();
            parts.pop_back();
            bool across = false;
            for (std::size_t room = 0; room < rooms_; ++room) {
                held[room] = 0;
                if (!near[room]) {
                    continue;
                }
                Vector3 there = middles[room];
                for (std::size_t axis = 0; axis < 3; ++axis) {
                    there.at(axis) += (sides[room][0].at(axis) * kPart.at[0]) +
                                      (sides[room][1].at(axis) * kPart.at[1]) + (sides[room][2].at(axis) * kPart.at[2]);
                }
                held[room] = shareAt(there, reachOf(sides[room], kPart.half), rooms[room].half);
                across = across || (held[room] > 0 && held[room] < 1);
            }
            if (across && kPart.halved < 2) {
                const Vector3 kHalf = {kPart.half[0] / 2, kPart.half[1] / 2, kPart.half[2] / 2};
                for (std::size_t corner = 0; corner < 8; ++corner) {
                    Part part{.at = kPart.at, .half = kHalf, .weight = kPart.weight / 8, .halved = kPart.halved + 1};
                    for (std::size_t axis = 0; axis < 3; ++axis) {
                        part.at.at(axis) += ((corner >> axis) & 1U) != 0 ? kHalf.at(axis) : -kHalf.at(axis);
                    }
                    parts.push_back(part);
                }
                continue;
            }
            std::ranges::fill(weights, 0.0F);
            weights[0] = kPart.weight;
            for (std::size_t from = 0; from <= rooms_; ++from) {
                if (weights[from] <= 0) {
                    continue;
                }
                reached_[(point * (rooms_ + 1)) + from] += weights[from];
                float left = 1;
                for (std::size_t room = from; room < rooms_ && left > 0; ++room) {
                    const float kShare = std::min(held[room] * kStands(from, room), left);
                    left -= kShare;
                    flow(point, from, room) += weights[from] * kShare;
                    weights[room + 1] += weights[from] * kShare;
                }
                flow(point, from, kSky) += weights[from] * left;
            }
        }
    }
}

float& Sharing::flow(std::size_t point, std::size_t from, std::size_t to) noexcept {
    return flows_[(((point * (rooms_ + 1)) + from) * (rooms_ + 1)) + to];
}

float Sharing::flow(std::size_t point, std::size_t from, std::size_t to) const noexcept {
    return flows_[(((point * (rooms_ + 1)) + from) * (rooms_ + 1)) + to];
}

float Sharing::reaches(std::size_t point, std::size_t room) const noexcept {
    return reached_[(point * (rooms_ + 1)) + room + 1];
}

float Sharing::first(std::size_t point, std::size_t room) const noexcept {
    return flow(point, 0, room);
}

float Sharing::open(std::size_t point) const noexcept {
    return flow(point, 0, rooms_);
}

float Sharing::beyond(std::size_t point, std::size_t from, std::size_t room) const noexcept {
    const float kReached = reaches(point, from);
    return kReached > 0 ? flow(point, from + 1, room) / kReached : 0;
}

float Sharing::openBeyond(std::size_t point, std::size_t from) const noexcept {
    const float kReached = reaches(point, from);
    return kReached > 0 ? flow(point, from + 1, rooms_) / kReached : 1;
}

} // namespace rawframe::light_volume
