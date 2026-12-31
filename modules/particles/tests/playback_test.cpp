// The effects a view's entities play from their documents: one emits as its
// document says while it plays, and what it left in the air lives on where
// it was; it starts over when told to; a parameter turns a value; one
// emitter's particles are born of another's; the wind carries what feels
// it; effects and emitters share the view's room and one order; and an
// effect that cannot play is left out.

#include "rawframe/particles/particles.h"
#include "rawframe/test/test.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace rawframe;
using namespace rawframe::particles;

namespace {

/// Steam: sixty-four puffs a second that live a second, growing.
vfx::Emitter steam() {
    vfx::Emitter made;
    made.name = "steam";
    made.capacity = 256;
    made.rate = 64;
    made.lifetime = {.minimum = 1, .maximum = 1, .parameter = std::nullopt};
    made.speed = {.minimum = 2, .maximum = 2, .parameter = std::nullopt};
    return made;
}

vfx::Vfx effectOf(std::vector<vfx::Emitter> emitters, std::vector<vfx::Parameter> parameters = {}) {
    return {.parameters = std::move(parameters), .emitters = std::move(emitters)};
}

/// One view looking down -Z from the World's origin that sees all before
/// it, and the effect it knows by the identity one.
struct Rig {
    Particles particles;
    Frame frame;
    Limits limits;
    std::vector<VfxInstance> effects;
    std::vector<EmitterInstance> emitters;
    std::map<std::uint64_t, std::uint32_t> materials;
    Viewer viewer{.sees =
                      [](const Vector& center, float radius) {
                          return center[2] < radius;
                      },
                  .forward = Vector{0, 0, -1},
                  .wind = {},
                  .sun = std::nullopt,
                  .lit = {}};

    explicit Rig(vfx::Vfx effect, Limits held = {})
        : particles(Documents{{1, std::make_shared<const vfx::Vfx>(std::move(effect))}}), limits(held) {
    }

    VfxInstance& place(double z, std::uint64_t vfx = 1) {
        effects.push_back({.entity = {.slot = static_cast<std::uint32_t>(effects.size() + 1), .generation = 1},
                           .player = {.vfx = vfx, .playing = true},
                           .position = {0, 0, z}});
        return effects.back();
    }

    const Frame& update(float elapsed) {
        particles.update(frame, emitters, {}, {}, effects, viewer, materials, limits, elapsed);
        return frame;
    }

    const Frame& run(int frames, float elapsed) {
        for (int at = 0; at < frames; ++at) {
            static_cast<void>(update(elapsed));
        }
        return frame;
    }
};

bool near(float a, float b, float within = 1e-3F) {
    return std::abs(a - b) <= within;
}

} // namespace

RAWFRAME_TEST(AnEffectPlaysAsItsDocumentSays) {
    vfx::Emitter growing = steam();
    growing.size = {.minimum = 2, .maximum = 2, .parameter = std::nullopt};
    growing.sizeOverLife = {{.time = 0, .value = 1}, {.time = 1, .value = 3}};
    growing.color = 0xFF0000FF;
    growing.colorOverLife = {{.time = 0, .color = 0xFFFFFFFF}, {.time = 1, .color = 0xFFFFFF00}};
    growing.columns = 4;
    growing.rows = 4;
    // And one whose flipbook never runs.
    vfx::Emitter still = steam();
    still.columns = 4;
    still.rows = 2;
    still.cycles = 0;
    Rig rig{effectOf({growing, still})};
    // A pose of no turn at all is not turned.
    rig.place(-5).rotation = {0, 0, 0, 0};
    const Frame& kFrame = rig.run(17, 0.125F);
    RAWFRAME_EXPECT(kFrame.emitters.size() == 2 && kFrame.records.size() == 128 && kFrame.emittersLeftOut == 0);
    for (const EmitterDraw& kDraw : kFrame.emitters) {
        RAWFRAME_EXPECT(kDraw.count == 64 && kDraw.columns == 4);
        std::array<int, 8> cells{};
        for (const ParticleRecord& kRecord : std::span{kFrame.records}.subspan(kDraw.first, kDraw.count)) {
            // Up at two meters a second, five ahead.
            RAWFRAME_EXPECT(near(kRecord.place[1], 2 * kRecord.through, 1e-2F) && near(kRecord.place[2], -5));
            if (kDraw.rows == 2) {
                RAWFRAME_EXPECT(kRecord.cell < 8);
                ++cells.at(kRecord.cell % 8);
                continue;
            }
            // As large and as clear as its age says, in the cell it has come
            // to.
            RAWFRAME_EXPECT(near(kRecord.size, 2 + (4 * kRecord.through), 2e-2F));
            RAWFRAME_EXPECT(near(kRecord.color[0], 1) && near(kRecord.color[1], 0) &&
                            near(kRecord.color[3], 1 - kRecord.through, 1e-2F));
            RAWFRAME_EXPECT(kRecord.cell == static_cast<std::uint32_t>(kRecord.through * 16));
        }
        // Every cell is some particle's.
        RAWFRAME_EXPECT(kDraw.rows == 4 || std::ranges::none_of(cells, [](int count) {
                            return count == 0;
                        }));
    }
}

RAWFRAME_TEST(WhatAnEffectLeftInTheAirStaysThere) {
    Rig rig{effectOf({steam()})};
    static_cast<void>(rig.place(-5));
    static_cast<void>(rig.run(9, 0.125F));
    // Moved on ten meters in half a second, its puffs are along the way.
    for (int frame = 1; frame <= 4; ++frame) {
        rig.effects[0].position[0] = 2.5 * frame;
        static_cast<void>(rig.update(0.125F));
    }
    const auto kAcross = std::ranges::minmax(rig.frame.records, {}, [](const ParticleRecord& record) {
        return record.place[0];
    });
    RAWFRAME_EXPECT(near(kAcross.min.place[0], 0) && kAcross.max.place[0] > 9.5F);
    // It stops: those in the air live on, and no more are born.
    rig.effects[0].player.playing = false;
    static_cast<void>(rig.update(0.5F));
    RAWFRAME_EXPECT(rig.frame.records.size() >= 31 && rig.frame.records.size() <= 33);
    static_cast<void>(rig.update(0.625F));
    RAWFRAME_EXPECT(rig.frame.records.empty());
    // It plays again.
    rig.effects[0].player.playing = true;
    static_cast<void>(rig.run(2, 0.125F));
    RAWFRAME_EXPECT(!rig.frame.records.empty());
    // Its entity gone, it keeps nothing.
    rig.effects.clear();
    RAWFRAME_EXPECT(rig.update(0.125F).records.empty());
}

RAWFRAME_TEST(ARateBeatsAlongTheWayWhateverTheFrames) {
    // Sixteen puffs in the first meter of each two, and none in the second.
    vfx::Emitter engine = steam();
    engine.rate = 0;
    engine.ratePerMeter = 8;
    engine.stretch = 2;
    engine.rateOverStretch = {{.time = 0, .value = 0}, {.time = 0.25F, .value = 4}, {.time = 0.5F, .value = 0}};
    engine.lifetime = {.minimum = 4, .maximum = 4, .parameter = std::nullopt};
    engine.speed = {};
    for (const int kFrames : {12, 60}) {
        Rig rig{effectOf({engine})};
        static_cast<void>(rig.place(-5));
        for (int frame = 0; frame <= kFrames; ++frame) {
            rig.effects[0].position[0] = 12.0 * frame / kFrames;
            static_cast<void>(rig.update(1.0F / static_cast<float>(kFrames)));
        }
        std::array<int, 6> beats{};
        for (const ParticleRecord& kRecord : rig.frame.records) {
            const float kAt = kRecord.place[0];
            ++beats.at(static_cast<std::size_t>(std::clamp(kAt / 2, 0.0F, 5.0F)));
            RAWFRAME_EXPECT(std::fmod(kAt, 2.0F) < 1.01F);
        }
        RAWFRAME_EXPECT(beats == (std::array{16, 16, 16, 16, 16, 16}));
    }
    // And over a loop: all of its puffs in the first half.
    vfx::Emitter pulse = steam();
    pulse.duration = 1;
    pulse.rateOverLoop = {{.time = 0, .value = 2}, {.time = 0.5F, .value = 0}};
    Rig rig{effectOf({pulse})};
    static_cast<void>(rig.place(-5));
    static_cast<void>(rig.run(9, 0.0625F));
    const std::size_t kHalf = rig.frame.records.size();
    static_cast<void>(rig.run(6, 0.0625F));
    RAWFRAME_EXPECT(kHalf >= 31 && kHalf <= 33 && rig.frame.records.size() == kHalf);
}

