// What a place sees, held to rays that ask every face, and to a window's
// share of a wall as geometry gives it.

#include "rawframe/base/sha256.h"
#include "rawframe/light_volume/document.h"
#include "rawframe/light_volume/errors.h"
#include "rawframe/light_volume/packed.h"
#include "rawframe/light_volume/seen.h"
#include "rawframe/light_volume/sharing.h"
#include "rawframe/light_volume/trace.h"
#include "rawframe/light_volume/volume.h"
#include "rawframe/test/test.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <numbers>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace rawframe;
using namespace rawframe::light_volume;

namespace {

/// Numbers from nought to one, the same every run.
struct Numbers {
    std::uint32_t state = 7;

    float next() {
        state = (state * 1664525U) + 1013904223U;
        return static_cast<float>(state >> 8U) / 16777216.0F;
    }
    float between(float low, float high) {
        return low + ((high - low) * next());
    }
    Vector3 place(float half) {
        return {((next() * 2) - 1) * half, ((next() * 2) - 1) * half, ((next() * 2) - 1) * half};
    }
};

/// A flat side from `corner` along `across` and `up`, its front the way their
/// cross product points.
void side(std::vector<Face>& faces, const Vector3& corner, const Vector3& across, const Vector3& up) {
    const auto kPlus = [](const Vector3& a, const Vector3& b) {
        return Vector3{a[0] + b[0], a[1] + b[1], a[2] + b[2]};
    };
    const Vector3 kFar = kPlus(kPlus(corner, across), up);
    faces.push_back({{corner, kPlus(corner, across), kFar}});
    faces.push_back({{corner, kFar, kPlus(corner, up)}});
}

/// A room four meters wide each way round the origin, seen from within, with
/// a window of two by two in the middle of its wall at +X.
std::vector<Face> room() {
    std::vector<Face> faces;
    side(faces, {-2, -2, -2}, {0, 0, 4}, {4, 0, 0}); // the floor
    side(faces, {-2, 2, -2}, {4, 0, 0}, {0, 0, 4});  // the ceiling
    side(faces, {-2, -2, -2}, {0, 4, 0}, {0, 0, 4}); // -X
    side(faces, {-2, -2, -2}, {4, 0, 0}, {0, 4, 0}); // -Z
    side(faces, {-2, -2, 2}, {0, 4, 0}, {4, 0, 0});  // +Z
    side(faces, {2, -2, -2}, {0, 0, 4}, {0, 1, 0});  // +X, round its window
    side(faces, {2, 1, -2}, {0, 0, 4}, {0, 1, 0});
    side(faces, {2, -1, -2}, {0, 0, 1}, {0, 2, 0});
    side(faces, {2, -1, 1}, {0, 0, 1}, {0, 2, 0});
    return faces;
}

/// All that comes to `seen` from outside, of what an open place gets.
double outsideOf(const Seen& seen) {
    double all = 0;
    for (std::size_t way = 0; way < kWays; ++way) {
        all += seen.outside.at(way) / 255.0 * ways().at(way).share;
    }
    return all;
}

} // namespace

RAWFRAME_TEST(ARayMeetsWhatAskingEveryFaceFinds) {
    Numbers numbers;
    std::vector<Face> faces;
    for (int at = 0; at < 600; ++at) {
        const Vector3 kMiddle = numbers.place(10);
        Face face;
        for (Vector3& corner : face.corners) {
            const Vector3 kOff = numbers.place(2);
            corner = {kMiddle[0] + kOff[0], kMiddle[1] + kOff[1], kMiddle[2] + kOff[2]};
        }
        faces.push_back(face);
    }
    const Tracer kTracer{faces};
    int met = 0;
    int wrong = 0;
    for (int at = 0; at < 2000; ++at) {
        const Vector3 kFrom = numbers.place(12);
        const Vector3 kWay = numbers.place(1);
        std::optional<Meeting> nearest;
        for (std::uint32_t each = 0; each < faces.size(); ++each) {
            auto one = Tracer{std::span{faces}.subspan(each, 1)}.met(kFrom, kWay, nearest ? nearest->along : 100.0F);
            if (one.has_value()) {
                nearest = Meeting{.along = one->along, .face = each, .back = one->back};
            }
        }
        const auto kMet = kTracer.met(kFrom, kWay, 100);
        met += kMet.has_value() ? 1 : 0;
        wrong += kMet.has_value() != nearest.has_value() ||
                         (kMet.has_value() &&
                          (kMet->face != nearest->face || kMet->along != nearest->along || kMet->back != nearest->back))
                     ? 1
                     : 0;
    }
    std::printf("%d of 2000 rays met a face\n", met);
    RAWFRAME_EXPECT(met > 200 && wrong == 0);
}

