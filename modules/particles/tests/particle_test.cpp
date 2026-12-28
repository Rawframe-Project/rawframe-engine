// Particle emitters in a view, simulated by Maul VFX: an emitter spawns
// at its rate, evenly across a frame and along the way it went, and a burst
// at the frame's end each time its count moves; its particles move with
// drag and acceleration as the closed form says; values that change every
// frame keep its rate, and its limit and the view's; what is in the air
// stays there until its life ends, whatever limit is reached; what a game
// changes of its look shows at once; a long frame ages its particles by all of it; emitters are kept by the
// view, or by the particles they left in it, up to the limits, and drawn
// farthest first, as their particles are; an emitter gone keeps nothing;
// its particles inherit its velocity, but nothing of a jump; and a frame
// that holds any is told as a typed event and summed.

#include "rawframe/diagnostics/router.h"
#include "rawframe/particles/particles.h"
#include "rawframe/test/test.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <functional>
#include <limits>
#include <span>
#include <utility>
#include <vector>

using namespace rawframe;
using namespace rawframe::particles;

namespace {

bool near(float a, float b, float within = 1e-3F) {
    return std::abs(a - b) <= within;
}

/// A fountain: sixty-four a second, living a second, a tenth of a meter.
/// Its births fall on whole ticks of the simulation's clock, as frames an
/// eighth of a second long do, eight births each.
constexpr float kEighth = 0.125F;
ParticleEmitter fountain() {
    return ParticleEmitter{.rate = 64, .lifetime = 1, .speed = 2, .spread = 0.3F, .sizeStart = 0.1F, .sizeEnd = 0.1F};
}

/// Sparks that only burst, `count` at a time.
ParticleEmitter sparks(std::uint32_t count) {
    return ParticleEmitter{.lifetime = 1, .sizeStart = 0.1F, .sizeEnd = 0.1F, .burstCount = count};
}

/// One view looking down -Z from the World's origin: it sees what reaches
/// before the eye.
struct Rig {
    Particles particles;
    Frame frame;
    Limits limits;
    std::vector<EmitterInstance> emitters;
    std::uint32_t entities = 0;
    Viewer viewer{.sees =
                      [](const Vector& center, float radius) {
                          return center[2] < radius;
                      },
                  .forward = Vector{0, 0, -1}};

    explicit Rig(Limits held = {}) : limits(held) {
    }

    std::size_t place(ParticleEmitter emitter, double z) {
        emitters.push_back(EmitterInstance{
            .entity = {.slot = ++entities, .generation = 1}, .emitter = emitter, .position = {0, 0, z}});
        return emitters.size() - 1;
    }

    const Frame& update(float elapsed) {
        particles.update(frame, emitters, {}, {}, {}, viewer, {}, limits, elapsed);
        return frame;
    }

    /// The particles the emitter drawn at `place` has in the last frame.
    [[nodiscard]] std::span<const ParticleRecord> of(std::size_t place) const {
        return place < frame.emitters.size()
                   ? std::span{frame.records}.subspan(frame.emitters[place].first, frame.emitters[place].count)
                   : std::span<const ParticleRecord>{};
    }
};

/// Of `before`, a frame's particles, those that live on through a frame that
/// takes `step` of their life; and of `now`, those as old as that at least.
std::size_t living(std::span<const ParticleRecord> before, float step) {
    return static_cast<std::size_t>(std::ranges::count_if(before, [step](const ParticleRecord& each) {
        return each.through + step < 0.999F;
    }));
}
std::size_t aged(std::span<const ParticleRecord> now, float step) {
    return static_cast<std::size_t>(std::ranges::count_if(now, [step](const ParticleRecord& each) {
        return each.through > step * 0.999F;
    }));
}

} // namespace

RAWFRAME_TEST(AnEmitterSpawnsAtItsRateAndBursts) {
    Rig rig;
    ParticleEmitter emitter = fountain();
    emitter.burstCount = 5;
    const std::size_t kFountain = rig.place(emitter, -5);
    // Its first frame owes nothing yet.
    RAWFRAME_EXPECT(rig.update(0).emitters.empty());
    // An eighth of a second: eight, born evenly across it.
    static_cast<void>(rig.update(kEighth));
    RAWFRAME_EXPECT(rig.frame.emitters.size() == 1 && rig.frame.records.size() == 8);
    std::vector<float> ages;
    for (const ParticleRecord& kRecord : rig.of(0)) {
        ages.push_back(kRecord.through);
        RAWFRAME_EXPECT(near(kRecord.size, 0.1F) && kRecord.color == (std::array<float, 4>{1, 1, 1, 1}));
    }
    std::ranges::sort(ages);
    for (std::size_t at = 0; at < ages.size(); ++at) {
        RAWFRAME_EXPECT(near(ages[at], static_cast<float>(at) / 64, 1e-5F));
    }
    // Its count moved twice: two bursts of five beside the steady eight,
    // born at the frame's end as the last of those is.
    rig.emitters[kFountain].emitter.bursts = 2;
    static_cast<void>(rig.update(kEighth));
    RAWFRAME_EXPECT(rig.of(0).size() == 26);
    RAWFRAME_EXPECT(std::ranges::count_if(rig.of(0), [](const ParticleRecord& record) {
                        return record.through < 1e-4F;
                    }) == 11);
    // They live a second: the bursts gone, a second's steady ones stay.
    for (int frame = 0; frame < 20; ++frame) {
        static_cast<void>(rig.update(kEighth));
    }
    RAWFRAME_EXPECT(rig.of(0).size() == 64);
    RAWFRAME_EXPECT(rig.frame.particlesLeftOut == 0 && rig.frame.emittersHeld == 0);
}

