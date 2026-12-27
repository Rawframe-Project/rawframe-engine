#include "windows.h"

#include "rawframe/texture/environment.h"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <vector>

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
    /// Its place among the frame's probes.
    std::size_t room = 0;
    std::array<Way, 3> axes{};
    Way at{};
    Way half{};
    float holds = 0;
    float intensity = 0;
};

/// A room that a way may come into past the windows of another: its middle from
/// the asked room's.
struct Beside {
    const Outlook* outlook = nullptr;
    std::array<Way, 3> axes{};
    Way middle{};
    Way half{};
    float intensity = 0;
};

/// The most rooms a way goes on through, one behind the other.
constexpr std::size_t kMostBeside = 24;

/// How much of `at`, from its middle, a room of `half` holds: all in its box,
/// nothing a tenth of its size past it (`heldBy` in scene.slang).
float heldBy(const Way& at, const Way& half) noexcept {
    float past = 0;
    for (std::size_t axis = 0; axis < 3; ++axis) {
        past = std::max(past, (std::abs(at[axis]) - half[axis]) / (0.1F * half[axis]));
    }
    return std::clamp(1 - past, 0.0F, 1.0F);
}

/// `way` in a room's `axes`.
Way turnedInto(const std::array<Way, 3>& axes, const Way& way) noexcept {
    return {dot(way, axes[0]), dot(way, axes[1]), dot(way, axes[2])};
}

/// How far along `along` a box of `half` is left from `at`, both from its middle
/// and in its axes.
float wallAlong(const Way& at, const Way& along, const Way& half) noexcept {
    float wall = 1e30F;
    for (std::size_t axis = 0; axis < 3; ++axis) {
        if (std::abs(along[axis]) > 1e-5F) {
            wall = std::min(wall, ((along[axis] < 0 ? -half[axis] : half[axis]) - at[axis]) / along[axis]);
        }
    }
    return std::max(wall, 0.0F);
}

/// What the rooms `beside` show of `way`, which leaves the last one at `from`,
/// going on from each into the next that holds the place it is left at; and what
/// of it none of them ends.
std::array<float, 4> goingOn(std::span<const Beside> beside, Way from, const Way& way) noexcept {
    std::array<float, 4> made{0, 0, 0, 1};
    std::uint32_t left = (std::uint32_t{1} << beside.size()) - 1;
    while (left != 0 && made[3] > 0.004F) {
        float holds = 0;
        std::size_t into = 0;
        for (std::size_t room = 0; room < beside.size(); ++room) {
            if ((left >> room & 1U) == 0) {
                continue;
            }
            const Way kFrom = {
                from[0] - beside[room].middle[0], from[1] - beside[room].middle[1], from[2] - beside[room].middle[2]};
            const float kHolds = heldBy(turnedInto(beside[room].axes, kFrom), beside[room].half);
            if (kHolds > holds) {
                holds = kHolds;
                into = room;
            }
        }
        if (!(holds > 0)) {
            break;
        }
        left &= ~(std::uint32_t{1} << into);
        const Beside& kRoom = beside[into];
        Way at =
            turnedInto(kRoom.axes, {from[0] - kRoom.middle[0], from[1] - kRoom.middle[1], from[2] - kRoom.middle[2]});
        for (std::size_t axis = 0; axis < 3; ++axis) {
            at[axis] = std::clamp(at[axis], -kRoom.half[axis], kRoom.half[axis]);
        }
        const Way kOnward = turnedInto(kRoom.axes, way);
        const float kWall = wallAlong(at, kOnward, kRoom.half);
        const std::array<float, 4> kSeen = shownAlong(
            *kRoom.outlook, {at[0] + (kOnward[0] * kWall), at[1] + (kOnward[1] * kWall), at[2] + (kOnward[2] * kWall)});
        for (std::size_t channel = 0; channel < 3; ++channel) {
            made[channel] += made[3] * holds * kRoom.intensity * kSeen[channel];
            from[channel] += way[channel] * kWall;
        }
        made[3] *= 1 - (holds * std::min(kSeen[3], 1.0F));
    }
    return made;
}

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

