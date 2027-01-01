#include "fixture.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <numeric>
#include <vector>

using namespace rawframe;
using namespace rawframe::physics;
using namespace rawframe::physics3d;
using namespace rawframe::physics3d_fixture;

// A character held to what the world does, at the sizes and the tick rates a
// game may have: a rule that is right for one of them is easily wrong for another.
namespace {

struct Size {
    float radius;
    float halfHeight;

    [[nodiscard]] float tall() const {
        return 2 * (radius + halfHeight);
    }
};
constexpr std::array<Size, 3> kSizes = {{{0.15F, 0.2F}, {0.35F, 0.55F}, {1.0F, 1.5F}}};
constexpr float kGravity = 20;
/// How deep in what it meets a sweep of Maul3D ends.
constexpr float kSlop = 0.005F;

/// A Scene ticked at `rate`, with one character of `size` in it.
struct Place : Scene {
    std::uint32_t rate;
    Size size;
    world::EntityHandle who{};

    Place(std::uint32_t ticks, Size of) : rate(ticks), size(of) {
    }

    world::EntityHandle box(Motion motion, double x, double y, float halfWidth, float halfHeight, float degrees = 0) {
        return body(boxOf(motion, halfWidth, halfHeight), turned(x, y, degrees));
    }

    static Body3D boxOf(Motion motion, float halfWidth, float halfHeight) {
        return Body3D{.motion = static_cast<std::uint8_t>(motion),
                      .shape = static_cast<std::uint8_t>(Shape::Box),
                      .width = halfWidth,
                      .height = halfHeight,
                      .depth = 20,
                      .friction = 0.6F};
    }

    static Pose3D turned(double x, double y, float degrees) {
        const float kRadians = degrees * 3.14159265F / 180;
        return Pose3D{.x = x, .y = y, .qz = std::sin(kRadians / 2), .qw = std::cos(kRadians / 2)};
    }

    void enter(double x, double feet) {
        who = body(Body3D{.motion = static_cast<std::uint8_t>(Motion::Kinematic),
                          .shape = static_cast<std::uint8_t>(Shape::Capsule),
                          .fixedRotation = true,
                          .width = size.radius,
                          .height = size.halfHeight},
                   turned(x, feet + size.radius + size.halfHeight, 0));
        const Character3D kWalks{.groundNormal = 0.7F, .snap = 0.3F, .stepHeight = 0.35F, .mass = 70, .pushRatio = 2};
        RAWFRAME_EXPECT(world.insert(who, *schema->key<Character3D>(), kWalks).has_value());
    }

