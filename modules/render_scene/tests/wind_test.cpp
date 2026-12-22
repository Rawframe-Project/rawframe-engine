// The wind's one formula: gusts carried by the wind, repeating where the
// drift wraps, and held to what the World's component may say.

#include "rawframe/render_scene/wind.h"
#include "rawframe/test/test.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <optional>
#include <type_traits>

using namespace rawframe;
using namespace rawframe::render_scene;

namespace {

template <typename Number>
bool near(const std::array<Number, 2>& left,
          const std::type_identity_t<std::array<Number, 2>>& right,
          double within = 1e-3) {
    return std::abs(left[0] - right[0]) < within && std::abs(left[1] - right[1]) < within;
}

} // namespace

RAWFRAME_TEST(AWindWithoutGustsIsTheSameEverywhere) {
    const SceneWind kSteady = windFrom({.velocityX = 3, .velocityZ = -4}, 0.5);
    RAWFRAME_EXPECT(near(kSteady.drift, {1.5, kWindWrap - 2}));
    for (const double kPlace : {-9000.5, 0.0, 12.25}) {
        RAWFRAME_EXPECT(windAt(kSteady, kPlace, -kPlace) == (std::array{3.0F, -4.0F}));
    }
}

RAWFRAME_TEST(AGustSwingsTheWindAlongItselfAndIsCarriedByIt) {
    const Wind kGusty{.velocityX = 6, .velocityZ = 8, .gust = 0.5F, .gustSize = 32};
    const SceneWind kNow = windFrom(kGusty, 0);
    const SceneWind kLater = windAfter(kNow, kGusty, 2);
    float weakest = 1e9F;
    float strongest = 0;
    for (int each = 0; each < 400; ++each) {
        const double kX = each * 7.3;
        const double kZ = each * -3.1;
        const std::array<float, 2> kHere = windAt(kNow, kX, kZ);
        const float kSpeed = std::hypot(kHere[0], kHere[1]);
        weakest = std::min(weakest, kSpeed);
        strongest = std::max(strongest, kSpeed);
        // Never turned, and two seconds on the same gust is where the wind
        // carried it.
        RAWFRAME_EXPECT(std::abs((kHere[0] * 8) - (kHere[1] * 6)) < 1e-3F);
        RAWFRAME_EXPECT(near(kHere, windAt(kLater, kX + 12, kZ + 16), 5e-3));
    }
    RAWFRAME_EXPECT(weakest >= 5 && weakest < 7.5F && strongest <= 15 && strongest > 12.5F);
}

RAWFRAME_TEST(NoPlaceIsTheLullOfEveryPattern) {
    // The corner at nought, where both octaves meet whatever the size: with
    // the strongest gusts the air there still moves.
    for (const float kSize : {8.0F, 64.0F, 512.0F}) {
        const SceneWind kGusty = windFrom({.velocityX = 10, .gust = 1, .gustSize = kSize}, 0);
        RAWFRAME_EXPECT(windAt(kGusty, 0, 0)[0] > 0.5F);
    }
}

RAWFRAME_TEST(TheWrapOfTheDriftDoesNotShow) {
    // A size that is no whole fraction of the wrap is rounded to one.
    const Wind kGusty{.velocityX = 100, .velocityZ = 0, .gust = 1, .gustSize = 30};
    SceneWind before = windFrom(kGusty, 40.95);
    RAWFRAME_EXPECT(std::abs((kWindWrap / before.gustSize) - 137) < 1e-3F);
    const SceneWind kAfter = windAfter(before, kGusty, 0.02);
    RAWFRAME_EXPECT(before.drift[0] > 4000 && kAfter.drift[0] < 10);
    // The gust moved two meters and no more: seen from there it is the same.
    for (int each = 0; each < 200; ++each) {
        const double kX = (each * 41.7) - 4100;
        const double kZ = each * 13.9;
        RAWFRAME_EXPECT(near(windAt(before, kX, kZ), windAt(kAfter, kX + 2, kZ), 0.1));
    }
}

