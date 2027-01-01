#include "rawframe/render_scene/clear_sky.h"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <utility>

namespace rawframe::render_scene {

namespace {

/// The light is followed by these many wavelengths, each for 20 nanometers from 400 on:
/// with eight the colors are off by some hundredths, and three are not enough.
constexpr std::size_t kWaves = 16;
constexpr double kFirstWave = 400;
constexpr double kWaveStep = 20;
using Waves = std::array<float, kWaves>;

/// The sun's light above the air in watts per square meter and nanometer: the mean of
/// the years to 2025 in NOAA's climate data record of it (SSI v03r00, 1 AU).
constexpr std::array<double, kWaves> kSun = {1.43574,
                                             1.73596,
                                             1.81748,
                                             2.06710,
                                             2.02383,
                                             1.97748,
                                             1.87332,
                                             1.90810,
                                             1.86500,
                                             1.83075,
                                             1.78105,
                                             1.68234,
                                             1.61717,
                                             1.54005,
                                             1.49923,
                                             1.42775};
/// What a molecule of ozone at 233 K takes of it, in square centimeters (Serdyuchenko,
/// Gorshelev and others 2014, University of Bremen).
constexpr std::array<double, kWaves> kOzone = {1.0952e-23,
                                               4.1412e-23,
                                               1.2137e-22,
                                               2.9925e-22,
                                               6.3378e-22,
                                               1.1910e-21,
                                               1.8704e-21,
                                               2.9227e-21,
                                               3.8831e-21,
                                               4.5352e-21,
                                               4.8604e-21,
                                               4.0227e-21,
                                               2.9385e-21,
                                               2.0455e-21,
                                               1.3408e-21,
                                               8.4392e-22};

constexpr double kPi = std::numbers::pi;
constexpr double kDegree = kPi / 180;
constexpr double kEarth = 6'360'000;
/// How high the air goes, above which next to nothing is scattered.
constexpr double kAir = 100'000;
constexpr double kTop = kEarth + kAir;
/// An eye stands a little over the ground, so that no way starts in it.
constexpr double kEye = 1;
/// Half the angle of the sun's disc, in radians.
constexpr double kSunHalf = 0.00465;
/// What the ground gives back of the light on it.
constexpr double kGround = 0.2;
/// How much of what a haze takes it scatters, and how far ahead (Cornette and Shanks):
/// a mean cosine of 0.70, as the mean haze over land has it (Hess, Koepke and Schult
/// 1998, "continental average").
constexpr double kHazeScatters = 0.92;
constexpr double kAhead = 0.64;

/// The tables' sides: what arrives of the sun by height and by the sun's own, and what
/// is scattered again by the same.
constexpr std::size_t kThroughHeights = 48;
constexpr std::size_t kThroughWays = 192;
constexpr std::size_t kAgainHeights = 16;
constexpr std::size_t kAgainWays = 48;
/// The lowest sun for which anything is scattered again, as the sine of its height.
constexpr double kLowestAgain = -0.5;
constexpr std::size_t kSteps = 24;
constexpr std::size_t kAgainSteps = 16;
constexpr std::size_t kAgainRound = 48;

/// What a haze scatters again it scatters ahead too. So it is not taken as even all round
/// like the air's, which leaves a dusk's glow low over the horizon a third as bright as
/// it is: the haze gathers the dome itself by its own phase, in so many turns, each of a
/// fourth of the dome's ways. A haze lies low, where the sky is as it is from the ground.
constexpr std::size_t kTurns = 3;
constexpr std::size_t kCoarseAround = SkyDome::kAround / 2;
constexpr std::size_t kCoarse = kCoarseAround * (SkyDome::kUp / 2);
/// How many of those ways a part gathers for.
constexpr std::size_t kGathered = 64;
constexpr std::size_t kGathers = kTurns * kCoarse / kGathered;
/// How many degrees under the horizon the ground's light is a third of what is seen, as
/// the air before it thins out.
constexpr double kGroundSeen = 5;

/// What a place of the air holds beside the sea's: air, haze and ozone.
struct Thickness {
    float air = 0;
    float haze = 0;
    float ozone = 0;
};

Thickness thicknessAt(double height) noexcept {
    return {.air = static_cast<float>(std::exp(-height / 8000)),
            .haze = static_cast<float>(std::exp(-height / 1200)),
            .ozone = static_cast<float>(std::max(1 - (std::abs(height - 25'000) / 15'000), 0.0))};
}

/// A haze that the sums hold for: none deeper than two.
float soundHaze(float haze) noexcept {
    return std::isfinite(haze) ? std::clamp(haze, 0.0F, 2.0F) : 0.0F;
}

double placeOf(double along, std::size_t count) noexcept {
    return std::clamp(along * static_cast<double>(count - 1), 0.0, static_cast<double>(count - 1) - 1e-3);
}

/// A table's light between its four next places.
Waves between(const std::vector<Waves>& table, std::size_t ways, double down, double across) noexcept {
    const auto kDown = static_cast<std::size_t>(down);
    const auto kAcross = static_cast<std::size_t>(across);
    const auto kU = static_cast<float>(down - static_cast<double>(kDown));
    const auto kV = static_cast<float>(across - static_cast<double>(kAcross));
    const Waves& kNear = table[(kDown * ways) + kAcross];
    const Waves& kUnder = table[((kDown + 1) * ways) + kAcross];
    const Waves& kBeside = table[(kDown * ways) + kAcross + 1];
    const Waves& kFar = table[((kDown + 1) * ways) + kAcross + 1];
    Waves made;
    for (std::size_t wave = 0; wave < kWaves; ++wave) {
        made[wave] = (((kNear[wave] * (1 - kU)) + (kUnder[wave] * kU)) * (1 - kV)) +
                     (((kBeside[wave] * (1 - kU)) + (kFar[wave] * kU)) * kV);
    }
    return made;
}

/// How far up the air a row of a table lies, the closer the nearer to the ground.
double heightOfRow(std::size_t row, std::size_t rows, double bend) noexcept {
    return std::pow(static_cast<double>(row) / static_cast<double>(rows - 1), bend) * (kAir - 1);
}

double rowOfHeight(double height, std::size_t rows, double bend) noexcept {
    return placeOf(std::pow(std::clamp(height / (kAir - 1), 0.0, 1.0), 1 / bend), rows);
}

/// How far under the horizon the ground's own light is all that is seen, as the sine.
constexpr float kGroundComes = 0.035F;

/// What comes along a way.
struct Seen {
    Waves even{};
    Waves haze{};
    /// The share of a light all round that is scattered on toward the eye: by all of the
    /// air, or of the sky's own by its haze.
    Waves on{};
};

/// A dome's light along a way with the haze's phase for a sun so high, which may stand a
/// little beside the dome's.
std::array<float, 3> seenUnder(const SkyDome& dome, float sunHeight, float up, float around) noexcept {
    if (!(up >= 0) || dome.even.size() != SkyDome::kAround * SkyDome::kUp) {
        return {};
    }
    constexpr auto kQuarter = static_cast<float>(kPi / 2);
    const float kRound = std::abs(std::remainder(around, static_cast<float>(2 * kPi)));
    const auto kPlace = [](float along, std::size_t count) {
        return std::clamp((along * static_cast<float>(count)) - 0.5F, 0.0F, static_cast<float>(count - 1) - 1e-3F);
    };
    const float kDown = kPlace(std::sqrt(std::min(up / kQuarter, 1.0F)), SkyDome::kUp);
    const float kAcross = kPlace(kRound / static_cast<float>(kPi), SkyDome::kAround);
    const auto kRow = static_cast<std::size_t>(kDown);
    const auto kColumn = static_cast<std::size_t>(kAcross);
    const float kU = kDown - static_cast<float>(kRow);
    const float kV = kAcross - static_cast<float>(kColumn);
    const float kPhase =
        hazePhase((std::cos(up) * std::cos(sunHeight) * std::cos(kRound)) + (std::sin(up) * std::sin(sunHeight)));
    std::array<float, 3> made{};
    for (std::size_t down = 0; down < 2; ++down) {
        for (std::size_t across = 0; across < 2; ++across) {
            const std::size_t kAt = ((kRow + down) * SkyDome::kAround) + kColumn + across;
            const float kWeight = (down == 0 ? 1 - kU : kU) * (across == 0 ? 1 - kV : kV);
            for (std::size_t channel = 0; channel < 3; ++channel) {
                made[channel] += kWeight * (dome.even[kAt][channel] + (dome.haze[kAt][channel] * kPhase));
            }
        }
    }
    return made;
}

} // namespace

float hazePhase(float cosine) noexcept {
    constexpr auto kG = static_cast<float>(kAhead);
    const float kBent = std::max(1 + (kG * kG) - (2 * kG * cosine), 1e-4F);
    return static_cast<float>(3 / (8 * kPi)) * (1 - (kG * kG)) * (1 + (cosine * cosine)) /
           ((2 + (kG * kG)) * kBent * std::sqrt(kBent));
}

std::array<float, 3> seenIn(const SkyDome& dome, float up, float around) noexcept {
    return seenUnder(dome, static_cast<float>(dome.sunHeight), up, around);
}

std::array<float, 3> seenIn(const SceneSky& sky, const std::array<float, 3>& way) noexcept {
    // What lies far off takes the horizon's light from the air before it, so the ground
    // comes in over two degrees. A cube's texel on the horizon would else mix its darkness
    // into the sky's brightest edge.
    const float kLand = std::clamp(-way[1] / kGroundComes, 0.0F, 1.0F);
    if (kLand >= 1) {
        return sky.ground;
    }
    const float kUp = std::asin(std::clamp(way[1], 0.0F, 1.0F));
    const float kAround = std::atan2(way[2], way[0]) - std::atan2(sky.toSun[2], sky.toSun[0]);
    const float kSunHigh = std::asin(std::clamp(sky.toSun[1], -1.0F, 1.0F));
    std::array<float, 3> made = sky.night;
    for (std::size_t at = 0; at < sky.domes.size(); ++at) {
        if (sky.domes[at] == nullptr) {
            continue;
        }
        const std::array<float, 3> kSeen = seenUnder(*sky.domes[at], kSunHigh, kUp, kAround);
        for (std::size_t channel = 0; channel < 3; ++channel) {
            made[channel] += kSeen[channel] * sky.by[channel] * (at == 0 ? 1 - sky.share : sky.share);
        }
    }
    for (std::size_t channel = 0; channel < 3; ++channel) {
        made[channel] = std::lerp(std::max(made[channel], 0.0F), sky.ground[channel], kLand);
    }
    return made;
}

std::array<float, 3> meanOf(const SceneSky& sky) noexcept {
    std::array<float, 3> made{};
    for (std::size_t at = 0; at < sky.domes.size(); ++at) {
        for (std::size_t channel = 0; sky.domes[at] != nullptr && channel < 3; ++channel) {
            made[channel] += sky.domes[at]->mean[channel] * (at == 0 ? 1 - sky.share : sky.share);
        }
    }
    return made;
}
namespace {

/// One of the fewer ways, the middle of four of the dome's: itself, and its solid angle.
struct CoarseWay {
    std::array<double, 3> way{};
    double angle = 0;
};

CoarseWay coarseWay(std::size_t at) noexcept {
    constexpr double kRows = static_cast<double>(SkyDome::kUp) / 2;
    const double kShare = (static_cast<double>(at / kCoarseAround) + 0.5) / kRows;
    const double kHigh = kShare * kShare * kPi / 2;
    const double kRound = (static_cast<double>(at % kCoarseAround) + 0.5) / kCoarseAround * kPi;
    return {.way = {std::cos(kHigh) * std::cos(kRound), std::sin(kHigh), std::cos(kHigh) * std::sin(kRound)},
            .angle = kShare / kRows * kPi * std::cos(kHigh) * kPi / kCoarseAround};
}

} // namespace

struct ClearAir::State {
    float depth = 0;
    /// What a meter of the air at the sea takes, by wavelength; the haze, and what it
    /// scatters of that; and the ozone where it is thickest.
    Waves air{};
    Waves hazeTakes{};
    Waves hazeScatters{};
    Waves ozone{};
    /// The sun's own light by wavelength as the three channels have it, one lux in all.
    std::array<std::array<float, 3>, kWaves> eye{};
    std::vector<Waves> through{std::vector<Waves>(kThroughHeights * kThroughWays)};
    std::vector<Waves> again{std::vector<Waves>(kAgainHeights * kAgainWays)};
    /// How many rows of the first table are worked out, and which places of the second.
    std::size_t throughDone = 0;
    std::vector<bool> againDone{std::vector<bool>(kAgainHeights * kAgainWays)};
    /// The dome that is being worked out, the sun's sine and cosine, the columns of the
    /// second table it reads, the next place of them, and the next of its own rows.
    std::shared_ptr<SkyDome> making;
    double sunUp = 0;
    double sunAlong = 1;
    std::size_t lastColumn = 0;
    std::size_t nextAgain = 0;
    std::size_t nextRow = 0;
    std::size_t nextGather = 0;
    /// The dome by wavelength, and by its row what a haze sends on; the same in fewer
    /// ways, without what the haze gathers and with it, and that alone.
    std::vector<Waves> straight{std::vector<Waves>(SkyDome::kAround * SkyDome::kUp)};
    std::vector<Waves> once{std::vector<Waves>(SkyDome::kAround * SkyDome::kUp)};
    std::array<Waves, SkyDome::kUp> sends{};
    std::vector<Waves> bare{std::vector<Waves>(kCoarse)};
    std::vector<Waves> seen{std::vector<Waves>(kCoarse)};
    std::vector<Waves> gathered{std::vector<Waves>(kCoarse)};
    /// For each of those ways, what share of its light a haze has of each other, over the
    /// horizon and as far under it; and what the ground gives back.
    std::vector<std::array<float, 2>> shares{std::vector<std::array<float, 2>>(kCoarse * kCoarse)};
    Waves ground{};
    /// For each of their rows how much of what lies as far under the horizon is the air's
    /// before the ground.
    std::array<float, SkyDome::kUp / 2> airBefore{};