    Character3D& walker() {
        return *world.get(who, *schema->key<Character3D>());
    }
    bool stands() {
        return walker().ground == static_cast<std::uint8_t>(Ground::Grounded);
    }
    /// A capsule of this radius as tall as it stands now, swept by that way from
    /// beside where it stands.
    RayHit3D swept(float radius, float halfHeight, std::array<double, 3> beside, std::array<float, 3> way) {
        Pose3D from = pose(who);
        from.x += beside[0];
        from.y += beside[1];
        from.z += beside[2];
        return physics->castShape(Probe3D{.shape = static_cast<std::uint8_t>(Shape::Capsule),
                                          .width = radius,
                                          .height = halfHeight,
                                          .without = who},
                                  from,
                                  way,
                                  kEveryClass);
    }
    /// Whether what it says it stands on is there within five centimeters, flat enough
    /// where the character now is: it settles onto a corner after it was told of it. From
    /// where it says, each sweep goes toward the point that the one before it met, until
    /// what it meets faces back along the way: then that is the nearest of it.
    bool standsAsItSays() {
        using Way = std::array<float, 3>;
        const Character3D& said = walker();
        const float kThin = size.radius - 0.01F;
        const auto kMet = [&](const Way& up) {
            std::vector<RayHit3D> met;
            physics->castShapeEach(Probe3D{.shape = static_cast<std::uint8_t>(Shape::Capsule),
                                           .width = kThin,
                                           .height = said.stanceHeight,
                                           .without = who},
                                   pose(who),
                                   {-0.065F * up[0], -0.065F * up[1], -0.065F * up[2]},
                                   kEveryClass,
                                   met);
            return met;
        };
        const Way kSays = {said.groundNormalX, said.groundNormalY, said.groundNormalZ};
        for (const RayHit3D& first : kMet(kSays)) {
            Way up = kSays;
            RayHit3D hit = first;
            for (int pass = 0; pass < 20 && hit.hit && !hit.inside; ++pass) {
                const Way kFaces = {hit.normalX, hit.normalY, hit.normalZ};
                const float kAlike = (up[0] * kFaces[0]) + (up[1] * kFaces[1]) + (up[2] * kFaces[2]);
                if (kAlike > 0.999999F) {
                    if (up[1] >= 0.6998F && hit.fraction * 0.065F < 0.06F) {
                        return true;
                    }
                    break;
                }
                float length = 0;
                for (std::size_t axis = 0; axis < 3; ++axis) {
                    up[axis] = (up[axis] * hit.fraction * 0.065F) + (kFaces[axis] * (kThin - kSlop));
                    length += up[axis] * up[axis];
                }
                for (float& part : up) {
                    part /= std::sqrt(length);
                }
                const std::vector<RayHit3D> kNext = kMet(up);
                const auto kSame = std::ranges::find(kNext, first.entity, &RayHit3D::entity);
                hit = kSame != kNext.end() ? *kSame : RayHit3D{};
            }
        }
        return false;
    }
    /// Whether it has something to stand on within ten centimeters: what it says, or the
    /// edge of a step with ground that is flat enough up to 32 cm below its feet, or no
    /// way down at all. A way down is two centimeters wider than it, and begins up to
    /// thirty centimeters beside it. An edge and a steep side look alike from below, so
    /// flat ground that near under a steep side counts too.
    bool overSomething() {
        const float kHalf = walker().stanceHeight;
        // Nothing at all: beside a wall it presses against, this begins in the wall,
        // so it is asked from two centimeters off too.
        for (const std::array<double, 2>& beside : {std::array{0.0, 0.0},
                                                    std::array{0.02, 0.0},
                                                    std::array{-0.02, 0.0},
                                                    std::array{0.0, 0.02},
                                                    std::array{0.0, -0.02}}) {
            if (!swept(size.radius + 0.01F, kHalf, {beside[0], 0, beside[1]}, {0, -0.1F, 0}).hit) {
                return false;
            }
        }
        if (standsAsItSays()) {
            return true;
        }
        const auto kFlat = [](const RayHit3D& hit) {
            return hit.hit && !hit.inside && hit.normalY >= 0.7F;
        };
        const int kWays = 8;
        for (int way = 0; way < kWays; ++way) {
            const double kTurn = way * 2 * 3.14159265 / kWays;
            const std::array<double, 2> kToward = {std::cos(kTurn), std::sin(kTurn)};
            for (const double part : {0.0, 0.5, 1.0}) {
                const double kAway = part * (static_cast<double>(size.radius) + 0.02);
                if (kFlat(swept(0.005F,
                                0.005F,
                                {kToward[0] * kAway, 0, kToward[1] * kAway},
                                {0, -(kHalf + size.radius + 0.32F), 0}))) {
                    return true;
                }
            }
            for (const float aside : {0.0F, 0.02F, 0.06F, 0.15F, 0.3F}) {
                const std::array<float, 2> kAside = {static_cast<float>(kToward[0]) * aside,
                                                     static_cast<float>(kToward[1]) * aside};
                const bool kGoes = aside == 0 || !swept(size.radius - 0.004F, kHalf, {}, {kAside[0], 0, kAside[1]}).hit;
                if (kGoes && !swept(size.radius + 0.01F,
                                    kHalf,
                                    {static_cast<double>(kAside[0]), 0, static_cast<double>(kAside[1])},
                                    {0, -0.1F, 0})
                                  .hit) {
                    return false;
                }
            }
        }
        return true;
    }
    double feet() {
        return pose(who).y - static_cast<double>(size.radius + walker().stanceHeight);
    }
    [[nodiscard]] int ticksOf(double seconds) const {
        return static_cast<int>(std::lround(seconds * rate));
    }

    /// What a game asks for one that goes at `along` and `across`, and falls unless it stands.
    void wish(float along, float across = 0) {
        Velocity3D& asked = velocity(who);
        asked =
            Velocity3D{.x = along, .y = stands() ? 0 : asked.y - (kGravity / static_cast<float>(rate)), .z = across};
    }
    /// One tick of that game.
    void go(float along, float across = 0) {
        wish(along, across);
        step();
    }
    void step() {
        RAWFRAME_EXPECT(schedule->runTick(world, tick, *world::TickRate::of(rate)).has_value());
    }
    void wait(double seconds) {
        for (int left = ticksOf(seconds); left > 0; --left) {
            go(0);
        }
    }
};

/// Says which of the `kinds` failed, once for each.
void hold(bool right, const char* what, Size size, std::uint32_t rate, float by) {
    if (!right) {
        std::printf("%s: %.2f m tall at %u Hz, %.2f\n",
                    what,
                    static_cast<double>(size.tall()),
                    static_cast<unsigned>(rate),
                    static_cast<double>(by));
    }
    RAWFRAME_EXPECT(right);
}

} // namespace

