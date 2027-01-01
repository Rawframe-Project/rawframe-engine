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

/// What comes back of the light from fields, woods and bare earth.
constexpr std::array<float, 3> kLand = {0.15F, 0.13F, 0.08F};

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
        return render_scene::kNothingStands;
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

Outside::Outside(const render_scene::SceneFrame& frame, const FrameBlock& block) noexcept
    : frame_(&frame), block_(&block) {
    light_volume::Terms terms{};
    for (std::size_t term = 0; term < terms.size(); ++term) {
        terms[term] = {block.irradiance[term][0], block.irradiance[term][1], block.irradiance[term][2]};
    }
    picture_ = light_volume::comingOf(terms);
}

std::array<float, 3> Outside::along(const std::array<float, 3>& way) const noexcept {
    const float kLevel = std::max(std::sqrt((way[0] * way[0]) + (way[2] * way[2])), 1e-4F);
    const float kLong = std::sqrt(dot(way, way));
    const std::array<float, 4>& kToSun = block_->toSun;
    const float kFaces =
        (std::max(kToSun[1], 0.0F) + std::max(-((way[0] * kToSun[0]) + (way[2] * kToSun[2])) / kLevel, 0.0F)) / 2;
    // As wide a step as a way sees.
    const float kUnder = std::clamp(0.5F + ((edgeAlong(*frame_, way) - (way[1] / kLevel)) * 2), 0.0F, 1.0F);
    const Way kPicture = light_volume::along(picture_, {way[0] / kLong, way[1] / kLong, way[2] / kLong});
    std::array<float, 3> made{};
    for (std::size_t channel = 0; channel < 3; ++channel) {
        const float kLooks = block_->environment[3] > 0.5F ? block_->sky[channel] * std::max(kPicture[channel], 0.0F)
                             : way[1] > 0                  ? block_->sky[channel]
                                                           : block_->ground[channel];
        made[channel] = std::lerp(kLooks + (way[1] > 0 ? block_->above[channel] : block_->below[channel]),
                                  block_->land[channel] + (block_->landInSun[channel] * kFaces),
                                  kUnder);
    }
    return made;
}

std::array<std::size_t, kMostTakenIn>
takenIn(const render_scene::SceneFrame& frame, std::size_t at, std::uint32_t rooms) noexcept {
    std::array<std::size_t, kMostTakenIn> made{};
    made.fill(frame.probes.size());
    const render_scene::SceneProbe& kRoom = frame.probes[at];
    std::size_t count = 0;
    for (std::size_t next = at + 1; next < frame.probes.size() && count + 1 < rooms && count < made.size(); ++next) {
        const render_scene::SceneProbe& kNext = frame.probes[next];
        const std::array<Way, 3> kAxes = render_scene::axesOf(kNext);
        const Way kTo = {kRoom.position[0] - kNext.position[0],
                         kRoom.position[1] - kNext.position[1],
                         kRoom.position[2] - kNext.position[2]};
        bool holds = kNext.environment != 0 && kNext.environment != kRoom.environment;
        for (std::size_t axis = 0; axis < 3; ++axis) {
            holds = holds && std::abs(dot(kTo, kAxes[axis])) <= kNext.half[axis];
        }
        if (holds) {
            made[count++] = next;
        }
    }
    return made;
}

