
// The Kest library's clock, asked by a game: past midnight, standing,
// running back, before the tick it was set at, turned to another pace,
// ages on, and where it puts the sun; and one that runs in a World, whose
// hour goes on from a checkpoint as it would have.

#include "game_harness.h"
#include "rawframe/test/scratch.h"

#include <cmath>
#include <filesystem>

using namespace rawframe;
using namespace rawframe::game_test;

namespace {

constexpr auto kAsked = schema::ComponentTypeId::fromText("8f2d6b10-4c3e-4f7a-9b58-1e6a0c7d3f92");
constexpr auto kShown = schema::ComponentTypeId::fromText("e6a19f3d-7b52-4c80-a4e7-50c8d1f26b3a");

struct Light {
    float x;
    float y;
    float z;
};

struct Asked {
    double midnight;
    double past;
    double still;
    double back;
    double before;
    double turned;
    double after;
    double ages;
    double never;
    Light rising;
    Light noon;
    Light east;
};

bool near(double value, double expected, double by = 1e-9) {
    return std::abs(value - expected) < by;
}

bool near(const Light& light, double x, double y, double z) {
    return near(light.x, x, 1e-6) && near(light.y, y, 1e-6) && near(light.z, z, 1e-6);
}

/// The hour the running clock's reader last wrote.
double shownHour() {
    world::World& world = *simulation->world();
    const std::vector<world::EntityHandle> kHeld = holding(world, kShown);
    return kHeld.size() == 1 ? *valueOf<double>(world, kHeld[0], kShown) : -1;
}

std::string hours(const std::string& extra = {}) {
    return std::string{"kest.game = "} + RAWFRAME_WORLD_KEST_GAMES + "hours.game\nworld.tick_rate = 60\n" + extra;
}

} // namespace

RAWFRAME_TEST(AClockTellsTheHourOfAnyTick) {
    PlayedGame game{kWatched, hours()};
    RAWFRAME_EXPECT(game.started());
    if (!game.started()) {
        return;
    }
    game.run(1);
    const std::vector<world::EntityHandle> kHeld = holding(*simulation->world(), kAsked);
    RAWFRAME_EXPECT(kHeld.size() == 1);
    if (kHeld.size() != 1) {
        return;
    }
    const Asked asked = *valueOf<Asked>(*simulation->world(), kHeld[0], kAsked);
    // On the stroke of midnight it is nought, not twenty four.
    RAWFRAME_EXPECT(asked.midnight == 0 && near(asked.past, 1));
    RAWFRAME_EXPECT(asked.still == 5.5);
    RAWFRAME_EXPECT(near(asked.back, 22) && near(asked.before, 23));
    // Turned at noon it shows noon, and runs on twice as fast.
    RAWFRAME_EXPECT(near(asked.turned, 12) && near(asked.after, 14));
    // Seventy thousand years on, within a second of a day of a minute.
    const double kAges = static_cast<double>((std::uint64_t{1} << 47U) % 3600) / 150.0;
    RAWFRAME_EXPECT(near(asked.ages, kAges, 1.0 / 3600.0));
    RAWFRAME_EXPECT(asked.never == 0);
    // It rises where a camera of yaw nought looks (-Z), so its light comes
    // from there; at noon straight overhead; and a quarter turn to the left
    // it rises at -X.
    RAWFRAME_EXPECT(near(asked.rising, 0, 0, 1) && near(asked.noon, 0, -1, 0) && near(asked.east, 1, 0, 0));
}

RAWFRAME_TEST(AClockRunsOnFromACheckpoint) {
    const std::filesystem::path kDirectory = test::scratchDirectory("clock");
    std::filesystem::create_directories(kDirectory);
    double unbroken = 0;
    {
        PlayedGame game{kWatched, hours()};
        RAWFRAME_EXPECT(game.started());
        if (!game.started()) {
            return;
        }
        game.run(30);
        // The last tick run is the twenty ninth: the pace is still the first.
        RAWFRAME_EXPECT(near(shownHour(), 6.29));
        game.run(1);
        // Hurried on the next, from the hour it shows there.
        RAWFRAME_EXPECT(near(shownHour(), 6.3));
        game.run(9);
        unbroken = shownHour();
        RAWFRAME_EXPECT(near(unbroken, 7.2));
    }
    {
        PlayedGame game{
            kWatched,
            hours("checkpoint.capture_ticks = 35\ncheckpoint.capture_prefix = " + (kDirectory / "c-").string() + "\n")};
        // The capture holds the World at its tick until it is written.
        game.run(35);
        game.maintain();
    }
    if (std::filesystem::exists(kDirectory / "c-35.rfsn")) {
        PlayedGame game{kWatched, hours("checkpoint.restore = " + (kDirectory / "c-35.rfsn").string() + "\n")};
        RAWFRAME_EXPECT(game.started());
        if (game.started()) {
            RAWFRAME_EXPECT(simulation->tick().value == 35);
            game.run(5);
            RAWFRAME_EXPECT(shownHour() == unbroken);
        }
    } else {
        RAWFRAME_EXPECT(false);
    }
    std::filesystem::remove_all(kDirectory);
}
