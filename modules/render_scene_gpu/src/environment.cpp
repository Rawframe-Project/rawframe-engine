#include "environment.h"

#include "rawframe/texture/environment.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace rawframe::render_scene_gpu {

namespace {

/// The texel of a level nought of a cube seen along (`x`, `y`, `z`), the
/// other way about from `directionOf`.
std::array<float, 3> seenAlong(const texture::Level& level, double x, double y, double z) {
    const std::array<double, 3> kSizes = {std::abs(x), std::abs(y), std::abs(z)};
    const auto kAxis = static_cast<std::uint32_t>(std::ranges::max_element(kSizes) - kSizes.begin());
    const std::array<double, 3> kToward = {x, y, z};
    const std::uint32_t kFace = (kAxis * 2) + (kToward[kAxis] < 0 ? 1U : 0U);
    const double kFar = kSizes[kAxis];
    double s = 0;
    double t = 0;
    if (kAxis == 0) {
        s = kFace == 0 ? -z : z;
        t = -y;
    } else if (kAxis == 1) {
        s = x;
        t = kFace == 2 ? z : -z;
    } else {
        s = kFace == 4 ? x : -x;
        t = -y;
    }
    const auto kTexel = [&](double along) {
        const double kPlace = ((along / kFar) + 1) * 0.5 * level.width;
        return static_cast<std::uint32_t>(std::clamp(kPlace, 0.0, static_cast<double>(level.width - 1)));
    };
    return texture::lightOf(level, kFace, kTexel(s), kTexel(t));
}

/// The color of the air before what `seen` shows along each way of unit length.
template <typename Seen> Horizon airBefore(const Seen& seen, const std::array<float, 3>& toSun, float glow) {
    constexpr std::size_t kRound = 64;
    constexpr std::array<double, 4> kUp = {0.5, 1.5, 2.5, 3.5};
    constexpr double kDegree = std::numbers::pi / 180;
    // Each way round, what its four heights show, and the phase there.
    std::array<std::array<double, 3>, kRound> shown{};
    std::array<double, kRound> phase{};
    const double kG = glow;
    for (std::size_t at = 0; at < kRound; ++at) {
        const double kAzimuth = 2 * std::numbers::pi * (static_cast<double>(at) + 0.5) / kRound;
        const double kX = std::cos(kAzimuth);
        const double kZ = std::sin(kAzimuth);
        for (const double kHeight : kUp) {
            const double kLevelled = std::cos(kHeight * kDegree);
            const std::array<float, 3> kLight = seen({kX * kLevelled, std::sin(kHeight * kDegree), kZ * kLevelled});
            for (std::size_t channel = 0; channel < 3; ++channel) {
                shown[at][channel] += kLight[channel] / static_cast<double>(kUp.size());
            }
        }
        const double kBent = 1 + (kG * kG) - (2 * kG * ((kX * toSun[0]) + (kZ * toSun[2])));
        phase[at] = (1 - (kG * kG)) / (std::max(kBent, 1e-4) * std::sqrt(std::max(kBent, 1e-4)));
    }
    // The least squares of the relative error, a channel at a time.
    Horizon made;
    for (std::size_t channel = 0; channel < 3; ++channel) {
        double mean = 0;
        for (const std::array<double, 3>& kLight : shown) {
            mean += kLight[channel] / kRound;
        }
        if (mean <= 0) {
            continue;
        }
        double weights = 0;
        double phases = 0;
        double squares = 0;
        double lights = 0;
        double both = 0;
        for (std::size_t at = 0; at < kRound; ++at) {
            // A black place weighs no more than a dark one.
            const double kWeight = 1 / std::pow(std::max(shown[at][channel], mean * 0.01), 2);
            weights += kWeight;
            phases += kWeight * phase[at];
            squares += kWeight * phase[at] * phase[at];
            lights += kWeight * shown[at][channel];
            both += kWeight * phase[at] * shown[at][channel];
        }
        const double kApart = (weights * squares) - (phases * phases);
        double around = lights / weights;
        double sun = 0;
        if (kApart > 1e-3 * weights * squares) {
            sun = ((weights * both) - (phases * lights)) / kApart;
            around = (lights - (sun * phases)) / weights;
            // No way is darker than black: not the one to the sun, whose
            // phase is the most, nor the one away from it.
            const double kMost = (1 + kG) / ((1 - kG) * (1 - kG));
            if (around < 0) {
                around = 0;
                sun = both / squares;
            }
            sun = std::max(sun, -around / kMost);
        }
        made.around[channel] = static_cast<float>(around);
        made.sun[channel] = static_cast<float>(sun);
    }
    return made;
}

} // namespace

