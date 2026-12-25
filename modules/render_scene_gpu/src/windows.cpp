#include "windows.h"

#include "rawframe/texture/environment.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace rawframe::render_scene_gpu {

namespace {

using Way = std::array<float, 3>;

/// The first two bands of the real spherical harmonics, as `texture::Irradiance`
/// has them.
constexpr float kEven = 0.282095F;
constexpr float kAlong = 0.488603F;

/// A tenth of the light comes back from a wood, a town or bare hills seen from
/// afar.
constexpr float kLand = 0.1F;

/// The way through the middle of a cell of a cube's face with `side` cells a
/// side, unnormalized.
Way wayOf(std::size_t face, std::size_t column, std::size_t row, std::size_t side) noexcept {
    const float kS = ((2 * static_cast<float>(column)) + 1) / static_cast<float>(side) - 1;
    const float kT = ((2 * static_cast<float>(row)) + 1) / static_cast<float>(side) - 1;
    switch (face) {
    case 0:
        return {1, -kT, -kS};
    case 1:
        return {-1, -kT, kS};
    case 2:
        return {kS, 1, kT};
    case 3:
        return {kS, -1, -kT};
    case 4:
        return {kS, -kT, 1};
    default:
        return {-kS, -kT, -1};
    }
}

/// What `outlook` shows along `way`, evenly between the cells of a face.
std::array<float, 4> shownAlong(const Outlook& outlook, const Way& way) noexcept {
    const Way kFar = {std::abs(way[0]), std::abs(way[1]), std::abs(way[2])};
    const std::size_t kAxis = kFar[0] >= kFar[1] && kFar[0] >= kFar[2] ? 0 : (kFar[1] >= kFar[2] ? 1 : 2);
    const float kMost = std::max(kFar[kAxis], 1e-12F);
    const bool kBack = way[kAxis] < 0;
    const float kSign = kBack ? -1.0F : 1.0F;
    const float kS = (kAxis == 0 ? -kSign * way[2] : kAxis == 1 ? way[0] : kSign * way[0]) / kMost;
    const float kT = (kAxis == 1 ? kSign * way[2] : -way[1]) / kMost;
    const auto kPlace = [](float value) {
        constexpr auto kLast = static_cast<float>(kOutlookSide - 1);
        return std::clamp(((value + 1) / 2 * static_cast<float>(kOutlookSide)) - 0.5F, 0.0F, kLast);
    };
    const std::size_t kFirst = ((kAxis * 2) + (kBack ? 1 : 0)) * kOutlookSide * kOutlookSide;
    const float kAcross = kPlace(kS);
    const float kDown = kPlace(kT);
    const auto kColumn = static_cast<std::size_t>(kAcross);
    const auto kRow = static_cast<std::size_t>(kDown);
    std::array<float, 4> made{};
    for (std::size_t corner = 0; corner < 4; ++corner) {
        const std::size_t kRight = std::min(kColumn + (corner % 2), kOutlookSide - 1);
        const std::size_t kLower = std::min(kRow + (corner / 2), kOutlookSide - 1);
        const float kX = kAcross - static_cast<float>(kColumn);
        const float kY = kDown - static_cast<float>(kRow);
        const float kShare = (corner % 2 == 0 ? 1 - kX : kX) * (corner / 2 == 0 ? 1 - kY : kY);
        for (std::size_t channel = 0; channel < 4; ++channel) {
            made[channel] += kShare * outlook.ways[kFirst + (kLower * kOutlookSide) + kRight][channel];
        }
    }
    return made;
}

float dot(const Way& a, const Way& b) noexcept {
    return (a[0] * b[0]) + (a[1] * b[1]) + (a[2] * b[2]);
}

/// A room about the one asked for, as its ways are asked: how much of the room's
/// middle it holds (`heldBy` in scene.slang), and where in it that is.
struct About {
    const Outlook* outlook = nullptr;
    std::array<Way, 3> axes{};
    Way at{};
    Way half{};
    float holds = 0;
    float intensity = 0;
};

/// How far over the horizon `frame`'s skyline stands along `way`.
float edgeAlong(const render_scene::SceneFrame& frame, const Way& way) noexcept {
    if (frame.skyline.size() != render_scene::kSkylineWays) {
        return 0;
    }
    constexpr auto kWays = static_cast<int>(render_scene::kSkylineWays);
    const float kTurn = std::atan2(way[0], way[2]) * (static_cast<float>(kWays) / (2 * std::numbers::pi_v<float>));
    const float kLow = std::floor(kTurn);
    const int kFirst = (static_cast<int>(kLow) + kWays) % kWays;
    return std::lerp(frame.skyline[static_cast<std::size_t>(kFirst)],
                     frame.skyline[static_cast<std::size_t>((kFirst + 1) % kWays)],
                     kTurn - kLow);
}

} // namespace