RAWFRAME_TEST(EddiesGoTheWayTheirDocumentSays) {
    // Going east through eddies that stand, or standing in eddies that go
    // west: the same to what goes along with the effect.
    constexpr float kSpeed = 4;
    // The mean of where the particles are, from the effect.
    const auto kPlayed = [](float eddies, float effect) {
        vfx::Emitter carried = steam();
        carried.attached = true;
        carried.forces = {{.kind = vfx::ForceKind::Turbulence,
                           .world = true,
                           .strength = 4,
                           .vector = {eddies, 0, 0},
                           .frequency = 0.2F}};
        Rig rig{effectOf({carried})};
        static_cast<void>(rig.place(-5));
        for (int tick = 0; tick < 60; ++tick) {
            rig.effects[0].position[0] = double{effect} * tick / 60;
            static_cast<void>(rig.update(1.0F / 60));
        }
        Vector mean{static_cast<float>(-rig.effects[0].position[0]), 0, 0};
        for (const ParticleRecord& kRecord : rig.frame.records) {
            for (std::size_t axis = 0; axis < 3; ++axis) {
                mean.at(axis) += kRecord.place.at(axis) / static_cast<float>(rig.frame.records.size());
            }
        }
        return mean;
    };
    const Vector kGoing = kPlayed(0, kSpeed);
    const auto kOff = [&kGoing](const Vector& mean) {
        return std::hypot(mean[0] - kGoing[0], mean[1] - kGoing[1], mean[2] - kGoing[2]);
    };
    const float kWest = kOff(kPlayed(-kSpeed, 0));
    const float kEast = kOff(kPlayed(kSpeed, 0));
    std::printf("eddies going west %.4f m off, going east %.4f\n", kWest, kEast);
    // A tick lies between the two, for the effect moves within one. How far the
    // eddies carry them is their seed's: of 400, the one was never over 0.08 m,
    // and the other never under 0.10.
    RAWFRAME_EXPECT(kWest < 0.09F && kEast > 0.09F);
}

RAWFRAME_TEST(AWarmEffectIsInFullFlowAtOnce) {
    vfx::Vfx warm = effectOf({steam()}, {{.name = "girth", .value = 1}});
    warm.warmup = 2;
    warm.emitters[0].size.parameter = 0;
    Rig rig{warm};
    rig.place(-5).player.given = 1;
    rig.effects[0].player.values[0] = 3;
    static_cast<void>(rig.update(0.125F));
    RAWFRAME_EXPECT(rig.frame.records.size() >= 63 && rig.frame.records.size() <= 65);
    RAWFRAME_EXPECT(std::ranges::all_of(rig.frame.records, [](const ParticleRecord& record) {
        return near(record.size, 3);
    }));
    // As much warms up in a frame as one effect may: of three that ask for
    // nearly that, one each frame, the nearest first.
    warm.warmup = 30;
    warm.emitters[0].capacity = 2048;
    Rig row{warm};
    for (const double kFar : {-30.0, -20.0, -10.0}) {
        static_cast<void>(row.place(kFar));
    }
    for (std::size_t frame = 1; frame <= 3; ++frame) {
        static_cast<void>(row.update(0.0625F));
        RAWFRAME_EXPECT(row.frame.emitters.size() == frame && row.frame.emittersLeftOut == 3 - frame);
        // The nearest of those that wait is named, and why.
        RAWFRAME_EXPECT(row.frame.firstLeftOut.has_value() == (frame < 3));
        if (frame < 3) {
            RAWFRAME_EXPECT(row.frame.firstLeftOut->entity == row.effects[2 - frame].entity &&
                            row.frame.firstLeftOut->why == LeftOut::WarmsLater);
        }
        RAWFRAME_EXPECT(row.frame.records.size() >= frame * 63 &&
                        row.frame.records[row.frame.emitters.back().first].place[2] > -11);
    }
}

RAWFRAME_TEST(AWarmEffectHasComeTheWayItGoes) {
    // One that has gone six meters a second for two seconds, and the same that
    // starts there warm: its steam stands along the way and not in one place.
    vfx::Vfx goes = effectOf({steam()});
    goes.emitters[0].inherit = 0;
    const auto kReach = [](const Frame& frame) {
        std::array<float, 2> reach{};
        for (const ParticleRecord& kRecord : frame.records) {
            reach[0] = std::min(reach[0], kRecord.place[0]);
            reach[1] += kRecord.place[0] / static_cast<float>(frame.records.size());
        }
        return reach;
    };
    Rig rig{goes};
    rig.place(-15).position[0] = -12;
    static_cast<void>(rig.update(0));
    for (int step = 1; step <= 32; ++step) {
        rig.effects[0].position[0] = -12 + (6 * 0.0625 * step);
        static_cast<void>(rig.update(0.0625F));
    }
    goes.warmup = 2;
    Rig warm{goes};
    warm.place(-15).velocity = {6, 0, 0};
    static_cast<void>(warm.update(0));
    const std::array<float, 2> kWent = kReach(rig.frame);
    const std::array<float, 2> kWarm = kReach(warm.frame);
    std::printf("steam of one that went %.2f to its mean of %.2f, of a warm one %.2f to %.2f\n",
                static_cast<double>(kWent[0]),
                static_cast<double>(kWent[1]),
                static_cast<double>(kWarm[0]),
                static_cast<double>(kWarm[1]));
    RAWFRAME_EXPECT(kWent[1] < -2 && near(kWarm[0], kWent[0], 0.4F) && near(kWarm[1], kWent[1], 0.2F));
    RAWFRAME_EXPECT(warm.frame.records.size() + 2 >= rig.frame.records.size());
}

RAWFRAME_TEST(AWarmEffectThatJumpedHasComeNoWay) {
    // Faster than an emitter may go, one farther than a place may be, and one
    // from the edge of all places: each plays, and as one that stands does.
    vfx::Vfx warm = effectOf({steam()});
    warm.warmup = 2;
    const auto kPlayed = [&warm](const Vector& velocity, double x) {
        Rig rig{warm};
        VfxInstance& made = rig.place(-15);
        made.velocity = velocity;
        made.position[0] = x;
        rig.viewer.eye[0] = x;
        return rig.run(2, 0.0625F).records;
    };
    const std::vector<ParticleRecord> kStands = kPlayed({}, 0);
    RAWFRAME_EXPECT(kStands.size() > 60);
    RAWFRAME_EXPECT(kPlayed({150, 0, 0}, 0) == kStands);
    RAWFRAME_EXPECT(kPlayed({1e30F, 0, 0}, 0) == kStands);
    constexpr double kEdge = -4503599627370496.0;
    RAWFRAME_EXPECT(!kPlayed({}, kEdge).empty() && kPlayed({50, 0, 0}, kEdge) == kPlayed({}, kEdge));
}

RAWFRAME_TEST(AnEffectStartsOverWhenToldTo) {
    vfx::Emitter once = steam();
    once.rate = 0;
    once.duration = 1;
    once.loops = 1;
    once.bursts = {{.time = 0, .minimum = 10, .maximum = 10}};
    Rig rig{effectOf({once}), {.maximumEffects = 1}};
    static_cast<void>(rig.place(-5));
    static_cast<void>(rig.run(2, 0.125F));
    RAWFRAME_EXPECT(rig.frame.records.size() == 10);
    // A frame without a sound place is no new start.
    rig.effects[0].position[0] = std::numeric_limits<double>::quiet_NaN();
    static_cast<void>(rig.update(0.125F));
    rig.effects[0].position[0] = 0;
    RAWFRAME_EXPECT(rig.update(0.125F).records.size() == 10);
    // Played through, it stays quiet until it is told again.
    static_cast<void>(rig.run(20, 0.125F));
    RAWFRAME_EXPECT(rig.frame.records.empty());
    ++rig.effects[0].player.restarts;
    static_cast<void>(rig.update(0.125F));
    RAWFRAME_EXPECT(rig.frame.records.size() == 10);
    // A prediction that takes that back and tells it again starts nothing.
    --rig.effects[0].player.restarts;
    static_cast<void>(rig.update(1.0F / 128));
    ++rig.effects[0].player.restarts;
    RAWFRAME_EXPECT(rig.update(1.0F / 128).records.size() == 10);
    // Told again at once, the first ten live on beside the next.
    ++rig.effects[0].player.restarts;
    static_cast<void>(rig.update(0.125F));
    RAWFRAME_EXPECT(rig.frame.records.size() == 20);
    // Told while nobody saw the view, it is over once somebody does.
    static_cast<void>(rig.run(20, 0.125F));
    ++rig.effects[0].player.restarts;
    rig.particles.rested();
    RAWFRAME_EXPECT(rig.update(0.125F).records.empty());
    // Played through, it gives the view's one place to a farther one, and
    // does not play again when that is through as well.
    static_cast<void>(rig.run(20, 0.125F));
    static_cast<void>(rig.place(-20));
    static_cast<void>(rig.run(2, 0.125F));
    RAWFRAME_EXPECT(rig.frame.records.size() == 10 && rig.frame.records[0].place[2] < -15);
    static_cast<void>(rig.run(20, 0.125F));
    RAWFRAME_EXPECT(rig.frame.records.empty() && rig.frame.emittersLeftOut == 0);
}