RAWFRAME_TEST(APlaceInARoomSeesTheOutsideByItsWindow) {
    std::vector<Face> faces = room();
    const Seen kMiddle = seenFrom(Tracer{faces}, {}, {0, 0, 0}, 8);
    // A square of two by two from two meters off, by its solid angle.
    const double kWindow = 4 * std::asin(1.0 / 5) / (4 * std::numbers::pi);
    std::printf("the middle sees %.4f of the outside, %.4f by its window\n", outsideOf(kMiddle), kWindow);
    RAWFRAME_EXPECT(std::abs(outsideOf(kMiddle) - kWindow) < kWindow * 0.05);
    RAWFRAME_EXPECT(kMiddle.outside.at(wayOf({-1, 0, 0})) == 0 && kMiddle.backs == 0);
    // Two meters to the wall behind.
    RAWFRAME_EXPECT(std::abs((kMiddle.distance.at(wayOf({-1, 0.1F, 0.1F})) * 8 / 255.0) - 2) < 0.2);
    // Outside the room all it sees of it are backs, and glass in the window
    // takes its part.
    RAWFRAME_EXPECT(seenFrom(Tracer{faces}, {}, {-3, 0, 0}, 8).backs > 60);
    std::vector<Skin> skins(faces.size());
    side(faces, {2, -1, -1}, {0, 0, 2}, {0, 2, 0});
    skins.resize(faces.size(), {.through = 0.5F});
    const Seen kGlazed = seenFrom(Tracer{faces}, skins, {0, 0, 0}, 8);
    RAWFRAME_EXPECT(std::abs(outsideOf(kGlazed) - (outsideOf(kMiddle) / 2)) < 0.001);
}