RAWFRAME_TEST(ACharacterOfAnySizeGoesUphillAtItsSpeedAndStandsInAValley) {
    for (const Size& size : kSizes) {
        for (const std::uint32_t rate : {20U, 60U, 120U}) {
            // Up a slope just short of the steepest it stands on.
            Place hill{rate, size};
            hill.box(Motion::Static, 0.347, -0.36, 60, 0.5F, 44);
            hill.enter(0, (static_cast<double>(size.radius) * 0.3902) + 0.01);
            hill.wait(0.3);
            const double kFrom = hill.pose(hill.who).x;
            for (int left = hill.ticksOf(1); left > 0; --left) {
                hill.go(5);
            }
            hold(std::abs(hill.pose(hill.who).x - kFrom - 5) < 0.05, "uphill", size, rate, 44);
            // Between two slopes that are both too steep to stand on.
            Place valley{rate, size};
            for (const int side : {-1, 1}) {
                valley.box(Motion::Static, side * 10.433, 17.0705, 20, 0.5F, static_cast<float>(side) * 60);
            }
            valley.enter(0.03, 1.5 * static_cast<double>(size.radius));
            valley.wait(2);
            hold(valley.stands() && std::abs(valley.velocity(valley.who).y) < 0.01F, "valley", size, rate, 60);
        }
    }
}

RAWFRAME_TEST(ACharacterGoesDownStairsOnItsFeet) {
    for (const Size& size : kSizes) {
        for (const std::uint32_t rate : {20U, 60U}) {
            for (const float speed : {2.0F, 5.0F}) {
                // Twelve steps of 17 by 28 cm.
                Place place{rate, size};
                place.box(Motion::Static, -10, 2.04 - 5, 10, 5);
                for (int step = 1; step < 12; ++step) {
                    place.box(Motion::Static, (step * 0.28) - 0.14, 2.04 - (step * 0.17) - 5, 0.14F, 5);
                }
                place.box(Motion::Static, 13.08, -5, 10, 5);
                place.enter(-0.5, 2.04);
                place.wait(0.3);
                bool stood = true;
                double rose = 0;
                while (stood && place.pose(place.who).x < 4) {
                    const double kWas = place.feet();
                    place.go(speed);
                    stood = place.stands();
                    rose = std::max(rose, place.feet() - kWas);
                }
                hold(stood && rose < 0.006 && place.feet() < 0.02, "down stairs", size, rate, speed);
            }
        }
    }
}

RAWFRAME_TEST(ACharacterLandsOnASlopeWhereItFalls) {
    for (const Size& size : kSizes) {
        for (const std::uint32_t rate : {20U, 60U}) {
            for (const float slope : {10.0F, 44.0F}) {
                Place place{rate, size};
                place.box(Motion::Static, 0, -0.5, 60, 0.5F, slope);
                place.enter(0, 3);
                place.wait(2);
                hold(place.stands() && std::abs(place.pose(place.who).x) < 0.001, "landing", size, rate, slope);
            }
        }
    }
}

RAWFRAME_TEST(ACharacterDoesNotHopOverTiles) {
    for (const Size& size : kSizes) {
        for (const std::uint32_t rate : {20U, 60U}) {
            for (const float speed : {2.0F, 5.0F, 20.0F}) {
                // Level, or half a millimeter higher and lower in turn.
                for (const double lip : {0.0, 0.0005}) {
                    Place place{rate, size};
                    for (int tile = -10; tile < 40; ++tile) {
                        place.box(Motion::Static, tile * 0.3, -0.5 - (tile % 2 == 0 ? 0 : lip), 0.15F, 0.5F);
                    }
                    place.enter(0, 0);
                    place.wait(0.3);
                    double lowest = 1;
                    double highest = 0;
                    while (place.pose(place.who).x < 9) {
                        place.go(speed);
                        lowest = std::min(lowest, place.feet());
                        highest = std::max(highest, place.feet());
                    }
                    hold(highest - lowest < 0.0065, "tiles", size, rate, speed);
                }
            }
        }
    }
}

