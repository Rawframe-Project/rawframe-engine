// A camera kept out of what stands still: in at once, out over time.

#include "../src/clearance.h"
#include "rawframe/test/test.h"

#include <algorithm>
#include <cmath>

using namespace rawframe;
using namespace rawframe::render_scene;

namespace {

/// A wall across Z at `wall`, and a ceiling at `ceiling`.
class Room final : public physics3d::StaticGeometrySource {
public:
    double wall = 1000;
    double ceiling = 1000;

    [[nodiscard]] std::uint64_t staticRevision() const noexcept override {
        return 1;
    }
    void staticGeometry(physics3d::StaticGeometry&) const override {
    }
    [[nodiscard]] float clearOf(const std::array<double, 3>& from,
                                float radius,
                                const std::array<float, 3>& toward,
                                std::uint64_t) const noexcept override {
        const auto kUntil = [radius](double at, double way, double side) {
            return way > 0 ? std::clamp((side - radius - at) / way, 0.0, 1.0) : 1.0;
        };
        return static_cast<float>(std::min(kUntil(from[2], toward[2], wall), kUntil(from[1], toward[1], ceiling)));
    }
};

bool near(double value, double expected) {
    return std::abs(value - expected) < 1e-4;
}

} // namespace

RAWFRAME_TEST(ACameraComesInAtOnceAndGoesOutOverTime) {
    Room room;
    const Clearance kAsked{.radius = 0.25F, .height = 1, .settle = 0.5F};
    const auto kKeep = [&](Clearing& clearing, double z, float seconds) {
        return clearing.keep(kAsked, {.y = 1, .z = z}, {0, 2, z + 4}, room, seconds);
    };
    Clearing clearing;
    RAWFRAME_EXPECT((kKeep(clearing, 0, 0) == std::array<double, 3>{0, 2, 4}));
    // In one frame, the sphere against the wall.
    room.wall = 3;
    RAWFRAME_EXPECT(near(kKeep(clearing, 0, 0.01F)[2], 2.75));
    // The way is free: a twentieth is left after half a second, by any frames.
    room.wall = 1000;
    double last = 2.75;
    for (int frame = 0; frame < 50; ++frame) {
        const double kNow = kKeep(clearing, 0, 0.01F)[2];
        RAWFRAME_EXPECT(kNow > last && kNow < 4);
        last = kNow;
    }
    RAWFRAME_EXPECT(near(last, 4 - (1.25 * std::exp(-3.0))));
    // A place far off is another picture: nothing is left of the wall there.
    RAWFRAME_EXPECT(near(kKeep(clearing, 100, 0.01F)[2], 104));
    // Under a ceiling lower than it would start, it starts below that.
    room.ceiling = 1.5;
    const std::array<double, 3> kLow = kKeep(clearing, 100, 0.01F);
    RAWFRAME_EXPECT(near(kLow[1], 1.25) && near(kLow[2], 100));
    // Without a radius nothing is asked.
    RAWFRAME_EXPECT((clearing.keep({}, {}, {0, 2, 4}, room, 0) == std::array<double, 3>{0, 2, 4}));
}