RAWFRAME_TEST(ARoomIsLitByItsWindowAndNotThroughItsWalls) {
    // The room, and a shell round it that leaves nine centimeters of wall.
    std::vector<Face> faces = room();
    const std::size_t kInside = faces.size();
    for (std::size_t at = 0; at < kInside; ++at) {
        Face out = faces[at];
        for (Vector3& corner : out.corners) {
            for (float& each : corner) {
                each = std::abs(each) == 2 ? each * (2.09F / 2) : each;
            }
        }
        std::swap(out.corners[1], out.corners[2]);
        faces.push_back(out);
    }
    const Tracer kTracer{faces};
    // A sky brighter overhead, over dark ground.
    const auto kOutside = [](const Vector3& way) {
        const float kLight = way[1] > 0 ? 1 + (way[1] / 2) : 0.25F;
        return Vector3{kLight, kLight / 2, 0};
    };
    const Volume kVolume = volumeOf(kTracer, {}, {2, 2, 2}, 0.5F);
    RAWFRAME_EXPECT(kVolume.seen.size() == 729);
    std::vector<Terms> terms;
    for (const Seen& each : kVolume.seen) {
        terms.push_back(litBy(each, kOutside));
    }
    // Against what comes to the very point by some thousand rays, over three
    // sides of the room: their light on the whole.
    struct Side {
        std::string_view name;
        Vector3 normal;
        std::array<std::size_t, 2> along;
        double least = 0;
    };
    const std::array<Side, 4> kSides = {Side{"floor", {0, 1, 0}, {0, 2}, 0.01},
                                        Side{"back", {1, 0, 0}, {1, 2}, 0.01},
                                        Side{"side", {0, 0, 1}, {0, 1}, 0.01},
                                        Side{"round the window", {-1, 0, 0}, {1, 2}, 0}};
    for (const Side& kSide : kSides) {
        double ours = 0;
        double truth = 0;
        for (int at = 0; at < 49; ++at) {
            Vector3 point = {-kSide.normal[0] * 1.999F, -kSide.normal[1] * 1.999F, -kSide.normal[2] * 1.999F};
            point.at(kSide.along[0]) = (static_cast<float>(at % 7) - 3) * 0.6F;
            point.at(kSide.along[1]) = (static_cast<float>(at / 7) - 3) * 0.6F;
            if (kSide.normal[0] < 0 && std::max(std::abs(point[1]), std::abs(point[2])) < 1.1F) {
                continue;
            }
            const Vector3 kOurs = lightAt(kVolume, terms, point, kSide.normal);
            RAWFRAME_EXPECT(std::abs(kOurs[1] - (kOurs[0] / 2)) < 1e-4F && kOurs[2] == 0);
            ours += kOurs[0] / 49;
            constexpr int kRays = 2000;
            for (int ray = 0; ray < kRays; ++ray) {
                const float kUp = 1 - ((2 * (static_cast<float>(ray) + 0.5F)) / kRays);
                const double kRound = 10.166407384630519 * ray;
                const float kFlat = std::sqrt(1 - (kUp * kUp));
                const Vector3 kWay = {
                    static_cast<float>(std::cos(kRound)) * kFlat, kUp, static_cast<float>(std::sin(kRound)) * kFlat};
                const float kCosine =
                    (kWay[0] * kSide.normal[0]) + (kWay[1] * kSide.normal[1]) + (kWay[2] * kSide.normal[2]);
                if (kCosine > 0 && !kTracer.met(point, kWay, 1000).has_value()) {
                    truth += 4.0 * kCosine * kOutside(kWay)[0] / kRays / 49;
                }
            }
        }
        std::printf("%.*s: %.4f, by rays %.4f\n", static_cast<int>(kSide.name.size()), kSide.name.data(), ours, truth);
        RAWFRAME_EXPECT(truth >= kSide.least && std::abs(ours - truth) < (truth * 0.08) + 0.0005);
    }
    // Cooked and read again, and refused when a byte is missing.
    std::vector<std::byte> bytes = bytesOf(kVolume);
    // The same bytes from every compiler, or a game cooks otherwise on one.
    base::Sha256 digest;
    digest.update(bytes);
    std::string pinned;
    for (const std::byte kByte : digest.finish()) {
        constexpr std::string_view kDigits = "0123456789abcdef";
        pinned += kDigits[std::to_integer<std::size_t>(kByte) >> 4];
        pinned += kDigits[std::to_integer<std::size_t>(kByte) & 15];
    }
    std::printf("the room's bytes: %s\n", pinned.c_str());
    RAWFRAME_EXPECT(pinned == "d0c17b46fbad2ea1dd66291685666c6d6b1db5d94eda3063f8600a51d2adf903");
    const auto kRead = volumeFrom(bytes);
    RAWFRAME_EXPECT(kRead.has_value() && *kRead == kVolume);
    bytes.pop_back();
    const auto kShort = volumeFrom(bytes);
    RAWFRAME_EXPECT(!kShort.has_value() && kShort.error().code() == code(LightVolumeError::BadPacked));
}