RAWFRAME_TEST(ACharacterStaysOnALiftOfAnySpeed) {
    for (const Size& size : kSizes) {
        for (const std::uint32_t rate : {20U, 60U}) {
            // Its way in a tick, in parts of what the character and the lift are high.
            for (const float part : {0.6F, 0.8F, 1.05F, 1.5F}) {
                const float kSpeed = part * (size.tall() + 0.2F) * static_cast<float>(rate);
                Place place{rate, size};
                const world::EntityHandle kLift = place.box(Motion::Kinematic, 0, 0, 3, 0.1F);
                place.enter(0.5, 0.1);
                place.wait(0.3);
                place.velocity(kLift).y = kSpeed;
                place.wait(1);
                hold(std::abs(place.feet() - place.pose(kLift).y - 0.1) < 0.05, "lift", size, rate, part);
            }
        }
    }
}

RAWFRAME_TEST(ACharacterPushesACrateNoFasterThanItGoes) {
    for (const std::uint32_t rate : {20U, 30U, 60U, 120U}) {
        // On ground that stands, and in a coach, to its front and to its back.
        for (const float coach : {0.0F, 10.0F, -10.0F}) {
            Place place{rate, kSizes[1]};
            const world::EntityHandle kCoach = place.box(Motion::Kinematic, 0, -0.5, 100, 0.5F);
            place.velocity(kCoach).x = coach;
            Body3D crate = Place::boxOf(Motion::Dynamic, 0.5F, 0.5F);
            crate.depth = 0.5F;
            crate.density = 40;
            const world::EntityHandle kCrateOf = place.body(crate, Place::turned(0, 0.5, 0));
            place.velocity(kCrateOf).x = coach;
            place.enter(-2, 0);
            place.wait(0.3);
            const auto kAt = [&](world::EntityHandle which) {
                return place.pose(which).x - place.pose(kCoach).x;
            };
            const double kFrom = kAt(place.who);
            float fastest = 0;
            double highest = 0;
            for (int left = place.ticksOf(2); left > 0; --left) {
                place.go(2);
                fastest = std::max(fastest, place.velocity(kCrateOf).x - coach);
                highest = std::max(highest, place.pose(kCrateOf).y);
            }
            // It slides before the character, and neither runs ahead nor tips.
            hold(kAt(place.who) - kFrom > 3.2 && kAt(kCrateOf) - kAt(place.who) < 1 && fastest < 2.2F && highest < 0.51,
                 "crate",
                 place.size,
                 rate,
                 fastest);
        }
    }
}

RAWFRAME_TEST(ACharacterStandsWhereItCanAndFallsWhereItCannot) {
    // Each has one flat side beside it, at every degree from a floor to a ceiling, or
    // two, at every ten degrees around it, and goes against the first.
    struct Beside {
        std::array<int, 2> degrees;
        world::EntityHandle who{};
        /// Whether one of them is ground, or the two leave no way down.
        bool held = false;
        double was = 0;
    };
    for (const std::uint32_t rate : {20U, 60U, 120U}) {
        Place place{rate, kSizes[1]};
        const auto kReach = static_cast<double>(place.size.radius) + 0.505;
        std::vector<Beside> all;
        for (int degrees = 0; degrees <= 180; ++degrees) {
            all.push_back({.degrees = {degrees, degrees}});
        }
        for (int first = 180; first > -180; first -= 10) {
            for (int second = first - 10; second > -180; second -= 10) {
                all.push_back({.degrees = {first, second}});
            }
        }
        for (std::size_t index = 0; index < all.size(); ++index) {
            Beside& one = all[index];
            const double kX = static_cast<double>(index % 29) * 64;
            const double kY = static_cast<double>(index / 29) * 64;
            // How far across it goes for each meter down: between these two.
            double least = -1.0e9;
            double most = 1.0e9;
            for (const int degrees : one.degrees) {
                const double kRadians = degrees * 3.14159265 / 180;
                const double kNormalX = -std::sin(kRadians);
                const double kNormalY = std::cos(kRadians);
                const double kEnd = place.size.halfHeight * (std::abs(degrees) > 90 ? 1.0 : -1.0);
                place.box(Motion::Static,
                          kX - (kNormalX * kReach),
                          kY + kEnd - (kNormalY * kReach),
                          20,
                          0.5F,
                          static_cast<float>(degrees));
                one.held = one.held || kNormalY >= 0.7;
                if (kNormalX > 1.0e-6) {
                    least = std::max(least, kNormalY / kNormalX);
                } else if (kNormalX < -1.0e-6) {
                    most = std::min(most, kNormalY / kNormalX);
                }
            }
            one.held = one.held || least > most + 1.0e-3;
            place.enter(kX, kY - (static_cast<double>(place.size.tall()) / 2));
            one.who = place.who;
        }
        for (int tick = 0; tick < place.ticksOf(1.2); ++tick) {
            for (std::size_t index = 0; index < all.size(); ++index) {
                place.who = all[index].who;
                place.wish(index % 2 == 0 ? 0.5F : 5);
                if (tick == place.ticksOf(0.8)) {
                    all[index].was = place.feet();
                }
            }
            place.step();
            for (const Beside& one : all) {
                place.who = one.who;
                if (!one.held && place.stands()) {
                    std::printf("%d and %d degrees: ", one.degrees[0], one.degrees[1]);
                    hold(false, "stands on a side too steep", place.size, rate, 0);
                }
            }
        }
        for (const Beside& one : all) {
            place.who = one.who;
            if (one.held ? !place.stands() : place.feet() > one.was - 0.02) {
                std::printf("%d and %d degrees: ", one.degrees[0], one.degrees[1]);
                hold(false, one.held ? "does not stand" : "does not fall", place.size, rate, 0);
            }
        }
    }
}

