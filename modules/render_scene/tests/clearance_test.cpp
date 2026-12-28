// A camera kept out of what stands still: in at once, out over time.

#include "../src/clearance.h"
#include "rawframe/test/test.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

using namespace rawframe;
using namespace rawframe::render_scene;

namespace {

/// What stands still, as flat sides without an end, each by its normal and how
/// far along it lies. A sphere in one at the start goes nowhere, as Maul3D has
/// it.
class Room final : public physics3d::StaticGeometrySource {
public:
    struct Side {
        std::array<double, 3> normal;
        double at = 0;
    };
    std::vector<Side> sides;

    [[nodiscard]] std::uint64_t staticRevision() const noexcept override {
        return 1;
    }
    void staticGeometry(physics3d::StaticGeometry&) const override {
    }
    [[nodiscard]] float clearOf(const std::array<double, 3>& from,
                                float radius,
                                const std::array<float, 3>& toward,
                                std::uint64_t) const noexcept override {
        double clear = 1;
        for (const Side& side : sides) {
            const double kGap =
                (from[0] * side.normal[0]) + (from[1] * side.normal[1]) + (from[2] * side.normal[2]) - side.at - radius;
            const double kWay =
                (toward[0] * side.normal[0]) + (toward[1] * side.normal[1]) + (toward[2] * side.normal[2]);
            clear = kGap < 0 ? 0 : kWay < 0 ? std::min(clear, kGap / -kWay) : clear;
        }
        return static_cast<float>(clear);
    }
};

/// A wall across Z, seen from before it, and a ceiling.
Room::Side wall(double z) {
    return {.normal = {0, 0, -1}, .at = -z};
}
Room::Side ceiling(double y) {
    return {.normal = {0, -1, 0}, .at = -y};
}

execution::MonotonicInstant after(double seconds) {
    return {.nanoseconds = static_cast<std::int64_t>(seconds * 1e9)};
}

bool near(double value, double expected) {
    return std::abs(value - expected) < 1e-4;
}

} // namespace

RAWFRAME_TEST(ACameraComesInAtOnceAndGoesOutOverTime) {
    Room room;
    const Clearance kAsked{.radius = 0.25F, .height = 1, .settle = 0.5F};
    const auto kKeep = [&](Clearing& clearing, double z, double seconds) {
        return clearing.keep(kAsked, {.y = 1, .z = z}, {0, 2, z + 4}, room, after(seconds));
    };
    Clearing clearing;
    RAWFRAME_EXPECT((kKeep(clearing, 0, 1) == std::array<double, 3>{0, 2, 4}));
    // In one frame, the sphere against the wall.
    room.sides = {wall(3)};
    RAWFRAME_EXPECT(near(kKeep(clearing, 0, 1.01)[2], 2.75));
    // The way is free: a twentieth is left after half a second, however often
    // it is asked meanwhile, at one moment too.
    room.sides.clear();
    double last = 2.75;
    for (int asked = 1; asked <= 100; ++asked) {
        const double kNow = kKeep(clearing, 0, 1.01 + (0.01 * ((asked + 1) / 2)))[2];
        RAWFRAME_EXPECT((asked % 2 == 1 ? kNow > last : kNow == last) && kNow < 4);
        last = kNow;
    }
    RAWFRAME_EXPECT(near(last, 4 - (1.25 * std::exp(-3.0))));
    // Nor is it of what held the eye before its entity jumped, however near.
    room.sides = {wall(3)};
    static_cast<void>(kKeep(clearing, 0, 1.515));
    clearing.counted(0);
    room.sides.clear();
    clearing.counted(1);
    RAWFRAME_EXPECT(near(kKeep(clearing, 0, 1.516)[2], 4));
    clearing.counted(1);
    // A place far off is another picture: nothing is left of the wall there.
    RAWFRAME_EXPECT(near(kKeep(clearing, 100, 1.52)[2], 104));
    // Under a ceiling lower than it would start, it starts below that.
    room.sides = {ceiling(1.5)};
    const std::array<double, 3> kLow = kKeep(clearing, 100, 1.53);
    RAWFRAME_EXPECT(near(kLow[1], 1.25) && kLow[2] < 100.1);
    // Without a radius nothing is asked.
    RAWFRAME_EXPECT((clearing.keep({}, {}, {0, 2, 4}, room, after(2)) == std::array<double, 3>{0, 2, 4}));
}

RAWFRAME_TEST(AnEyeStartsOverTheGroundItsPlayersFeetAreOn) {
    const Clearance kAsked{.radius = 0.25F, .height = 1.6F, .settle = 0};
    const auto kEye = [&](const std::vector<Room::Side>& sides, double y, std::array<double, 3> wanted) {
        Room room;
        room.sides = sides;
        return Clearing{}.keep(kAsked, {.y = y}, wanted, room, after(1));
    };
    // On flat ground, and sunk a little into it: the eye is where it is wanted.
    const Room::Side kFlat{.normal = {0, 1, 0}};
    const std::array<double, 3> kBehind{0, 2, 4};
    RAWFRAME_EXPECT(kEye({kFlat}, 0, kBehind) == kBehind && kEye({kFlat}, -0.05, kBehind) == kBehind);
    // On a slope of 45 degrees that rises behind the player, over it.
    const double kHalf = std::sqrt(0.5);
    const std::array<double, 3> kOver = kEye({{.normal = {0, kHalf, -kHalf}}}, 0, kBehind);
    RAWFRAME_EXPECT(near((kOver[1] - kOver[2]) * kHalf, 0.25) && kOver[2] > 0.5);
    // Under a roof lower than it would start: below that, and never through one
    // that leaves the sphere no room.
    RAWFRAME_EXPECT(near(kEye({kFlat, ceiling(1.2)}, 0, {0, 0.95, 4})[2], 4));
    RAWFRAME_EXPECT(kEye({kFlat, ceiling(0.4)}, 0, kBehind)[1] < 0.4);
}
