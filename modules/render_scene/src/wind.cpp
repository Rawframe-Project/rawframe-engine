#include "rawframe/render_scene/wind.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace rawframe::render_scene {

namespace {

/// A corner of the gusts' lattice: a number from minus one to one, of
/// nothing but its place, in whole numbers, so every device gives the same.
float corner(std::uint32_t x, std::uint32_t z) noexcept {
    // The number added keeps nought from mixing to nought, which would lay
    // the full lull at one place whatever the pattern.
    std::uint32_t mixed = ((x * 1597334677U) ^ (z * 3812015801U)) + 2654435769U;
    mixed = (mixed ^ (mixed >> 15U)) * 2246822519U;
    mixed ^= mixed >> 13U;
    return (static_cast<float>(mixed & 0xFFFFU) / 32767.5F) - 1.0F;
}

/// The pattern at `x` and `z`, in its own cells, repeating every `cells`:
/// its corners, blended with no crease between two cells.
float pattern(double x, double z, std::uint32_t cells) noexcept {
    const double kFloorX = std::floor(x);
    const double kFloorZ = std::floor(z);
    const auto kFractionX = static_cast<float>(x - kFloorX);
    const auto kFractionZ = static_cast<float>(z - kFloorZ);
    const auto kWithin = [cells](double floor) {
        const double kLeft = std::fmod(floor, cells);
        return static_cast<std::uint32_t>(kLeft < 0 ? kLeft + cells : kLeft);
    };
    const std::uint32_t kX = kWithin(kFloorX);
    const std::uint32_t kZ = kWithin(kFloorZ);
    const std::uint32_t kNextX = (kX + 1) % cells;
    const std::uint32_t kNextZ = (kZ + 1) % cells;
    const auto kEased = [](float at) {
        return at * at * at * ((at * ((at * 6.0F) - 15.0F)) + 10.0F);
    };
    const float kAcross = kEased(kFractionX);
    const float kAlong = kEased(kFractionZ);
    const float kNear = std::lerp(corner(kX, kZ), corner(kNextX, kZ), kAcross);
    const float kFar = std::lerp(corner(kX, kNextZ), corner(kNextX, kNextZ), kAcross);
    return std::lerp(kNear, kFar, kAlong);
}

std::uint32_t cellsOf(float size) noexcept {
    return static_cast<std::uint32_t>(std::clamp(std::round(kWindWrap / size), 1.0F, kWindWrap));
}

float finite(float value) noexcept {
    return std::isfinite(value) ? value : 0.0F;
}

/// What the World names, held to what a wind may be, its drift nought.
SceneWind named(const Wind& now) noexcept {
    // Faster than any storm by far, and a drift a double holds well.
    constexpr float kMostSpeed = 1000;
    SceneWind made{.velocity = {std::clamp(finite(now.velocityX), -kMostSpeed, kMostSpeed),
                                std::clamp(finite(now.velocityZ), -kMostSpeed, kMostSpeed)},
                   .gust = std::clamp(finite(now.gust), 0.0F, 1.0F)};
    const float kSize = std::isfinite(now.gustSize) && now.gustSize > 0 ? now.gustSize : kWindWrap;
    made.gustSize = kWindWrap / static_cast<float>(cellsOf(std::clamp(kSize, 1.0F, kWindWrap)));
    return made;
}

/// A presented time may step back by this much as its clock is set right.
constexpr double kWoundBack = 1;

/// A way in meters within the wrap; none where it is no number.
double wrapped(double way) noexcept {
    const double kMoved = std::fmod(way, static_cast<double>(kWindWrap));
    const double kWithin = kMoved < 0 ? kMoved + kWindWrap : kMoved;
    // A hair below nought rounds up to the wrap itself.
    return kWithin < kWindWrap ? kWithin : 0;
}

} // namespace

SceneWind windFrom(const Wind& now, double seconds) noexcept {
    SceneWind made = named(now);
    for (std::size_t axis = 0; axis < 2; ++axis) {
        made.drift.at(axis) = wrapped(static_cast<double>(made.velocity.at(axis)) * seconds);
    }
    return made;
}

SceneWind windAfter(const SceneWind& before, const Wind& now, double seconds) noexcept {
    // Nineteen twentieths of a change within nine tenths of a second.
    constexpr double kEase = 0.3;
    SceneWind made = named(now);
    const double kLeft = std::exp(-seconds / kEase);
    const auto kToward = [kLeft](float from, float to) {
        const double kStill = (static_cast<double>(from) - to) * kLeft;
        // The last of a change nobody sees, so it ends.
        return std::abs(kStill) < 1e-4 ? to : static_cast<float>(to + kStill);
    };
    for (std::size_t axis = 0; axis < 2; ++axis) {
        const float kTo = made.velocity.at(axis);
        const float kFrom = before.velocity.at(axis);
        // The way under a velocity that eases, so it is the same whatever the
        // frames' lengths.
        const double kWay = (kTo * seconds) + ((static_cast<double>(kFrom) - kTo) * kEase * (1 - kLeft));
        made.drift.at(axis) = wrapped(before.drift.at(axis) + kWay);
        made.velocity.at(axis) = kToward(kFrom, kTo);
    }
    made.gust = kToward(before.gust, made.gust);
    return made;
}

const SceneWind& CarriedWind::at(const std::optional<Wind>& named, double seconds, bool edited) noexcept {
    const bool kAnew = edited || !at_.has_value() || seconds < *at_ - kWoundBack;
    if (kAnew && !named.has_value()) {
        wind_ = SceneWind{};
        at_.reset();
        return wind_;
    }
    if (kAnew) {
        wind_ = windFrom(*named, seconds);
        at_ = seconds;
    } else {
        wind_ = windAfter(wind_, named.value_or(Wind{.gustSize = wind_.gustSize}), std::max(seconds - *at_, 0.0));
        // The furthest reached: a way gone once is not gone again after a
        // step back.
        at_ = std::max(*at_, seconds);
    }
    return wind_;
}

const std::array<double, 2>&
CarriedClouds::at(const std::optional<Clouds>& named, double seconds, bool edited) noexcept {
    if (!named.has_value()) {
        drift_ = {};
        at_.reset();
        return drift_;
    }
    if (edited || !at_.has_value() || seconds < *at_ - kWoundBack) {
        drift_ = {};
        at_ = 0;
    }
    const double kPast = std::max(seconds - *at_, 0.0);
    drift_[0] += finite(named->windX) * kPast;
    drift_[1] += finite(named->windZ) * kPast;
    at_ = std::max(*at_, seconds);
    return drift_;
}

std::array<float, 2> windAt(const SceneWind& wind, double x, double z) noexcept {
    if (wind.gust <= 0) {
        return wind.velocity;
    }
    const std::uint32_t kCells = cellsOf(wind.gustSize);
    const double kX = (x - wind.drift[0]) / wind.gustSize;
    const double kZ = (z - wind.drift[1]) / wind.gustSize;
    // Gusts, and lighter ones half as far apart within them.
    const float kSwing = ((2.0F * pattern(kX, kZ, kCells)) + pattern(kX * 2, kZ * 2, kCells * 2)) / 3.0F;
    const float kScale = 1.0F + (wind.gust * kSwing);
    return {wind.velocity[0] * kScale, wind.velocity[1] * kScale};
}

} // namespace rawframe::render_scene