RAWFRAME_TEST(APartitionKeepsTheNextRoomsLightOut) {
    // The room cut in two between two rows of its places, by a wall of nine
    // centimeters and by a sheet without a back, with the window in the one
    // half: a point of the dark one before the partition has lit places
    // round it, which what stands before them leaves out.
    const Vector3 kHalf = {2, 2, 2};
    constexpr float kDark = 0.2F;
    for (const bool kSheet : {false, true}) {
        const float kLit = kSheet ? kDark : 0.29F;
        std::vector<Face> faces = room();
        std::vector<Skin> skins(faces.size());
        side(faces, {kLit, -2, -2}, {0, 4, 0}, {0, 0, 4});
        if (!kSheet) {
            side(faces, {kDark, -2, -2}, {0, 0, 4}, {0, 4, 0});
        }
        skins.resize(faces.size(), {.sheet = kSheet});
        const Volume kVolume = volumeOf(Tracer{faces}, skins, kHalf, 0.5F);
        std::vector<Terms> terms;
        for (const Seen& each : kVolume.seen) {
            terms.push_back(litBy(each, [](const Vector3&) {
                return Vector3{1, 1, 1};
            }));
        }
        float lit = 0;
        float back = 0;
        float foot = 0;
        for (int at = 0; at < 81; ++at) {
            const float kUp = static_cast<float>((at % 9) - 4) * 0.45F;
            const float kAlong = static_cast<float>((at / 9) - 4) * 0.45F;
            lit += lightAt(kVolume, terms, {kLit, kUp, kAlong}, {1, 0, 0})[0] / 81;
            back = std::max(back, lightAt(kVolume, terms, {kDark, kUp, kAlong}, {-1, 0, 0})[0]);
            foot = std::max(foot, lightAt(kVolume, terms, {0.15F, -2, kAlong}, {0, 1, 0})[0]);
        }
        std::printf("%s: lit %.4f, its back at most %.4f, the floor at its foot %.4f\n",
                    kSheet ? "a sheet" : "a wall",
                    static_cast<double>(lit),
                    static_cast<double>(back),
                    static_cast<double>(foot));
        // A sheet keeps less off the floor at its foot, some ten centimeters
        // wide: the lit places round it are only a little behind it.
        RAWFRAME_EXPECT(lit > 0.05F && back < lit * 0.01F && foot < lit * (kSheet ? 0.1F : 0.01F));
    }
}

RAWFRAME_TEST(WhatStandsOutsideARoomOfOneSheetGivesItNothing) {
    // The room shut, its walls without thickness, in a box that reaches a
    // meter past them, as a tunnel's box is square round its bore.
    std::vector<Face> faces = room();
    side(faces, {2, -1, -1}, {0, 0, 2}, {0, 2, 0});
    const Volume kVolume = volumeOf(Tracer{faces}, {}, {3, 3, 3}, 1);
    std::vector<Terms> terms;
    for (const Seen& each : kVolume.seen) {
        terms.push_back(litBy(each, [](const Vector3&) {
            return Vector3{1, 1, 1};
        }));
    }
    float most = 0;
    for (int at = 0; at < 400; ++at) {
        const Vector3 kPoint = {
            (static_cast<float>(at % 20) - 9.5F) * 0.2F, -1.999F, (static_cast<float>(at / 20) - 9.5F) * 0.2F};
        most = std::max(most, lightAt(kVolume, terms, kPoint, {0, 1, 0})[0]);
    }
    std::printf("of the light outside a shut room takes %.7f at most\n", static_cast<double>(most));
    RAWFRAME_EXPECT(most < 1e-5F);
}

RAWFRAME_TEST(ABackFarOutsideAWindowBlindsNoPlace) {
    // A great side three meters before the window hides as much whichever way
    // it is turned, so the window's sill takes as much from either.
    std::array<std::array<float, 40>, 2> lit{};
    for (std::size_t turned = 0; turned < 2; ++turned) {
        std::vector<Face> faces = room();
        turned == 0 ? side(faces, {5, -2, -6}, {0, 0, 12}, {0, 3, 0}) : side(faces, {5, -2, -6}, {0, 3, 0}, {0, 0, 12});
        const Volume kVolume = volumeOf(Tracer{faces}, {}, {2, 2, 2}, 0.5F);
        std::vector<Terms> terms;
        for (const Seen& each : kVolume.seen) {
            terms.push_back(litBy(each, [](const Vector3&) {
                return Vector3{1, 1, 1};
            }));
        }
        for (std::size_t at = 0; at < 40; ++at) {
            const Vector3 kSill = {at < 20 ? 1.7F : 1.9F, -0.95F, (static_cast<float>(at % 20) - 9.5F) * 0.1F};
            lit.at(turned).at(at) = lightAt(kVolume, terms, kSill, {0, 1, 0})[0];
        }
    }
    float apart = 0;
    float most = 0;
    for (std::size_t at = 0; at < 40; ++at) {
        apart = std::max(apart, std::abs(lit[0].at(at) - lit[1].at(at)));
        most = std::max(most, lit[0].at(at));
    }
    std::printf("of the light outside the sill takes %.4f at most, %.4f apart\n",
                static_cast<double>(most),
                static_cast<double>(apart));
    RAWFRAME_EXPECT(most > 0.05F && apart < 1e-6F);
}