RAWFRAME_TEST(ABurstEachFrameIsWhole) {
    // A burst of three a frame for forty frames, living past them all: each
    // one drawn, however many are in the air.
    Rig rig;
    const std::size_t kSparks = rig.place(sparks(3), -5);
    static_cast<void>(rig.update(0));
    for (std::size_t frame = 1; frame <= 40; ++frame) {
        ++rig.emitters[kSparks].emitter.bursts;
        static_cast<void>(rig.update(1.0F / 128));
        RAWFRAME_EXPECT(rig.of(0).size() == frame * 3 && rig.frame.particlesLeftOut == 0);
    }
    // Five in one frame are drawn whole.
    rig.emitters[kSparks].emitter.bursts += 5;
    static_cast<void>(rig.update(1.0F / 128));
    RAWFRAME_EXPECT(rig.of(0).size() == 45 * 3 && rig.frame.particlesLeftOut == 0);
    // One in no time at all is drawn too.
    ++rig.emitters[kSparks].emitter.bursts;
    static_cast<void>(rig.update(0));
    RAWFRAME_EXPECT(rig.of(0).size() == 46 * 3);
    // One longer than its particles live shows the burst it ends with.
    ++rig.emitters[kSparks].emitter.bursts;
    static_cast<void>(rig.update(3));
    RAWFRAME_EXPECT(rig.of(0).size() == 3);
}

RAWFRAME_TEST(ABurstTakenBackIsNotShownTwice) {
    Rig rig;
    const std::size_t kSparks = rig.place(sparks(3), -5);
    std::uint32_t& bursts = rig.emitters[kSparks].emitter.bursts;
    bursts = 7;
    static_cast<void>(rig.update(0));
    // Predicted, rolled back, and predicted again: one burst.
    for (const std::uint32_t kCount : {8U, 7U, 8U}) {
        bursts = kCount;
        static_cast<void>(rig.update(1.0F / 128));
        RAWFRAME_EXPECT(rig.of(0).size() == 3 && rig.frame.particlesLeftOut == 0);
    }
    // The next is another.
    bursts = 9;
    static_cast<void>(rig.update(1.0F / 128));
    RAWFRAME_EXPECT(rig.of(0).size() == 6);
    // Set back on purpose, it counts on from there after a while.
    bursts = 0;
    for (int frame = 0; frame < 5; ++frame) {
        static_cast<void>(rig.update(0.125F));
    }
    RAWFRAME_EXPECT(rig.of(0).size() == 6);
    bursts = 1;
    static_cast<void>(rig.update(1.0F / 128));
    RAWFRAME_EXPECT(rig.of(0).size() == 9);
}

RAWFRAME_TEST(AParticleMovesAsTheClosedFormSays) {
    Rig rig;
    ParticleEmitter emitter = sparks(1);
    emitter.lifetime = 4;
    emitter.speed = 2;
    emitter.drag = 1;
    emitter.accelerationY = -3;
    // Turned so its up is the World's +X; it shrinks, fades from red to
    // blue, and steps through four cells.
    emitter.sizeStart = 1;
    emitter.sizeEnd = 0;
    emitter.colorStart = 0xFF0000FF;
    emitter.colorEnd = 0x0000FF00;
    emitter.columns = 2;
    emitter.rows = 2;
    const std::size_t kSpark = rig.place(emitter, -5);
    rig.emitters[kSpark].way = {1, 0, 0};
    static_cast<void>(rig.update(0));
    ++rig.emitters[kSpark].emitter.bursts;
    static_cast<void>(rig.update(1.0F / 64));
    for (int frame = 0; frame < 64; ++frame) {
        static_cast<void>(rig.update(1.0F / 64));
    }
    RAWFRAME_EXPECT(rig.of(0).size() == 1);
    if (rig.of(0).size() == 1) {
        const ParticleRecord& kRecord = rig.of(0)[0];
        const float kSlowed = 1 - std::exp(-1.0F);
        RAWFRAME_EXPECT(near(kRecord.place[0], 2 * kSlowed) && near(kRecord.place[1], -3 * (1 - kSlowed)) &&
                        near(kRecord.place[2], -5));
        RAWFRAME_EXPECT(near(kRecord.velocity[0], 2 * std::exp(-1.0F)) && near(kRecord.velocity[1], -3 * kSlowed));
        RAWFRAME_EXPECT(near(kRecord.through, 0.25F) && near(kRecord.size, 0.75F) && kRecord.cell <= 1);
        RAWFRAME_EXPECT(near(kRecord.color[0], 0.75F) && near(kRecord.color[2], 0.25F) &&
                        near(kRecord.color[3], 0.75F));
    }
    // Its look is the emitter's now, on the particle in the air.
    rig.emitters[kSpark].emitter.sizeStart = 2;
    rig.emitters[kSpark].emitter.colorStart = 0x00FF00FF;
    static_cast<void>(rig.update(0));
    RAWFRAME_EXPECT(rig.of(0).size() == 1);
    if (rig.of(0).size() == 1) {
        RAWFRAME_EXPECT(near(rig.of(0)[0].size, 1.5F) && near(rig.of(0)[0].color[1], 0.75F));
    }
    // A negative speed goes the other way.
    rig.emitters[kSpark].emitter.speed = -2;
    ++rig.emitters[kSpark].emitter.bursts;
    static_cast<void>(rig.update(0));
    RAWFRAME_EXPECT(std::ranges::any_of(rig.of(0), [](const ParticleRecord& record) {
        return near(record.velocity[0], -2);
    }));
}

