// Air moved at a place: what goes by drags it along and leaves it to settle,
// a jump cuts the wake, of many sources a place takes the strongest, and
// however a source is led nothing comes, goes or turns about at once.

#include "rawframe/render_scene/air.h"
#include "rawframe/test/test.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <vector>

using namespace rawframe;
using namespace rawframe::render_scene;

namespace {

float speedOf(const std::array<float, 3>& air) {
    return std::hypot(air[0], air[1], air[2]);
}

float apart(const std::array<float, 3>& a, const std::array<float, 3>& b) {
    return std::hypot(a[0] - b[0], a[1] - b[1], a[2] - b[2]);
}

} // namespace

RAWFRAME_TEST(WhatGoesByDragsTheAirAndLeavesItToSettle) {
    // Seven coaches of a train going down -Z at 18 m/s, past the origin a
    // meter and a half and seven and a half from their sides. At six seconds
    // they are put far away. In steps so fine that the air changes little in
    // each, but for what comes or goes at once.
    constexpr WindSource kCoach{
        .radius = 1.5F, .length = 16.8F, .reach = 8, .carry = 0.35F, .settle = 1.2F, .spread = 0.5F, .rough = 0.4F};
    MovedAir air;
    std::size_t leftOut = 0;
    std::array<std::array<float, 3>, 4> before{};
    float ahead = 0;
    float beside = 0;
    float outside = 0;
    float largestStep = 0;
    std::array<float, 3> settling{};
    for (int frame = 0; frame <= 6000; ++frame) {
        const double kSeconds = frame / 600.0;
        const bool kGone = kSeconds > 6;
        std::vector<PlacedSource> coaches;
        for (std::uint64_t each = 0; each < 7; ++each) {
            coaches.push_back({.entity = each + 1,
                               .source = kCoach,
                               .position = {kGone ? 200.0 : 0.0, 1, 60 - (18 * kSeconds) + (19.6 * each)},
                               .jumps = kGone ? 1U : 0U});
        }
        const std::vector<AirRow> kPacked = packedAir(air.at(coaches, kSeconds, false), {5, 2, 0}, leftOut);
        const std::array<float, 3> kNear = airAt(kPacked, {3, 1, 0});
        for (std::size_t at = 0; at < before.size(); ++at) {
            const std::array<float, 3> kBeside = airAt(kPacked, {3 + (0.5 * static_cast<double>(at)), 1, -6});
            largestStep = std::max(largestStep, apart(kBeside, before.at(at)));
            before.at(at) = kBeside;
        }
        // Its nose is at the origin after 2.8 s.
        ahead = kSeconds < 2.75 ? std::max(ahead, kNear[0]) : ahead;
        beside = kSeconds > 3 && kSeconds < 4.5 ? std::max(beside, -kNear[2]) : beside;
        outside = std::max(outside, speedOf(airAt(kPacked, {9, 1, 0})));
        if (frame == 3660) {
            settling = kNear;
            // Nothing blows between where they were and where they are.
            RAWFRAME_EXPECT(speedOf(airAt(kPacked, {100, 1, -50})) == 0);
        }
    }
    // Pushed aside before it, dragged along beside it, next to nothing at the
    // edge of its reach, and still moving after a jump, then calm.
    RAWFRAME_EXPECT(ahead > 0.5F && beside > 1 && beside < 6.3F && outside < 0.1F);
    RAWFRAME_EXPECT(settling[2] < -0.2F && speedOf(before.front()) == 0 && largestStep < 0.1F);
}

RAWFRAME_TEST(OfManySourcesAPlaceTakesTheStrongestAndNoneComesAtOnce) {
    // Twenty fans about one place, eight of them alike, and one more that is
    // carried past it. Where the eye is has no part in it.
    MovedAir air;
    std::size_t leftOut = 0;
    std::array<float, 3> before{};
    float largestStep = 0;
    float least = 1e9F;
    float most = 0;
    for (int frame = 0; frame <= 300; ++frame) {
        std::vector<PlacedSource> fans;
        for (std::uint64_t each = 0; each < 21; ++each) {
            const double kTurn = static_cast<double>(each) * 0.5;
            fans.push_back({.entity = each + 1,
                            .source = {.radius = 0.5F,
                                       .reach = 6,
                                       .along = 4 - (0.2F * static_cast<float>(each < 12 ? each : 12)),
                                       .settle = 1},
                            .position = {3 * std::cos(kTurn), 1, 3 * std::sin(kTurn)}});
        }
        fans.back().source.along = 8;
        fans.back().position = {-15 + (frame * 0.1), 1, 1};
        const std::array<float, 3> kHere =
            airAt(packedAir(air.at(fans, frame / 60.0, false), {0, 2, 0}, leftOut), {0, 1, 0});
        const std::array<float, 3> kFromAfar =
            airAt(packedAir(air.at(fans, frame / 60.0, false), {60, 9, -70}, leftOut), {0, 1, 0});
        RAWFRAME_EXPECT(apart(kHere, kFromAfar) < 1e-4F);
        largestStep = frame > 0 ? std::max(largestStep, apart(kHere, before)) : 0;
        before = kHere;
        least = std::min(least, speedOf(kHere));
        most = std::max(most, speedOf(kHere));
    }
    // What is no number, or no place near, gives nothing and harms nothing.
    constexpr float kNone = std::numeric_limits<float>::quiet_NaN();
    MovedAir odd;
    for (const double kAt : {0.0, 1e300, std::numeric_limits<double>::quiet_NaN(), -1e300}) {
        const std::array<PlacedSource, 2> kOdd = {
            PlacedSource{
                .entity = 1, .source = {.radius = 1, .reach = 5, .carry = 1, .settle = 1}, .position = {kAt, 0, 0}},
            PlacedSource{.entity = 2,
                         .source = {.radius = kNone, .reach = 9, .along = kNone, .outward = 2, .settle = 1},
                         .rotation = {kNone, 0, 0, 1}}};
        const std::array<float, 3> kThere = airAt(packedAir(odd.at(kOdd, 1, false), {0, 0, 0}, leftOut), {1, 0, 0});
        RAWFRAME_EXPECT(std::isfinite(speedOf(kThere)) && speedOf(kThere) <= 151);
    }
    RAWFRAME_EXPECT(leftOut > 0 && least > 0.5F && most <= 8.001F && largestStep < 0.4F);
}