std::shared_ptr<const texture::Texture> darkCube() {
    texture::Texture made{.format = texture::Format::Rgba16Float, .faces = 6};
    texture::Level level{.width = 1, .height = 1};
    for (std::uint32_t face = 0; face < 6; ++face) {
        // Black, alpha one: 0x3C00 is one as a half.
        for (const std::uint8_t kByte : {0, 0, 0, 0, 0, 0, 0x00, 0x3C}) {
            level.bytes.push_back(std::byte{kByte});
        }
    }
    made.levels.push_back(std::move(level));
    return std::make_shared<const texture::Texture>(std::move(made));
}

Horizon horizonOf(const texture::Texture& cube, const std::array<float, 3>& toSun, float glow) noexcept {
    if (!texture::isEnvironment(cube) || cube.levels.front().bytes.size() != std::size_t{6} *
                                                                                 cube.levels.front().width *
                                                                                 cube.levels.front().width * 8) {
        return {};
    }
    return airBefore(
        [&](const std::array<double, 3>& way) {
            return seenAlong(cube.levels.front(), way[0], way[1], way[2]);
        },
        toSun,
        glow);
}

Horizon horizonOf(const render_scene::SceneSky& sky, float glow) noexcept {
    return airBefore(
        [&](const std::array<double, 3>& way) {
            return seenIn(sky, {static_cast<float>(way[0]), static_cast<float>(way[1]), static_cast<float>(way[2])});
        },
        sky.toSun,
        glow);
}

texture::Irradiance irradianceOf(const render_scene::SceneSky& sky) noexcept {
    // Evenly over the ball: as many heights, and as many ways round each.
    constexpr std::size_t kHeights = 32;
    constexpr std::size_t kRound = 32;
    texture::IrradianceSum sum;
    for (std::size_t row = 0; row < kHeights; ++row) {
        const double kUp = 1 - ((2 * static_cast<double>(row) + 1) / kHeights);
        const double kLevel = std::sqrt(1 - (kUp * kUp));
        for (std::size_t at = 0; at < kRound; ++at) {
            const double kTurn = 2 * std::numbers::pi * (static_cast<double>(at) + 0.5) / kRound;
            const std::array<double, 3> kWay = {std::cos(kTurn) * kLevel, kUp, std::sin(kTurn) * kLevel};
            const std::array<float, 3> kSeen =
                seenIn(sky, {static_cast<float>(kWay[0]), static_cast<float>(kWay[1]), static_cast<float>(kWay[2])});
            sum.add(kWay, {kSeen[0], kSeen[1], kSeen[2], 1}, 1);
        }
    }
    return sum.made();
}