Outlook outlookOf(const texture::Texture& cube) noexcept {
    Outlook made;
    if (!texture::isEnvironment(cube)) {
        return made;
    }
    // A level of a few texels a cell: enough to tell a window from its frame.
    std::size_t at = 0;
    while (at + 1 < cube.levels.size() && cube.levels[at + 1].width >= 4 * kOutlookSide) {
        ++at;
    }
    const texture::Level& kLevel = cube.levels[at];
    const std::uint32_t kSide = kLevel.width;
    if (kSide == 0 || kLevel.bytes.size() != std::size_t{6} * kSide * kSide * 8) {
        return made;
    }
    std::array<float, 6 * kOutlookSide * kOutlookSide> whole{};
    float most = 0;
    for (std::uint32_t face = 0; face < 6; ++face) {
        // A picture of fewer texels than cells has each of them in several.
        const std::uint32_t kSteps = std::max(kSide, static_cast<std::uint32_t>(kOutlookSide));
        for (std::uint32_t y = 0; y < kSteps; ++y) {
            for (std::uint32_t x = 0; x < kSteps; ++x) {
                const std::array<float, 4> kTexel =
                    texture::texelOf(kLevel, face, x * kSide / kSteps, y * kSide / kSteps);
                const std::size_t kCell =
                    ((face * kOutlookSide) + (y * kOutlookSide / kSteps)) * kOutlookSide + (x * kOutlookSide / kSteps);
                for (std::size_t channel = 0; channel < 4; ++channel) {
                    made.ways[kCell][channel] += kTexel[channel];
                }
                most = std::max(most, kTexel[3]);
                whole[kCell] += 1;
            }
        }
    }
    // Some way ends at a wall, so the most is all of one.
    made.rooms = static_cast<std::uint32_t>(std::clamp(std::round(most), 1.0F, 8.0F));
    for (std::size_t cell = 0; cell < made.ways.size(); ++cell) {
        for (float& value : made.ways[cell]) {
            value /= std::max(whole[cell], 1.0F);
        }
        made.ways[cell][3] /= static_cast<float>(made.rooms);
    }
    return made;
}