RAWFRAME_TEST(ASourceLedAnywhereChangesTheAirNoFasterThanItGoes) {
    // A van that speeds up, stops short, stands, turns back, goes sideways and
    // passes eight fans. Whatever changes evenly changes half as much in half
    // the time; what comes, goes or changes ends at once does not.
    const auto kLargestSteps = [](int aSecond) {
        constexpr double kEnd = 13;
        constexpr double kMostGain = 40;
        MovedAir air;
        std::size_t leftOut = 0;
        std::array<double, 2> at = {0, 20};
        std::array<double, 2> goes{};
        std::array<std::array<float, 3>, 28> before{};
        std::array<float, 13> largest{};
        float standing = 0;
        for (int step = 0; step < kEnd * aSecond; ++step) {
            const double kSeconds = static_cast<double>(step) / aSecond;
            const std::array<double, 2> kWants = kSeconds < 2     ? std::array<double, 2>{0, -18}
                                                 : kSeconds < 6.5 ? std::array<double, 2>{0, 0}
                                                 : kSeconds < 8   ? std::array<double, 2>{0, 18}
                                                 : kSeconds < 9   ? std::array<double, 2>{0, -18}
                                                 : kSeconds < 10  ? std::array<double, 2>{12, 0}
                                                                  : std::array<double, 2>{-14, at[1] > 1 ? -6.0 : 6.0};
            for (std::size_t axis = 0; axis < 2; ++axis) {
                goes.at(axis) += std::clamp(kWants.at(axis) - goes.at(axis), -kMostGain / aSecond, kMostGain / aSecond);
                at.at(axis) += goes.at(axis) / aSecond;
            }
            std::vector<PlacedSource> sources = {{.entity = 9,
                                                  .source = {.radius = 1.4F,
                                                             .length = 10,
                                                             .reach = 6,
                                                             .carry = 0.4F,
                                                             .settle = 1,
                                                             .spread = 0.5F,
                                                             .rough = 0.5F},
                                                  .position = {at[0], 1, at[1]}}};
            for (std::uint64_t each = 0; each < 8; ++each) {
                sources.push_back({.entity = each + 1,
                                   .source = {.radius = 0.4F, .reach = 6, .along = 3, .settle = 1},
                                   .position = {-20 + (3.0 * static_cast<double>(each % 4)),
                                                1,
                                                -3 + (4.0 * static_cast<double>(each / 4))}});
            }
            const std::vector<AirRow> kPacked = packedAir(air.at(sources, kSeconds, false), {0, 2, 0}, leftOut);
            for (std::size_t place = 0; place < before.size(); ++place) {
                const auto kPlace = static_cast<double>(place);
                const std::array<float, 3> kHere =
                    airAt(kPacked,
                          place < 18 ? std::array<double, 3>{2.5, 1, -28 + (3 * kPlace)}
                                     : std::array<double, 3>{-22 + (2.6 * (kPlace - 18)), 1, 0});
                float& most = largest.at(static_cast<std::size_t>(kSeconds));
                most = step > 0 ? std::max(most, apart(kHere, before.at(place))) : most;
                before.at(place) = kHere;
                standing = kSeconds > 6 && kSeconds < 6.5 && place < 18 ? std::max(standing, speedOf(kHere)) : standing;
            }
        }
        // Three seconds after it stopped nothing blows where it stands.
        RAWFRAME_EXPECT(standing < 0.001F);
        return largest;
    };
    const auto kCoarse = kLargestSteps(300);
    const auto kFine = kLargestSteps(600);
    for (std::size_t second = 0; second < kCoarse.size(); ++second) {
        RAWFRAME_EXPECT(kFine.at(second) < (0.6F * kCoarse.at(second)) + 0.002F);
        if (kFine.at(second) >= (0.6F * kCoarse.at(second)) + 0.002F) {
            std::printf("second %zu: %.4f and %.4f\n", second, kCoarse.at(second), kFine.at(second));
        }
    }
}