RAWFRAME_TEST(AVolumesDocumentSaysWhatStandsInIt) {
    const auto kRead = parseDocument("volume 1\n"
                                     "box 1.4 1.2 9.6  # a coach\n"
                                     "apart 0.5\n"
                                     "mesh coach.glb\n"
                                     "mesh chair.glb 0.6 -1.1 -3 90\n"
                                     "sheet curtain.glb 1.3 0 2\n"
                                     "clear window 0.85\n");
    const Document kSaid = {.half = {1.4, 1.2, 9.6},
                            .apart = 0.5,
                            .meshes = {{.mesh = "coach.glb"},
                                       {.mesh = "chair.glb", .at = {0.6, -1.1, -3}, .turn = 90},
                                       {.mesh = "curtain.glb", .at = {1.3, 0, 2}, .sheet = true}},
                            .clear = {{.material = "window", .share = 0.85}}};
    RAWFRAME_EXPECT(kRead.has_value() && *kRead == kSaid);
    const auto kRefusedAt = [](std::string_view text, std::string_view line) {
        const auto kWrong = parseDocument(text);
        return !kWrong.has_value() && kWrong.error().code() == code(LightVolumeError::BadSource) &&
               kWrong.error().description().starts_with("light volume line " + std::string{line} + ":");
    };
    RAWFRAME_EXPECT(kRefusedAt("", "1") && kRefusedAt("volume 2\n", "1"));
    RAWFRAME_EXPECT(kRefusedAt("volume 1\nbox 1 1\n", "2") && kRefusedAt("volume 1\nbox 1 nan 1\n", "2") &&
                    kRefusedAt("volume 1\nbox 1 1 1\nbox 1 1 1\n", "3"));
    RAWFRAME_EXPECT(kRefusedAt("volume 1\napart 0\n", "2") && kRefusedAt("volume 1\nmesh a 1 2\n", "2") &&
                    kRefusedAt("volume 1\nclear a 2\n", "2") && kRefusedAt("volume 1\nsun 1\n", "2"));
    // Whole but for its box, and one of more places than a volume has.
    RAWFRAME_EXPECT(kRefusedAt("volume 1\napart 1\nmesh a", "3") &&
                    kRefusedAt("volume 1\nbox 100 100 100\napart 0.1\nmesh a", "4"));
}