RAWFRAME_TEST(ACrateTooHeavyForACharacterOnlyStopsIt) {
    for (const std::uint32_t rate : {20U, 60U, 120U}) {
        // It walks against one of two tons, or a platform takes it against one that
        // stands beside the track, and goes on without it.
        for (const bool rides : {false, true}) {
            Place place{rate, kSizes[1]};
            const world::EntityHandle kFloor = place.box(Motion::Kinematic, 0, -0.1, rides ? 1 : 100, 0.1F);
            place.box(Motion::Static, 8, 0.05, 5, 0.05F);
            Body3D crate = Place::boxOf(Motion::Dynamic, 0.5F, 0.5F);
            crate.depth = 0.5F;
            crate.density = 2000;
            const world::EntityHandle kCrateOf = place.body(crate, Place::turned(3.1, 0.6, 0));
            place.enter(0, 0);
            place.walker().stepHeight = 0;
            place.wait(0.5);
            const double kAt = place.pose(kCrateOf).x;
            place.velocity(kFloor).x = rides ? 3 : 0;
            for (int left = place.ticksOf(2); left > 0; --left) {
                place.go(rides ? 0 : 2);
            }
            hold(std::abs(place.pose(kCrateOf).x - kAt) < 0.001 && place.pose(place.who).x > 2.2,
                 rides ? "rides against two tons" : "walks against two tons",
                 place.size,
                 rate,
                 0);
        }
    }
}

RAWFRAME_TEST(ACrushedCharacterNeverComesOutOnTheOtherSide) {
    for (const Size& size : {kSizes[0], kSizes[1]}) {
        for (const std::uint32_t rate : {20U, 60U}) {
            for (const float speed : {0.5F, 1.0F, 4.5F}) {
                for (const float thick : {0.2F, 5.0F}) {
                    // A lift that goes on for a second after it has no room left,
                    // under a ceiling, and one who runs back and forth on it: the
                    // way along is free.
                    Place place{rate, size};
                    const world::EntityHandle kLift = place.box(Motion::Kinematic, 0, 0, 3, 0.1F);
                    place.box(Motion::Static, 0, static_cast<double>(1 + size.tall() + (thick / 2)), 30, thick / 2);
                    place.enter(0, 0.1);
                    place.wait(0.3);
                    place.velocity(kLift).y = speed;
                    double deepest = 0;
                    double gone = 0;
                    const int kTicks = place.ticksOf(1 + (0.9 / static_cast<double>(speed)));
                    for (int tick = 0; tick < kTicks; ++tick) {
                        const double kFrom = place.pose(place.who).x;
                        place.go((tick / 10) % 2 == 0 ? 3.0F : -3.0F);
                        gone += std::abs(place.pose(place.who).x - kFrom) * rate;
                        deepest = std::max(deepest, place.feet() - 1);
                    }
                    hold(deepest < static_cast<double>(size.radius) && gone > 2.9 * kTicks,
                         "crushed",
                         size,
                         rate,
                         speed);
                }
            }
        }
    }
}

namespace {

/// Whole numbers and parts of one from a seed, the same everywhere.
struct Dice {
    std::uint64_t state;

    explicit Dice(std::uint64_t seed) : state(0x9E3779B97F4A7C15ULL * (seed + 1)) {
    }

    float roll() {
        state ^= state << 13U;
        state ^= state >> 7U;
        state ^= state << 17U;
        return static_cast<float>(state >> 40U) / 16777216.0F;
    }
    double roll(double from, double to) {
        return from + (static_cast<double>(roll()) * (to - from));
    }
};

/// A box of a room, turned by so many radians in the plane of the room and then about
/// the vertical.
struct Turned {
    double x = 0;
    double y = 0;
    double z = 0;
    double wide = 0;
    double high = 0;
    double deep = 20;
    double turn = 0;
    double about = 0;

