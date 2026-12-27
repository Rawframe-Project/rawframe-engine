#include "rawframe/render_scene/scene.h"

#include <algorithm>
#include <cmath>

namespace rawframe::render_scene {

namespace {

using Row = std::array<double, 3>;
using Matrix3 = std::array<Row, 3>;

/// A place on CIE's 1931 diagram.
struct Chromaticity {
    double x = 0;
    double y = 0;
};

/// Linear Rec. 709 to CIE's XYZ (ITU-R BT.709's primaries and white).
constexpr Matrix3 kToXyz = {
    {{0.4123908, 0.3575843, 0.1804808}, {0.2126390, 0.7151687, 0.0721923}, {0.0193308, 0.1191948, 0.9505322}}};
/// XYZ to the eye's three cones, as CIECAM02 adapts them to a white
/// (CIE 159:2004).
constexpr Matrix3 kToCones = {{{0.7328, 0.4296, -0.1624}, {-0.7036, 1.6975, 0.0061}, {0.0030, 0.0136, 0.9834}}};

/// The daylight a grade starts from, and how far one of its temperature moves
/// it: in mireds, a million over the kelvins, of which as many look like as much
/// at any warmth.
constexpr double kDaylight = 1e6 / 6504;
constexpr double kMireds = 100;
/// How far one of its tint moves it, on CIE's 1960 diagram.
constexpr double kAside = 0.02;

/// The daylight of so many mireds, by CIE 15's curve of it. Under 4,000 kelvins,
/// where CIE's ends, it goes on by the same numbers and stays by a black body's.
Chromaticity daylightOf(double mireds) noexcept {
    const double kWarmth = mireds / 1000;
    const double kX = mireds > 1e6 / 7000
                          ? 0.244063 + (kWarmth * (0.09911 + (kWarmth * (2.9678 - (kWarmth * 4.6070)))))
                          : 0.237040 + (kWarmth * (0.24748 + (kWarmth * (1.9018 - (kWarmth * 2.0064)))));
    return {.x = kX, .y = (kX * (2.870 - (3 * kX))) - 0.275};
}

/// Places on the 1960 diagram, where the way across the daylights' curve is the
/// way from green to magenta, and back.
std::array<double, 2> evenOf(const Chromaticity& white) noexcept {
    const double kUnder = (-2 * white.x) + (12 * white.y) + 3;
    return {4 * white.x / kUnder, 6 * white.y / kUnder};
}

Chromaticity chromaticityOf(const std::array<double, 2>& even) noexcept {
    const double kUnder = (2 * even[0]) - (8 * even[1]) + 4;
    return {.x = 3 * even[0] / kUnder, .y = 2 * even[1] / kUnder};
}

/// The white that a temperature and a tint take for white: a light warmer than
/// daylight leaves the picture cooler, and a greener one more magenta.
Chromaticity whiteOf(double temperature, double tint) noexcept {
    const double kAt = kDaylight - (kMireds * temperature);
    const std::array<double, 2> kHere = evenOf(daylightOf(kAt));
    const std::array<double, 2> kBefore = evenOf(daylightOf(kAt - 1));
    const std::array<double, 2> kAfter = evenOf(daylightOf(kAt + 1));
    const double kAlongU = kAfter[0] - kBefore[0];
    const double kAlongV = kAfter[1] - kBefore[1];
    const double kStep = kAside * tint / std::hypot(kAlongU, kAlongV);
    // Warmer is along rising u, so the greener side is across to rising v.
    return chromaticityOf({kHere[0] - (kAlongV * kStep), kHere[1] + (kAlongU * kStep)});
}

Row taken(const Matrix3& matrix, const Row& row) noexcept {
    Row out{};
    for (std::size_t at = 0; at < 3; ++at) {
        out[at] = (matrix[at][0] * row[0]) + (matrix[at][1] * row[1]) + (matrix[at][2] * row[2]);
    }
    return out;
}

Matrix3 times(const Matrix3& left, const Matrix3& right) noexcept {
    Matrix3 out{};
    for (std::size_t row = 0; row < 3; ++row) {
        for (std::size_t column = 0; column < 3; ++column) {
            for (std::size_t k = 0; k < 3; ++k) {
                out[row][column] += left[row][k] * right[k][column];
            }
        }
    }
    return out;
}

Matrix3 inverse(const Matrix3& of) noexcept {
    const auto kMinor = [&of](std::size_t row, std::size_t column) {
        const std::size_t kDown = (row + 1) % 3;
        const std::size_t kFar = (row + 2) % 3;
        const std::size_t kNext = (column + 1) % 3;
        const std::size_t kLast = (column + 2) % 3;
        return (of[kDown][kNext] * of[kFar][kLast]) - (of[kDown][kLast] * of[kFar][kNext]);
    };
    const double kWhole = (of[0][0] * kMinor(0, 0)) + (of[0][1] * kMinor(0, 1)) + (of[0][2] * kMinor(0, 2));
    Matrix3 out{};
    for (std::size_t row = 0; row < 3; ++row) {
        for (std::size_t column = 0; column < 3; ++column) {
            out[row][column] = kMinor(column, row) / kWhole;
        }
    }
    return out;
}

/// What a white of luminance one does to the cones.
Row conesOf(const Chromaticity& white) noexcept {
    return taken(kToCones, {white.x / white.y, 1, (1 - white.x - white.y) / white.y});
}

} // namespace

SceneGrading gradingOf(const std::optional<Grading>& asked) noexcept {
    if (!asked.has_value()) {
        return {};
    }
    const Grading& kGrade = *asked;
    const std::array kValues = {kGrade.slopeR,
                                kGrade.slopeG,
                                kGrade.slopeB,
                                kGrade.offsetR,
                                kGrade.offsetG,
                                kGrade.offsetB,
                                kGrade.powerR,
                                kGrade.powerG,
                                kGrade.powerB,
                                kGrade.saturation,
                                kGrade.contrast,
                                kGrade.temperature,
                                kGrade.tint};
    if (!std::ranges::all_of(kValues,
                             [](float value) {
                                 return std::isfinite(value);
                             }) ||
        kGrade.powerR <= 0 || kGrade.powerG <= 0 || kGrade.powerB <= 0) {
        return {};
    }
    SceneGrading made{.enabled = true,
                      .slope = {kGrade.slopeR, kGrade.slopeG, kGrade.slopeB},
                      .offset = {kGrade.offsetR, kGrade.offsetG, kGrade.offsetB},
                      .power = {kGrade.powerR, kGrade.powerG, kGrade.powerB},
                      .saturation = std::max(kGrade.saturation, 0.0F),
                      .contrast = std::max(kGrade.contrast, 0.0F),
                      .table = kGrade.table};
    // The light's effect on each cone, scaled by what daylight does to it over
    // what the white named does (von Kries).
    const Row kFrom = conesOf(whiteOf(0, 0));
    const Row kTo = conesOf(whiteOf(std::clamp(kGrade.temperature, -2.5F, 1.5F), std::clamp(kGrade.tint, -1.5F, 1.5F)));
    const Matrix3 kInto = times(kToCones, kToXyz);
    Matrix3 scaled = kInto;
    for (std::size_t cone = 0; cone < 3; ++cone) {
        for (double& value : scaled[cone]) {
            value *= kFrom[cone] / kTo[cone];
        }
    }
    const Matrix3 kBalance = times(inverse(kInto), scaled);
    for (std::size_t row = 0; row < 3; ++row) {
        for (std::size_t column = 0; column < 3; ++column) {
            made.balance[(row * 3) + column] = static_cast<float>(kBalance[row][column]);
        }
    }
    return made;
}

} // namespace rawframe::render_scene