RAWFRAME_TEST(AParameterTurnsAValue) {
    vfx::Emitter turned = steam();
    turned.size = {.minimum = 1, .maximum = 1, .parameter = 0};
    Rig rig{effectOf({turned}, {{.name = "girth", .value = 2}})};
    const auto kAll = [&rig](float size) {
        return !rig.frame.records.empty() && std::ranges::all_of(rig.frame.records, [size](const auto& record) {
            return near(record.size, size);
        });
    };
    // The document's own, until the entity gives one.
    rig.place(-5).player.values[0] = 3;
    static_cast<void>(rig.run(3, 0.125F));
    RAWFRAME_EXPECT(kAll(2));
    rig.effects[0].player.given = 1;
    static_cast<void>(rig.run(12, 0.125F));
    RAWFRAME_EXPECT(kAll(3));
    // A value that is no number leaves the one before.
    rig.effects[0].player.values[0] = std::numeric_limits<float>::quiet_NaN();
    static_cast<void>(rig.run(12, 0.125F));
    RAWFRAME_EXPECT(kAll(3));
    // So are a rate and a speed: at half the rate, half as many.
    vfx::Emitter driven = steam();
    driven.rateParameter = 0;
    driven.speed = {.minimum = 1, .maximum = 1, .parameter = 1};
    Rig other{effectOf({driven}, {{.name = "throttle", .value = 1}, {.name = "push", .value = 1}})};
    other.place(-5).player.given = 2;
    other.effects[0].player.values = {0.5F, 3, 0, 0};
    static_cast<void>(other.run(8, 0.125F));
    RAWFRAME_EXPECT(other.frame.records.size() >= 31 && other.frame.records.size() <= 33);
    RAWFRAME_EXPECT(std::ranges::all_of(other.frame.records, [](const auto& record) {
        return near(record.velocity[1], 3);
    }));
    // And a color's light, at its birth, its opacity left as it is.
    vfx::Emitter sooty = steam();
    sooty.brightnessParameter = 0;
    Rig fired{effectOf({sooty}, {{.name = "clean", .value = 1}})};
    fired.place(-5).player.given = 1;
    fired.effects[0].player.values[0] = 0.5F;
    static_cast<void>(fired.run(3, 0.125F));
    const auto kLit = [&fired](float light) {
        return std::ranges::count_if(fired.frame.records, [light](const auto& record) {
            return near(record.color[0], light) && near(record.color[2], light) && near(record.color[3], 1);
        });
    };
    const auto kDim = kLit(0.5F);
    RAWFRAME_EXPECT(kDim > 0 && std::cmp_equal(kDim, fired.frame.records.size()));
    fired.effects[0].player.values[0] = 1;
    static_cast<void>(fired.run(2, 0.125F));
    RAWFRAME_EXPECT(kLit(0.5F) == kDim && kLit(1) > 0);
    // One below nought leaves the one before.
    fired.effects[0].player.values[0] = -1;
    static_cast<void>(fired.run(12, 0.125F));
    RAWFRAME_EXPECT(std::cmp_equal(kLit(1), fired.frame.records.size()));
}

RAWFRAME_TEST(ParticlesAreBornOfOthers) {
    vfx::Emitter drops = steam();
    drops.rate = 8;
    vfx::Emitter splashes = steam();
    splashes.name = "splashes";
    splashes.rate = 0;
    splashes.size = {.minimum = 0.25F, .maximum = 0.25F, .parameter = std::nullopt};
    splashes.from = vfx::From{.emitter = 0, .event = vfx::Event::Death, .minimum = 3, .maximum = 3};
    Rig rig{effectOf({drops, splashes})};
    static_cast<void>(rig.place(-5));
    static_cast<void>(rig.run(9, 0.125F));
    const auto kSplashes = [&rig] {
        return std::ranges::count_if(rig.frame.records, [](const ParticleRecord& record) {
            return near(record.size, 0.25F);
        });
    };
    static_cast<void>(rig.run(8, 0.125F));
    // Eight a second die, three each, and live a second.
    RAWFRAME_EXPECT(kSplashes() >= 21 && kSplashes() <= 27);
}

RAWFRAME_TEST(TheWindCarriesWhatFeelsIt) {
    vfx::Emitter light = steam();
    light.forces = {{.kind = vfx::ForceKind::GameWind, .world = true, .strength = 4}};
    Rig rig{effectOf({light})};
    static_cast<void>(rig.place(-5));
    double asked = 0;
    rig.viewer.wind = [&asked](const std::array<double, 3>& place) {
        asked = place[2];
        return Vector{6, 0, 0};
    };
    static_cast<void>(rig.run(12, 0.125F));
    const auto kFarthest = std::ranges::max(rig.frame.records, {}, &ParticleRecord::through);
    // Toward six meters a second, a quarter of the way there each
    // sixteenth: 4.5 meters in its second.
    RAWFRAME_EXPECT(asked == -5 && kFarthest.place[0] > 3.5F && kFarthest.place[0] < 5);
    RAWFRAME_EXPECT(kFarthest.velocity[0] > 5 && kFarthest.velocity[0] < 6);
}

RAWFRAME_TEST(EffectsAndEmittersShareOneViewsRoomAndOrder) {
    Rig rig{effectOf({steam()}), {.maximumParticles = 600}};
    static_cast<void>(rig.place(-10));
    static_cast<void>(rig.place(-30));
    static_cast<void>(rig.place(-40));
    rig.emitters.push_back({.entity = {.slot = 90, .generation = 1},
                            .emitter = {.rate = 64, .lifetime = 1, .speed = 2, .sizeStart = 1, .sizeEnd = 1},
                            .position = {0, 0, -20}});
    static_cast<void>(rig.run(9, 0.125F));
    // Room for two of the three effects, which may hold 256 each, and for
    // the emitter's sixty-five in what they leave; drawn farthest first.
    RAWFRAME_EXPECT(rig.frame.emitters.size() == 3 && rig.frame.emittersLeftOut == 1);
    std::vector<float> depths;
    for (const EmitterDraw& kDraw : rig.frame.emitters) {
        depths.push_back(rig.frame.records[kDraw.first].place[2]);
    }
    RAWFRAME_EXPECT(std::ranges::is_sorted(depths));
    RAWFRAME_EXPECT(rig.frame.records.size() <= 600);
}

RAWFRAME_TEST(ParticlesTakeTurnsByWhereTheyAreWhosesoeverTheyAre) {
    // Two emitters in one place, whose puffs lie among one another's.
    vfx::Emitter one = steam();
    one.angle = {.minimum = -1, .maximum = 1, .parameter = std::nullopt};
    one.shape = {.kind = vfx::ShapeKind::Sphere, .radius = 2};
    vfx::Emitter other = one;
    other.name = "other";
    other.material = 5;
    const auto kPlayed = [&](std::uint32_t otherPicture, std::size_t draws) {
        Rig rig{effectOf({one, other}), {.maximumDraws = draws}};
        static_cast<void>(rig.place(-10));
        rig.materials = {{5, otherPicture}};
        static_cast<void>(rig.run(12, 0.125F));
        return rig;
    };
    // Every particle once, and of one picture each no nearer than the next.
    const Rig kAlike = kPlayed(0, 1);
    const Frame& kFrame = kAlike.frame;
    RAWFRAME_EXPECT(kFrame.emitters.size() == 2 && kFrame.order.size() == kFrame.records.size());
    std::set<std::uint32_t> told;
    std::size_t changes = 0;
    bool sorted = true;
    for (std::size_t at = 0; at < kFrame.order.size(); ++at) {
        const Turn& kTurn = kFrame.order[at];
        const EmitterDraw& kDraw = kFrame.emitters.at(kTurn.emitter);
        told.insert(kTurn.record);
        sorted = sorted && kTurn.record >= kDraw.first && kTurn.record < kDraw.first + kDraw.count;
        if (at > 0) {
            const Turn& kLast = kFrame.order[at - 1];
            sorted = sorted && kFrame.records.at(kLast.record).place[2] <= kFrame.records.at(kTurn.record).place[2];
            changes += kLast.emitter != kTurn.emitter ? 1 : 0;
        }
    }
    RAWFRAME_EXPECT(sorted && told.size() == kFrame.records.size() && changes > 20);
    // The same of two pictures, as long as there are draws for it.
    RAWFRAME_EXPECT(kPlayed(1, 1024).frame.order == kFrame.order);
    const std::vector<Turn> kHeld = kPlayed(1, 20).frame.order;
    std::size_t runs = 1;
    for (std::size_t at = 1; at < kHeld.size(); ++at) {
        runs += kHeld[at - 1].emitter != kHeld[at].emitter ? 1 : 0;
    }
    RAWFRAME_EXPECT(kHeld.size() == told.size() && runs > 2 && runs <= 20);
}

