// Particles lit as the body they make: those toward the sun are lit and
// those behind them dimmer, more so the denser the body; the top is open to
// the sky and the underside is not; each knows where it is across its body,
// wherever the body is and however it bends; one alone is hardly shaded;
// and a particle that moves a little changes the light a little.

#include "../src/body.h"
#include "rawframe/test/test.h"

#include <algorithm>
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

/// The mean of `value` over a tube's puffs at one of its twelve places
/// around, away from its ends.
template <typename Value> float meanAt(const std::vector<BodyLight>& light, int around, Value value) {
    float sum = 0;
    for (int ring = 5; ring < 25; ++ring) {
        sum += value(light[static_cast<std::size_t>((ring * 13) + around)]);
    }
    return sum / 20;
}

float sunOf(const BodyLight& light) {
    return light.sun;
}
float skyOf(const BodyLight& light) {
    return light.sky;
}

} // namespace

RAWFRAME_TEST(ABodyIsLitFromTheSunsSide) {
    BodyLighter lighter;
    std::vector<BodyLight> thick;
    // The sun toward +Z: the first of the twelve faces it, the seventh is
    // behind the tube, the fourth on top and the tenth beneath.
    lighter.light(plume(0.7F), {0, 0, 1}, thick);
    RAWFRAME_EXPECT(meanAt(thick, 0, sunOf) > meanAt(thick, 12, sunOf) + 0.1F);
    RAWFRAME_EXPECT(meanAt(thick, 12, sunOf) > meanAt(thick, 6, sunOf) + 0.1F);
    RAWFRAME_EXPECT(meanAt(thick, 3, skyOf) > meanAt(thick, 9, skyOf) + 0.2F);
    for (const BodyLight& kLight : thick) {
        RAWFRAME_EXPECT(kLight.sun > 0 && kLight.sun <= 1 && kLight.sky > 0 && kLight.sky <= 1);
    }
    std::vector<BodyLight> thin;
    lighter.light(plume(0.1F), {0, 0, 1}, thin);
    RAWFRAME_EXPECT(meanAt(thin, 6, sunOf) > meanAt(thick, 6, sunOf) + 0.2F);
}

RAWFRAME_TEST(EachParticleKnowsWhereItIsAcrossItsBody) {
    BodyLighter lighter;
    std::vector<BodyLight> near;
    std::vector<BodyLight> far;
    lighter.light(plume(0.5F), {0, 1, 0}, near);
    lighter.light(plume(0.5F, {900, -40, 700}), {0, 1, 0}, far);
    const auto kZ = [](const BodyLight& light) {
        return light.across[2];
    };
    const auto kY = [](const BodyLight& light) {
        return light.across[1];
    };
    RAWFRAME_EXPECT(meanAt(near, 0, kZ) > 0.6F && meanAt(near, 6, kZ) < -0.6F);
    RAWFRAME_EXPECT(meanAt(near, 3, kY) > 0.6F && meanAt(near, 9, kY) < -0.6F);
    RAWFRAME_EXPECT(std::abs(meanAt(near, 12, kZ)) < 0.05F && std::abs(meanAt(near, 12, kY)) < 0.15F);
    for (std::size_t at = 0; at < near.size(); ++at) {
        RAWFRAME_EXPECT(std::abs(near[at].across[2] - far[at].across[2]) < 0.02F &&
                        std::abs(near[at].sun - far[at].sun) < 0.05F);
    }
}

RAWFRAME_TEST(OneAloneIsHardlyShaded) {
    BodyLighter lighter;
    std::vector<BodyLight> made;
    lighter.light(
        std::vector<BodyPoint>{{.place = {3, 4, 5}, .radius = 1, .opacity = 0.6F, .age = 0.5F}}, {0.6F, 0.8F, 0}, made);
    RAWFRAME_EXPECT(made.size() == 1 && made[0].sun > 0.6F && made[0].sky > 0.6F);
    RAWFRAME_EXPECT(std::abs(made[0].across[0]) < 0.01F && std::abs(made[0].across[1]) < 0.01F);
    // None, all in one place, and none of any size.
    lighter.light({}, {0, 1, 0}, made);
    RAWFRAME_EXPECT(made.empty());
    lighter.light(std::vector<BodyPoint>(9), {0, 1, 0}, made);
    for (const BodyLight& kLight : made) {
        RAWFRAME_EXPECT(kLight.sun == 1 && kLight.across[0] == 0);
    }
}

RAWFRAME_TEST(ALittleWayChangesTheLightALittle) {
    // A puff goes through the tube toward the sun a centimeter at a time.
    BodyLighter lighter;
    std::vector<BodyPoint> points = plume(0.6F);
    points.push_back({.place = {15, 1.5F, -4}, .radius = 1, .opacity = 0.9F, .age = 0.5F});
    std::vector<BodyLight> before;
    lighter.light(points, {0, 0, 1}, before);
    float most = 0;
    for (int step = 0; step < 800; ++step) {
        points.back().place[2] += 0.01F;
        std::vector<BodyLight> now;
        lighter.light(points, {0, 0, 1}, now);
        for (std::size_t at = 0; at < now.size(); ++at) {
            most = std::max({most, std::abs(now[at].sun - before[at].sun), std::abs(now[at].sky - before[at].sky)});
        }
        before = std::move(now);
    }
    RAWFRAME_EXPECT(most < 0.02F);
}