    /// Whether one of `size` with its feet there is in it, asked every few centimeters.
    [[nodiscard]] bool meets(Size size, double atX, double feet) const {
        for (int step = 0; step <= 32; ++step) {
            const double kX = ((atX - x) * std::cos(about)) + (z * std::sin(about));
            const double kZ = ((atX - x) * std::sin(about)) - (z * std::cos(about));
            const double kY =
                feet + static_cast<double>(size.radius + (size.halfHeight * 2 * static_cast<float>(step) / 32)) - y;
            const double kAlong = std::max(std::abs((kX * std::cos(turn)) + (kY * std::sin(turn))) - wide, 0.0);
            const double kAcross = std::max(std::abs((kY * std::cos(turn)) - (kX * std::sin(turn))) - high, 0.0);
            if (std::hypot(kAlong, kAcross, std::max(std::abs(kZ) - deep, 0.0)) < static_cast<double>(size.radius)) {
                return true;
            }
        }
        return false;
    }
};

/// A closed room of 20 by 10 m with walls 0.2 m thick, twelve turned boxes and
/// maybe three platforms that come and go, and one who runs at up to `most`,
/// jumps and crouches in it for half a minute.
struct Room {
    Place place;
    Dice dice;
    float most;
    std::array<world::EntityHandle, 3> platforms{};
    std::array<float, 3> speeds{};
    bool moving;

    Room(std::uint64_t seed, std::uint32_t rate, Size size, float fastest, bool moves)
        : place{rate, size}, dice{seed}, most{fastest}, moving{moves} {
        for (const double y : {-0.1, 10.1}) {
            place.box(Motion::Static, 0, y, 10.4F, 0.1F);
        }
        for (const double x : {-10.1, 10.1}) {
            place.box(Motion::Static, x, 5, 0.1F, 5.2F);
        }
        for (const double z : {-3.1, 3.1}) {
            Body3D wall = Place::boxOf(Motion::Static, 10.4F, 5.2F);
            wall.depth = 0.1F;
            place.body(wall, {.y = 5, .z = z, .qw = 1});
        }
        std::array<Turned, 12> boxes{};
        for (Turned& made : boxes) {
            const double kX = dice.roll(-9, 9);
            const double kY = dice.roll(0, 8);
            const float kWide = 0.1F + (dice.roll() * 1.5F);
            const float kHigh = 0.05F + (dice.roll() * 0.5F);
            const float kDegrees = dice.roll() * 180;
            made = {.x = kX, .y = kY, .wide = kWide, .high = kHigh, .turn = kDegrees * 3.14159265 / 180};
            Body3D box = Place::boxOf(Motion::Static, kWide, kHigh);
            Pose3D stands = Place::turned(kX, kY, kDegrees);
            // In every fourth room they are shorter and turned about the vertical too, half
            // of them by a few degrees: then a wall goes up a slope as it follows it.
            if (seed % 4 == 2) {
                box.depth = 0.5F + (dice.roll() * 3);
                const float kMost = dice.roll() < 0.5F ? 0.1F : 1.57F;
                const float kAbout = (dice.roll() - 0.5F) * 2 * kMost;
                made.z = stands.z = dice.roll(-2.5, 2.5);
                made.deep = box.depth;
                made.about = kAbout;
                const float kSine = std::sin(kAbout / 2);
                const float kCosine = std::cos(kAbout / 2);
                stands.qx = kSine * stands.qz;
                stands.qy = kSine * stands.qw;
                stands.qz *= kCosine;
                stands.qw *= kCosine;
            }
            place.body(box, stands);
        }
        for (std::size_t index = 0; moving && index < platforms.size(); ++index) {
            speeds[index] = 1 + (dice.roll() * 4);
            platforms[index] =
                place.box(Motion::Kinematic, -6 + (static_cast<double>(index) * 6), dice.roll(2, 6), 1, 0.15F);
        }
        // Where there is room for it: who begins inside a box may never come out.
        const double kFeet = 9.7 - static_cast<double>(size.tall());
        double x = dice.roll(-9, 9);
        for (int again = 50; again > 0 && std::ranges::any_of(boxes,
                                                              [&](const Turned& box) {
                                                                  return box.meets(size, x, kFeet);
                                                              });
             --again) {
            x = dice.roll(-9, 9);
        }
        place.enter(x, kFeet);
    }