RAWFRAME_TEST(ValuesThatChangeEveryFrameKeepTheRate) {
    // Forty a second at a hundred and twenty-eight frames, its speed other
    // every frame and its rate now less and now more: no birth is due within
    // one frame.
    Rig rig;
    ParticleEmitter emitter = fountain();
    emitter.rate = 40;
    emitter.lifetime = 10;
    const std::size_t kFountain = rig.place(emitter, -5);
    for (int frame = 0; frame < 256; ++frame) {
        rig.emitters[kFountain].emitter.speed = 1 + (static_cast<float>(frame) / 256);
        rig.emitters[kFountain].emitter.rate = frame % 32 < 16 ? 30.0F : 50.0F;
        static_cast<void>(rig.update(1.0F / 128));
    }
    RAWFRAME_EXPECT(rig.of(0).size() >= 79 && rig.of(0).size() <= 81);
    // Ten times as many that live a tenth as long, which need the room it
    // already has, while the old ones fill it: all of them are born, and the
    // old ones live on.
    Rig pulling;
    emitter.rate = 100;
    const std::size_t kStack = pulling.place(emitter, -5);
    for (int frame = 0; frame < 640; ++frame) {
        static_cast<void>(pulling.update(1.0F / 64));
    }
    pulling.emitters[kStack].emitter.rate = 1000;
    pulling.emitters[kStack].emitter.lifetime = 1;
    std::size_t leftOut = 0;
    for (int frame = 0; frame < 48; ++frame) {
        leftOut += pulling.update(1.0F / 64).particlesLeftOut;
    }
    std::printf("%zu in the air, %zu left out\n", pulling.frame.records.size(), leftOut);
    RAWFRAME_EXPECT(pulling.frame.records.size() > 1600 && leftOut == 0);
}

RAWFRAME_TEST(WhatAFrameBearsHasItsSpeedAndLife) {
    // Another speed and life at each of a hundred and forty-four frames a
    // second: a burst of each has that frame's.
    Rig rig;
    ParticleEmitter emitter = sparks(4);
    emitter.variation = 0;
    emitter.drag = 0;
    emitter.accelerationY = 0;
    const std::size_t kSparks = rig.place(emitter, -5);
    static_cast<void>(rig.update(0));
    for (int frame = 1; frame <= 64; ++frame) {
        ParticleEmitter& given = rig.emitters[kSparks].emitter;
        given.speed = static_cast<float>(frame) / 4;
        ++given.bursts;
        static_cast<void>(rig.update(1.0F / 144));
        std::size_t these = 0;
        for (const ParticleRecord& kRecord : rig.of(0)) {
            const float kSpeed = std::hypot(kRecord.velocity[0], kRecord.velocity[1], kRecord.velocity[2]);
            these += near(kSpeed, given.speed, 1e-3F) ? 1 : 0;
        }
        RAWFRAME_EXPECT(these == 4 && rig.of(0).size() == static_cast<std::size_t>(frame) * 4);
    }
    // A life of a tenth of a second ends those born with it, no others.
    rig.emitters[kSparks].emitter.lifetime = 0.1F;
    ++rig.emitters[kSparks].emitter.bursts;
    static_cast<void>(rig.update(1.0F / 144));
    RAWFRAME_EXPECT(rig.of(0).size() == 65 * 4);
    static_cast<void>(rig.update(0.125F));
    RAWFRAME_EXPECT(rig.of(0).size() == 64 * 4);
}

RAWFRAME_TEST(ALongFrameAgesParticlesByAllOfIt) {
    Rig rig;
    const std::size_t kSparks = rig.place(sparks(4), -5);
    static_cast<void>(rig.update(0));
    ++rig.emitters[kSparks].emitter.bursts;
    static_cast<void>(rig.update(0.1F));
    RAWFRAME_EXPECT(rig.of(0).size() == 4);
    static_cast<void>(rig.update(0.5F));
    RAWFRAME_EXPECT(rig.of(0).size() == 4 && near(rig.of(0)[0].through, 0.5F, 1e-4F));
    static_cast<void>(rig.update(2));
    RAWFRAME_EXPECT(rig.of(0).empty());
    // A fountain past one has as many as ever, none more.
    rig.emitters.clear();
    rig.place(fountain(), -5);
    static_cast<void>(rig.update(500));
    RAWFRAME_EXPECT(rig.of(0).size() == 64);
}

RAWFRAME_TEST(EmittersAreKeptByTheViewAndTheLimits) {
    Rig rig({.maximumEmitters = 2});
    // Before the eye, nearer and farther; behind it; one not sound; one
    // asking past the limit points.
    rig.place(fountain(), -5);
    rig.place(fountain(), -20);
    rig.place(fountain(), 30);
    ParticleEmitter broken = fountain();
    broken.speed = std::numeric_limits<float>::quiet_NaN();
    rig.place(broken, -6);
    ParticleEmitter greedy = fountain();
    greedy.rate = 5000;
    greedy.lifetime = 60;
    greedy.speed = 0;
    rig.place(greedy, -10);
    static_cast<void>(rig.update(0));
    const Frame& kFrame = rig.update(kEighth);
    // The nearest two in view kept, the farthest first; the third in view
    // past the limit and the unsound left out; the greedy held.
    RAWFRAME_EXPECT(kFrame.emitters.size() == 2 && kFrame.emittersLeftOut == 2 && kFrame.emittersHeld == 1);
    if (kFrame.emitters.size() == 2) {
        RAWFRAME_EXPECT(near(rig.of(0)[0].place[2], -10) && rig.of(1).size() == 8);
        // Held to twenty seconds and to four thousand odd in the air, born
        // evenly over them.
        RAWFRAME_EXPECT(kFrame.emitters[0].lifetime == 20 && rig.of(0).size() == 25);
    }
    for (int frame = 0; frame < 300; ++frame) {
        static_cast<void>(rig.update(0.1F));
    }
    RAWFRAME_EXPECT(rig.of(0).size() >= 4090 && rig.of(0).size() <= 4096);
}

RAWFRAME_TEST(AViewsParticlesGoToTheNearestEmittersFirst) {
    Rig rig({.maximumParticles = 14});
    for (const double kZ : {-5.0, -20.0}) {
        ++rig.emitters[rig.place(sparks(10), kZ)].emitter.bursts;
    }
    static_cast<void>(rig.update(0));
    RAWFRAME_EXPECT(rig.frame.records.empty());
    for (EmitterInstance& each : rig.emitters) {
        ++each.emitter.bursts;
    }
    static_cast<void>(rig.update(0.1F));
    RAWFRAME_EXPECT(rig.frame.emitters.size() == 2 && rig.of(0).size() == 4 && rig.of(1).size() == 10 &&
                    rig.frame.particlesLeftOut == 6);
}

