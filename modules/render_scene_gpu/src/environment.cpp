#include "environment.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace rawframe::render_scene_gpu {

namespace {

/// The direction through a face's point, `s` rightward and `t` downward
/// from -1 to 1, as Vulkan addresses a cube, unnormalized.
std::array<double, 3> directionOf(std::uint32_t face, double s, double t) noexcept {
    switch (face) {
    case 0:
        return {1, -t, -s};
    case 1:
        return {-1, -t, s};
    case 2:
        return {s, 1, t};
    case 3:
        return {s, -1, -t};
    case 4:
        return {s, -t, 1};
    default:
        return {-s, -t, -1};
    }
}

/// A texel's three channels, nought for one that is not a finite light.
std::array<float, 3> texelOf(const texture::Level& level, std::uint32_t face, std::uint32_t x, std::uint32_t y) {
    const std::size_t kAt = ((std::size_t{face} * level.width + y) * level.width + x) * 8;
    std::array<float, 3> light{};
    for (std::size_t channel = 0; channel < 3; ++channel) {
        const auto kLow = std::to_integer<std::uint16_t>(level.bytes[kAt + (channel * 2)]);
        const auto kHigh = std::to_integer<std::uint16_t>(level.bytes[kAt + (channel * 2) + 1]);
        const float kLight = texture::floatOf(static_cast<std::uint16_t>(kLow | (kHigh << 8U)));
        light[channel] = std::isfinite(kLight) ? kLight : 0;
    }
    return light;
}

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
    return texelOf(level, kFace, kTexel(s), kTexel(t));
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

bool isEnvironment(const texture::Texture& texture) noexcept {
    return texture.faces == 6 && texture.format == texture::Format::Rgba16Float && !texture.levels.empty();
}

std::array<std::array<float, 4>, 9> irradianceOf(const texture::Texture& cube) noexcept {
    std::array<std::array<double, 3>, 9> sums{};
    double angles = 0;
    if (!isEnvironment(cube)) {
        return {};
    }
    const texture::Level& kLevel = cube.levels.front();
    const std::uint32_t kSide = kLevel.width;
    if (kLevel.bytes.size() != std::size_t{6} * kSide * kSide * 8) {
        return {};
    }
    for (std::uint32_t face = 0; face < 6; ++face) {
        for (std::uint32_t y = 0; y < kSide; ++y) {
            for (std::uint32_t x = 0; x < kSide; ++x) {
                const double kS = (2.0 * (x + 0.5) / kSide) - 1;
                const double kT = (2.0 * (y + 0.5) / kSide) - 1;
                const std::array<double, 3> kToward = directionOf(face, kS, kT);
                const double kLength = std::hypot(kToward[0], kToward[1], kToward[2]);
                const double kX = kToward[0] / kLength;
                const double kY = kToward[1] / kLength;
                const double kZ = kToward[2] / kLength;
                // A texel's solid angle: its area on the face over the cube
                // of its distance.
                const double kAngle = 4.0 / (static_cast<double>(kSide) * kSide * kLength * kLength * kLength);
                const std::array<double, 9> kBasis = {0.282095,
                                                      0.488603 * kY,
                                                      0.488603 * kZ,
                                                      0.488603 * kX,
                                                      1.092548 * kX * kY,
                                                      1.092548 * kY * kZ,
                                                      0.315392 * ((3 * kZ * kZ) - 1),
                                                      1.092548 * kX * kZ,
                                                      0.546274 * ((kX * kX) - (kY * kY))};
                const std::array<float, 3> kLight = texelOf(kLevel, face, x, y);
                for (std::size_t channel = 0; channel < 3; ++channel) {
                    for (std::size_t term = 0; term < 9; ++term) {
                        sums[term][channel] += kLight[channel] * kBasis[term] * kAngle;
                    }
                }
                angles += kAngle;
            }
        }
    }
    // The texels' angles, which approximate, made to cover the sphere; the
    // cosine lobe's bands, π, 2π/3, and π/4, over π.
    const double kCover = 4 * std::numbers::pi / angles;
    std::array<std::array<float, 4>, 9> made{};
    for (std::size_t term = 0; term < 9; ++term) {
        const double kBand = term == 0 ? 1.0 : (term < 4 ? 2.0 / 3.0 : 0.25);
        for (std::size_t channel = 0; channel < 3; ++channel) {
            made[term][channel] = static_cast<float>(sums[term][channel] * kCover * kBand);
        }
    }
    return made;
}

Horizon horizonOf(const texture::Texture& cube, const std::array<float, 3>& toSun, float glow) noexcept {
    if (!isEnvironment(cube) || cube.levels.front().bytes.size() !=
                                    std::size_t{6} * cube.levels.front().width * cube.levels.front().width * 8) {
        return {};
    }
    const texture::Level& kLevel = cube.levels.front();
    constexpr std::size_t kRound = 64;
    constexpr std::array<double, 4> kUp = {0.5, 1.5, 2.5, 3.5};
    constexpr double kDegree = std::numbers::pi / 180;
    // Each way round, what its four heights show, and the phase there.
    std::array<std::array<double, 3>, kRound> seen{};
    std::array<double, kRound> phase{};
    const double kG = glow;
    for (std::size_t at = 0; at < kRound; ++at) {
        const double kAzimuth = 2 * std::numbers::pi * (static_cast<double>(at) + 0.5) / kRound;
        const double kX = std::cos(kAzimuth);
        const double kZ = std::sin(kAzimuth);
        for (const double kHeight : kUp) {
            const double kLevelled = std::cos(kHeight * kDegree);
            const std::array<float, 3> kLight =
                seenAlong(kLevel, kX * kLevelled, std::sin(kHeight * kDegree), kZ * kLevelled);
            for (std::size_t channel = 0; channel < 3; ++channel) {
                seen[at][channel] += kLight[channel] / static_cast<double>(kUp.size());
            }
        }
        const double kBent = 1 + (kG * kG) - (2 * kG * ((kX * toSun[0]) + (kZ * toSun[2])));
        phase[at] = (1 - (kG * kG)) / (std::max(kBent, 1e-4) * std::sqrt(std::max(kBent, 1e-4)));
    }
    // The least squares of the relative error, a channel at a time.
    Horizon made;
    for (std::size_t channel = 0; channel < 3; ++channel) {
        double mean = 0;
        for (const std::array<double, 3>& kLight : seen) {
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
            const double kWeight = 1 / std::pow(std::max(seen[at][channel], mean * 0.01), 2);
            weights += kWeight;
            phases += kWeight * phase[at];
            squares += kWeight * phase[at] * phase[at];
            lights += kWeight * seen[at][channel];
            both += kWeight * phase[at] * seen[at][channel];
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

} // namespace rawframe::render_scene_gpu