namespace {

/// The rooms a way may go on into from the one at `at`, whose middle the rooms
/// `about` hold and whose picture has those `taken` in: none that stands in
/// another, as a coach in a tunnel, which the other's picture does not have.
std::vector<Beside> besideOf(const render_scene::SceneFrame& frame,
                             std::span<const ShownPicture> shown,
                             std::size_t at,
                             const std::map<std::uint64_t, Outlook>& known,
                             std::span<const About> about,
                             std::span<const std::size_t> taken) {
    std::vector<Beside> made;
    const auto kFrom = [&frame](std::size_t room, std::size_t from) {
        const std::array<float, 3>& kPlace = frame.probes[room].position;
        const std::array<float, 3>& kOther = frame.probes[from].position;
        return Way{kPlace[0] - kOther[0], kPlace[1] - kOther[1], kPlace[2] - kOther[2]};
    };
    const auto kReach = [](const render_scene::SceneProbe& probe) {
        return std::sqrt(dot(probe.half, probe.half));
    };
    // Those a row of rooms may lead to: each touches one before it.
    std::vector<std::size_t> row{at};
    for (std::size_t done = 0; done < row.size() && made.size() < kMostBeside; ++done) {
        for (std::size_t next = 0; next < frame.probes.size() && made.size() < kMostBeside; ++next) {
            const render_scene::SceneProbe& kNext = frame.probes[next];
            const Way kTo = kFrom(next, row[done]);
            const float kNear = 1.1F * (kReach(kNext) + kReach(frame.probes[row[done]]));
            if (dot(kTo, kTo) > kNear * kNear || std::ranges::contains(row, next) ||
                std::ranges::contains(taken, next)) {
                continue;
            }
            const auto kKnown = known.find(shown[next].picture);
            if (kKnown == known.end()) {
                continue;
            }
            bool within = false;
            for (std::size_t other = next + 1; other < frame.probes.size() && !within; ++other) {
                within = known.contains(shown[other].picture) &&
                         heldBy(turnedInto(render_scene::axesOf(frame.probes[other]), kFrom(next, other)),
                                frame.probes[other].half) > 0;
            }
            if (within) {
                continue;
            }
            row.push_back(next);
            // What holds the room's middle is asked before.
            if (!std::ranges::contains(about, next, &About::room)) {
                made.push_back(Beside{.outlook = &kKnown->second,
                                      .axes = render_scene::axesOf(kNext),
                                      .middle = kFrom(next, at),
                                      .half = kNext.half,
                                      .intensity = shown[next].intensity});
            }
        }
    }
    return made;
}

} // namespace

PastWindows pastWindows(const render_scene::SceneFrame& frame,
                        std::span<const ShownPicture> shown,
                        std::size_t at,
                        const std::map<std::uint64_t, Outlook>& known,
                        const FrameBlock& block) {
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
                   .room = next,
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
    const std::vector<Beside> kBeside = besideOf(frame, shown, at, known, std::span{about}.first(count), kTaken);
    // Where a way leaves the room, and the ones that hold its middle.
    const auto kLeft = [&](const Way& way, const Way& own) {
        float wall = wallAlong({}, own, kRoom.half);
        for (const About& kNext : std::span{about}.first(count)) {
            wall = std::max(wall, wallAlong(kNext.at, turnedInto(kNext.axes, way), kNext.half));
        }
        return Way{way[0] * wall, way[1] * wall, way[2] * wall};
    };
    float whole = 0;
    float open = 0;
    const Outside kOutside{frame, block};
    // Every second cell each way, half as many again as a window takes.
    constexpr std::size_t kAsked = kOutlookSide / 2;
    // Three degrees, a tunnel's mouth from some 90 m.
    constexpr std::size_t kFiner = 8;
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
                const auto kTurned = [&kAxes](const Way& own) {
                    Way turned{};
                    for (std::size_t axis = 0; axis < 3; ++axis) {
                        for (std::size_t of = 0; of < 3; ++of) {
                            turned[axis] += kAxes[of][axis] * own[of];
                        }
                    }
                    return turned;
                };
                const Way way = kTurned(kWay);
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
                if (!kBeside.empty()) {
                    // By finer ways: the far end of a row of rooms is small.
                    std::array<float, 4> further{};
                    float shares = 0;
                    for (std::size_t part = 0; part < kFiner * kFiner; ++part) {
                        const std::size_t kColumn = (column * kFiner) + (part % kFiner);
                        const std::size_t kRow = (row * kFiner) + (part / kFiner);
                        const Way kOwnWay = wayOf(face, kColumn, kRow, kAsked * kFiner);
                        const float kShare =
                            1 -
                            std::min(kOwn->second.ways[(((face * kOutlookSide) + (kRow * 2 / kFiner)) * kOutlookSide) +
                                                       (kColumn * 2 / kFiner)][3],
                                     1.0F);
                        if (!(kShare > 0)) {
                            continue;
                        }
                        const Way kFine = kTurned(kOwnWay);
                        const std::array<float, 4> kOn = goingOn(kBeside, kLeft(kFine, kOwnWay), kFine);
                        for (std::size_t channel = 0; channel < 4; ++channel) {
                            further[channel] += kShare * kOn[channel];
                        }
                        shares += kShare;
                    }
                    for (std::size_t channel = 0; channel < 3; ++channel) {
                        made.rooms[channel] += left * further[channel] / shares;
                    }
                    left *= further[3] / shares;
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

void landInto(FrameBlock& block) noexcept {
    // Without a picture the ground's light is that of all that lies below.
    const bool kPictured = block.environment[3] > 0.5F;
    for (std::size_t channel = 0; channel < 3; ++channel) {
        const auto kTerm = [&](std::size_t term) {
            return block.irradiance[term][channel];
        };
        const float kLooks =
            std::max((kTerm(0) * kEven) + (kTerm(1) * kAlong) - (kTerm(6) * 0.315392F) - (kTerm(8) * 0.546274F), 0.0F);
        block.land[channel] =
            block.below[channel] + (kPictured ? kLand[channel] * ((block.sky[channel] * kLooks) + block.above[channel])
                                              : block.ground[channel]);
        block.landInSun[channel] = kPictured ? kLand[channel] * block.sun[channel] / std::numbers::pi_v<float> : 0;
    }
}

} // namespace rawframe::render_scene_gpu