RAWFRAME_TEST(AnEmittersLimitHoldsWhateverChanges) {
    // Its speed another every frame and a burst of all it may hold in each,
    // living past them all: it holds its limit, the first of them.
    Rig rig;
    ParticleEmitter emitter = sparks(5000);
    emitter.rate = 100;
    emitter.lifetime = 5;
    const std::size_t kSparks = rig.place(emitter, -5);
    static_cast<void>(rig.update(0));
    std::size_t before = 0;
    for (int frame = 1; frame <= 60; ++frame) {
        rig.emitters[kSparks].emitter.speed = static_cast<float>(frame) / 60;
        ++rig.emitters[kSparks].emitter.bursts;
        static_cast<void>(rig.update(1.0F / 60));
        // All but the room its steady particles come to need is taken at
        // once, and none goes for what comes after.
        RAWFRAME_EXPECT(rig.of(0).size() >= std::max<std::size_t>(before, 3500) && rig.of(0).size() <= 4096);
        before = rig.of(0).size();
    }
}

RAWFRAME_TEST(WhatIsInTheAirStaysWhenAnEmitterBurstsPastItsLimit) {
    // Bursts of two thousand a second living three, of which it may hold
    // two; and a steady six hundred a second that bursts twice as many.
    ParticleEmitter steady = sparks(1200);
    steady.rate = 600;
    for (ParticleEmitter emitter : {sparks(2000), steady}) {
        emitter.lifetime = 3;
        Rig rig;
        rig.place(emitter, -5);
        static_cast<void>(rig.update(0));
        std::size_t most = 0;
        for (int frame = 1; frame <= 600; ++frame) {
            const std::vector<ParticleRecord> kBefore(rig.of(0).begin(), rig.of(0).end());
            rig.emitters[0].emitter.bursts += frame % 60 == 0 ? 1 : 0;
            constexpr float kStep = 1.0F / 180;
            static_cast<void>(rig.update(1.0F / 60));
            RAWFRAME_EXPECT(aged(rig.of(0), kStep) >= living(kBefore, kStep));
            RAWFRAME_EXPECT(rig.of(0).size() <= 4096);
            most = std::max(most, rig.of(0).size());
            // A burst takes all the room there is beside the steady.
            if (frame == 180 && emitter.rate <= 0) {
                RAWFRAME_EXPECT(rig.of(0).size() == 4096 && rig.frame.particlesLeftOut == 2000 - 96);
            }
        }
        RAWFRAME_EXPECT(most > 4000);
    }
}

RAWFRAME_TEST(WhatIsInTheAirStaysWhenANearerEmitterBursts) {
    // The far one holds five hundred of the view's thousand when the near
    // one, which was quiet, asks for all of it; and the near has them once
    // the far one's life is over.
    Rig rig({.maximumParticles = 1000});
    ParticleEmitter far = fountain();
    far.rate = 500;
    const std::size_t kFar = rig.place(far, -20);
    const std::size_t kNear = rig.place(sparks(900), -5);
    const auto kOf = [&rig](double z) {
        for (std::size_t at = 0; at < rig.frame.emitters.size(); ++at) {
            if (near(rig.of(at)[0].place[2], static_cast<float>(z), 3)) {
                return rig.of(at);
            }
        }
        return std::span<const ParticleRecord>{};
    };
    for (int frame = 0; frame < 120; ++frame) {
        static_cast<void>(rig.update(1.0F / 60));
    }
    RAWFRAME_EXPECT(kOf(-20).size() >= 499);
    for (int frame = 0; frame < 120; ++frame) {
        const std::vector<ParticleRecord> kBefore(kOf(-20).begin(), kOf(-20).end());
        constexpr float kStep = 1.0F / 60;
        ++rig.emitters[kNear].emitter.bursts;
        static_cast<void>(rig.update(kStep));
        RAWFRAME_EXPECT(aged(kOf(-20), kStep) >= living(kBefore, kStep));
        RAWFRAME_EXPECT(rig.frame.records.size() <= 1000);
    }
    RAWFRAME_EXPECT(kOf(-5).size() > 800);
    // Turned off, it shows what it had until that is gone.
    rig.emitters[kNear].emitter.burstCount = 0;
    rig.emitters[kFar].emitter.rate = 0;
    const std::size_t kLiving = living(rig.frame.records, 1.0F / 60);
    static_cast<void>(rig.update(1.0F / 60));
    RAWFRAME_EXPECT(kLiving > 100 && rig.frame.records.size() >= kLiving);
    static_cast<void>(rig.update(1));
    RAWFRAME_EXPECT(rig.frame.records.empty());
}

RAWFRAME_TEST(WhatIsInTheAirStaysWhenEveryFrameHasItsValues) {
    // Smoke of two hundred a second that lives three, at each of a hundred
    // and forty-four frames a second another speed, which its instance
    // takes, and another acceleration, which needs an instance of its own.
    Rig rig;
    ParticleEmitter smoke = fountain();
    smoke.rate = 200;
    smoke.lifetime = 3;
    rig.place(smoke, -5);
    for (int frame = 0; frame < 1440; ++frame) {
        const std::vector<ParticleRecord> kBefore(rig.of(0).begin(), rig.of(0).end());
        rig.emitters[0].emitter.speed = 1 + (static_cast<float>(frame % 288) / 288);
        rig.emitters[0].emitter.accelerationX = static_cast<float>(frame % 288) / 288;
        constexpr float kStep = 1.0F / 432;
        static_cast<void>(rig.update(1.0F / 144));
        RAWFRAME_EXPECT(aged(rig.of(0), kStep) >= living(kBefore, kStep));
    }
    RAWFRAME_EXPECT(rig.of(0).size() >= 597 && rig.of(0).size() <= 603);
    // And for as long a life as there is, forty seconds at most, which the
    // values are taken less often for: as many as its limit has room for if
    // each lived so long, and half as many are alive.
    rig.emitters[0].emitter.lifetime = 20;
    rig.emitters[0].emitter.variation = 1;
    for (int frame = 0; frame < 5000; ++frame) {
        rig.emitters[0].emitter.speed = 1 + (static_cast<float>(frame % 288) / 288);
        rig.emitters[0].emitter.accelerationX = static_cast<float>(frame % 288) / 288;
        static_cast<void>(rig.update(1.0F / 144));
    }
    RAWFRAME_EXPECT(rig.of(0).size() > 1900 && rig.frame.emittersLeftOut == 0);
}

