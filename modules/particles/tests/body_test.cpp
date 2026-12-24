// Particles that make one body: each knows where it is across it, wherever
// the body is and however it bends, and one that moves a little moves the
// others' places in it a little.

#include "../src/body.h"
#include "rawframe/test/test.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <vector>

using namespace rawframe;
using namespace rawframe::particles;

namespace {

/// A plume along +X that bends up, a tube two meters about its middle,
/// thirty rings of twelve puffs and one inside.
std::vector<BodyPoint> plume(float opacity, std::array<float, 3> at = {}) {
    std::vector<BodyPoint> made;
    for (int ring = 0; ring < 30; ++ring) {
        const float kThrough = static_cast<float>(ring) / 29;
        const float kAlong = kThrough * 30;
        const float kUp = kThrough * kThrough * 6;
        for (int around = 0; around < 13; ++around) {
            const float kAngle = static_cast<float>(around) * 0.5235988F;
            const float kOut = around < 12 ? 2.0F : 0.0F;
            made.push_back(
                {.place = {at[0] + kAlong, at[1] + kUp + (kOut * std::sin(kAngle)), at[2] + (kOut * std::cos(kAngle))},
                 .radius = 1,
                 .opacity = opacity,
                 .age = kThrough});
        }
    }
    return made;
}

/// The mean over a tube's puffs at one of its twelve places around, away
/// from its ends, of where they are across it along `axis`.
float meanAt(const std::vector<std::array<float, 3>>& across, int around, std::size_t axis) {
    float sum = 0;
    for (int ring = 5; ring < 25; ++ring) {
        sum += across[static_cast<std::size_t>((ring * 13) + around)].at(axis);
    }
    return sum / 20;
}

} // namespace

RAWFRAME_TEST(EachParticleKnowsWhereItIsAcrossItsBody) {
    std::vector<std::array<float, 3>> near;
    std::vector<std::array<float, 3>> far;
    placeInBody(plume(0.5F), near);
    placeInBody(plume(0.5F, {900, -40, 700}), far);
    // The first of the twelve is toward +Z and the seventh away from it, the
    // fourth on top and the tenth beneath.
    RAWFRAME_EXPECT(meanAt(near, 0, 2) > 0.6F && meanAt(near, 6, 2) < -0.6F);
    RAWFRAME_EXPECT(meanAt(near, 3, 1) > 0.6F && meanAt(near, 9, 1) < -0.6F);
    RAWFRAME_EXPECT(std::abs(meanAt(near, 12, 2)) < 0.05F && std::abs(meanAt(near, 12, 1)) < 0.15F);
    for (std::size_t at = 0; at < near.size(); ++at) {
        RAWFRAME_EXPECT(std::abs(near[at][2] - far[at][2]) < 0.02F);
    }
    // One alone, none, and all in one place and of no size.
    placeInBody(std::vector<BodyPoint>{{.place = {3, 4, 5}, .radius = 1, .opacity = 0.6F, .age = 0.5F}}, near);
    RAWFRAME_EXPECT(near.size() == 1 && std::abs(near[0][0]) < 0.01F && std::abs(near[0][1]) < 0.01F);
    placeInBody({}, near);
    RAWFRAME_EXPECT(near.empty());
    placeInBody(std::vector<BodyPoint>(9), near);
    RAWFRAME_EXPECT(near.size() == 9 && near[4][0] == 0 && near[4][1] == 0);
}

RAWFRAME_TEST(ALittleWayMovesTheRestALittle) {
    // A puff goes through the tube a centimeter at a time.
    std::vector<BodyPoint> points = plume(0.6F);
    points.push_back({.place = {15, 1.5F, -4}, .radius = 1, .opacity = 0.9F, .age = 0.5F});
    std::vector<std::array<float, 3>> before;
    placeInBody(points, before);
    float most = 0;
    for (int step = 0; step < 800; ++step) {
        points.back().place[2] += 0.01F;
        std::vector<std::array<float, 3>> now;
        placeInBody(points, now);
        for (std::size_t at = 0; at < now.size(); ++at) {
            most = std::max(most, std::abs(now[at][2] - before[at][2]));
        }
        before = std::move(now);
    }
    RAWFRAME_EXPECT(most < 0.02F);
}

RAWFRAME_TEST(OneItsAgeWouldPutElsewhereIsWhereItIs) {
    // Uneven wind: every third puff is where those lie that are a good deal
    // older or younger than it.
    std::vector<BodyPoint> points = plume(0.6F);
    std::vector<std::array<float, 3>> even;
    placeInBody(points, even);
    for (std::size_t at = 0; at < points.size(); at += 3) {
        points[at].age = std::clamp(points[at].age + (at % 2 == 0 ? 0.12F : -0.12F), 0.0F, 1.0F);
    }
    std::vector<std::array<float, 3>> uneven;
    placeInBody(points, uneven);
    // Away from the ends.
    float most = 0;
    for (std::size_t at = 65; at < 325; ++at) {
        for (std::size_t axis = 0; axis < 3; ++axis) {
            most = std::max(most, std::abs(uneven[at].at(axis) - even[at].at(axis)));
        }
    }
    RAWFRAME_EXPECT(most < 0.25F);
}