    explicit State(float haze);
    void throughRow(std::size_t row);
    void againAt(std::size_t place);
    void domeRow(std::size_t row);
    void beginGathering();
    void gather(std::size_t part);
    void finish();
    [[nodiscard]] double cosineToSun(std::size_t row, std::size_t column) const noexcept;
    [[nodiscard]] Waves arriving(double height, double up) const noexcept;
    [[nodiscard]] std::array<float, 3> colorOf(const Waves& light) const noexcept;
    [[nodiscard]] Seen along(double height,
                             const std::array<double, 3>& way,
                             double along,
                             double up,
                             std::size_t steps,
                             bool even) const noexcept;
};

ClearAir::State::State(float haze) : depth(soundHaze(haze)) {
    // The three channels of a wavelength by the eye's own curves (Wyman, Sloan and
    // Shirley 2013) and Rec. 709's primaries.
    const auto kBell = [](double at, double middle, double before, double after) {
        const double kOff = (at - middle) / (at < middle ? before : after);
        return std::exp(-0.5 * kOff * kOff);
    };
    double whole = 0;
    for (std::size_t wave = 0; wave < kWaves; ++wave) {
        const double kAt = kFirstWave + (kWaveStep * static_cast<double>(wave));
        const double kMicro = kAt / 1000;
        air[wave] = static_cast<float>(1.24062e-6 / (kMicro * kMicro * kMicro * kMicro));
        hazeTakes[wave] = static_cast<float>(depth / 1200 * std::pow(kMicro / 0.55, -1.3));
        hazeScatters[wave] = static_cast<float>(kHazeScatters * hazeTakes[wave]);
        // 300 Dobson units, as many molecules over a square centimeter, in a layer that
        // would be 15 kilometers thick were it as dense throughout.
        ozone[wave] = static_cast<float>(kOzone[wave] * 300 * 2.687e16 / 15'000);
        const double kX = (1.056 * kBell(kAt, 599.8, 37.9, 31.0)) + (0.362 * kBell(kAt, 442.0, 16.0, 26.7)) -
                          (0.065 * kBell(kAt, 501.1, 20.4, 26.2));
        const double kY = (0.821 * kBell(kAt, 568.8, 46.9, 40.5)) + (0.286 * kBell(kAt, 530.9, 16.3, 31.1));
        const double kZ = (1.217 * kBell(kAt, 437.0, 11.8, 36.0)) + (0.681 * kBell(kAt, 459.0, 26.0, 13.8));
        whole += kSun[wave] * kY;
        eye[wave] = {static_cast<float>(kSun[wave] * ((3.2406 * kX) - (1.5372 * kY) - (0.4986 * kZ))),
                     static_cast<float>(kSun[wave] * ((-0.9689 * kX) + (1.8758 * kY) + (0.0415 * kZ))),
                     static_cast<float>(kSun[wave] * ((0.0557 * kX) - (0.2040 * kY) + (1.0570 * kZ)))};
    }
    for (std::array<float, 3>& channels : eye) {
        for (float& channel : channels) {
            channel = static_cast<float>(channel / whole);
        }
    }
    for (std::size_t row = 0; row < airBefore.size(); ++row) {
        airBefore[row] =
            static_cast<float>(std::exp(-std::asin(coarseWay(row * kCoarseAround).way[1]) / (kGroundSeen * kDegree)));
    }
    std::array<CoarseWay, kCoarse> ways;
    for (std::size_t at = 0; at < kCoarse; ++at) {
        ways[at] = coarseWay(at);
    }
    for (std::size_t to = 0; to < kCoarse; ++to) {
        double all = 0;
        for (std::size_t from = 0; from < kCoarse; ++from) {
            // From both sides of the sun, which are alike.
            const double kAlong = ways[to].way[0] * ways[from].way[0];
            const double kSide = ways[to].way[2] * ways[from].way[2];
            const double kUp = ways[to].way[1] * ways[from].way[1];
            const auto kBoth = [&](double up) {
                return ways[from].angle * (hazePhase(static_cast<float>(kAlong + kSide + up)) +
                                           hazePhase(static_cast<float>(kAlong - kSide + up)));
            };
            const std::array<double, 2> kShare = {kBoth(kUp), kBoth(-kUp)};
            all += kShare[0] + kShare[1];
            shares[(to * kCoarse) + from] = {static_cast<float>(kShare[0]), static_cast<float>(kShare[1])};
        }
        for (std::size_t from = 0; from < kCoarse; ++from) {
            for (float& share : shares[(to * kCoarse) + from]) {
                share = static_cast<float>(share / all);
            }
        }
    }
}

/// What comes through the air to one height, for every height of the sun: nothing where
/// the ground hides it, and its disc by and by as it sets.
void ClearAir::State::throughRow(std::size_t row) {
    const double kFrom = kEarth + kEye + heightOfRow(row, kThroughHeights, 2);
    for (std::size_t column = 0; column < kThroughWays; ++column) {
        const double kAcross = (2 * static_cast<double>(column) / (kThroughWays - 1)) - 1;
        const double kUp = std::copysign(std::pow(std::abs(kAcross), 1.8), kAcross);
        const double kFar =
            (-kFrom * kUp) + std::sqrt(std::max((kFrom * kFrom * ((kUp * kUp) - 1)) + (kTop * kTop), 0.0));
        std::array<double, 3> passed{};
        constexpr std::size_t kCount = 48;
        for (std::size_t step = 0; step < kCount; ++step) {
            const double kShare = (static_cast<double>(step) + 0.5) / kCount;
            const double kAlong = kFar * kShare * std::sqrt(kShare);
            const double kLong = 1.5 * std::sqrt(kShare) / kCount * kFar;
            const Thickness kHere = thicknessAt(
                std::max(std::sqrt((kFrom * kFrom) + (kAlong * kAlong) + (2 * kFrom * kAlong * kUp)) - kEarth, 0.0));
            passed[0] += kHere.air * kLong;
            passed[1] += kHere.haze * kLong;
            passed[2] += kHere.ozone * kLong;
        }
        const double kEdge = -std::sqrt(std::max(1 - ((kEarth / kFrom) * (kEarth / kFrom)), 0.0));
        const double kShown = std::clamp(((kUp - kEdge) / (2 * kSunHalf)) + 0.5, 0.0, 1.0);
        for (std::size_t wave = 0; wave < kWaves; ++wave) {
            through[(row * kThroughWays) + column][wave] = static_cast<float>(
                std::exp(-((air[wave] * passed[0]) + (hazeTakes[wave] * passed[1]) + (ozone[wave] * passed[2]))) *
                kShown);
        }
    }
}

Waves ClearAir::State::arriving(double height, double up) const noexcept {
    const double kAcross = 0.5 + (0.5 * std::copysign(std::pow(std::abs(up), 1 / 1.8), up));
    return between(through, kThroughWays, rowOfHeight(height, kThroughHeights, 2), placeOf(kAcross, kThroughWays));
}

/// What comes along `way` to an eye `height` up, with the sun `along` and `up`. With
/// `even` all is scattered alike to every side and only once, as the sum of all that is
/// scattered again wants it (Hillaire 2020); else that sum is added.
Seen ClearAir::State::along(double height,
                            const std::array<double, 3>& way,
                            double along,
                            double up,
                            std::size_t steps,
                            bool even) const noexcept {
    const double kFrom = kEarth + kEye + height;
    const double kBend = kFrom * kFrom * ((way[1] * way[1]) - 1);
    const bool kLow = way[1] < 0 && kBend + (kEarth * kEarth) >= 0;
    const double kFar = (-kFrom * way[1]) + (kLow ? -std::sqrt(kBend + (kEarth * kEarth))
                                                  : std::sqrt(std::max(kBend + (kTop * kTop), 0.0)));
    const double kCosine = (way[0] * along) + (way[1] * up);
    const auto kPhase = static_cast<float>(even ? 1 / (4 * kPi) : 3 / (16 * kPi) * (1 + (kCosine * kCosine)));
    Seen made;
    Waves left;
    left.fill(1);
    double last = 0;
    for (std::size_t step = 0; step < steps; ++step) {
        const double kShare = static_cast<double>(step + 1) / static_cast<double>(steps);
        const double kEnd = kFar * kShare * kShare;
        const double kAt = (kEnd + last) / 2;
        const auto kLong = static_cast<float>(kEnd - last);
        last = kEnd;
        const std::array<double, 3> kPlace = {kAt * way[0], (kAt * way[1]) + kFrom, kAt * way[2]};
        const double kOut = std::hypot(kPlace[0], kPlace[1], kPlace[2]);
        const double kHigh = std::max(kOut - kEarth, 0.0);
        const double kSunUp = ((kPlace[0] * along) + (kPlace[1] * up)) / kOut;
        const Thickness kHere = thicknessAt(kHigh);
        const Waves kSunHere = arriving(kHigh, kSunUp);
        Waves more{};
        if (!even) {
            const double kAcross = (kSunUp - kLowestAgain) / (1 - kLowestAgain);
            more = between(
                again, kAgainWays, rowOfHeight(kHigh, kAgainHeights, 1.6), placeOf(std::max(kAcross, 0.0), kAgainWays));
        }
        for (std::size_t wave = 0; wave < kWaves; ++wave) {
            const float kAirs = kHere.air * air[wave];
            const float kHazes = kHere.haze * hazeScatters[wave];
            const float kTaken = std::max(kAirs + (kHere.haze * hazeTakes[wave]) + (kHere.ozone * ozone[wave]), 1e-12F);
            const float kPasses = std::exp(-kTaken * kLong);
            const float kPart = left[wave] * (1 - kPasses) / kTaken;
            if (even) {
                made.even[wave] += kPart * (kAirs + kHazes) * kPhase * kSunHere[wave];
                made.on[wave] += kPart * (kAirs + kHazes);
            } else {
                made.even[wave] += kPart * kAirs * ((kPhase * kSunHere[wave]) + more[wave]);
                made.on[wave] += kPart * kHazes;
                made.haze[wave] += kPart * kHazes * kSunHere[wave];
            }
            left[wave] *= kPasses;
        }
    }
    if (kLow) {
        const std::array<double, 3> kMet = {kFar * way[0], (kFar * way[1]) + kFrom, kFar * way[2]};
        const double kSunUp = ((kMet[0] * along) + (kMet[1] * up)) / kEarth;
        const Waves kLit = arriving(0, kSunUp);
        const auto kBack = static_cast<float>(std::max(kSunUp, 0.0) * kGround / kPi);
        for (std::size_t wave = 0; wave < kWaves; ++wave) {
            made.even[wave] += left[wave] * kLit[wave] * kBack;
        }
    }
    return made;
}

/// What is scattered more than once at one height, for one height of the sun: the light
/// that comes there from all round once, and how much of a light all round comes back
/// again, for each time anew.
void ClearAir::State::againAt(std::size_t place) {
    const std::size_t kRow = place % kAgainHeights;
    const std::size_t kColumn = place / kAgainHeights;
    const std::size_t kInto = (kRow * kAgainWays) + kColumn;
    if (againDone[kInto]) {
        return;
    }
    const double kUp = kLowestAgain + ((1 - kLowestAgain) * static_cast<double>(kColumn) / (kAgainWays - 1));
    const double kAlong = std::sqrt(std::max(1 - (kUp * kUp), 0.0));
    Waves comes{};
    Waves on{};
    for (std::size_t round = 0; round < kAgainRound; ++round) {
        // Even over the ball, each a golden turn on from the one before.
        const double kPart = static_cast<double>(round) + 0.5;
        const double kHigh = 1 - (2 * kPart / kAgainRound);
        const double kTurn = kPi * (1 + std::sqrt(5.0)) * kPart;
        const double kLevel = std::sqrt(1 - (kHigh * kHigh));
        const Seen kSeen = along(heightOfRow(kRow, kAgainHeights, 1.6),
                                 {std::cos(kTurn) * kLevel, kHigh, std::sin(kTurn) * kLevel},
                                 kAlong,
                                 kUp,
                                 kAgainSteps,
                                 true);
        for (std::size_t wave = 0; wave < kWaves; ++wave) {
            comes[wave] += kSeen.even[wave] / kAgainRound;
            on[wave] += kSeen.on[wave] / kAgainRound;
        }
    }
    for (std::size_t wave = 0; wave < kWaves; ++wave) {
        again[kInto][wave] = comes[wave] / std::max(1 - on[wave], 1e-3F);
    }
    againDone[kInto] = true;
}

std::array<float, 3> ClearAir::State::colorOf(const Waves& light) const noexcept {
    std::array<float, 3> made{};
    for (std::size_t wave = 0; wave < kWaves; ++wave) {
        for (std::size_t channel = 0; channel < 3; ++channel) {
            made[channel] += light[wave] * eye[wave][channel];
        }
    }
    return made;
}

void ClearAir::State::domeRow(std::size_t row) {
    const double kShare = (static_cast<double>(row) + 0.5) / SkyDome::kUp;
    const double kHigh = kShare * kShare * kPi / 2;
    for (std::size_t column = 0; column < SkyDome::kAround; ++column) {
        const double kRound = (static_cast<double>(column) + 0.5) / SkyDome::kAround * kPi;
        const Seen kSeen =
            along(0,
                  {std::cos(kHigh) * std::cos(kRound), std::sin(kHigh), std::cos(kHigh) * std::sin(kRound)},
                  sunAlong,
                  sunUp,
                  kSteps,
                  false);
        const std::size_t kInto = (row * SkyDome::kAround) + column;
        straight[kInto] = kSeen.even;
        once[kInto] = kSeen.haze;
        sends[row] = kSeen.on;
    }
}

/// What the haze gathers from: the mean of four ways each, and the ground under them.
void ClearAir::State::beginGathering() {
    std::ranges::fill(bare, Waves{});
    for (std::size_t at = 0; at < straight.size(); ++at) {
        const std::size_t kRow = at / SkyDome::kAround;
        const std::size_t kColumn = at % SkyDome::kAround;
        const float kPhase = hazePhase(static_cast<float>(cosineToSun(kRow, kColumn)));
        Waves& into = bare[((kRow / 2) * kCoarseAround) + (kColumn / 2)];
        for (std::size_t wave = 0; wave < kWaves; ++wave) {
            into[wave] += 0.25F * (straight[at][wave] + (once[at][wave] * kPhase));
        }
    }
    seen = bare;
}

/// One part of a turn: what so many ways have of all the others, by the haze's phase.
void ClearAir::State::gather(std::size_t part) {
    const std::size_t kFirst = (part * kGathered) % kCoarse;
    if (kFirst == 0) {
        // What level ground has of sky and sun, given back evenly.
        const Waves kSunny = arriving(0, sunUp);
        for (std::size_t wave = 0; wave < kWaves; ++wave) {
            ground[wave] = static_cast<float>(std::max(sunUp, 0.0) * kGround / kPi) * kSunny[wave];
        }
        for (std::size_t from = 0; from < kCoarse; ++from) {
            const CoarseWay kWay = coarseWay(from);
            const auto kBy = static_cast<float>(2 * kWay.angle * kWay.way[1] * kGround / kPi);
            for (std::size_t wave = 0; wave < kWaves; ++wave) {
                ground[wave] += kBy * seen[from][wave];
            }
        }
    }
    for (std::size_t to = kFirst; to < kFirst + kGathered; ++to) {
        Waves sum{};
        for (std::size_t from = 0; from < kCoarse; ++from) {
            const std::array<float, 2>& kShare = shares[(to * kCoarse) + from];
            const float kAired = airBefore[from / kCoarseAround];
            const float kSky = kShare[0] + (kShare[1] * kAired);
            const float kLand = kShare[1] * (1 - kAired);
            for (std::size_t wave = 0; wave < kWaves; ++wave) {
                sum[wave] += (kSky * seen[from][wave]) + (kLand * ground[wave]);
            }
        }
        gathered[to] = sum;
    }
    if (kFirst + kGathered == kCoarse) {
        for (std::size_t at = 0; at < kCoarse; ++at) {
            const std::size_t kRow = at / kCoarseAround * 2;
            for (std::size_t wave = 0; wave < kWaves; ++wave) {
                seen[at][wave] =
                    bare[at][wave] + (0.5F * (sends[kRow][wave] + sends[kRow + 1][wave]) * gathered[at][wave]);
            }
        }
    }
}

/// The dome in the eye's colors, with what the haze gathered last between its fewer ways.
void ClearAir::State::finish() {
    constexpr std::size_t kCoarseUp = SkyDome::kUp / 2;
    for (std::size_t row = 0; row < SkyDome::kUp; ++row) {
        const double kShare = (static_cast<double>(row) + 0.5) / SkyDome::kUp;
        const double kHigh = kShare * kShare * kPi / 2;
        const double kDown = std::clamp((static_cast<double>(row) / 2) - 0.25, 0.0, kCoarseUp - 1.001);
        for (std::size_t column = 0; column < SkyDome::kAround; ++column) {
            const double kAcross = std::clamp((static_cast<double>(column) / 2) - 0.25, 0.0, kCoarseAround - 1.001);
            const Waves kMore = between(gathered, kCoarseAround, kDown, kAcross);
            const std::size_t kInto = (row * SkyDome::kAround) + column;
            Waves light;
            for (std::size_t wave = 0; wave < kWaves; ++wave) {
                light[wave] = straight[kInto][wave] + (sends[row][wave] * kMore[wave]);
            }
            making->even[kInto] = colorOf(light);
            making->haze[kInto] = colorOf(once[kInto]);
            // How much of level ground's light comes from here: both sides of the sun, the
            // row's height, and how far up it is.
            const double kPart =
                4 * kShare / (SkyDome::kAround * SkyDome::kUp) * std::cos(kHigh) * std::sin(kHigh) * kPi / 2;
            const float kPhase = hazePhase(static_cast<float>(cosineToSun(row, column)));
            for (std::size_t channel = 0; channel < 3; ++channel) {
                making->mean[channel] += static_cast<float>(
                    kPart * (making->even[kInto][channel] + (making->haze[kInto][channel] * kPhase)));
            }
        }
    }
}

double ClearAir::State::cosineToSun(std::size_t row, std::size_t column) const noexcept {
    const double kShare = (static_cast<double>(row) + 0.5) / SkyDome::kUp;
    const double kHigh = kShare * kShare * kPi / 2;
    const double kRound = (static_cast<double>(column) + 0.5) / SkyDome::kAround * kPi;
    return (std::cos(kHigh) * std::cos(kRound) * sunAlong) + (std::sin(kHigh) * sunUp);
}

ClearAir::ClearAir(float haze) : state_(std::make_unique<State>(haze)) {
}

ClearAir::~ClearAir() = default;
ClearAir::ClearAir(ClearAir&&) noexcept = default;
ClearAir& ClearAir::operator=(ClearAir&&) noexcept = default;

float ClearAir::haze() const noexcept {
    return state_->depth;
}

void ClearAir::begin(double sunHeight) {
    State& state = *state_;
    const double kHigh = std::isfinite(sunHeight) ? std::clamp(sunHeight, -kPi / 2, kPi / 2) : 0.0;
    state.making = std::make_shared<SkyDome>();
    state.making->sunHeight = kHigh;
    state.making->even.resize(SkyDome::kAround * SkyDome::kUp);
    state.making->haze.resize(SkyDome::kAround * SkyDome::kUp);
    // Not bent: with that the dusk would be twice as light again, which is measured at
    // some 3 lux on level ground with the sun 6 degrees under.
    state.sunUp = std::sin(kHigh);
    state.sunAlong = std::cos(kHigh);
    // A way leaves the air at the most as far round the Earth as its top is under the
    // horizon from there, so the sun is as much higher or lower there and no more.
    const double kReaches = std::acos(kEarth / kTop) + 0.01;
    const auto kColumnOf = [](double height) {
        const double kUp = std::sin(std::clamp(height, -kPi / 2, kPi / 2));
        return static_cast<std::size_t>(placeOf(std::max((kUp - kLowestAgain) / (1 - kLowestAgain), 0.0), kAgainWays));
    };
    // By the sine, the sun is highest there where it is right overhead.
    const double kHighest = kHigh + kReaches;
    state.nextAgain = kColumnOf(kHigh - kReaches) * kAgainHeights;
    state.lastColumn = kHighest >= kPi / 2 ? kAgainWays - 1 : std::min(kColumnOf(kHighest) + 1, kAgainWays - 1);
    state.nextRow = 0;
    state.nextGather = 0;
}

bool ClearAir::work(std::uint32_t parts) {
    State& state = *state_;
    if (state.making == nullptr) {
        return true;
    }
    for (std::uint32_t part = 0; part < parts && state.nextGather <= kGathers;) {
        if (state.throughDone < kThroughHeights) {
            state.throughRow(state.throughDone++);
            ++part;
        } else if (state.nextAgain < (state.lastColumn + 1) * kAgainHeights) {
            const std::size_t kPlace = state.nextAgain++;
            part += state.againDone[((kPlace % kAgainHeights) * kAgainWays) + (kPlace / kAgainHeights)] ? 0 : 1;
            state.againAt(kPlace);
        } else if (state.nextRow < SkyDome::kUp) {
            state.domeRow(state.nextRow++);
            ++part;
        } else if (state.nextGather < kGathers) {
            if (state.nextGather == 0) {
                state.beginGathering();
            }
            state.gather(state.nextGather++);
            ++part;
        } else {
            state.finish();
            ++state.nextGather;
            ++part;
        }
    }
    return state.nextGather > kGathers;
}

std::shared_ptr<const SkyDome> ClearAir::take() noexcept {
    State& state = *state_;
    if (state.making == nullptr || state.nextGather <= kGathers) {
        return nullptr;
    }
    return std::exchange(state.making, nullptr);
}

namespace {

/// The sun's height from one dome to the next, in radians: half a degree, in which the
/// light of a dusk does not fall by half.
constexpr double kStep = 0.5 * kDegree;
/// The lowest and the highest: with the sun under the one no light is left to see.
constexpr int kLowestStep = -40;
constexpr int kHighestStep = 180;
/// How many parts a frame works out of what is not wanted yet: some tenths of a
/// millisecond of a desktop's core.
constexpr std::uint32_t kPartsAFrame = 4;
/// From what other haze on the air is worked out anew.
constexpr float kOtherHaze = 0.002F;

} // namespace

std::shared_ptr<const SkyDome> SkyKeeper::domeOf(int step) {
    for (const Held& kHeld : held_) {
        if (kHeld.dome != nullptr && kHeld.step == step) {
            return kHeld.dome;
        }
    }
    if (making_ != step) {
        air_->begin(step * kStep);
    }
    while (!air_->work(~0U)) {
    }
    making_.reset();
    return air_->take();
}

SceneSky SkyKeeper::about(float asked, const std::array<float, 3>& toSun) {
    const float kHaze = soundHaze(asked);
    const double kHigh = std::asin(std::clamp(static_cast<double>(toSun[1]), -1.0, 1.0));
    const double kAt = std::clamp(kHigh / kStep, static_cast<double>(kLowestStep), kHighestStep - 1e-6);
    const int kFirst = static_cast<int>(std::floor(kAt));
    if (!air_.has_value()) {
        air_.emplace(kHaze);
    }
    // Another haze: both its domes for where the sun is now, and then in the other's place.
    if (std::abs(air_->haze() - kHaze) <= kOtherHaze) {
        coming_.reset();
    } else {
        if (!coming_.has_value()) {
            coming_.emplace(kHaze);
            comingHeld_ = {Held{.step = kFirst}, Held{.step = kFirst + 1}};
            coming_->begin(kFirst * kStep);
        }
        if (coming_->work(2 * kPartsAFrame)) {
            const bool kSecond = comingHeld_[0].dome != nullptr;
            comingHeld_[kSecond ? 1 : 0].dome = coming_->take();
            if (kSecond) {
                air_ = std::move(coming_);
                coming_.reset();
                held_ = {comingHeld_[0], comingHeld_[1], Held{}};
                making_.reset();
            } else {
                coming_->begin(comingHeld_[1].step * kStep);
            }
        }
    }
    SceneSky made{.domes = {domeOf(kFirst), domeOf(kFirst + 1)}, .haze = air_->haze(), .toSun = toSun};
    // The one after them on the sun's way, if it goes one.
    const int kNext = kHigh < last_ ? kFirst - 1 : kFirst + 2;
    const bool kGoes = kHigh != last_;
    last_ = kHigh;
    Held next;
    for (const Held& kHeld : held_) {
        if (kHeld.step != kFirst && kHeld.step != kFirst + 1 && (kHeld.step == kNext || !kGoes)) {
            next = kHeld;
        }
    }
    if (kGoes && next.dome == nullptr && kNext >= kLowestStep && kNext <= kHighestStep && !coming_.has_value()) {
        if (making_ != kNext) {
            air_->begin(kNext * kStep);
            making_ = kNext;
        }
        if (air_->work(kPartsAFrame)) {
            next = Held{.step = kNext, .dome = air_->take()};
            making_.reset();
        }
    }
    held_ = {Held{.step = kFirst, .dome = made.domes[0]}, Held{.step = kFirst + 1, .dome = made.domes[1]}, next};
    // Light falls by a share for each step of a dusk, and by less and less of a day.
    const auto kLight = [](const SkyDome& dome) {
        return (0.2126 * dome.mean[0]) + (0.7152 * dome.mean[1]) + (0.0722 * dome.mean[2]);
    };
    const double kAlong = kAt - kFirst;
    const double kBy = kLight(*made.domes[1]) / std::max(kLight(*made.domes[0]), 1e-12);
    made.share =
        static_cast<float>(std::abs(kBy - 1) < 1e-3 || kBy <= 0 ? kAlong : (std::pow(kBy, kAlong) - 1) / (kBy - 1));
    return made;
}

} // namespace rawframe::render_scene
