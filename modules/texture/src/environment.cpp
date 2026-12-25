#include "rawframe/texture/environment.h"

#include "rawframe/base/half.h"

#include <cmath>
#include <numbers>

namespace rawframe::texture {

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

/// A texel's light and its alpha; what is no number is nought.
std::array<float, 4> texelOf(const Level& level, std::uint32_t face, std::uint32_t x, std::uint32_t y) noexcept {
    const std::size_t kAt = ((std::size_t{face} * level.width + y) * level.width + x) * 8;
    std::array<float, 4> texel{};
    for (std::size_t channel = 0; channel < 4; ++channel) {
        const auto kLow = std::to_integer<std::uint16_t>(level.bytes[kAt + (channel * 2)]);
        const auto kHigh = std::to_integer<std::uint16_t>(level.bytes[kAt + (channel * 2) + 1]);
        const float kValue = base::floatOf(static_cast<std::uint16_t>(kLow | (kHigh << 8U)));
        texel[channel] = std::isfinite(kValue) ? kValue : 0;
    }
    return texel;
}

} // namespace

bool isEnvironment(const Texture& texture) noexcept {
    return texture.faces == 6 && texture.format == Format::Rgba16Float && !texture.levels.empty();
}

std::array<float, 3> lightOf(const Level& level, std::uint32_t face, std::uint32_t x, std::uint32_t y) noexcept {
    const std::array<float, 4> kTexel = texelOf(level, face, x, y);
    return {kTexel[0], kTexel[1], kTexel[2]};
}

Irradiance irradianceOf(const Texture& cube) noexcept {
    std::array<std::array<double, 4>, 9> sums{};
    double angles = 0;
    if (!isEnvironment(cube)) {
        return {};
    }
    const Level& kLevel = cube.levels.front();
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
                // One of the three is one: the face's own axis.
                const double kLength = std::sqrt(1 + (kS * kS) + (kT * kT));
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
                const std::array<float, 4> kLight = texelOf(kLevel, face, x, y);
                for (std::size_t channel = 0; channel < 4; ++channel) {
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
    Irradiance made{};
    for (std::size_t term = 0; term < 9; ++term) {
        const double kBand = term == 0 ? 1.0 : (term < 4 ? 2.0 / 3.0 : 0.25);
        for (std::size_t channel = 0; channel < 4; ++channel) {
            made[term][channel] = static_cast<float>(sums[term][channel] * kCover * kBand);
        }
    }
    return made;
}

} // namespace rawframe::texture