namespace {

Box boxAt(const Vector3& middle, const Vector3& half, float turned) {
    const float kSine = std::sin(turned);
    const float kCosine = std::cos(turned);
    return {.middle = middle, .half = half, .axes = {{{kCosine, 0, -kSine}, {0, 1, 0}, {kSine, 0, kCosine}}}};
}

/// What the sharing out of `thing` says less what many places of it say: each
/// is in the rooms that hold it, takes the first, and that one's light the next
/// it stands in, which `inside` says by how the rooms were laid, the thing
/// itself nought. The most and the mean over what each room has of a stretch,
/// and the most that a level's shares miss one by.
template <typename Inside>
std::array<float, 3> missedBy(const Box& thing, std::span<const Box> rooms, std::size_t points, const Inside& inside) {
    const Sharing kSharing{thing, rooms, points};
    std::array<float, 3> missed{};
    const std::size_t kLong = static_cast<std::size_t>(std::ranges::max_element(thing.half) - thing.half.begin());
    constexpr int kAcross = 8;
    for (std::size_t point = 0; point < points; ++point) {
        const float kStretch = 2 * thing.half.at(kLong) / static_cast<float>(points - 1);
        const float kOn = (static_cast<float>(point) * kStretch) - thing.half.at(kLong);
        const float kFrom = std::max(kOn - (kStretch / 2), -thing.half.at(kLong));
        const float kTo = std::min(kOn + (kStretch / 2), thing.half.at(kLong));
        std::vector<float> counted(rooms.size() + 1, 0);
        for (int place = 0; place < kAcross * kAcross * kAcross; ++place) {
            const std::array<int, 3> kCell = {place % kAcross, (place / kAcross) % kAcross, place / kAcross / kAcross};
            Vector3 at = thing.middle;
            for (std::size_t axis = 0; axis < 3; ++axis) {
                const float kPart = (static_cast<float>(kCell.at(axis)) + 0.5F) / kAcross;
                const float kAlong =
                    axis == kLong ? kFrom + (kPart * (kTo - kFrom)) : ((2 * kPart) - 1) * thing.half.at(axis);
                for (std::size_t each = 0; each < 3; ++each) {
                    at.at(each) += thing.axes.at(axis).at(each) * kAlong;
                }
            }
            std::vector<float> weights(rooms.size() + 1, 0);
            weights[0] = 1.0F / (kAcross * kAcross * kAcross);
            for (std::size_t from = 0; from <= rooms.size(); ++from) {
                float left = 1;
                for (std::size_t room = from; room < rooms.size(); ++room) {
                    const Box kPoint{.middle = at, .half = {1e-4F, 1e-4F, 1e-4F}, .axes = thing.axes};
                    const float kShare = shareIn(kPoint, rooms[room]) > 0.5F && inside(from, room) ? left : 0;
                    left -= kShare;
                    weights[room + 1] += weights[from] * kShare;
                }
                counted[from] += weights[from];
            }
        }
        float whole = kSharing.open(point);
        for (std::size_t room = 0; room < rooms.size(); ++room) {
            const float kOff = std::abs(kSharing.reaches(point, room) - counted[room + 1]);
            missed[0] = std::max(missed[0], kOff);
            missed[1] += kOff / static_cast<float>(points * rooms.size());
            whole += kSharing.first(point, room);
            float level = kSharing.openBeyond(point, room);
            for (std::size_t next = room + 1; next < rooms.size(); ++next) {
                level += kSharing.beyond(point, room, next);
            }
            missed[2] = std::max(missed[2], std::abs(level - 1));
        }
        missed[2] = std::max(missed[2], std::abs(whole - 1));
    }
    return missed;
}

/// `count` rooms of a tunnel along Z, each as long as `half` says twice over,
/// lapping over each other by a tenth.
std::vector<Box> tunnel(std::size_t count, const Vector3& half, float turned) {
    std::vector<Box> rooms;
    for (std::size_t room = 0; room < count; ++room) {
        const float kAlong = (static_cast<float>(room) - (static_cast<float>(count - 1) / 2)) * 1.8F * half[2];
        rooms.push_back(boxAt({std::sin(turned) * kAlong, 0, std::cos(turned) * kAlong}, half, turned));
    }
    return rooms;
}

} // namespace

