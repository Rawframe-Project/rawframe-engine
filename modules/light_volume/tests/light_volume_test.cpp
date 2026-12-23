// What a place sees, held to rays that ask every face, and to a window's
// share of a wall as geometry gives it.

#include "rawframe/base/sha256.h"
#include "rawframe/light_volume/document.h"
#include "rawframe/light_volume/errors.h"
#include "rawframe/light_volume/packed.h"
#include "rawframe/light_volume/seen.h"
#include "rawframe/light_volume/trace.h"
#include "rawframe/light_volume/volume.h"
#include "rawframe/test/test.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <numbers>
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
    RAWFRAME_EXPECT(pinned == "acaa44a4659e62b727b8b6126202307125eff0ae79c3e50c41ad084e0f3ca27c");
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
    // And what stands out there is told from what stands in the room.
    int wrong = 0;
    for (std::size_t at = 0; at < kVolume.seen.size(); ++at) {
        const Vector3 kPlace = placeOf(kVolume, at);
        const bool kOut = std::ranges::any_of(kPlace, [](float along) {
            return std::abs(along) > 2;
        });
        wrong += standsOutside(kVolume.seen[at]) != kOut ? 1 : 0;
    }
    RAWFRAME_EXPECT(wrong == 0);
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
        RAWFRAME_EXPECT(std::ranges::none_of(kVolume.seen, standsOutside));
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