PastWindows pastWindows(const render_scene::SceneFrame& frame,
                        std::size_t at,
                        const std::map<std::uint64_t, Outlook>& known) noexcept {
    PastWindows made;
    const render_scene::SceneProbe& kRoom = frame.probes[at];
    const auto kOwn = known.find(kRoom.environment);
    if (kOwn == known.end()) {
        return made;
    }
    // The few rooms that hold its middle; a fifth is not looked for.
    std::array<About, 4> about{};
    std::size_t count = 0;
    // The first that hold it wholly were there when its picture was taken.
    std::uint32_t inPicture = kOwn->second.rooms - 1;
    for (std::size_t next = at + 1; next < frame.probes.size() && count < about.size(); ++next) {
        const render_scene::SceneProbe& kNext = frame.probes[next];
        const auto kKnown = known.find(kNext.environment);
        if (kKnown == known.end() || kKnown == kOwn) {
            continue;
        }
        About room{.outlook = &kKnown->second,
                   .axes = render_scene::axesOf(kNext),
                   .half = kNext.half,
                   .intensity = kNext.intensity};
        const Way kTo = {kRoom.position[0] - kNext.position[0],
                         kRoom.position[1] - kNext.position[1],
                         kRoom.position[2] - kNext.position[2]};
        float past = 0;
        for (std::size_t axis = 0; axis < 3; ++axis) {
            room.at[axis] = dot(kTo, room.axes[axis]);
            past = std::max(past, (std::abs(room.at[axis]) - room.half[axis]) / (0.1F * room.half[axis]));
            room.at[axis] = std::clamp(room.at[axis], -room.half[axis], room.half[axis]);
        }
        room.holds = std::clamp(1 - past, 0.0F, 1.0F);
        if (inPicture > 0 && room.holds >= 1) {
            --inPicture;
            continue;
        }
        if (room.holds > 0) {
            about[count++] = room;
        }
    }
    const std::array<Way, 3> kAxes = render_scene::axesOf(kRoom);
    float whole = 0;
    float open = 0;
    float under = 0;
    // Every second cell each way, half as many again as a window takes.
    constexpr std::size_t kAsked = kOutlookSide / 2;
    for (std::size_t face = 0; face < 6; ++face) {
        for (std::size_t row = 0; row < kAsked; ++row) {
            for (std::size_t column = 0; column < kAsked; ++column) {
                const Way kWay = wayOf(face, column, row, kAsked);
                const float kLong = dot(kWay, kWay);
                float seen = 0;
                for (std::size_t cell = 0; cell < 4; ++cell) {
                    seen +=
                        1 -
                        std::min(kOwn->second.ways[((((face * kOutlookSide) + (row * 2) + (cell / 2)) * kOutlookSide) +
                                                    (column * 2) + (cell % 2))][3],
                                 1.0F);
                }
                // By the angle the cell has.
                const float kWeight = seen / (kLong * std::sqrt(kLong));
                if (!(kWeight > 1e-4F)) {
                    continue;
                }
                Way way{};
                for (std::size_t axis = 0; axis < 3; ++axis) {
                    for (std::size_t of = 0; of < 3; ++of) {
                        way[axis] += kAxes[of][axis] * kWay[of];
                    }
                }
                float left = kWeight;
                for (const About& kNext : std::span{about}.first(count)) {
                    // Where the way meets that room's box, seen from its middle.
                    Way along{};
                    float wall = 1e30F;
                    for (std::size_t axis = 0; axis < 3; ++axis) {
                        along[axis] = dot(way, kNext.axes[axis]);
                        const float kTo = along[axis] < 0 ? -kNext.half[axis] : kNext.half[axis];
                        wall =
                            std::abs(along[axis]) > 1e-5F ? std::min(wall, (kTo - kNext.at[axis]) / along[axis]) : wall;
                    }
                    const std::array<float, 4> kSeen = shownAlong(*kNext.outlook,
                                                                  {kNext.at[0] + (along[0] * wall),
                                                                   kNext.at[1] + (along[1] * wall),
                                                                   kNext.at[2] + (along[2] * wall)});
                    for (std::size_t channel = 0; channel < 3; ++channel) {
                        made.light[channel] += left * kNext.holds * kNext.intensity * kSeen[channel];
                    }
                    left *= 1 - (kNext.holds * std::min(kSeen[3], 1.0F));
                }
                whole += kWeight;
                open += left;
                const float kRise = way[1] / std::max(std::sqrt((way[0] * way[0]) + (way[2] * way[2])), 1e-4F);
                // As wide a step as a cell sees.
                under += left * std::clamp(0.5F + ((edgeAlong(frame, way) - kRise) * 2), 0.0F, 1.0F);
            }
        }
    }
    if (!(whole > 0)) {
        return made;
    }
    for (float& channel : made.light) {
        channel /= whole;
    }
    made.under = open > 0 ? under / open : 0;
    made.open = open / whole;
    return made;
}

std::array<float, 4> landOf(const FrameBlock& block) noexcept {
    const bool kPictured = block.environment[3] > 0.5F;
    std::array<float, 4> made{};
    for (std::size_t channel = 0; channel < 3; ++channel) {
        const auto kTerm = [&](std::size_t term) {
            return block.irradiance[term][channel];
        };
        const float kLooks =
            kPictured
                ? std::max((kTerm(0) * kEven) + (kTerm(1) * kAlong) - (kTerm(6) * 0.315392F) - (kTerm(8) * 0.546274F),
                           0.0F)
                : 1.0F;
        made[channel] = kLand * ((block.sun[channel] * std::max(block.toSun[1], 0.0F) /
                                  std::numbers::pi_v<float>)+(block.sky[channel] * kLooks) +
                                 block.above[channel]);
    }
    return made;
}

std::array<float, 3> openMeanOf(const FrameBlock& block) noexcept {
    const bool kPictured = block.environment[3] > 0.5F;
    std::array<float, 3> made{};
    for (std::size_t channel = 0; channel < 3; ++channel) {
        made[channel] = (kPictured ? block.sky[channel] * block.irradiance[0][channel] * kEven
                                   : (block.sky[channel] + block.ground[channel]) / 2) +
                        ((block.above[channel] + block.below[channel]) / 2);
    }
    return made;
}

} // namespace rawframe::render_scene_gpu