RAWFRAME_TEST(GlowsOfTwoBodiesAreJoinedAsTheyAreDrawn) {
    // One effect of lit sparks that hide nothing, placed twice so that the two
    // lie in one another: a draw tells one body's.
    vfx::Emitter sparks = steam();
    sparks.shape = {.kind = vfx::ShapeKind::Sphere, .radius = 2};
    Rig rig{effectOf({sparks}), {.maximumDraws = 200}};
    static_cast<void>(rig.place(-10));
    static_cast<void>(rig.place(-10));
    rig.materials = {{sparks.material, 0}};
    rig.viewer.sun = Vector{0, 1, 0};
    rig.viewer.lit = [](std::uint32_t) {
        return Falls::Glow;
    };
    const Frame& kFrame = rig.run(12, 0.125F);
    RAWFRAME_EXPECT(kFrame.emitters.size() == 2 && kFrame.emitters[0].channel != kFrame.emitters[1].channel);
    std::size_t draws = 0;
    for (std::size_t at = 0; at < kFrame.order.size(); ++at) {
        const EmitterDraw& kDraw = kFrame.emitters.at(kFrame.order[at].emitter);
        if (at == 0 || kFrame.order[at - 1].emitter != kFrame.order[at].emitter) {
            draws += kDraw.sun.width > 0 ? 5 : 3;
        }
    }
    std::printf("%zu draws of %zu sparks\n", draws, kFrame.order.size());
    RAWFRAME_EXPECT(kFrame.order.size() > 100 && draws > 40 && draws <= 200);
}

RAWFRAME_TEST(WhatFliesThroughSmokeKeepsItsTurns) {
    // Smoke of two materials, and sparks of two that no light falls on, all
    // through one another.
    std::vector<vfx::Emitter> emitters(4, steam());
    std::map<std::uint64_t, std::uint32_t> materials;
    for (std::uint32_t at = 0; at < 4; ++at) {
        emitters[at].name = std::string(1, static_cast<char>('a' + at));
        emitters[at].angle = {.minimum = -1, .maximum = 1, .parameter = std::nullopt};
        emitters[at].shape = {.kind = vfx::ShapeKind::Sphere, .radius = 2};
        emitters[at].material = at + 5;
        materials[at + 5] = at;
    }
    Rig rig{effectOf(emitters), {.maximumDraws = 200}};
    static_cast<void>(rig.place(-10));
    rig.materials = materials;
    rig.viewer.sun = Vector{0, 1, 0};
    rig.viewer.lit = [](std::uint32_t material) {
        return material < 2 ? Falls::Haze : Falls::Nothing;
    };
    const Frame& kFrame = rig.run(12, 0.125F);
    std::set<std::uint32_t> told;
    std::size_t sparks = 0;
    std::size_t smoke = 0;
    bool sorted = true;
    for (std::size_t at = 0; at < kFrame.order.size(); ++at) {
        const Turn& kTurn = kFrame.order[at];
        told.insert(kTurn.record);
        const Turn* const kLast = at > 0 ? &kFrame.order[at - 1] : nullptr;
        const bool kNext = kLast == nullptr || kLast->emitter != kTurn.emitter;
        const bool kSmoke = gathers(kFrame.emitters.at(kTurn.emitter));
        (kSmoke ? smoke : sparks) += kNext ? 1 : 0;
        sorted = sorted && (kSmoke || kLast == nullptr || kLast->ahead >= kTurn.ahead);
    }
    // The sparks change places with none, though the smoke among them would
    // take more draws than there are; and it takes a run a material.
    std::printf("%zu runs of sparks, %zu of smoke\n", sparks, smoke);
    RAWFRAME_EXPECT(sorted && sparks > 20 && smoke == 2);
    RAWFRAME_EXPECT(told.size() == kFrame.records.size() && kFrame.order.size() == told.size());
}

RAWFRAME_TEST(TurnsOfManyMaterialsTakeNoMoreDrawsThanTheyMay) {
    // Twelve lit materials all through one another, three thousand particles
    // from thirty meters off to three.
    constexpr std::uint32_t kKinds = 12;
    constexpr std::uint32_t kAll = 3000;
    std::vector<Drawn> kinds;
    for (std::uint32_t kind = 0; kind < kKinds; ++kind) {
        kinds.push_back({.picture = kind, .draws = 4});
    }
    std::vector<Turn> turns;
    for (std::uint32_t at = 0; at < kAll; ++at) {
        turns.push_back({.record = at,
                         .emitter = (at * 7) % kKinds,
                         .ahead = 30 - (27 * static_cast<float>(at) / static_cast<float>(kAll))});
    }
    struct Made {
        std::size_t draws = 0;
        std::size_t told = 0;
        bool whole = false;
        float worst = 1;
    };
    const auto kJoined = [&](std::size_t most) {
        std::vector<Turn> order = turns;
        Made made{.draws = joinTurns(order, kinds, most)};
        std::set<std::uint32_t> records;
        float nearest = order.front().ahead;
        for (std::size_t at = 0; at < order.size(); ++at) {
            records.insert(order[at].record);
            made.told += at == 0 || order[at - 1].emitter != order[at].emitter ? 4 : 0;
            // How much farther off one is than one drawn before it.
            made.worst = std::max(made.worst, order[at].ahead / nearest);
            nearest = std::min(nearest, order[at].ahead);
        }
        made.whole = records.size() == kAll;
        return made;
    };
    // With room for all, not one leaves its place.
    const Made kFree = kJoined(std::size_t{4} * kAll);
    RAWFRAME_EXPECT(kFree.draws == std::size_t{4} * kAll && kFree.worst == 1 && kFree.whole);
    // Half a thousand draws: most of them used, and what changes places is
    // nowhere farther off by a third than what it is drawn after.
    const Made kHeld = kJoined(512);
    std::printf("drawn %zu of 512, the worst out of place by %.2f\n", kHeld.draws, static_cast<double>(kHeld.worst));
    RAWFRAME_EXPECT(kHeld.draws <= 512 && kHeld.draws > 384 && kHeld.told <= kHeld.draws && kHeld.whole);
    RAWFRAME_EXPECT(kHeld.worst > 1 && kHeld.worst < 1.34F);
    // And with none, one run each.
    const Made kLeast = kJoined(0);
    RAWFRAME_EXPECT(kLeast.draws == std::size_t{4} * kKinds && kLeast.told == kLeast.draws && kLeast.whole);
}

RAWFRAME_TEST(WhatAnEffectHasInTheAirStaysWhenANearerOneStarts) {
    // A view with room for one effect of two hundred and fifty-six, and for
    // an emitter's particles that fill the rest.
    Rig rig{effectOf({steam()}), {.maximumParticles = 400}};
    static_cast<void>(rig.place(-30));
    rig.emitters.push_back({.entity = {.slot = 90, .generation = 1},
                            .emitter = {.rate = 100, .lifetime = 1, .speed = 2, .sizeStart = 1, .sizeEnd = 1},
                            .position = {0, 0, -20}});
    static_cast<void>(rig.run(32, 0.0625F));
    const auto kFar = [&rig] {
        return static_cast<std::size_t>(std::ranges::count_if(rig.frame.records, [](const ParticleRecord& each) {
            return each.place[2] < -25;
        }));
    };
    const auto kNear = [&rig] {
        return static_cast<std::size_t>(std::ranges::count_if(rig.frame.records, [](const ParticleRecord& each) {
            return each.place[2] > -15;
        }));
    };
    const std::size_t kHad = kFar();
    RAWFRAME_EXPECT(kHad > 0 && rig.frame.emittersLeftOut == 0);
    static_cast<void>(rig.place(-10));
    std::size_t before = kHad;
    bool overlapped = false;
    for (int frame = 0; frame < 48; ++frame) {
        static_cast<void>(rig.run(1, 0.0625F));
        // The far one's go a frame's worth at a time as they die, and the
        // near one starts when they are gone.
        RAWFRAME_EXPECT(kFar() <= before && kFar() + (kHad / 4) + 2 >= before);
        overlapped = overlapped || (kFar() > 0 && kNear() > 0);
        before = kFar();
        RAWFRAME_EXPECT(rig.frame.records.size() <= 400);
    }
    RAWFRAME_EXPECT(kFar() == 0 && kNear() > 0 && !overlapped && rig.frame.emittersLeftOut == 1);
    // The one that plays keeps its place while the other is hardly nearer.
    rig.effects[1].position[2] = -31;
    static_cast<void>(rig.run(32, 0.0625F));
    RAWFRAME_EXPECT(kFar() > 0 && std::ranges::none_of(rig.frame.records, [](const ParticleRecord& each) {
                        return each.place[2] > -30.5F && each.place[2] < -25;
                    }));
    // Begun anew alone, it waits until what it has in the air makes room, and is
    // told as one that waits.
    rig.effects.resize(1);
    static_cast<void>(rig.run(48, 0.0625F));
    RAWFRAME_EXPECT(rig.frame.emittersLeftOut == 0);
    rig.effects[0].player.restarts += 1;
    static_cast<void>(rig.update(0.0625F));
    RAWFRAME_EXPECT(rig.frame.emittersLeftOut == 1 && rig.frame.firstLeftOut->effect &&
                    rig.frame.firstLeftOut->why == LeftOut::WaitsForRoom);
}

