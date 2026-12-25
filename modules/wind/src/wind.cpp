#include "rawframe/wind/wind.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <tuple>

namespace rawframe::wind {

namespace {

/// Faster than any train, and slower than what a source of this kind is of.
constexpr float kMostSourceSpeed = 150;
/// Faster than any storm by far.
constexpr float kMostWindSpeed = 1000;
/// Half of what a cubic meter of air weighs near the ground, 1.2 kg.
constexpr float kHalfDensityOfAir = 0.6F;
/// How much more or less the air must speed a sleeper up to wake it, in meters
/// a second squared: a twentieth of its weight on Earth.
constexpr float kWakes = 0.5F;

float held(float value, float least, float most) noexcept {
    return std::isfinite(value) ? std::clamp(value, least, most) : least;
}

float speedOf(float value, float most) noexcept {
    return std::isfinite(value) ? std::clamp(value, -most, most) : 0;
}

float dotOf(const Vec& a, const Vec& b) noexcept {
    return (a[0] * b[0]) + (a[1] * b[1]) + (a[2] * b[2]);
}

float lengthOf(const Vec& a) noexcept {
    return std::sqrt(dotOf(a, a));
}

Vec plus(const Vec& a, const Vec& b, float by) noexcept {
    return {a[0] + (b[0] * by), a[1] + (b[1] * by), a[2] + (b[2] * by)};
}

Vec between(const Place& from, const Place& to) noexcept {
    return {
        static_cast<float>(to[0] - from[0]), static_cast<float>(to[1] - from[1]), static_cast<float>(to[2] - from[2])};
}

} // namespace

std::array<float, 2> velocityOf(const Wind& named) noexcept {
    return {speedOf(named.velocityX, kMostWindSpeed), speedOf(named.velocityZ, kMostWindSpeed)};
}

WindSource heldTo(const WindSource& named) noexcept {
    return {.radius = held(named.radius, 0.01F, 100),
            .length = held(named.length, 0, 1000),
            .reach = held(named.reach, 0.1F, 100),
            .along = speedOf(named.along, kMostSourceSpeed),
            .outward = speedOf(named.outward, kMostSourceSpeed),
            .around = speedOf(named.around, kMostSourceSpeed),
            .carry = held(named.carry, 0, 1),
            .settle = held(named.settle, 0.05F, 30),
            .spread = held(named.spread, 0, 100),
            .rough = held(named.rough, 0, 1)};
}

Vec draggedBy(const WindSource& held, const Vec& velocity) noexcept {
    const float kGoes = lengthOf(velocity);
    // Asked so that a speed that is no number drags nothing.
    return kGoes > 0 && std::isfinite(kGoes)
               ? plus({}, velocity, held.carry * std::min(kGoes, kMostSourceSpeed) / kGoes)
               : Vec{};
}

Stretch stretchOf(const WindSource& held,
                  const Place& place,
                  const std::array<float, 4>& rotation,
                  const Vec& dragged) noexcept {
    // In doubles, where the square of no float is past what one holds.
    const double kSquared = (double{rotation[0]} * rotation[0]) + (double{rotation[1]} * rotation[1]) +
                            (double{rotation[2]} * rotation[2]) + (double{rotation[3]} * rotation[3]);
    const bool kTurns = kSquared > 0 && std::isfinite(kSquared);
    const double kLength = kTurns ? std::sqrt(kSquared) : 1;
    const auto kPart = [&](std::size_t part) {
        return kTurns ? static_cast<float>(rotation.at(part) / kLength) : 0;
    };
    const float kX = kPart(0);
    const float kY = kPart(1);
    const float kZ = kPart(2);
    const float kW = kTurns ? kPart(3) : 1;
    const Vec kForward = {
        -2 * ((kX * kZ) + (kY * kW)), -2 * ((kY * kZ) - (kX * kW)), (2 * ((kX * kX) + (kY * kY))) - 1};
    const float kHalf = std::max(held.length / 2, 0.01F);
    const auto kEnd = [&](float by) {
        return Place{place[0] + (kForward[0] * by), place[1] + (kForward[1] * by), place[2] + (kForward[2] * by)};
    };
    return {.from = kEnd(-kHalf),
            .to = kEnd(kHalf),
            .radius = held.radius,
            .reach = {held.reach, held.reach},
            .flow = plus(dragged, kForward, held.along),
            .outward = held.outward,
            .around = held.around,
            // By how fast it goes along itself: nothing changes ends as it
            // turns back or goes sideways.
            .ends = dotOf(dragged, kForward)};
}

Given givenAt(const Stretch& stretch, const Place& place) noexcept {
    const Vec kWay = between(stretch.from, stretch.to);
    const Vec kFromBack = between(stretch.from, place);
    const float kAlong = std::clamp(dotOf(kFromBack, kWay) / std::max(dotOf(kWay, kWay), 1e-6F), 0.0F, 1.0F);
    const Vec kOff = plus(kFromBack, kWay, -kAlong);
    const float kAway = lengthOf(kOff);
    const float kReach = stretch.reach[0] + ((stretch.reach[1] - stretch.reach[0]) * kAlong);
    const auto kFelt = [&](float away) {
        const float kLeft = std::max(1 - (std::max(away - stretch.radius, 0.0F) / kReach), 0.0F);
        return kLeft * kLeft * kLeft;
    };
    const float kNear = kFelt(kAway);
    const Vec kOut = plus({}, kOff, 1 / std::max(kAway, stretch.radius));
    const Vec kAxis = plus({}, kWay, 1 / std::max(lengthOf(kWay), 1e-3F));
    const Vec kRound = {(kAxis[1] * kOut[2]) - (kAxis[2] * kOut[1]),
                        (kAxis[2] * kOut[0]) - (kAxis[0] * kOut[2]),
                        (kAxis[0] * kOut[1]) - (kAxis[1] * kOut[0])};
    Vec given = plus({}, stretch.flow, kNear);
    given = plus(given, kOut, stretch.outward * kNear);
    given = plus(given, kRound, stretch.around * kNear);
    // Pushed away before one end, and drawn in behind the other.
    const Vec kBefore = between(stretch.to, place);
    const float kToNose = lengthOf(kBefore);
    given = plus(given, kBefore, stretch.ends * kFelt(kToNose) / std::max(kToNose, stretch.radius));
    const float kToTail = lengthOf(kFromBack);
    given = plus(given, kFromBack, -stretch.ends * kFelt(kToTail) / std::max(kToTail, stretch.radius));
    return {.air = given, .along = kAlong};
}

void Joined::add(const Vec& air) noexcept {
    total_ = plus(total_, air, 1);
    strongest_ = std::max(strongest_, lengthOf(air));
}

Vec Joined::air() const noexcept {
    const float kAll = lengthOf(total_);
    return kAll > strongest_ ? plus({}, total_, strongest_ / kAll) : total_;
}

Field::Field(const Wind& wind, std::span<const Placed> sources) : velocity_{velocityOf(wind)} {
    felt_.reserve(sources.size());
    for (const Placed& kPlaced : sources) {
        const WindSource kHeld = heldTo(kPlaced.source);
        Felt felt{.stretch = stretchOf(kHeld, kPlaced.place, kPlaced.rotation, draggedBy(kHeld, kPlaced.velocity))};
        const double kWide = static_cast<double>(kHeld.radius) + kHeld.reach;
        bool finite = std::isfinite(lengthOf(felt.stretch.flow));
        for (std::size_t axis = 0; axis < 3; ++axis) {
            const double kFrom = felt.stretch.from.at(axis);
            const double kTo = felt.stretch.to.at(axis);
            felt.least.at(axis) = std::min(kFrom, kTo) - kWide;
            felt.most.at(axis) = std::max(kFrom, kTo) + kWide;
            finite = finite && std::isfinite(kFrom) && std::isfinite(kTo);
        }
        if (finite) {
            felt_.push_back(felt);
        }
    }
    // A sum of floats hangs on its order, and a client's entities do not lie
    // as the server's do. So by what they are: two alike in all of it give the
    // same either way round.
    std::ranges::sort(felt_, {}, [](const Felt& felt) {
        const Stretch& kEach = felt.stretch;
        return std::tuple{
            kEach.from, kEach.to, kEach.radius, kEach.reach, kEach.flow, kEach.outward, kEach.around, kEach.ends};
    });
}

Vec Field::at(const Place& place) const noexcept {
    Joined joined;
    for (const Felt& kFelt : felt_) {
        if (place[0] > kFelt.least[0] && place[0] < kFelt.most[0] && place[2] > kFelt.least[2] &&
            place[2] < kFelt.most[2] && place[1] > kFelt.least[1] && place[1] < kFelt.most[1]) {
            joined.add(givenAt(kFelt.stretch, place).air);
        }
    }
    const Vec kMoved = joined.air();
    return {velocity_[0] + kMoved[0], kMoved[1], velocity_[1] + kMoved[2]};
}

Vec speedUp(float area, float mass, const Vec& past, float seconds) noexcept {
    // A speed u past the air is u / (1 + k u t) after a time t.
    const float kRate = kHalfDensityOfAir * area / mass * lengthOf(past);
    return plus({}, past, kRate / (1 + (kRate * seconds)));
}

bool wakes(const Vec& asleep, const Vec& now) noexcept {
    return lengthOf(plus(now, asleep, -1)) > kWakes;
}

} // namespace rawframe::wind
