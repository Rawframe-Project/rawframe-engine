// The air a World says there is, the same bits on every machine.

#include "rawframe/test/test.h"
#include "rawframe/wind/wind.h"

#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <limits>

using namespace rawframe;
using namespace rawframe::wind;

RAWFRAME_TEST(TheAirAtAPlaceIsTheWorldsWindAndTheSourcesNearIt) {
    // A fan down -Z, a blast, an eddy that goes along X, one that is nowhere,
    // and the same air whichever way round they are named.
    constexpr float kNone = std::numeric_limits<float>::quiet_NaN();
    const std::array<Placed, 4> kSources = {
        Placed{.source = {.radius = 1, .reach = 6, .along = 8}, .place = {0, 1, 0}},
        Placed{.source = {.radius = 0.5F, .reach = 4, .outward = 5}, .place = {2, 1, -3}},
        Placed{.source = {.radius = 1, .length = 6, .reach = 5, .around = -4, .carry = 0.5F},
               .place = {1, 2, -2},
               .rotation = {0.6F, 0, 0, 0.8F},
               .velocity = {7, 0, 0}},
        Placed{.source = {.radius = 1, .reach = 9, .along = 9}, .place = {0, 0, 0}, .rotation = {kNone, 0, 0, 1}}};
    const std::array<Placed, 4> kOtherWay = {kSources[3], kSources[2], kSources[1], kSources[0]};
    const Wind kWind{.velocityX = 3, .velocityZ = kNone, .gust = 1, .gustSize = 5};
    const Field kField{kWind, kSources};
    const Field kSame{kWind, kOtherWay};
    std::uint32_t mixed = 0;
    for (int step = 0; step < 200; ++step) {
        const Place kPlace = {-3 + (0.03 * step), 0.5 + (0.01 * step), 2 - (0.05 * step)};
        const Vec kAir = kField.at(kPlace);
        RAWFRAME_EXPECT(kAir == kSame.at(kPlace));
        for (const float kEach : kAir) {
            mixed = (std::rotl(mixed, 5) ^ std::bit_cast<std::uint32_t>(kEach)) * 0x9E3779B1U;
        }
    }
    std::printf("the air's bits: %08x\n", mixed);
    RAWFRAME_EXPECT(mixed == 0x10C40AA7U);
    // The fan alone: whole within its radius, an eighth of it half way out,
    // and nothing past its reach.
    const Field kFan{{}, std::span{kSources}.first(1)};
    RAWFRAME_EXPECT(std::abs(kFan.at({0, 1, -0.5})[2] + 8) < 1e-5F && std::abs(kFan.at({4, 1, 0})[2] + 1) < 1e-4F);
    RAWFRAME_EXPECT(kFan.at({0, 1, -7.1}) == Vec{} && kFan.at({kNone, 1, 0}) == Vec{});
    RAWFRAME_EXPECT((Field{kWind, {}}.at({9, 9, 9}) == Vec{3, 0, 0}));
}