/// A document as it is kept: each value on a line of its own, two spaces
/// deeper for each it is in. No string here has a brace or a comma.
std::string laidOut(std::string_view text) {
    std::string made;
    std::size_t depth = 0;
    const auto kLine = [&made, &depth] {
        made += '\n';
        made.append(2 * depth, ' ');
    };
    for (const char kChar : text) {
        const bool kCloses = kChar == '}' || kChar == ']';
        if (kCloses) {
            --depth;
            kLine();
        }
        made += kChar;
        if (kChar == '{' || kChar == '[') {
            ++depth;
            kLine();
        } else if (kChar == ',') {
            kLine();
        } else if (kChar == ':') {
            made += ' ';
        }
    }
    return made + '\n';
}

/// An effect of one emitter: its parameter's value, its capacity, and its
/// fields before its life, that, and after it.
std::string effectSaying(std::string_view parameter,
                         std::string_view births,
                         std::string_view life,
                         std::string_view rest,
                         std::string_view more = "") {
    std::string text = R"({"kind":"particles.vfx","formatVersion":1,"parameters":[{"name":"p","value":)";
    text += parameter;
    text += R"(}],"emitters":[{"name":"e",)";
    text += births;
    text += R"(,"lifetime":)";
    text += life;
    text += rest;
    text += "}";
    text += more;
    text += "]}";
    return laidOut(text);
}

RAWFRAME_TEST(WhatIsReadAtItsLimitsPlays) {
    // Each document at the edge of what the reader takes, which Maul VFX,
    // with limits of its own, has to make an effect of.
    constexpr std::string_view kSome = R"("capacity":4,"rate":2)";
    constexpr std::string_view kP = R"("parameter":"p"})";
    const auto kRange = [&](std::string_view value) {
        return std::string{R"({"minimum":)"} + std::string{value} + R"(,"maximum":)" + std::string{value} + "," +
               std::string{kP};
    };
    std::vector<std::string> documents = {
        effectSaying("-100000", R"("capacity":65536,"rate":100000)", "0.001", ""),
        effectSaying("-100000", R"("capacity":4,"rate":1,"rateParameter":"p")", "3600", ""),
        effectSaying("10000", R"("capacity":4,"rate":10,"ratePerMeter":1,"rateParameter":"p")", "1", ""),
        effectSaying("2", R"("capacity":4,"ratePerMeter":10000)", "1", ""),
        effectSaying("2",
                     R"("capacity":4,"ratePerMeter":2,"stretch":0.01,"rateOverStretch":[{"time":0.5,"value":5000}])",
                     "1",
                     ""),
        effectSaying(
            "10000",
            R"("capacity":4,"ratePerMeter":0.5,"stretch":100000,"rateOverStretch":[{"time":0},{"time":1,"value":2}],"rateParameter":"p")",
            "1",
            ""),
        effectSaying(
            "2", R"("capacity":4,"rate":2,"rateOverLoop":[{"time":0,"value":50000}],"duration":0.001)", "1", ""),
        effectSaying("2",
                     R"("capacity":4,"bursts":[{"time":3600,"minimum":0,"maximum":1000,"cycles":0,"interval":0.001}])",
                     "1",
                     ""),
        effectSaying(
            "2", R"("capacity":4,"bursts":[{"minimum":1000,"maximum":1000}],"delay":3600,"duration":0.001)", "1", ""),
        effectSaying(
            "2", R"("capacity":4,"bursts":[{"minimum":1,"maximum":65536}],"duration":0.001,"loops":1)", "1", ""),
        effectSaying("100000", kSome, kRange("0.036"), ""),
        effectSaying("100000", kSome, "1", R"(,"speed":)" + kRange("1")),
        effectSaying("-100000", kSome, "1", R"(,"speed":)" + kRange("1")),
        effectSaying(
            "-2",
            kSome,
            "1",
            R"(,"way":[2e-06,0,0],"spread":3.141592653589793,"speed":100000,"inherit":10,"gravity":[-100000,100000,100000],"drag":1000)"),
        effectSaying("2", kSome, "1", R"(,"size":100000)"),
        effectSaying("2", kSome, "1", R"(,"size":0,"sizeOverLife":[{"time":0,"value":100000}])"),
        effectSaying(
            "100000", kSome, "1", R"(,"size":)" + kRange("0.01") + R"(,"sizeOverLife":[{"time":1,"value":100}])"),
        effectSaying(
            "2",
            kSome,
            "1",
            R"(,"brightness":1000,"colorOverLife":[{"time":0,"brightness":1000},{"time":1,"color":"00000000","brightness":0}])"),
        effectSaying("15915", kSome, "1", R"(,"angle":)" + kRange("6.28318")),
        effectSaying("100000", kSome, "1", R"(,"turn":)" + kRange("1")),
        effectSaying("2", kSome, "1", R"(,"angle":-6.283185307179586,"turn":-100000)"),
        effectSaying("2", kSome, "1", R"(,"flipbook":{"columns":256,"rows":256,"cycles":1000},"streak":3600)"),
        effectSaying("2", kSome, "1", R"(,"flipbook":{"columns":256,"rows":256,"cycles":0})"),
        effectSaying("2", kSome, "1", R"(,"flipbook":{"columns":2,"cycles":1e-04})"),
        effectSaying(
            "2",
            R"("capacity":65535,"rate":100000)",
            "0.001",
            "",
            R"(,{"name":"f","capacity":1,"from":{"emitter":"e","event":"death","minimum":1024,"maximum":1024,"inherit":1,"color":true},"lifetime":3600})"),
    };
    for (const std::string_view kShape : {R"("kind":"line","at":[100000,-100000,100000],"length":100000)",
                                          R"("kind":"circle","radius":100000,"depth":0)",
                                          R"("kind":"sphere","radius":1e-04)",
                                          R"("kind":"hemisphere","radius":100000)",
                                          R"("kind":"box","half":[100000,1e-04,100000],"depth":0)",
                                          R"("kind":"cone","length":7000,"angle":1.5)",
                                          R"("kind":"cone","radius":99999,"length":0.001,"angle":0.001)"}) {
        for (const std::string_view kHeading : {"", R"(,"heading":"surface")", R"(,"heading":"outward")"}) {
            documents.push_back(effectSaying("2",
                                             kSome,
                                             "1",
                                             std::string{R"(,"shape":{)"} + std::string{kShape} + "}" +
                                                 std::string{kHeading} + R"(,"speed":1)"));
        }
    }
    for (const std::string_view kForce :
         {R"("kind":"wind","world":true,"strength":1000,"vector":[100000,100000,-100000])",
          R"("kind":"wind","strength":1,"strengthParameter":"p","vector":[1,0,0],"at":[100000,0,0],"reach":100000)",
          R"("kind":"game_wind","strength":1000)",
          R"("kind":"game_wind","world":true,"strength":1,"reach":1e-04)",
          R"("kind":"attractor","strength":-100000,"radius":0.001)",
          R"("kind":"attractor","strength":100,"strengthParameter":"p","at":[0,100000,0],"radius":100000)",
          R"("kind":"vortex","strength":100000,"vector":[0,2e-06,0],"pull":-100000)",
          R"("kind":"vortex","strength":-100000,"vector":[100000,100000,100000],"pull":100000)",
          R"("kind":"turbulence","strength":-100000,"vector":[100000,0,0],"frequency":1000,"octaves":8)",
          R"("kind":"turbulence","strength":100000,"frequency":1e-06)"}) {
        documents.push_back(
            effectSaying("1000", kSome, "1", std::string{R"(,"forces":[{)"} + std::string{kForce} + "}]"));
    }
    for (const std::string_view kCollider : {R"("kind":"plane","at":[100000,0,0],"normal":[0,0,2e-06])",
                                             R"("kind":"sphere","inside":true,"radius":0.001)",
                                             R"("kind":"sphere","world":true,"radius":100000)",
                                             R"("kind":"box","inside":true,"half":[1e-04,100000,100000])"}) {
        documents.push_back(effectSaying(
            "2",
            kSome,
            "1",
            std::string{R"(,"collision":{"bounce":1,"friction":1,"lifeLoss":1,"radius":100000,"colliders":[{)"} +
                std::string{kCollider} + "}]}"));
    }
    for (const std::string& kText : documents) {
        auto read = vfx::readVfx(kText);
        if (!read.has_value()) {
            std::printf("not read: %s\n%s\n", std::string{read.error().description()}.c_str(), kText.c_str());
        }
        RAWFRAME_EXPECT(read.has_value());
        if (!read.has_value()) {
            continue;
        }
        Rig rig{std::move(*read)};
        rig.viewer.sees = [](const Vector&, float) {
            return true;
        };
        static_cast<void>(rig.place(-5));
        static_cast<void>(rig.update(0.01F));
        static_cast<void>(rig.update(0.01F));
        if (rig.frame.emittersLeftOut != 0) {
            std::printf("not played: %s\n", kText.c_str());
        }
        RAWFRAME_EXPECT(rig.frame.emittersLeftOut == 0);
    }
}