RAWFRAME_TEST(WhatIsInTheAirStaysWhenAnEmitterIsPastTheViewsNumber) {
    Rig rig({.maximumEmitters = 1});
    rig.place(fountain(), -20);
    for (int frame = 0; frame < 16; ++frame) {
        static_cast<void>(rig.update(kEighth));
    }
    // A nearer one comes: the far one spawns no more, and what it has goes
    // as its life ends.
    rig.place(fountain(), -5);
    for (std::size_t frame = 1; frame <= 7; ++frame) {
        static_cast<void>(rig.update(kEighth));
        RAWFRAME_EXPECT(rig.frame.emitters.size() == 2 && rig.of(0).size() == 64 - (8 * frame) &&
                        rig.of(1).size() == 8 * frame);
    }
    static_cast<void>(rig.update(kEighth));
    RAWFRAME_EXPECT(rig.frame.emitters.size() == 1 && rig.of(0).size() == 64);
    static_cast<void>(rig.update(kEighth));
    RAWFRAME_EXPECT(rig.frame.emittersLeftOut == 1 && rig.frame.firstLeftOut->entity == rig.emitters[0].entity &&
                    rig.frame.firstLeftOut->why == LeftOut::PastTheLimit);
}

RAWFRAME_TEST(AViewSimulatesNoMoreThanItsLimit) {
    // Eight emitters that would each hold their limit, in a view with room
    // for four and a half: the nearest whole, the next thinned, the rest
    // left out, and nothing simulated that is not drawn.
    Rig rig({.maximumParticles = 1152, .maximumParticlesPerEmitter = 256});
    ParticleEmitter emitter = fountain();
    emitter.rate = 200;
    for (int at = 0; at < 8; ++at) {
        rig.place(emitter, -20.0 - at);
    }
    for (int frame = 0; frame < 120; ++frame) {
        if (frame >= 60) {
            for (EmitterInstance& each : rig.emitters) {
                each.emitter.speed = 1 + (static_cast<float>(frame) / 60);
            }
        }
        static_cast<void>(rig.update(1.0F / 60));
        RAWFRAME_EXPECT(rig.frame.records.size() <= 1152 && rig.frame.particlesLeftOut == 0);
    }
    RAWFRAME_EXPECT(rig.frame.emitters.size() >= 5 && rig.frame.emittersLeftOut + rig.frame.emitters.size() == 8);
    RAWFRAME_EXPECT(rig.frame.records.size() > 900 && rig.frame.emittersHeld > 0 &&
                    rig.frame.firstLeftOut->why == LeftOut::NoRoom);
    const std::size_t kLast = rig.frame.emitters.size() - 1;
    RAWFRAME_EXPECT(near(rig.of(kLast)[0].place[2], -20, 5) && rig.of(kLast).size() >= 199);
}

RAWFRAME_TEST(ValuesThatSettleHaveAllTheirRoom) {
    // Once its values stand again, an emitter comes to hold as many as one
    // whose values never changed.
    Rig rig;
    ParticleEmitter emitter = fountain();
    emitter.rate = 512;
    const std::size_t kFountain = rig.place(emitter, -5);
    for (int frame = 0; frame < 64; ++frame) {
        rig.emitters[kFountain].emitter.speed = 1 + (static_cast<float>(frame) / 64);
        static_cast<void>(rig.update(1.0F / 64));
    }
    for (int frame = 0; frame < 128; ++frame) {
        static_cast<void>(rig.update(1.0F / 64));
        RAWFRAME_EXPECT(rig.of(0).size() >= 511 && rig.of(0).size() <= 513);
    }
}

RAWFRAME_TEST(ASizeOfAScriptsIsHeldAsItsOtherLengthsAre) {
    // As large as a number may be, and twice that by its variation.
    Rig rig;
    ParticleEmitter vast = fountain();
    vast.sizeStart = 3e38F;
    vast.sizeEnd = 3e38F;
    vast.variation = 1;
    static_cast<void>(rig.place(vast, -5));
    rig.viewer.sun = Vector{0.6F, 0.8F, 0};
    rig.viewer.lit = [](std::uint32_t) {
        return Falls::Haze;
    };
    static_cast<void>(rig.update(kEighth));
    static_cast<void>(rig.update(kEighth));
    RAWFRAME_EXPECT(!rig.of(0).empty());
    float largest = 0;
    for (const ParticleRecord& kRecord : rig.of(0)) {
        RAWFRAME_EXPECT(kRecord.size >= 0 && kRecord.size <= 2e6F);
        largest = std::max(largest, kRecord.size);
    }
    const SunSquare& kSun = rig.frame.emitters.at(0).sun;
    RAWFRAME_EXPECT(largest > 1e5F && kSun.width >= largest && kSun.width < 1e7F);
}

RAWFRAME_TEST(ParticlesAreDrawnFarthestFirst) {
    Rig rig;
    ParticleEmitter emitter = sparks(50);
    emitter.radius = 2;
    const std::size_t kSparks = rig.place(emitter, -5);
    static_cast<void>(rig.update(0));
    // Three bursts, the last in an instance of its own.
    for (int each = 0; each < 3; ++each) {
        ++rig.emitters[kSparks].emitter.bursts;
        static_cast<void>(rig.update(0.1F));
    }
    const auto kFarthestFirst = [&rig] {
        return std::ranges::is_sorted(rig.of(0), {}, [](const ParticleRecord& record) {
            return record.place[2];
        });
    };
    RAWFRAME_EXPECT(rig.of(0).size() == 150 && kFarthestFirst());
    // Each within the sphere, and spread through it.
    float farthest = 0;
    for (const ParticleRecord& kRecord : rig.of(0)) {
        farthest = std::max(farthest, std::hypot(kRecord.place[0], kRecord.place[1], kRecord.place[2] + 5));
    }
    RAWFRAME_EXPECT(farthest <= 2.001F && farthest > 1.7F);
    // In a flat view, the oldest first.
    Rig flat;
    flat.viewer.forward.reset();
    const std::size_t kFlat = flat.place(emitter, -5);
    static_cast<void>(flat.update(0));
    for (int each = 0; each < 4; ++each) {
        ++flat.emitters[kFlat].emitter.bursts;
        static_cast<void>(flat.update(0.1F));
    }
    RAWFRAME_EXPECT(flat.of(0).size() == 200 &&
                    std::ranges::is_sorted(flat.of(0), std::ranges::greater{}, &ParticleRecord::through));
}