    void movePlatforms(int tick) {
        const float kWay = (tick / place.ticksOf(1)) % 2 == 0 ? 1.0F : -1.0F;
        for (std::size_t index = 0; moving && index < platforms.size(); ++index) {
            Velocity3D& speed = place.velocity(platforms[index]);
            (index == 1 ? speed.x : speed.y) = kWay * speeds[index];
        }
    }

    [[nodiscard]] bool holds(const Pose3D& at) const {
        return at.y > 0 && at.y < 10 && std::abs(at.x) < 10 && std::abs(at.z) < 3;
    }

    /// What went wrong, if anything: it left the room, hung in the air for five
    /// seconds, or was told to stand over nothing.
    const char* play() {
        const float kTick = 1 / static_cast<float>(place.rate);
        float along = 0;
        float across = 0;
        int hangs = 0;
        int hovers = 0;
        for (int tick = 0; tick < place.ticksOf(30); ++tick) {
            if (dice.roll() < 3 * kTick) {
                along = (dice.roll() - 0.5F) * 2 * most;
                across = (dice.roll() - 0.5F) * most;
                place.walker().stance = dice.roll() < 0.3F ? place.size.halfHeight / 2 : 0;
            }
            movePlatforms(tick);
            Velocity3D& wish = place.velocity(place.who);
            const bool kJumps = place.stands() && dice.roll() < 2 * kTick;
            const float kUp = kJumps ? 4 + (dice.roll() * most) : place.stands() ? 0 : wish.y - (kGravity * kTick);
            wish = Velocity3D{.x = along, .y = kUp, .z = across};
            const Pose3D kWas = place.pose(place.who);
            place.step();
            const Pose3D& at = place.pose(place.who);
            if (!holds(at)) {
                return "left";
            }
            hangs = place.stands() || std::hypot(at.x - kWas.x, at.y - kWas.y) > 0.02 ? 0 : hangs + 1;
            if (hangs > place.ticksOf(5)) {
                return "caught";
            }
            // Not where it is only on its way up a step, or pushed off one.
            if (!place.stands() || place.overSomething()) {
                hovers = 0;
            } else if (at.y < kWas.y + 1.0e-4) {
                ++hovers;
            }
            if (hovers > place.ticksOf(0.25)) {
                return "stands on nothing";
            }
        }
        return nullptr;
    }
};

/// The number in the environment variable `name`, or `otherwise`.
std::uint64_t numberOf(const char* name, std::uint64_t otherwise) {
    const char* const kText = std::getenv(name);
    return kText == nullptr ? otherwise : std::strtoull(kText, nullptr, 10);
}

} // namespace

RAWFRAME_TEST(ACharacterAtAWallComesDownToTheSlopeItGoesAlong) {
    // It walks along a wall that leans away from it, over a steep slope that goes on into
    // the wall. The wall follows the slope's level line, or leads a little up or down it.
    const Size& size = kSizes[1];
    const double kTilt = 39.3 * 3.14159265 / 180;
    for (const std::uint32_t rate : {20U, 60U, 120U}) {
        for (const float off : {-5.0F, -2.0F, 0.0F, 2.0F, 5.0F}) {
            Place place{rate, size};
            place.box(Motion::Static, 0, 0, 3, 0.1F, -39.3F);
            const float kHalfOff = off * 3.14159265F / 360;
            Pose3D wall = Place::turned(-0.6, 1.2, 2.8F);
            wall.qx = std::sin(kHalfOff) * wall.qz;
            wall.qy = std::sin(kHalfOff) * wall.qw;
            wall.qz *= std::cos(kHalfOff);
            wall.qw *= std::cos(kHalfOff);
            place.body(Place::boxOf(Motion::Static, 0.25F, 1.25F), wall);
            place.enter(0.03, 0.55);
            place.walker().ground = static_cast<std::uint8_t>(Ground::Grounded);
            int glides = 0;
            const int kTicks = place.ticksOf(2);
            for (int tick = 0; tick < kTicks; ++tick) {
                Velocity3D& wish = place.velocity(place.who);
                wish = Velocity3D{
                    .x = -2, .y = place.stands() ? 0 : wish.y - (kGravity / static_cast<float>(rate)), .z = -1.4F};
                place.step();
                const Pose3D& at = place.pose(place.who);
                const double kOver =
                    ((at.x * std::sin(kTilt)) + ((at.y - static_cast<double>(size.halfHeight)) * std::cos(kTilt))) -
                    0.1 - static_cast<double>(size.radius);
                glides += place.stands() && kOver > 0.03 ? 1 : 0;
            }
            hold(glides == 0, "glides", size, rate, off);
        }
    }
}