RAWFRAME_TEST(AnEffectThatCannotPlayIsLeftOut) {
    Rig rig{effectOf({steam()})};
    static_cast<void>(rig.place(-5, 7));
    rig.place(-5).rotation = {0, 0, 0, 2};
    rig.place(-5).position[0] = std::numeric_limits<double>::infinity();
    static_cast<void>(rig.run(3, 0.125F));
    RAWFRAME_EXPECT(rig.frame.records.empty() && rig.frame.emittersLeftOut == 3 &&
                    rig.frame.firstLeftOut->why == LeftOut::Unsound);
    // One that names none any more plays none, and nothing is wrong; what
    // it had in the air lives on.
    rig.effects.resize(1);
    rig.effects[0].player.vfx = 1;
    static_cast<void>(rig.run(9, 0.125F));
    rig.effects[0].player.vfx = 0;
    static_cast<void>(rig.run(4, 0.125F));
    RAWFRAME_EXPECT(rig.frame.records.size() >= 30 && rig.frame.records.size() <= 34 && rig.frame.emittersLeftOut == 0);
    // Begun anew where its turn is not whole, it waits for one that is.
    rig.effects[0].player.vfx = 1;
    static_cast<void>(rig.run(1, 0.125F));
    rig.effects[0].player.restarts += 1;
    rig.effects[0].rotation = {0, 0.6F, 0, 0.6F};
    static_cast<void>(rig.run(1, 0.125F));
    RAWFRAME_EXPECT(rig.frame.emittersLeftOut == 1 && rig.frame.firstLeftOut->why == LeftOut::Unsound);
    rig.effects[0].rotation = {0, 0, 0, 1};
    static_cast<void>(rig.run(1, 0.125F));
    RAWFRAME_EXPECT(rig.frame.emittersLeftOut == 0);
}

RAWFRAME_TEST(ALitEffectKnowsItsBody) {
    // Two emitters of one effect, the second beside the first toward the
    // sun, and an entity's own emitter, with a material no light falls on.
    vfx::Emitter behind = steam();
    behind.angle = {.minimum = 1, .maximum = 1, .parameter = std::nullopt};
    // Thin steam: what stands behind it is dimmed, not black.
    behind.color = 0xFFFFFF30;
    behind.material = 5;
    vfx::Emitter toward = behind;
    toward.name = "toward";
    toward.shape.at = {1, 0, 0};
    Rig rig{effectOf({behind, toward})};
    static_cast<void>(rig.place(-5));
    rig.emitters.push_back({.entity = {.slot = 90, .generation = 1},
                            .emitter = {.rate = 64, .lifetime = 1, .speed = 2, .sizeStart = 1, .sizeEnd = 1},
                            .position = {0, 0, -20}});
    rig.materials = {{5, 1}};
    rig.viewer.sun = Vector{1, 0, 0};
    rig.viewer.lit = [](std::uint32_t material) {
        return material == 1 ? Falls::Haze : Falls::Nothing;
    };
    static_cast<void>(rig.run(12, 0.125F));
    RAWFRAME_EXPECT(rig.frame.emitters.size() == 3);
    // How deep each stands in the shade, as halves, which rise as they do.
    std::uint16_t deepToward = 0;
    std::uint16_t deepBehind = 0;
    std::uint16_t deepestSky = 0;
    for (const EmitterDraw& kDraw : rig.frame.emitters) {
        RAWFRAME_EXPECT(kDraw.lit == (kDraw.material == 1));
        for (const ParticleRecord& kRecord : std::span{rig.frame.records}.subspan(kDraw.first, kDraw.count)) {
            if (!kDraw.lit) {
                RAWFRAME_EXPECT(kRecord.cover[0] == 0 && kRecord.body[0] == 0);
                continue;
            }
            const bool kToward = kRecord.place[0] > 0.5F;
            (kToward ? deepToward : deepBehind) = std::max(kToward ? deepToward : deepBehind, kRecord.cover[0]);
            deepestSky = std::max(deepestSky, kRecord.cover[1]);
            RAWFRAME_EXPECT(kToward ? kRecord.body[0] > 40 : kRecord.body[0] < -40);
            // One radian, a half.
            RAWFRAME_EXPECT(kRecord.angle == 0x3C00);
        }
    }
    // Those behind twice as deep, one in a half's exponent; and the lower
    // beneath the upper.
    RAWFRAME_EXPECT(deepBehind > deepToward + 0x200 && deepestSky > 0x3000);
    // The two cast one shadow away from the sun, not the entity's own emitter.
    RAWFRAME_EXPECT(rig.frame.shadows.size() == 1 && rig.frame.shadows[0].away[0] < 0 &&
                    rig.frame.shadowCells.size() ==
                        std::size_t{rig.frame.shadows[0].size} * rig.frame.shadows[0].size &&
                    std::ranges::any_of(
                        rig.frame.shadowCells,
                        [](const ShadowCell& cell) {
                            return cell[0] > 0x3000;
                        }));
    // And the same one where a parameter makes them as large.
    behind.size.parameter = 0;
    toward.size.parameter = 0;
    Rig turned{effectOf({behind, toward}, {{.name = "girth", .value = 1}})};
    static_cast<void>(turned.place(-5));
    turned.emitters = rig.emitters;
    turned.materials = rig.materials;
    turned.viewer = rig.viewer;
    static_cast<void>(turned.run(12, 0.125F));
    RAWFRAME_EXPECT(turned.frame.shadowCells == rig.frame.shadowCells);
}

RAWFRAME_TEST(ABodyIsWholeToTheSunWhateverTheEyeSees) {
    vfx::Emitter low = steam();
    low.gravity = {0, 0, 0};
    vfx::Emitter high = low;
    high.name = "high";
    high.shape.at = {0, 30, 0};
    Rig rig{effectOf({low, high})};
    static_cast<void>(rig.place(-5));
    rig.viewer.sun = Vector{0, 1, 0};
    rig.viewer.lit = [](std::uint32_t) {
        return Falls::Haze;
    };
    static_cast<void>(rig.run(12, 0.125F));
    RAWFRAME_EXPECT(rig.frame.emitters.size() == 2 && rig.frame.unseen.empty());
    const SunSquare kWhole = rig.frame.emitters[0].sun;
    // The eye sees the lower alone, no time gone by: the upper is still told,
    // and the square is the same.
    rig.viewer.sees = [](const Vector& center, float) {
        return center[1] < 10;
    };
    static_cast<void>(rig.update(0));
    RAWFRAME_EXPECT(rig.frame.emitters.size() == 1 && rig.frame.unseen.size() == 1);
    if (rig.frame.emitters.size() == 1 && rig.frame.unseen.size() == 1) {
        RAWFRAME_EXPECT(kWhole.width > 1 && rig.frame.emitters[0].sun == kWhole && rig.frame.unseen[0].sun == kWhole);
        RAWFRAME_EXPECT(rig.frame.unseen[0].count > 0 && rig.frame.records.at(rig.frame.unseen[0].first).place[1] > 20);
    }
    // As the effect goes on its way the square goes by whole texels, and not
    // off what it shows.
    rig.viewer.sees = [](const Vector&, float) {
        return true;
    };
    float worst = 0;
    int steps = 0;
    float width = kWhole.width;
    for (int at = 0; at < 60; ++at) {
        rig.effects[0].position[0] += 0.0371;
        static_cast<void>(rig.update(1.0F / 60));
        const SunSquare& kNow = rig.frame.emitters[0].sun;
        steps += kNow.width != width ? 1 : 0;
        width = kNow.width;
        const float kTexels = kNow.middle[0] * static_cast<float>(kSunTexels) / kNow.width;
        worst = std::max(worst, std::abs(kTexels - std::round(kTexels)));
    }
    std::printf(
        "%.3f m wide and then %.3f in %d steps, off the whole texels by %.4f\n", kWhole.width, width, steps, worst);
    RAWFRAME_EXPECT(steps < 8 && worst < 0.01F && rig.frame.emitters[0].sun.middle[0] > 0.5F);
    // Nothing of a body that the eye does not see at all, and none by night.
    rig.viewer.sees = [](const Vector&, float) {
        return false;
    };
    RAWFRAME_EXPECT(rig.update(0).emitters.empty() && rig.frame.unseen.empty());
    rig.viewer.sees = [](const Vector&, float) {
        return true;
    };
    rig.viewer.sun = std::nullopt;
    static_cast<void>(rig.update(0));
    RAWFRAME_EXPECT(rig.frame.emitters.size() == 2 && rig.frame.emitters[0].sun == SunSquare{});
}