RAWFRAME_TEST(EachStretchOfAThingIsInTheRoomsItsPlacesAreIn) {
    // A coach with its middle at the joint of two rooms of a tunnel, and a
    // table's room in it there: no sky comes in at the joint.
    std::vector<Box> rooms = tunnel(4, {7, 6, 13}, 0);
    const Box kCoach = boxAt({0, 0, 0}, {1.4F, 1.3F, 9}, 0);
    rooms.insert(rooms.begin(), kCoach);
    const Sharing kTable{boxAt({0, 0, 0}, {1.3F, 1.2F, 1.5F}, 0), rooms, 5};
    // Two rooms that lap over each other, and a stretch half without both.
    const std::vector<Box> kLapped = {boxAt({-1, 0, 0}, {1, 1, 4}, 0), boxAt({-1, 0, 1}, {1, 1, 4}, 0)};
    const Sharing kHalf{boxAt({0, 0, 0}, {1, 1, 2}, 0), kLapped, 3};
    // A long train through a short room.
    const std::vector<Box> kGate = {boxAt({0, 0, 0}, {1.6F, 1.6F, 1.5F}, 0)};
    const Sharing kTrain{boxAt({0, 0, 0}, {1.4F, 1.3F, 9}, 0), kGate, 13};
    std::printf(
        "a table at a joint has %.3f of the sky beyond its coach; half without two rooms %.3f; a train in a short "
        "room %.3f\n",
        static_cast<double>(kTable.openBeyond(2, 0)),
        static_cast<double>(kHalf.open(1)),
        static_cast<double>(kTrain.open(6)));
    RAWFRAME_EXPECT(kTable.first(2, 0) > 0.99F && kTable.openBeyond(2, 0) < 0.01F &&
                    std::abs(kHalf.open(1) - 0.5F) < 0.02F && kTrain.open(6) < 0.01F);

    // An underground's train, three quarters as wide as its tunnel, six of its
    // twenty meters in: no neighbor of it. One wider yet says so itself.
    const std::vector<Box> kDeep = {boxAt({0, 0, 13}, {2, 2, 13}, 0)};
    const Sharing kNose{boxAt({0, 0, -4}, {1.5F, 1.5F, 10}, 0), kDeep, 11};
    Box wider = boxAt({0, 0, -4}, {1.95F, 1.95F, 10}, 0);
    wider.priority = 1;
    const Sharing kWider{wider, kDeep, 11};
    std::printf("the nose of a train that fills its tunnel has %.3f of the sky, a wider one's %.3f, its tail %.3f\n",
                static_cast<double>(kNose.open(10)),
                static_cast<double>(kWider.open(10)),
                static_cast<double>(kNose.open(0)));
    RAWFRAME_EXPECT(kNose.open(10) < 0.01F && kWider.open(10) < 0.01F && kNose.open(0) > 0.99F);

    // Any arrangement beside a count of many places.
    Numbers numbers;
    std::array<float, 3> most{};
    for (int each = 0; each < 200; ++each) {
        const float kTurned = numbers.between(-0.6F, 0.6F);
        // A tunnel's rooms stand in none of each other, a thing in them all.
        const Vector3 kBore = {numbers.between(3, 8), numbers.between(3, 8), numbers.between(9, 16)};
        rooms = tunnel(3, kBore, kTurned);
        std::size_t moving = 1;
        Box thing = boxAt({numbers.between(-3, 3), numbers.between(-1, 1), numbers.between(-40, 40)},
                          {1.4F, 1.3F, numbers.between(4, 10)},
                          kTurned + numbers.between(-0.1F, 0.1F));
        if (each % 2 == 1) {
            // One that fills it, on the tunnel's own line.
            thing = boxAt({0, 0, 0}, {0.8F * kBore[0], 0.8F * kBore[1], thing.half[2]}, kTurned);
            const float kAlong = numbers.between(-40, 40);
            thing.middle = {std::sin(kTurned) * kAlong, 0, std::cos(kTurned) * kAlong};
        }
        if (each % 3 == 1) {
            rooms.insert(rooms.begin(), thing);
            moving = 2;
            const float kAlong = numbers.between(-0.8F, 0.8F) * thing.half[2];
            for (std::size_t axis = 0; axis < 3; ++axis) {
                thing.middle.at(axis) += thing.axes[2].at(axis) * kAlong;
            }
            thing.half = {0.9F * thing.half[0], 0.9F * thing.half[1], thing.half[2] * 0.15F};
        } else if (each % 3 == 2) {
            // Boxes anyhow, each said to stand in those after it.
            rooms.clear();
            thing.priority = 5;
            moving = 5;
            for (float larger = 1; larger < 5; ++larger) {
                rooms.push_back(
                    boxAt({numbers.between(-8, 8), numbers.between(-3, 3), numbers.between(-8, 8)},
                          {numbers.between(1, 2 * larger), numbers.between(1, 6), numbers.between(1, 2 * larger)},
                          numbers.between(-1.5F, 1.5F)));
                rooms.back().priority = 5 - static_cast<std::uint32_t>(larger);
            }
        }
        const std::array<float, 3> kMissed =
            missedBy(thing, rooms, 9, [moving](std::size_t from, std::size_t /*room*/) {
                return from < moving;
            });
        for (std::size_t which = 0; which < most.size(); ++which) {
            most.at(which) = std::max(most.at(which), kMissed.at(which));
        }
    }
    std::printf("beside many places: off by %.3f at most, %.4f on the mean at most, a level's shares by %.6f\n",
                static_cast<double>(most[0]),
                static_cast<double>(most[1]),
                static_cast<double>(most[2]));
    RAWFRAME_EXPECT(most[0] < 0.2F && most[1] < 0.03F && most[2] < 1e-4F);
}