RAWFRAME_TEST(AnEmitterGoneKeepsNothing) {
    Rig rig;
    ParticleEmitter emitter = fountain();
    emitter.bursts = 3;
    emitter.burstCount = 4;
    const std::size_t kFountain = rig.place(emitter, -5);
    static_cast<void>(rig.update(0));
    static_cast<void>(rig.update(kEighth));
    // Gone, then back: new, so its count of bursts is not a burst.
    rig.emitters.erase(rig.emitters.begin() + static_cast<std::ptrdiff_t>(kFountain));
    RAWFRAME_EXPECT(rig.update(kEighth).emitters.empty() && rig.frame.records.empty());
    rig.place(emitter, -5);
    static_cast<void>(rig.update(kEighth));
    RAWFRAME_EXPECT(rig.of(0).size() == 8);
}

RAWFRAME_TEST(AnEmitterOutOfViewIsKeptByWhatItLeftInIt) {
    // It goes behind the eye, its particles hanging where they were born.
    Rig rig;
    ParticleEmitter emitter = fountain();
    emitter.speed = 0;
    const std::size_t kEngine = rig.place(emitter, -5);
    static_cast<void>(rig.update(0));
    static_cast<void>(rig.update(kEighth));
    rig.emitters[kEngine].position[2] = 5;
    for (int frame = 0; frame < 6; ++frame) {
        static_cast<void>(rig.update(kEighth));
    }
    RAWFRAME_EXPECT(std::ranges::count_if(rig.of(0), [](const ParticleRecord& record) {
                        return near(record.place[2], -5);
                    }) == 8);
    // Once they are gone, so is it.
    for (int frame = 0; frame < 5; ++frame) {
        static_cast<void>(rig.update(kEighth));
    }
    RAWFRAME_EXPECT(rig.frame.emitters.empty());
}

RAWFRAME_TEST(AnEmitterSeenAgainIsInFullFlow) {
    // A fountain; an engine at eight meters a second whose steam hangs where it
    // was born; and sparks, that burst as the eye turns away, and once more
    // while it is turned.
    Rig rig;
    rig.place(fountain(), -5);
    ParticleEmitter steam = fountain();
    steam.speed = 0;
    const std::size_t kEngine = rig.place(steam, -30);
    const std::size_t kSparks = rig.place(sparks(16), -90);
    const auto kSees = std::exchange(rig.viewer.sees, nullptr);
    std::array<double, 3> ahead{0, 0, -1};
    const auto kFrames = [&](int frames, bool turned) {
        rig.viewer.sees = turned ? [](const Vector&, float) { return false; } : kSees;
        for (int frame = 0; frame < frames; ++frame) {
            rig.emitters[kEngine].position[0] += ahead[0];
            rig.emitters[kEngine].position[2] += ahead[2];
            static_cast<void>(rig.update(kEighth));
        }
    };
    kFrames(11, false);
    rig.emitters[kSparks].emitter.bursts = 1;
    kFrames(1, false);
    RAWFRAME_EXPECT(rig.frame.emitters.size() == 3 && rig.of(0).size() == 16);
    kFrames(10, true);
    RAWFRAME_EXPECT(rig.frame.emitters.empty());
    rig.emitters[kSparks].emitter.bursts = 2;
    kFrames(6, true);
    // The engine turns off to the side.
    ahead = {1, 0, 0};
    kFrames(4, true);
    kFrames(1, false);
    // The farthest first, and nothing of the sparks.
    RAWFRAME_EXPECT(rig.frame.emitters.size() == 2 && rig.frame.particlesLeftOut == 0);
    for (const std::size_t kAt : {0U, 1U}) {
        RAWFRAME_EXPECT(rig.of(kAt).size() >= 64 && rig.of(kAt).size() <= 65);
        RAWFRAME_EXPECT(aged(rig.of(kAt), 0.5F) >= 32 && aged(rig.of(kAt), 0.5F) <= 33);
    }
    // The steam lies over the last second of the engine's way, its turn five
    // eighths of a second ago in it.
    const float kEnd = static_cast<float>(rig.emitters[kEngine].position[2]);
    const bool kAlong = std::ranges::all_of(rig.of(0), [kEnd](const ParticleRecord& record) {
        return near(record.place[0], std::max(5 - (8 * record.through), 0.0F), 0.05F) &&
               near(record.place[2], kEnd + std::max((8 * record.through) - 5, 0.0F), 0.05F);
    });
    RAWFRAME_EXPECT(kAlong);
}