RAWFRAME_TEST(ASurfaceTakesABodysShadeAndIsNoPartOfIt) {
    vfx::Emitter leaves = steam();
    leaves.name = "leaves";
    leaves.material = 6;
    leaves.shape.at = {0.25F, -1, 0};
    vfx::Emitter thin = steam();
    thin.thickness = 2;
    const auto kPlayed = [](std::vector<vfx::Emitter> emitters, Falls first = Falls::Haze, bool leavesAlone = false) {
        Rig rig{effectOf(std::move(emitters))};
        static_cast<void>(rig.place(-5));
        rig.materials = {{6, 1}};
        rig.viewer.sun = Vector{1, 0, 0};
        rig.viewer.lit = [first](std::uint32_t material) {
            return material == 1 ? Falls::Surface : first;
        };
        if (leavesAlone) {
            rig.viewer.sees = [](const Vector& middle, float) {
                return middle[0] > 0.2F;
            };
        }
        static_cast<void>(rig.run(12, 0.125F));
        return rig;
    };
    const Rig kAlone = kPlayed({thin});
    const Rig kAmong = kPlayed({thin, leaves});
    // The steam knows nothing of the leaves between it and the sun. They read what
    // it hides of the sky from them, and its picture toward the sun.
    std::vector<ParticleRecord> hazy;
    std::size_t leafy = 0;
    std::size_t shaded = 0;
    for (const EmitterDraw& kDraw : kAmong.frame.emitters) {
        RAWFRAME_EXPECT(kDraw.lit && kDraw.surface == (kDraw.material == 1));
        for (const ParticleRecord& kRecord : std::span{kAmong.frame.records}.subspan(kDraw.first, kDraw.count)) {
            if (!kDraw.surface) {
                hazy.push_back(kRecord);
                continue;
            }
            ++leafy;
            shaded += kRecord.cover[1] != 0 ? 1 : 0;
            RAWFRAME_EXPECT(kRecord.body == ParticleRecord{}.body);
        }
        RAWFRAME_EXPECT(kDraw.thickness == 2 && kDraw.channel == kAmong.frame.emitters[0].channel &&
                        kDraw.sun.width > 0 && kDraw.sun == kAlone.frame.emitters[0].sun);
    }
    std::printf("%zu of %zu leaves are in the steam's shade\n", shaded, leafy);
    RAWFRAME_EXPECT(leafy > 60 && shaded > 10 && hazy == kAlone.frame.records);
    RAWFRAME_EXPECT(kAmong.frame.shadowCells == kAlone.frame.shadowCells && !kAlone.frame.shadowCells.empty());
    // The steam out of the view, it shades them all the same.
    const Rig kUnder = kPlayed({thin, leaves}, Falls::Haze, true);
    RAWFRAME_EXPECT(kUnder.frame.emitters.size() == 1 && kUnder.frame.unseen.size() == 1);
    RAWFRAME_EXPECT(kUnder.frame.emitters[0].surface && kUnder.frame.emitters[0].sun.width > 0 &&
                    kUnder.frame.emitters[0].sun == kUnder.frame.unseen.at(0).sun);
    // Much fine dust among it changes little of how thick it is on the mean.
    vfx::Emitter dust = steam();
    dust.name = "dust";
    dust.rate = 200;
    dust.size = {.minimum = 0.05F, .maximum = 0.05F, .parameter = std::nullopt};
    dust.thickness = 0.5F;
    const Rig kDusty = kPlayed({thin, leaves, dust});
    for (const EmitterDraw& kDraw : kDusty.frame.emitters) {
        RAWFRAME_EXPECT(!kDraw.surface || (kDraw.thickness > 1.95F && kDraw.thickness < 2));
    }
    // What only shines shades nothing.
    const Rig kShining = kPlayed({steam(), leaves}, Falls::Glow);
    RAWFRAME_EXPECT(std::ranges::all_of(kShining.frame.records, [](const ParticleRecord& record) {
        return record.cover[1] == 0;
    }));
}

RAWFRAME_TEST(ABodyKeepsItsChannelWhileItIsLit) {
    Rig rig{effectOf({steam()})};
    rig.viewer.sun = Vector{1, 0, 0};
    rig.viewer.lit = [](std::uint32_t) {
        return Falls::Haze;
    };
    for (const double kAhead : {-10.0, -20.0, -30.0, -40.0, -50.0}) {
        static_cast<void>(rig.place(kAhead));
    }
    // The channel of each, by how far ahead it stands.
    const auto kChannels = [&rig] {
        std::map<int, std::uint32_t> made;
        for (const EmitterDraw& kDraw : rig.frame.emitters) {
            const float kAhead = rig.frame.records[kDraw.first].place[2] + static_cast<float>(rig.viewer.eye[2]);
            made[static_cast<int>(std::lround(kAhead / 10))] = kDraw.channel;
        }
        return made;
    };
    static_cast<void>(rig.run(4, 0.125F));
    const std::map<int, std::uint32_t> kFirst = kChannels();
    std::array<int, kBodyChannels> have{};
    for (const auto& [kAhead, kChannel] : kFirst) {
        ++have.at(kChannel);
    }
    std::ranges::sort(have);
    RAWFRAME_EXPECT(kFirst.size() == 5 && have == (std::array{1, 1, 1, 2}));
    // The eye goes past them all and looks at them from the other side: the
    // farthest are the nearest now, and none has another channel.
    rig.viewer.eye[2] = -60;
    rig.viewer.forward = Vector{0, 0, 1};
    rig.viewer.sees = [](const Vector&, float) {
        return true;
    };
    static_cast<void>(rig.update(0.125F));
    RAWFRAME_EXPECT(kChannels() == kFirst);
}

RAWFRAME_TEST(ABodyThatCastsNoShadowAsksNothingOfTheSun) {
    // One more than may cast.
    Rig rig{effectOf({steam()})};
    rig.viewer.sun = Vector{1, 0, 0};
    rig.viewer.lit = [](std::uint32_t) {
        return Falls::Haze;
    };
    for (std::size_t body = 0; body <= kMostBodyShadows; ++body) {
        static_cast<void>(rig.place(-10.0 - (10.0 * static_cast<double>(body))));
    }
    static_cast<void>(rig.run(8, 0.125F));
    std::size_t sunned = 0;
    std::size_t skied = 0;
    for (const EmitterDraw& kDraw : rig.frame.emitters) {
        const auto kAny = [&](std::initializer_list<std::size_t> covers) {
            return std::ranges::any_of(std::span{rig.frame.records}.subspan(kDraw.first, kDraw.count),
                                       [&](const ParticleRecord& record) {
                                           return std::ranges::any_of(covers, [&](std::size_t at) {
                                               return record.cover.at(at) > 0;
                                           });
                                       });
        };
        sunned += kAny({0, 2}) ? 1 : 0;
        skied += kAny({1}) ? 1 : 0;
    }
    RAWFRAME_EXPECT(rig.frame.shadows.size() == kMostBodyShadows && rig.frame.bodiesUncovered == 0);
    RAWFRAME_EXPECT(sunned == kMostBodyShadows && skied == kMostBodyShadows + 1);
    // The eye goes to the other end and looks away from them all, and no time goes
    // by: the one that casts now does so in that very frame.
    rig.viewer.eye[2] = -110;
    rig.viewer.sees = [](const Vector&, float) {
        return false;
    };
    RAWFRAME_EXPECT(rig.update(0).shadows.size() == kMostBodyShadows);
}