PastWindows pastWindows(const render_scene::SceneFrame& frame,
                        std::span<const ShownPicture> shown,
                        std::size_t at,
                        const std::map<std::uint64_t, Outlook>& known,
                        const FrameBlock& block) noexcept {
    PastWindows made;
    const render_scene::SceneProbe& kRoom = frame.probes[at];
    const auto kOwn = known.find(shown[at].picture);
    if (kOwn == known.end()) {
        return made;
    }
    // The few rooms that hold its middle; a fifth is not looked for.
    std::array<About, 4> about{};
    std::size_t count = 0;
    const std::array<std::size_t, kMostTakenIn> kTaken = takenIn(frame, at, kOwn->second.rooms);
    for (std::size_t next = at + 1; next < frame.probes.size() && count < about.size(); ++next) {
        const render_scene::SceneProbe& kNext = frame.probes[next];
        const auto kKnown = known.find(shown[next].picture);
        if (kKnown == known.end() || kKnown == kOwn || std::ranges::contains(kTaken, next)) {
            continue;
        }
        About room{.outlook = &kKnown->second,
                   .axes = render_scene::axesOf(kNext),
                   .half = kNext.half,
                   .intensity = shown[next].intensity};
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
        if (room.holds > 0) {
            about[count++] = room;
        }
    }
    const std::array<Way, 3> kAxes = render_scene::axesOf(kRoom);
    float whole = 0;
    float open = 0;
    const Outside kOutside{frame, block};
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
                        made.rooms[channel] += left * kNext.holds * kNext.intensity * kSeen[channel];
                    }
                    left *= 1 - (kNext.holds * std::min(kSeen[3], 1.0F));
                }
                whole += kWeight;
                open += left;
                const Way kOpen = kOutside.along(way);
                for (std::size_t channel = 0; channel < 3; ++channel) {
                    made.all[channel] += left * kOpen[channel];
                }
            }
        }
    }
    if (!(whole > 0)) {
        return made;
    }
    made.open = open / whole;
    for (std::size_t channel = 0; channel < 3; ++channel) {
        made.rooms[channel] /= whole;
        made.all[channel] = (made.all[channel] / whole) + made.rooms[channel];
    }
    return made;
}

namespace {

/// What a level surface takes of the sky's picture's light in `channel`, over π.
float fromAbove(const FrameBlock& block, std::size_t channel) noexcept {
    const auto kTerm = [&](std::size_t term) {
        return block.irradiance[term][channel];
    };
    return std::max((kTerm(0) * kEven) + (kTerm(1) * kAlong) - (kTerm(6) * 0.315392F) - (kTerm(8) * 0.546274F), 0.0F);
}

/// The mean of the sky's picture over its upper half in `channel`, every way alike: what
/// stands low counts for as much as what stands overhead, where a level surface hardly has
/// it. Of the terms, which hold two thirds of a band that goes by the height, that band
/// has half at the mean and the next none.
float meanAbove(const FrameBlock& block, std::size_t channel) noexcept {
    return std::max((block.irradiance[0][channel] * kEven) + (block.irradiance[1][channel] * kAlong * 0.75F), 0.0F);
}

} // namespace

std::array<float, 3>
lightInShade(const FrameBlock& block, const std::array<float, 3>& sky, const std::array<float, 3>& ground) noexcept {
    const bool kPictured = block.environment[3] > 0.5F;
    std::array<float, 3> made{};
    for (std::size_t channel = 0; channel < 3; ++channel) {
        if (!kPictured) {
            made[channel] = 0.5F * (sky[channel] + ground[channel]);
            continue;
        }
        const float kClouds = block.above[channel];
        const float kOnLand = (sky[channel] * fromAbove(block, channel)) + kClouds;
        made[channel] = 0.5F * ((sky[channel] * meanAbove(block, channel)) + kClouds + (kLand[channel] * kOnLand));
    }
    return made;
}

void landInto(FrameBlock& block) noexcept {
    // Without a picture the ground's light is that of all that lies below.
    const bool kPictured = block.environment[3] > 0.5F;
    for (std::size_t channel = 0; channel < 3; ++channel) {
        const float kLooks = fromAbove(block, channel);
        block.land[channel] =
            block.below[channel] + (kPictured ? kLand[channel] * ((block.sky[channel] * kLooks) + block.above[channel])
                                              : block.ground[channel]);
        block.landInSun[channel] = kPictured ? kLand[channel] * block.sun[channel] / std::numbers::pi_v<float> : 0;
    }
}

} // namespace rawframe::render_scene_gpu