RAWFRAME_TEST(AWindThatIsNoNumberIsStill) {
    constexpr float kNan = std::numeric_limits<float>::quiet_NaN();
    constexpr float kEndless = std::numeric_limits<float>::infinity();
    const SceneWind kMade = windAfter(
        {.drift = {5, 6}}, {.velocityX = kNan, .velocityZ = kEndless, .gust = kNan, .gustSize = -kEndless}, 1);
    RAWFRAME_EXPECT(kMade == (SceneWind{.drift = {5, 6}}));
    const SceneWind kHeld = windFrom({.velocityX = 1e30F, .gust = 7, .gustSize = 1e-9F}, 1);
    RAWFRAME_EXPECT(kHeld.velocity[0] == 1000 && kHeld.gust == 1 && kHeld.gustSize == 1);
}

RAWFRAME_TEST(AChangeOfTheWindComesWithinASecondWhateverTheFrames) {
    const Wind kCalm{.velocityX = 3, .gust = 0.2F, .gustSize = 32};
    const Wind kStorm{.velocityX = 12, .velocityZ = -4, .gust = 0.8F, .gustSize = 32};
    const SceneWind kBefore = windFrom(kCalm, 10);
    // Not at once, most of it in a second, and all of it soon after.
    const SceneWind kSoon = windAfter(kBefore, kStorm, 1.0 / 60);
    RAWFRAME_EXPECT(kSoon.velocity[0] > 3 && kSoon.velocity[0] < 4 && kSoon.gust < 0.3F);
    const SceneWind kSecond = windAfter(kBefore, kStorm, 1);
    RAWFRAME_EXPECT(kSecond.velocity[0] > 11.5F && kSecond.velocity[1] < -3.8F && kSecond.gust > 0.75F);
    RAWFRAME_EXPECT((windAfter(kBefore, kStorm, 6).velocity == std::array{12.0F, -4.0F}));
    // The gusts go the same way in sixty short frames as in one long.
    SceneWind stepped = kBefore;
    for (int each = 0; each < 60; ++each) {
        stepped = windAfter(stepped, kStorm, 1.0 / 60);
    }
    RAWFRAME_EXPECT(near(stepped.velocity, kSecond.velocity) && near(stepped.drift, kSecond.drift, 1e-3));
    RAWFRAME_EXPECT(kSecond.drift[0] > kBefore.drift[0] + 3 && kSecond.drift[0] < kBefore.drift[0] + 12);
}

RAWFRAME_TEST(AClientsWindFollowsTheWorldsTime) {
    const Wind kNamed{.velocityX = 5, .velocityZ = -2, .gust = 0.5F, .gustSize = 32};
    // One who joined after a minute, and saw no wind in the first frame, has
    // the gusts of one there from the start.
    CarriedWind early;
    CarriedWind late;
    static_cast<void>(late.at(std::nullopt, 60, false));
    static_cast<void>(late.at(kNamed, 61, false));
    for (int frame = 0; frame <= 7200; ++frame) {
        static_cast<void>(early.at(kNamed, frame / 60.0, false));
        // The presented time steps back a little where its clock is set right.
        static_cast<void>(early.at(kNamed, (frame - 0.5) / 60.0, false));
    }
    RAWFRAME_EXPECT(near(early.at(kNamed, 120, false).drift, late.at(kNamed, 120, false).drift, 1e-6));
    // Wound back, it is where it was then; in an edited World it is what the
    // document says at once.
    RAWFRAME_EXPECT(near(early.at(kNamed, 30, false).drift, windFrom(kNamed, 30).drift));
    const Wind kOther{.velocityX = 12, .gust = 0.1F, .gustSize = 32};
    RAWFRAME_EXPECT(early.at(kOther, 30, true) == windFrom(kOther, 30));
}