RAWFRAME_TEST(APausedWorldIsShadedForTheEyeItIsSeenBy) {
    vfx::Emitter thin = steam();
    thin.color = 0xFFFFFF30;
    // Cells for the coarse cover of one alone.
    Rig rig{effectOf({thin}), {.maximumCoverCells = 400'000}};
    static_cast<void>(rig.place(-5));
    static_cast<void>(rig.place(-50));
    rig.viewer.sun = Vector{0, 1, 0};
    rig.viewer.lit = [](std::uint32_t) {
        return Falls::Haze;
    };
    // Only what stands before the eye is seen.
    rig.viewer.sees = [](const Vector& center, float radius) {
        return center[2] < radius && center[2] > -20;
    };
    static_cast<void>(rig.run(32, 1.0F / 16));
    // Where the particles of the one in view are in the World, along the way
    // up, in order; and whether they hide the sun from one another.
    const auto kSeen = [&rig] {
        std::vector<float> places;
        for (const ParticleRecord& kRecord : rig.frame.records) {
            places.push_back(kRecord.place[1]);
        }
        std::ranges::sort(places);
        return places;
    };
    const auto kShaded = [&rig] {
        return std::ranges::any_of(rig.frame.records, [](const ParticleRecord& record) {
            return record.cover[2] > 0;
        });
    };
    const std::vector<float> kNear = kSeen();
    RAWFRAME_EXPECT(kNear.size() > 60 && kShaded() && rig.frame.bodiesUncovered == 1);
    // No time goes by for a thousand frames, while the eye cuts from one to
    // the other and back: whichever it sees is shaded in that very frame,
    // nothing is born, and nothing moves.
    std::vector<float> far;
    for (int at = 0; at < 1000; ++at) {
        const bool kFar = at / 5 % 2 == 0;
        rig.viewer.eye[2] = kFar ? -45 : 0;
        static_cast<void>(rig.update(0));
        far = kFar && far.empty() ? kSeen() : far;
        RAWFRAME_EXPECT(kShaded() && rig.frame.shadows.size() == 1 && kSeen() == (kFar ? far : kNear));
    }
    // With cells for all, both are shaded; with none, neither.
    rig.limits.maximumCoverCells = Limits{}.maximumCoverCells;
    RAWFRAME_EXPECT(rig.update(0).bodiesUncovered == 0 && rig.frame.shadows.size() == 2);
    rig.limits.maximumCoverCells = 0;
    RAWFRAME_EXPECT(rig.update(0).bodiesUncovered == 2 && rig.frame.shadows.empty() && !kShaded());
}

RAWFRAME_TEST(WornSmokeHidesLessAndItsNoiseGoesAlong) {
    const auto kLitOf = [](float from) {
        vfx::Emitter worn = steam();
        worn.wear = vfx::Wear{.from = from, .to = 1, .scale = 2};
        Rig rig{effectOf({worn})};
        static_cast<void>(rig.place(-5));
        rig.viewer.sun = Vector{0, 1, 0};
        rig.viewer.lit = [](std::uint32_t) {
            return Falls::Haze;
        };
        static_cast<void>(rig.run(32, 1.0F / 16));
        return rig;
    };
    const auto kDeepest = [](const Rig& rig) {
        std::uint16_t deepest = 0;
        for (const ShadowCell& kCell : rig.frame.shadowCells) {
            deepest = std::max(deepest, kCell[0]);
        }
        return deepest;
    };
    // What the air has eaten whole is there and hides nothing.
    Rig rig = kLitOf(0);
    const Rig kGone = kLitOf(1);
    RAWFRAME_EXPECT(!kGone.frame.records.empty() && kDeepest(kGone) == 0 && kDeepest(rig) > 0x3000);
    // Its noise goes as fast as its smoke does, and the eye, at rest, the
    // other way through it.
    float smokes = 0;
    float eaten = 0;
    for (const ParticleRecord& kRecord : rig.frame.records) {
        smokes += kRecord.through * kRecord.velocity[1];
        eaten += kRecord.through;
    }
    const WearDraw kLast = rig.frame.emitters.at(0).wear.value_or(WearDraw{});
    static_cast<void>(rig.update(1.0F / 16));
    const WearDraw kNow = rig.frame.emitters.at(0).wear.value_or(WearDraw{});
    const float kWent = (smokes / eaten) / 16 / kNow.across;
    RAWFRAME_EXPECT(smokes > 0 && kNow.across == 8);
    RAWFRAME_EXPECT(near(std::remainder(kLast.eye[1] - kNow.eye[1], 2.0F), kWent, 1e-4F));
}

RAWFRAME_TEST(ViewsOfAnEffectHaveItsNoiseAtOnePlace) {
    // A slow plume, and a fast one far to the side that one of two eyes
    // does not see.
    vfx::Emitter slow = steam();
    slow.wear = vfx::Wear{.scale = 2};
    vfx::Emitter fast = slow;
    fast.speed = {.minimum = 6, .maximum = 6, .parameter = std::nullopt};
    fast.shape.at = {50, 0, 0};
    Rig both{effectOf({slow, fast})};
    Rig one{effectOf({slow, fast})};
    static_cast<void>(both.place(-5));
    static_cast<void>(one.place(-5));
    one.viewer.sees = [](const Vector& center, float) {
        return center[0] < 25;
    };
    static_cast<void>(both.run(32, 1.0F / 16));
    static_cast<void>(one.run(32, 1.0F / 16));
    RAWFRAME_EXPECT(both.frame.emitters.size() == 2 && one.frame.emitters.size() == 1);
    RAWFRAME_EXPECT(one.frame.records.size() == one.frame.emitters.at(0).count);
    const WearDraw kOne = one.frame.emitters.at(0).wear.value_or(WearDraw{});
    const WearDraw kBoth = both.frame.emitters.at(0).wear.value_or(WearDraw{});
    // Four meters a second on the mean, not the slow one's two.
    RAWFRAME_EXPECT(kOne == kBoth && kOne.eye[1] != 0);
}

RAWFRAME_TEST(AFrameMovedToAnotherEyeIsWhatThatEyeWouldPlay) {
    // Worn smoke in the sun, so that it has a noise and casts a shadow, a
    // trail beside it, and an eye apart along every axis; the noise's cube is
    // crossed on the way.
    vfx::Emitter worn = steam();
    worn.material = 1;
    worn.size = {.minimum = 0.5F, .maximum = 0.5F, .parameter = std::nullopt};
    worn.wear = vfx::Wear{.scale = 0.01F};
    const std::array<double, 3> kApart = {0.0325, -0.01, 0.005};
    std::array<Frame, 2> seen;
    for (const bool kThere : {false, true}) {
        Rig rig{effectOf({worn})};
        static_cast<void>(rig.place(-5));
        rig.materials = {{1, 1}};
        rig.viewer.sun = Vector{0, 1, 0};
        rig.viewer.lit = [](std::uint32_t material) {
            return material == 1 ? Falls::Haze : Falls::Nothing;
        };
        rig.viewer.eye = kThere ? kApart : std::array<double, 3>{};
        const std::array<BeamInstance, 1> kBeams = {
            BeamInstance{.entity = {.slot = 9, .generation = 1},
                         .ribbon = {.toX = 1, .segments = 2, .widthStart = 0.1F, .widthEnd = 0.1F},
                         .position = {0, 0, -4}}};
        for (int at = 0; at < 6; ++at) {
            rig.particles.update(
                rig.frame, rig.emitters, {}, kBeams, rig.effects, rig.viewer, rig.materials, rig.limits, 0.125F);
        }
        seen.at(kThere ? 1 : 0) = rig.frame;
    }
    auto& [moved, kPlayed] = seen;
    RAWFRAME_EXPECT(moved.records.size() > 32 && moved.shadows.size() == 1 && moved.ribbonPoints.size() == 3);
    moveEye(moved, kApart);
    const auto kAlike = [](const auto& one, const auto& other) {
        return near(one[0], other[0], 1e-5F) && near(one[1], other[1], 1e-5F) && near(one[2], other[2], 1e-5F);
    };
    RAWFRAME_EXPECT(
        std::ranges::equal(moved.records, kPlayed.records, kAlike, &ParticleRecord::place, &ParticleRecord::place));
    RAWFRAME_EXPECT(
        std::ranges::equal(moved.shadows, kPlayed.shadows, kAlike, &BodyShadow::corner, &BodyShadow::corner));
    RAWFRAME_EXPECT(
        std::ranges::equal(moved.ribbonPoints, kPlayed.ribbonPoints, kAlike, &RibbonPoint::place, &RibbonPoint::place));
    const std::optional<WearDraw>& kNoise = moved.emitters.at(0).wear;
    const std::optional<WearDraw>& kWanted = kPlayed.emitters.at(0).wear;
    RAWFRAME_EXPECT(kNoise.has_value() && kWanted.has_value());
    for (std::size_t axis = 0; kNoise && kWanted && axis < 3; ++axis) {
        // The same place in the noise, which comes again every two cubes.
        const double kOff = (double{kNoise->eye.at(axis)} - kWanted->eye.at(axis)) / 2;
        RAWFRAME_EXPECT(kNoise->eye.at(axis) >= 0 && kNoise->eye.at(axis) <= 2 &&
                        std::abs(kOff - std::round(kOff)) < 1e-4);
    }
}

RAWFRAME_TEST(WhatIsBornOfWornSmokeHasTheColorItWasGiven) {
    vfx::Emitter worn = steam();
    worn.color = 0xFF0000FF;
    worn.wear = vfx::Wear{.scale = 2};
    vfx::Emitter born = steam();
    born.rate = 0;
    born.from = vfx::From{.emitter = 0, .event = vfx::Event::Death, .color = true};
    Rig rig{effectOf({worn, born})};
    static_cast<void>(rig.place(-5));
    static_cast<void>(rig.run(24, 1.0F / 16));
    RAWFRAME_EXPECT(rig.frame.emitters.size() == 2);
    for (const EmitterDraw& kDraw : rig.frame.emitters) {
        for (const ParticleRecord& kRecord : std::span{rig.frame.records}.subspan(kDraw.first, kDraw.count)) {
            // The worn one's own opacity says what is left of it.
            const float kLeft =
                kDraw.wear ? std::pow(1 - std::pow(kDraw.wear->wear.at(kRecord.through), 2.0F), 1.8F) : 1;
            RAWFRAME_EXPECT(near(kRecord.color[3], kLeft, 1e-2F) && near(kRecord.color[1], 0));
        }
    }
}