Matrix4 inverseOf(const Matrix4& matrix) noexcept {
    std::array<double, 16> m{};
    for (std::size_t at = 0; at < 16; ++at) {
        m[at] = matrix[at];
    }
    // The adjugate by cofactors, over the determinant (the layout is the
    // same whether read by rows or columns).
    std::array<double, 16> inverse{};
    inverse[0] = m[5] * m[10] * m[15] - m[5] * m[11] * m[14] - m[9] * m[6] * m[15] + m[9] * m[7] * m[14] +
                 m[13] * m[6] * m[11] - m[13] * m[7] * m[10];
    inverse[4] = -m[4] * m[10] * m[15] + m[4] * m[11] * m[14] + m[8] * m[6] * m[15] - m[8] * m[7] * m[14] -
                 m[12] * m[6] * m[11] + m[12] * m[7] * m[10];
    inverse[8] = m[4] * m[9] * m[15] - m[4] * m[11] * m[13] - m[8] * m[5] * m[15] + m[8] * m[7] * m[13] +
                 m[12] * m[5] * m[11] - m[12] * m[7] * m[9];
    inverse[12] = -m[4] * m[9] * m[14] + m[4] * m[10] * m[13] + m[8] * m[5] * m[14] - m[8] * m[6] * m[13] -
                  m[12] * m[5] * m[10] + m[12] * m[6] * m[9];
    inverse[1] = -m[1] * m[10] * m[15] + m[1] * m[11] * m[14] + m[9] * m[2] * m[15] - m[9] * m[3] * m[14] -
                 m[13] * m[2] * m[11] + m[13] * m[3] * m[10];
    inverse[5] = m[0] * m[10] * m[15] - m[0] * m[11] * m[14] - m[8] * m[2] * m[15] + m[8] * m[3] * m[14] +
                 m[12] * m[2] * m[11] - m[12] * m[3] * m[10];
    inverse[9] = -m[0] * m[9] * m[15] + m[0] * m[11] * m[13] + m[8] * m[1] * m[15] - m[8] * m[3] * m[13] -
                 m[12] * m[1] * m[11] + m[12] * m[3] * m[9];
    inverse[13] = m[0] * m[9] * m[14] - m[0] * m[10] * m[13] - m[8] * m[1] * m[14] + m[8] * m[2] * m[13] +
                  m[12] * m[1] * m[10] - m[12] * m[2] * m[9];
    inverse[2] = m[1] * m[6] * m[15] - m[1] * m[7] * m[14] - m[5] * m[2] * m[15] + m[5] * m[3] * m[14] +
                 m[13] * m[2] * m[7] - m[13] * m[3] * m[6];
    inverse[6] = -m[0] * m[6] * m[15] + m[0] * m[7] * m[14] + m[4] * m[2] * m[15] - m[4] * m[3] * m[14] -
                 m[12] * m[2] * m[7] + m[12] * m[3] * m[6];
    inverse[10] = m[0] * m[5] * m[15] - m[0] * m[7] * m[13] - m[4] * m[1] * m[15] + m[4] * m[3] * m[13] +
                  m[12] * m[1] * m[7] - m[12] * m[3] * m[5];
    inverse[14] = -m[0] * m[5] * m[14] + m[0] * m[6] * m[13] + m[4] * m[1] * m[14] - m[4] * m[2] * m[13] -
                  m[12] * m[1] * m[6] + m[12] * m[2] * m[5];
    inverse[3] = -m[1] * m[6] * m[11] + m[1] * m[7] * m[10] + m[5] * m[2] * m[11] - m[5] * m[3] * m[10] -
                 m[9] * m[2] * m[7] + m[9] * m[3] * m[6];
    inverse[7] = m[0] * m[6] * m[11] - m[0] * m[7] * m[10] - m[4] * m[2] * m[11] + m[4] * m[3] * m[10] +
                 m[8] * m[2] * m[7] - m[8] * m[3] * m[6];
    inverse[11] = -m[0] * m[5] * m[11] + m[0] * m[7] * m[9] + m[4] * m[1] * m[11] - m[4] * m[3] * m[9] -
                  m[8] * m[1] * m[7] + m[8] * m[3] * m[5];
    inverse[15] = m[0] * m[5] * m[10] - m[0] * m[6] * m[9] - m[4] * m[1] * m[10] + m[4] * m[2] * m[9] +
                  m[8] * m[1] * m[6] - m[8] * m[2] * m[5];
    const double kDeterminant = m[0] * inverse[0] + m[1] * inverse[4] + m[2] * inverse[8] + m[3] * inverse[12];
    Matrix4 made{};
    if (kDeterminant == 0 || !std::isfinite(kDeterminant)) {
        return made;
    }
    for (std::size_t at = 0; at < 16; ++at) {
        made[at] = static_cast<float>(inverse[at] / kDeterminant);
    }
    return made;
}

void SkyPictures::keep(std::uint64_t id, std::uint64_t other, const std::shared_ptr<const texture::Texture>& picture) {
    auto place = std::ranges::find(pictures_, id, &SkyPicture::id);
    if (place == pictures_.end()) {
        place = pictures_.begin() + (pictures_.front().id == other ? 1 : 0);
    }
    if (place->id != id || place->texture != picture) {
        *place = SkyPicture{.id = id,
                            .texture = picture,
                            .irradiance = picture->irradiance.has_value() ? *picture->irradiance
                                                                          : texture::irradianceOf(*picture),
                            .read = ++readings_};
    }
}

const SkyPicture* SkyPictures::find(std::uint64_t id) const noexcept {
    const auto kHeld = std::ranges::find(pictures_, id, &SkyPicture::id);
    return id == 0 || kHeld == pictures_.end() ? nullptr : &*kHeld;
}

} // namespace rawframe::render_scene_gpu