RAWFRAME_TEST(ACharacterSunkBetweenTwoBoxesIsNotThrownOut) {
    for (const Size& size : kSizes) {
        for (const std::uint32_t rate : {20U, 60U}) {
            // Sunk as deep as it is tall into a floor of two boxes, 4 mm apart. Their
            // sides lean by a hair, so that the planes of both leave room only many
            // meters above, or below the floor.
            for (const float lean : {-1.0F, 1.0F}) {
                Place place{rate, size};
                const float kHalf = size.tall();
                const auto kFar = static_cast<double>(kHalf);
                place.box(Motion::Static, -kFar - 0.002, -kFar, kHalf, kHalf, lean * 0.01F);
                place.box(Motion::Static, kFar + 0.002, -kFar, kHalf, kHalf, lean * 0.02F);
                place.enter(0, -kFar);
                double farthest = 0;
                for (int tick = place.ticksOf(0.5); tick > 0; --tick) {
                    const double kWas = place.feet();
                    place.go(0);
                    farthest = std::max(farthest, std::abs(place.feet() - kWas));
                }
                hold(farthest < 5 * static_cast<double>(size.radius) && place.feet() > -1.2 * kFar &&
                         place.feet() < 0.1,
                     "sunk",
                     size,
                     rate,
                     lean);
            }
        }
    }
}

RAWFRAME_TEST(TheRoomsAskForACornerThatIsFlatEnough) {
    // At the corner of a plate whose long side is too steep, and told that it stands
    // there: where it touches the corner a hair flatter than it may, and a hair steeper.
    for (const Size& size : kSizes) {
        for (const float up : {0.71F, 0.701F, 0.699F, 0.689F, 0.67F}) {
            Place place{60, size};
            const float kLean = 47.9F;
            const double kTurn = static_cast<double>(kLean) * 3.14159265 / 180;
            const double kLong = 3;
            const double kThick = 0.01;
            place.box(Motion::Static,
                      (kLong * std::cos(kTurn)) - (kThick * std::sin(kTurn)),
                      5 - (kLong * std::sin(kTurn)) - (kThick * std::cos(kTurn)),
                      static_cast<float>(kLong),
                      static_cast<float>(kThick),
                      -kLean);
            place.enter(0, 20);
            place.step();
            const float kAside = std::sqrt(1 - (up * up));
            const double kAway = static_cast<double>(size.radius) + 0.004;
            Pose3D& at = place.pose(place.who);
            at.x = static_cast<double>(kAside) * kAway;
            at.y = 5 + (static_cast<double>(up) * kAway) + static_cast<double>(size.halfHeight);
            place.walker().groundNormalX = kAside;
            place.walker().groundNormalY = up;
            place.walker().groundNormalZ = 0;
            hold(place.overSomething() == (up > 0.7F), "corner", size, 60, up);
        }
    }
}

RAWFRAME_TEST(ACharacterStaysInAClosedRoomAndIsNeverCaughtInIt) {
    // Always the same four rooms: one that caught many before they stood where they
    // were held, one whose floor one went under, between it and a box that leans
    // over it, and two with a corner to stand on that looks like a steep side from
    // below.
    // At night many that no run had before.
    const std::uint64_t kFirst = numberOf("RAWFRAME_FIRST_ROOM", 4);
    const std::uint64_t kRooms = numberOf("RAWFRAME_ROOMS", 0);
    std::vector<std::uint64_t> rooms = {4, 83568, 183103, 183257, 1035473};
    if (kRooms != 0) {
        rooms.resize(kRooms);
        std::iota(rooms.begin(), rooms.end(), kFirst);
    }
    for (const std::uint64_t seed : rooms) {
        for (const float most : {6.0F, 25.0F, 80.0F}) {
            for (const Size& size : {kSizes[0], kSizes[1]}) {
                for (const std::uint32_t rate : {20U, 60U, 120U}) {
                    for (const bool moving : {false, true}) {
                        Room played{seed, rate, size, most, moving};
                        if (const char* const kWrong = played.play(); kWrong != nullptr) {
                            const Pose3D& at = played.place.pose(played.place.who);
                            std::printf("room %llu%s at %.3f %.3f: ",
                                        static_cast<unsigned long long>(seed),
                                        moving ? " with platforms" : "",
                                        at.x,
                                        at.y);
                            hold(false, kWrong, size, rate, most);
                        }
                    }
                }
            }
        }
    }
}