RAWFRAME_TEST(WhatBurstWhileNobodySawTheViewIsOver) {
    // A gun that fired forty times in a minute, a fountain, and a trail that
    // outlasts the minute, all gone on six meters.
    Rig rig{{.maximumParticleLifetime = 100}};
    rig.place(fountain(), -5);
    const std::size_t kGun = rig.place(sparks(16), -90);
    std::vector<TrailInstance> trails = {{.entity = {.slot = 9, .generation = 1},
                                          .ribbon = {.lifetime = 100, .widthStart = 0.2F, .widthEnd = 0.2F},
                                          .position = {0, 0, -5}}};
    const auto kUpdate = [&](float elapsed) {
        rig.particles.update(rig.frame, rig.emitters, trails, {}, {}, rig.viewer, {}, rig.limits, elapsed);
    };
    for (int frame = 0; frame < 12; ++frame) {
        kUpdate(kEighth);
    }
    RAWFRAME_EXPECT(rig.frame.emitters.size() == 1);
    rig.emitters[kGun].emitter.bursts = 40;
    for (EmitterInstance& each : rig.emitters) {
        each.position[0] = 6;
    }
    trails[0].position[0] = 6;
    rig.particles.rested();
    kUpdate(60);
    RAWFRAME_EXPECT(rig.frame.emitters.size() == 1 && rig.of(0).size() >= 64 && rig.of(0).size() <= 65);
    RAWFRAME_EXPECT(rig.frame.ribbons.empty());
    // What bursts from now on is seen.
    ++rig.emitters[kGun].emitter.bursts;
    kUpdate(kEighth);
    RAWFRAME_EXPECT(rig.frame.emitters.size() == 2 && rig.of(0).size() == 16);

    // An engine at twenty meters a second, whose steam hangs for eight seconds
    // where it was born: a minute on, it trails the last eight of its way.
    Rig line;
    ParticleEmitter steam = fountain();
    steam.rate = 8;
    steam.lifetime = 8;
    steam.speed = 0;
    const std::size_t kEngine = line.place(steam, -5);
    static_cast<void>(line.update(0));
    line.emitters[kEngine].position[0] = 1200;
    line.particles.rested();
    static_cast<void>(line.update(60));
    RAWFRAME_EXPECT(line.of(0).size() >= 64 && line.of(0).size() <= 65);
    RAWFRAME_EXPECT(std::ranges::all_of(line.of(0), [](const ParticleRecord& record) {
        return near(record.place[0], 1200 - (160 * record.through), 1.0F);
    }));
}

RAWFRAME_TEST(AnEmitterSeenAgainIsWhatItCameToBe) {
    // Four whose smoke hangs for ten seconds. While they are unseen, for five
    // seconds, one is put three hundred meters away, one comes to live one
    // second, one bears four times as many, and one feels a wind.
    Rig rig;
    ParticleEmitter smoke = fountain();
    smoke.speed = 0;
    smoke.lifetime = 10;
    smoke.rate = 8;
    for (const double kAt : {-500.0, -400.0, -300.0, -200.0}) {
        rig.place(smoke, kAt);
    }
    const auto kSees = rig.viewer.sees;
    const auto kFrames = [&](int frames, bool turned) {
        rig.viewer.sees = turned ? [](const Vector&, float) { return false; } : kSees;
        for (int frame = 0; frame < frames; ++frame) {
            static_cast<void>(rig.update(kEighth));
        }
    };
    const auto kCount = [&rig](std::size_t place, auto is) {
        return std::ranges::count_if(rig.of(place), is);
    };
    kFrames(100, false);
    kFrames(20, true);
    rig.emitters[0].position[0] = 300;
    rig.emitters[1].emitter.lifetime = 1;
    rig.emitters[2].emitter.rate = 32;
    rig.emitters[3].emitter.accelerationX = 2;
    kFrames(20, true);
    kFrames(1, false);
    RAWFRAME_EXPECT(rig.frame.emitters.size() == 4 && rig.frame.particlesLeftOut == 0);
    // What each left with lives on: 39 a frame past five seconds later. What it
    // bore since is as it is now.
    const auto kNear = [](double count, double wanted) {
        return std::abs(count - wanted) <= 2;
    };
    const auto kHere = kCount(0, [](const ParticleRecord& record) {
        return near(record.place[0], 300, 0.01F);
    });
    const auto kThere = kCount(0, [](const ParticleRecord& record) {
        return near(record.place[0], 0, 0.01F);
    });
    RAWFRAME_EXPECT(kNear(kHere, 41) && kNear(kThere, 39) &&
                    rig.of(0).size() == static_cast<std::size_t>(kHere + kThere));
    RAWFRAME_EXPECT(kNear(static_cast<double>(rig.of(1).size()), 39 + 8));
    RAWFRAME_EXPECT(kNear(static_cast<double>(rig.of(2).size()), 39 + 164));
    RAWFRAME_EXPECT(kNear(kCount(3,
                                 [](const ParticleRecord& record) {
                                     const float kAge = 10 * record.through;
                                     return record.through < 0.51F &&
                                            near(record.place[0], kAge * kAge, 0.05F * (1 + kAge));
                                 }),
                          41));
    // Unseen for longer than all that lived: nothing old is left.
    kFrames(80, true);
    kFrames(1, false);
    RAWFRAME_EXPECT(kNear(static_cast<double>(rig.of(1).size()), 8));
}

RAWFRAME_TEST(AnEmittersWayOutlastsTheLifeItHad) {
    // Steam that lives a second behind an engine at eight meters a second, and
    // comes to live ten while it is unseen for five: it lies along all of them.
    Rig rig;
    ParticleEmitter steam = fountain();
    steam.speed = 0;
    const std::size_t kEngine = rig.place(steam, -30);
    const auto kSees = rig.viewer.sees;
    const auto kFrames = [&](int frames, bool turned) {
        rig.viewer.sees = turned ? [](const Vector&, float) { return false; } : kSees;
        for (int frame = 0; frame < frames; ++frame) {
            rig.emitters[kEngine].position[2] -= 1;
            static_cast<void>(rig.update(kEighth));
        }
    };
    kFrames(10, false);
    kFrames(39, true);
    rig.emitters[kEngine].emitter.lifetime = 10;
    kFrames(1, true);
    kFrames(1, false);
    const auto kEnd = static_cast<float>(rig.emitters[kEngine].position[2]);
    RAWFRAME_EXPECT(rig.of(0).size() >= 300 && std::ranges::all_of(rig.of(0), [kEnd](const ParticleRecord& record) {
                        return near(record.place[2], kEnd + (80 * record.through), 0.05F);
                    }));
}

RAWFRAME_TEST(EmittersSeenAgainShareTheRoomThereIs) {
    // Each would fill the view alone. The eye turns from the one to the other.
    Rig rig({.maximumParticles = 80});
    rig.place(fountain(), -5);
    rig.place(fountain(), 5);
    const auto kAhead = rig.viewer.sees;
    const auto kBehind = [](const Vector& center, float radius) {
        return center[2] > -radius;
    };
    for (int turn = 0; turn < 6; ++turn) {
        rig.viewer.sees = turn % 2 == 0 ? std::function<bool(const Vector&, float)>{kAhead} : kBehind;
        for (int frame = 0; frame < 12; ++frame) {
            static_cast<void>(rig.update(kEighth));
            RAWFRAME_EXPECT(rig.frame.records.size() <= 80 && rig.frame.particlesLeftOut == 0);
        }
        RAWFRAME_EXPECT(rig.of(0).size() >= 60);
    }
}

RAWFRAME_TEST(ManyEmittersSeenAgainComeOneAfterAnother) {
    // Three that hold as many as an emitter may for as long as a particle
    // lives: each is all a frame catches up on.
    Rig rig;
    ParticleEmitter smoke = fountain();
    smoke.rate = 300;
    smoke.lifetime = 20;
    for (const double kAt : {-5.0, -6.0, -7.0}) {
        rig.place(smoke, kAt);
    }
    const auto kSees = rig.viewer.sees;
    for (const bool kTurned : {false, true}) {
        rig.viewer.sees = kTurned ? [](const Vector&, float) { return false; } : kSees;
        for (int frame = 0; frame < 170; ++frame) {
            static_cast<void>(rig.update(kEighth));
        }
    }
    rig.viewer.sees = kSees;
    for (const std::size_t kCame : {1U, 2U, 3U, 3U}) {
        static_cast<void>(rig.update(kEighth));
        RAWFRAME_EXPECT(rig.frame.emitters.size() == kCame && rig.frame.records.size() >= kCame * 4000);
    }
}

RAWFRAME_TEST(AnEmittersParticlesInheritItsVelocity) {
    Rig rig;
    ParticleEmitter emitter = fountain();
    emitter.inherit = 0.5F;
    emitter.speed = 0;
    emitter.burstCount = 1;
    const std::size_t kFountain = rig.place(emitter, -5);
    // Where it was not drawn the frame before, it gives nothing.
    static_cast<void>(rig.update(kEighth));
    RAWFRAME_EXPECT(std::ranges::all_of(rig.of(0), [](const ParticleRecord& record) {
        return near(record.velocity[0], 0);
    }));
    // A meter to the right in an eighth of a second: half of eight meters a
    // second, a burst's too, born along the way.
    rig.emitters[kFountain].position[0] = 1;
    ++rig.emitters[kFountain].emitter.bursts;
    static_cast<void>(rig.update(kEighth));
    std::size_t moving = 0;
    for (const ParticleRecord& kRecord : rig.of(0)) {
        if (kRecord.through < 0.1245F) {
            ++moving;
            RAWFRAME_EXPECT(near(kRecord.velocity[0], 4, 0.05F));
            // Born where the emitter was then, and gone on at half its
            // speed.
            RAWFRAME_EXPECT(near(kRecord.place[0], 1 - (4 * kRecord.through), 0.01F));
        }
    }
    RAWFRAME_EXPECT(moving == 9 && rig.frame.emittersHeld == 0);
    // A jump gives nothing of itself, is held, and leaves none on the way.
    rig.emitters[kFountain].position[0] = 1001;
    ++rig.emitters[kFountain].emitter.bursts;
    static_cast<void>(rig.update(kEighth));
    RAWFRAME_EXPECT(rig.frame.emittersHeld == 1);
    RAWFRAME_EXPECT(std::ranges::count_if(rig.of(0), [](const ParticleRecord& record) {
                        return near(record.place[0], 1001) && near(record.velocity[0], 0);
                    }) == 9);
}

RAWFRAME_TEST(AMoveInNoTimeIsTheNextFramesToGo) {
    Rig rig;
    ParticleEmitter emitter = fountain();
    emitter.inherit = 1;
    emitter.speed = 0;
    const std::size_t kFountain = rig.place(emitter, -5);
    static_cast<void>(rig.update(0));
    // Moved while no time passes, then a frame of time: its particles are
    // born along the way at the speed it went, as if the two were one.
    rig.emitters[kFountain].position[0] = 1;
    RAWFRAME_EXPECT(rig.update(0).records.empty());
    static_cast<void>(rig.update(kEighth));
    RAWFRAME_EXPECT(rig.of(0).size() == 8 && rig.frame.emittersHeld == 0);
    for (const ParticleRecord& kRecord : rig.of(0)) {
        RAWFRAME_EXPECT(near(kRecord.velocity[0], 8, 0.05F) && near(kRecord.place[0], 1, 0.01F));
    }
}

RAWFRAME_TEST(AFrameHoldingParticlesIsTold) {
    // A sink that counts what reaches it by code.
    struct Counted final : diagnostics::Sink {
        int held = 0;
        void accept(const diagnostics::Record& record) noexcept override {
            held += record.identity.code == "particles_held" ? 1 : 0;
        }
    };
    Counted counted;
    std::array<diagnostics::Sink*, 1> sinks = {&counted};
    diagnostics::Router router({}, sinks);
    Rig rig;
    rig.place(fountain(), -5);
    Tally tally;
    tally.add(rig.update(0.1F), router.emitter());
    RAWFRAME_EXPECT(counted.held == 0);
    // Past the rate's limit point: held, told, and summed.
    rig.emitters[0].emitter.rate = 5000;
    tally.add(rig.update(0.1F), router.emitter());
    RAWFRAME_EXPECT(counted.held == 1);
    // What only waits to warm up is no fault.
    Frame waits;
    waits.leaveOut({.why = LeftOut::WarmsLater});
    tally.add(waits, router.emitter());
    RAWFRAME_EXPECT(counted.held == 1);
    const auto kFields = tally.fields();
    RAWFRAME_EXPECT(kFields.size() == 8);
}
