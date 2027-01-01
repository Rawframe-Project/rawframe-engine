// Lag compensation end to end: a client over a slow, jittery
// network aims at where it sees a moving target, which is where the target
// was a while ago. Each command carries the moment the client saw, and the
// server casts the shot back to that moment. Cast now, the same shots miss.
// Only what the client was sent is taken back (the victim gate).

#include "rawframe/network_loopback/loopback.h"
#include "rawframe/physics2d/components.h"
#include "rawframe/physics2d/physics.h"
#include "rawframe/test/test.h"
#include "rawframe/world/jumps.h"
#include "rawframe/world/query.h"
#include "rawframe/world_replication/client.h"
#include "rawframe/world_replication/perception.h"
#include "rawframe/world_replication/server.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <optional>
#include <random>
#include <span>
#include <vector>

using namespace rawframe;
using execution::ManualClock;
using execution::MonotonicDuration;
using physics2d::Body2D;
using physics2d::Pose2D;
using world_replication::ComponentCodec;
using world_replication::Perception;
using world_replication::WireKind;

namespace {

/// Where the player aims: straight down at this x.
struct Aim {
    static constexpr schema::ComponentTypeId kComponentTypeId =
        schema::ComponentTypeId::fromText("5c0e9a13-7b42-4d8e-a1f6-3e29b8d74c05");
    static constexpr std::string_view kComponentName = "scenario.aim";
    double x = 0;
};

ComponentCodec poseCodec() {
    return {.component = Pose2D::kComponentTypeId,
            .size = sizeof(Pose2D),
            .fields = {{offsetof(Pose2D, x), WireKind::F64},
                       {offsetof(Pose2D, y), WireKind::F64},
                       {offsetof(Pose2D, c), WireKind::F32},
                       {offsetof(Pose2D, s), WireKind::F32}}};
}

ComponentCodec jumpsCodec() {
    return {.component = world::Jumps::kComponentTypeId,
            .size = sizeof(world::Jumps),
            .fields = {{offsetof(world::Jumps, count), WireKind::U32}}};
}

ComponentCodec attachCodec() {
    return {.component = physics2d::Attach2D::kComponentTypeId,
            .size = sizeof(physics2d::Attach2D),
            .fields = {{offsetof(physics2d::Attach2D, parent), WireKind::Entity},
                       {offsetof(physics2d::Attach2D, x), WireKind::F32},
                       {offsetof(physics2d::Attach2D, y), WireKind::F32}}};
}

/// What is attached is where the physics would put it, unturned.
world_replication::Fastening fastening() {
    return {.attachment = physics2d::Attach2D::kComponentTypeId,
            .pose = Pose2D::kComponentTypeId,
            .carrierOf =
                [](const std::byte* attachment) noexcept {
                    return reinterpret_cast<const physics2d::Attach2D*>(attachment)->parent;
                },
            .place =
                [](const std::byte* carrier, const std::byte* attachment, std::byte* pose) noexcept {
                    const auto* const kAt = reinterpret_cast<const Pose2D*>(carrier);
                    const auto* const kSeat = reinterpret_cast<const physics2d::Attach2D*>(attachment);
                    const Pose2D kPlaced{.x = kAt->x + kSeat->x, .y = kAt->y + kSeat->y, .c = kAt->c, .s = kAt->s};
                    std::memcpy(pose, &kPlaced, sizeof kPlaced);
                }};
}

ComponentCodec aimCodec() {
    return {.component = Aim::kComponentTypeId, .size = sizeof(Aim), .fields = {{offsetof(Aim, x), WireKind::F64}}};
}

std::shared_ptr<const schema::SchemaRegistry> registry() {
    schema::RegistryBuilder builder;
    builder.add<Body2D>()
        .add<Pose2D>()
        .add<physics2d::Velocity2D>()
        .add<physics2d::Impulse2D>()
        .add<physics2d::Target2D>()
        .add<physics2d::Contact2D>()
        .add<physics2d::Character2D>()
        .add<physics2d::Pressed2D>()
        .add<physics2d::Joint2D>()
        .add<physics2d::Attach2D>()
        .add<physics2d::Force2D>()
        .add<physics2d::Align2D>()
        .add<physics2d::AirDrag2D>()
        .add<physics2d::Tiles2D>()
        .add<Aim>()
        .add<world::Jumps>()
        .add<Perception>();
    return *builder.freeze();
}

constexpr network::ProviderProfile kTransport{.maximumConnections = 4,
                                              .maximumStreamsPerConnection = 4,
                                              .maximumStreamSend = 1024,
                                              .maximumDatagram = 1200,
                                              .maximumQueuedEvents = 4096,
                                              .maximumQueuedBytes = 1 << 20};

constexpr network::SessionProfile kSessions{.maximumSessions = 4,
                                            .maximumPreAdmissionBytes = 4096,
                                            .maximumControlBuffer = 1 << 16,
                                            .maximumFramePayload = 4096,
                                            .maximumDatagramPayload = 1100,
                                            .admissionTimeout = MonotonicDuration{2'000'000'000}};

network::Compatibility compatibility() {
    network::Compatibility made{.protocol = network::protocolFingerprint()};
    made.game.bytes.fill(std::byte{9});
    return made;
}

/// Takes back only what one connection was sent by the moment it saw.
class SentGate final : public physics::RewindGate {
public:
    SentGate(const world_replication::InterestHistory& interest, const Perception& seen) noexcept
        : interest_(&interest), seen_(seen) {
    }
    [[nodiscard]] std::optional<std::uint64_t> since(world::EntityHandle entity) const noexcept override {
        return interest_->sentSince(seen_.viewer, entity, seen_.baseTick);
    }
    [[nodiscard]] std::optional<Own> own(world::EntityHandle entity) const noexcept override {
        const auto kLate = interest_->lateStatesSeen(seen_, entity);
        return kLate.has_value()
                   ? std::optional{Own{.base = kLate->from, .fraction = kLate->fraction, .ticks = kLate->ticks}}
                   : std::nullopt;
    }

private:
    const world_replication::InterestHistory* interest_;
    Perception seen_;
};

/// Half the target's width.
constexpr double kHalfWidth = 0.5;

/// What the shooter counted.
struct Shots {
    int shots = 0;
    /// Straight down at the aim, cast back through the gate: hit the target.
    int compensated = 0;
    /// Through the gate, the target was within a centimeter of the aim.
    int exact = 0;
    /// The same, cast now.
    int present = 0;
    /// Along the target's track, which meets it wherever it is: through the
    /// gate, where it was taken back to without one, and where it is now.
    int gatedAsRewound = 0;
    int gatedAsNow = 0;
    int rewoundNotNow = 0;
    /// The most ticks a state was taken before the moment seen.
    std::uint64_t furthest = 0;
    /// The most ticks a moment kept lay back as it was shot at.
    std::uint64_t oldest = 0;
    /// The most ticks the target was taken back by.
    double back = 0;
};

/// The server's shooter: every player that aims casts back to the moment
/// it saw and now, and counts what each hits.
class Shoot final : public world::System {
public:
    Shoot(const schema::SchemaRegistry& registry,
          const physics2d::Physics2D& physics,
          const world_replication::InterestHistory& interest,
          world::EntityHandle target,
          double trackY)
        : query_(*world::Query<world::Read<Aim>, world::Read<Perception>>::resolve(registry)), physics_(&physics),
          interest_(&interest), target_(target), trackY_(trackY) {
    }
    result::Status run(world::SystemContext& context) noexcept override {
        query_.forEach(
            context.world,
            [this, tick = context.tick.value](world::EntityHandle, const Aim& aim, const Perception& seen) {
                if (aim.x == 0 || seen.baseTick == 0 || seen.viewer == 0) {
                    return;
                }
                ++counted.shots;
                const SentGate kGate{*interest_, seen};
                const world_replication::StatesSeen kStates = interest_->statesSeen(seen);
                counted.oldest = std::max(counted.oldest, tick - seen.baseTick);
                counted.furthest = std::max(counted.furthest, seen.baseTick - kStates.from);
                if (const auto kOwn = kGate.own(target_); kOwn.has_value()) {
                    counted.back =
                        std::max(counted.back,
                                 static_cast<double>(tick - kOwn->base) - (kOwn->ticks * kOwn->fraction / 65536.0));
                }
                const physics::Moment kGated{
                    .base = kStates.from, .fraction = kStates.fraction, .ticks = kStates.ticks, .gate = &kGate};
                const physics::Moment kEvery{
                    .base = kStates.from, .fraction = kStates.fraction, .ticks = kStates.ticks};
                counted.compensated +=
                    physics_->castRayAt(aim.x, trackY_ + 5, 0, -10, kGated, physics::kEveryClass).entity == target_;
                counted.present +=
                    physics_->castRay(aim.x, trackY_ + 5, 0, -10, physics::kEveryClass).entity == target_;
                const double kGatedX = physics_->castRayAt(-60, trackY_, 120, 0, kGated, physics::kEveryClass).x;
                const double kRewoundX = physics_->castRayAt(-60, trackY_, 120, 0, kEvery, physics::kEveryClass).x;
                const double kNowX = physics_->castRay(-60, trackY_, 120, 0, physics::kEveryClass).x;
                counted.exact += std::abs(kGatedX + kHalfWidth - aim.x) < 0.01;
                counted.gatedAsRewound += kGatedX == kRewoundX;
                counted.gatedAsNow += kGatedX == kNowX;
                counted.rewoundNotNow += kRewoundX != kNowX;
            });
        return {};
    }
    Shots counted;

private:
    world::Query<world::Read<Aim>, world::Read<Perception>> query_;
    const physics2d::Physics2D* physics_;
    const world_replication::InterestHistory* interest_;
    world::EntityHandle target_;
    double trackY_;
};

struct Played {
    Shots shots;
    physics2d::Physics2DStatistics physics;
    world_replication::ServerReplicationStatistics replication;
    /// Poses the client had by that of what they are attached to.
    std::uint64_t workedOut = 0;
};

/// What a play is about.
struct Play {
    bool unseen = false;
    /// The target jumps back and forth as well, some ticks apart.
    bool jumping = false;
    /// Ticks from one state to the next.
    std::uint32_t statePeriod = 1;
    std::uint32_t lossPerMillion = 0;
    std::int64_t latencyMilliseconds = 50;
    /// Ticks the client shows others behind.
    std::uint32_t behind = 6;
    /// Others that move too, high above, where a publish holds three of them.
    int crowd = 0;
    /// The target is attached to another that goes as it does, below it.
    bool attached = false;
    /// It lets go in mid-play, and the crowd stands from then on.
    bool letsGo = false;
    /// Ticks further ahead than it is asked that it names its commands once.
    std::uint64_t ahead = 0;
};

/// Three seconds of play. With `unseen`, each connection is sent only what
/// is within a meter of its player, who stands at the origin, and the target
/// slides by fifty meters above it: the client never sees it and aims
/// blindly; otherwise it is sent everything and aims where it shows the
/// target.
Played play(const Play& about) {
    const bool unseen = about.unseen;
    ManualClock clock;
    network_loopback::LoopbackNetwork network{
        clock,
        {.latency = MonotonicDuration::fromMilliseconds(about.latencyMilliseconds),
         .jitter = MonotonicDuration::fromMilliseconds(10),
         .datagramLossPerMillion = about.lossPerMillion,
         .seed = 21}};
    const auto kSchema = registry();
    const double kTrackY = unseen ? 50 : 0;

    // The server: a target sliding right at 4 m/s, physics, and replication
    // of every pose, with perceived input.
    world::World server{kSchema};
    auto physics = *physics2d::Physics2D::create({.gravityY = 0, .historyTicks = 64});
    const world::EntityHandle kTarget = *server.create();
    RAWFRAME_EXPECT(server
                        .insert(kTarget,
                                *kSchema->key<Body2D>(),
                                Body2D{.motion = static_cast<std::uint8_t>(physics::Motion::Kinematic),
                                       .shape = static_cast<std::uint8_t>(physics2d::Shape::Box),
                                       .width = 0.5F,
                                       .height = 0.5F})
                        .has_value());
    RAWFRAME_EXPECT(server.insert(kTarget, *kSchema->key<Pose2D>(), Pose2D{.x = -6, .y = kTrackY}).has_value());
    RAWFRAME_EXPECT(server.insert(kTarget, *kSchema->key<physics2d::Velocity2D>(), {.x = 4}).has_value());
    RAWFRAME_EXPECT(server.insert(kTarget, *kSchema->key<physics2d::Impulse2D>(), {}).has_value());
    RAWFRAME_EXPECT(server.insert(kTarget, *kSchema->key<physics2d::Contact2D>(), {}).has_value());
    world::Jumps jumps;
    RAWFRAME_EXPECT(server.insert(kTarget, *kSchema->key<world::Jumps>(), jumps).has_value());
    if (about.attached) {
        const world::EntityHandle kBelow = *server.create();
        RAWFRAME_EXPECT(
            server.insert(kBelow, *kSchema->key<Body2D>(), Body2D{*server.get(kTarget, *kSchema->key<Body2D>())})
                .has_value());
        RAWFRAME_EXPECT(server.insert(kBelow, *kSchema->key<Pose2D>(), Pose2D{.x = -6, .y = -3}).has_value());
        RAWFRAME_EXPECT(server.insert(kBelow, *kSchema->key<physics2d::Velocity2D>(), {.x = 4}).has_value());
        RAWFRAME_EXPECT(server.insert(kBelow, *kSchema->key<physics2d::Impulse2D>(), {}).has_value());
        RAWFRAME_EXPECT(server.insert(kBelow, *kSchema->key<physics2d::Contact2D>(), {}).has_value());
        RAWFRAME_EXPECT(
            server.insert(kTarget, *kSchema->key<physics2d::Attach2D>(), {.parent = kBelow, .y = 3}).has_value());
    }
    std::vector<world::EntityHandle> crowd(static_cast<std::size_t>(about.crowd));
    for (world::EntityHandle& each : crowd) {
        each = *server.create();
        RAWFRAME_EXPECT(server.insert(each, *kSchema->key<Pose2D>(), Pose2D{.y = 90}).has_value());
    }
    auto serverTransport = *network.provider(kTransport);
    auto serverSessions = *network::Sessions::server(
        *serverTransport, clock, {.profile = kSessions, .expected = compatibility(), .seed = 1});
    RAWFRAME_EXPECT(serverSessions->listen({"server"}).has_value());
    world_replication::ServerReplicationSettings settings{
        .table = {.components = {poseCodec(), jumpsCodec(), attachCodec()}},
        .interpolated = {Pose2D::kComponentTypeId, world::Jumps::kComponentTypeId},
        .playerComponents = {Aim::kComponentTypeId, Perception::kComponentTypeId},
        .input = aimCodec(),
        .perception = true,
        .statePeriod = about.statePeriod,
        .fastenings = {fastening()}};
    if (about.crowd > 0) {
        settings.stateBytesPerPublish = 110;
    }
    if (unseen) {
        // The player stands at the origin, and its own pose keeps states
        // coming.
        settings.playerComponents.push_back(Pose2D::kComponentTypeId);
        settings.interest = world_replication::InterestSettings{
            .position = Pose2D::kComponentTypeId,
            .axes = {{offsetof(Pose2D, x), WireKind::F64}, {offsetof(Pose2D, y), WireKind::F64}},
            .radius = 1,
            .leaveRadius = 1.125};
    }
    auto replication = *world_replication::ReplicationServer::create(*serverSessions, std::move(settings));
    std::vector<world::SystemDeclaration> declarations;
    RAWFRAME_EXPECT(replication->declareSystems(*kSchema, declarations).has_value());
    RAWFRAME_EXPECT(physics->declareSystems(*kSchema, declarations).has_value());
    Shoot shoot{*kSchema, *physics, *replication, kTarget, kTrackY};
    constexpr std::array<std::string_view, 1> kBeforeStep = {physics2d::kStepSystem};
    declarations.push_back(
        world::SystemDeclaration{.identity = "scenario.shoot", .before = kBeforeStep, .system = &shoot});
    auto schedule = *world::Schedule::compile(declarations, *kSchema);
    // It has played on for a while when the client comes.
    world::TickIndex tick{1000};

    // The client: it shows remote poses between states, and aims at the
    // target where it shows it.
    world::World mirror{kSchema};
    auto clientTransport = *network.provider(kTransport);
    auto clientSessions = *network::Sessions::client(*clientTransport, clock, {.profile = kSessions, .seed = 2});
    auto client = *world_replication::ReplicationClient::create(
        *clientSessions,
        mirror,
        {.table = {.components = {poseCodec(), jumpsCodec(), attachCodec()}},
         .input = aimCodec(),
         .perception = true,
         .interpolation = world_replication::InterpolationSettings{.interpolated = {Pose2D::kComponentTypeId,
                                                                                    world::Jumps::kComponentTypeId},
                                                                   .clock = &clock,
                                                                   .delay = about.behind},
         .fastenings = {fastening()}});
    RAWFRAME_EXPECT(
        client
            ->connect({"server"},
                      network::Hello{.compatibility = compatibility(), .maximumDatagram = 1100, .maximumFrame = 4096})
            .has_value());
    auto shown = *world::Query<world::Read<Pose2D>>::resolve(*kSchema);

    // Half a tick for the server, half a tick later the client aims: what it
    // shows then lies between two states.
    for (int step = 0; step < 180; ++step) {
        clock.advance(MonotonicDuration{8'333'333});
        replication->pump(server, tick);
        if (about.jumping && step % 7 == 3) {
            jumps.count += 1;
            server.get(kTarget, *kSchema->key<Pose2D>())->x += jumps.count % 2 == 0 ? -5 : 5;
            *server.get(kTarget, *kSchema->key<world::Jumps>()) = jumps;
        }
        for (const world::EntityHandle kEach : crowd) {
            server.get(kEach, *kSchema->key<Pose2D>())->x += about.letsGo && step >= 90 ? 0 : 1;
        }
        if (about.letsGo && step == 90) {
            RAWFRAME_EXPECT(server.remove(kTarget, *kSchema->key<physics2d::Attach2D>()).has_value());
        }
        RAWFRAME_EXPECT(schedule.runTick(server, tick, *world::TickRate::of(60)).has_value());
        client->pump();
        clock.advance(MonotonicDuration{8'333'334});
        client->pump();
        if (!client->admitted()) {
            continue;
        }
        if (step == 60) {
            client->skipInputTo(client->nextInputTick() + about.ahead);
        }
        Aim aim{.x = 1};
        if (!unseen) {
            shown.forEach(mirror, [&aim](world::EntityHandle, const Pose2D& pose) {
                aim.x = std::abs(pose.y) < 1 ? pose.x : aim.x;
            });
        }
        RAWFRAME_EXPECT(client->submitInput(std::as_bytes(std::span{&aim, 1})).has_value());
    }
    return Played{.shots = shoot.counted,
                  .physics = physics->statistics(),
                  .replication = replication->statistics(),
                  .workedOut = client->statistics().posesWorkedOut};
}

} // namespace

RAWFRAME_TEST(AShotCastBackToWhatThePlayerSawHits) {
    const Played kPlayed = play({});
    const Shots& kShots = kPlayed.shots;
    // Shot after shot at what the client saw hits, though the target has
    // moved on by more than its half width; cast now, they miss.
    RAWFRAME_EXPECT(kShots.shots > 120);
    RAWFRAME_EXPECT(kShots.compensated == kShots.shots);
    RAWFRAME_EXPECT(kShots.present < kShots.shots / 10);
    RAWFRAME_EXPECT(kPlayed.physics.rewindsClamped == 0);
    // The target was sent, so the gate takes it back, but no further than
    // the first state sent: the first shot, aimed before a second state
    // arrived, is at that state as the client showed it. An honest client's
    // moments are never clamped.
    RAWFRAME_EXPECT(kShots.gatedAsRewound >= kShots.shots - 2 && kShots.rewoundNotNow > kShots.shots * 9 / 10);
    RAWFRAME_EXPECT(kPlayed.replication.perceptionsClamped == 0);
    // The step reads the target's count of jumps and leaves it at rest: with
    // its pose alone, little more than a value a tick.
    RAWFRAME_EXPECT(kPlayed.replication.valuesEncoded < 220);
}

RAWFRAME_TEST(AShotHitsWhatIsShownFurtherBehindThanTheOthers) {
    // Among so many that its states come some ten ticks apart, the target is
    // shown that much further behind, and hit there. Also where its pose is left
    // to the client, which has it by that of what it is attached to, and after it
    // let go of that, while it comes back to the others' moment; and with one
    // datagram in twenty lost.
    for (const Play& each : {Play{.crowd = 20},
                             Play{.crowd = 20, .attached = true},
                             Play{.crowd = 20, .attached = true, .letsGo = true},
                             Play{.lossPerMillion = 50'000, .crowd = 12}}) {
        Play about = each;
        about.latencyMilliseconds = 10;
        const Played kPlayed = play(about);
        std::printf(
            "in a crowd of %d, attached %d, lets go %d, %u lost of a million: %d shots, %d to the centimeter, at most "
            "%.1f ticks back\n",
            about.crowd,
            about.attached ? 1 : 0,
            about.letsGo ? 1 : 0,
            about.lossPerMillion,
            kPlayed.shots.shots,
            kPlayed.shots.exact,
            kPlayed.shots.back);
        RAWFRAME_EXPECT(kPlayed.shots.shots > 120 && kPlayed.shots.exact == kPlayed.shots.shots);
        RAWFRAME_EXPECT(kPlayed.shots.back > 13 && (kPlayed.workedOut > 0) == about.attached);
    }
    // Yet no further than the six ticks others are shown behind and 250 ms, also
    // for one that answers for few states, or says so.
    const Played kFar = play({.lossPerMillion = 500'000, .crowd = 40});
    std::printf("and far away in a larger one, half of it lost: at most %.1f ticks back\n", kFar.shots.back);
    RAWFRAME_EXPECT(kFar.shots.back > 20 && kFar.shots.back < 21.01);
}

namespace {

/// How often a shot was cast at another moment than the client showed.
struct Wandered {
    int looks = 0;
    int late = 0;
    int apart = 0;
    double furthest = 0;
    /// Poses the client had by that of what they are attached to.
    std::uint64_t workedOut = 0;
};

/// A minute of a World whose every entity is, along x, at the tick: so where it
/// is seen says when. Twelve riders board four coaches, let go of them and change
/// over at random, among a crowd that moves for half of the time, too much for
/// the budget. For each input the client sends, where it shows each entity is
/// held against where the server has it at the moment it casts at.
Wandered wander(std::uint32_t lossPerMillion, std::uint64_t seed) {
    ManualClock clock;
    network_loopback::LoopbackNetwork network{clock,
                                              {.latency = MonotonicDuration::fromMilliseconds(20),
                                               .jitter = MonotonicDuration::fromMilliseconds(5),
                                               .datagramLossPerMillion = lossPerMillion,
                                               .seed = seed}};
    const auto kSchema = registry();
    const auto kPose = *kSchema->key<Pose2D>();
    const auto kAttach = *kSchema->key<physics2d::Attach2D>();
    world::World server{kSchema};
    auto serverTransport = *network.provider(kTransport);
    auto serverSessions = *network::Sessions::server(
        *serverTransport, clock, {.profile = kSessions, .expected = compatibility(), .seed = 1});
    RAWFRAME_EXPECT(serverSessions->listen({"server"}).has_value());
    auto replication = *world_replication::ReplicationServer::create(
        *serverSessions,
        {.table = {.components = {poseCodec(), jumpsCodec(), attachCodec()}},
         .interpolated = {Pose2D::kComponentTypeId, physics2d::Attach2D::kComponentTypeId},
         .playerComponents = {Aim::kComponentTypeId, Perception::kComponentTypeId},
         .input = aimCodec(),
         .perception = true,
         .perceptionMaximumLagMilliseconds = 1000,
         .stateBytesPerPublish = 160,
         .fastenings = {fastening()}});
    std::vector<world::SystemDeclaration> declarations;
    RAWFRAME_EXPECT(replication->declareSystems(*kSchema, declarations).has_value());
    auto schedule = *world::Schedule::compile(declarations, *kSchema);

    // Each is known on the client by its y; first the coaches, then the riders.
    constexpr int kCoaches = 4;
    constexpr int kRiders = 12;
    constexpr int kAll = 40;
    std::vector<world::EntityHandle> all;
    for (int each = 0; each < kAll; ++each) {
        all.push_back(*server.create());
        RAWFRAME_EXPECT(server.insert(all.back(), kPose, Pose2D{.x = 1000, .y = 1.0 + each, .c = 1}).has_value());
    }
    world::World mirror{kSchema};
    auto clientTransport = *network.provider(kTransport);
    auto clientSessions = *network::Sessions::client(*clientTransport, clock, {.profile = kSessions, .seed = 2});
    auto client = *world_replication::ReplicationClient::create(
        *clientSessions,
        mirror,
        {.table = {.components = {poseCodec(), jumpsCodec(), attachCodec()}},
         .input = aimCodec(),
         .perception = true,
         .interpolation =
             world_replication::InterpolationSettings{
                 .interpolated = {Pose2D::kComponentTypeId, physics2d::Attach2D::kComponentTypeId}, .clock = &clock},
         .fastenings = {fastening()}});
    RAWFRAME_EXPECT(
        client
            ->connect({"server"},
                      network::Hello{.compatibility = compatibility(), .maximumDatagram = 1100, .maximumFrame = 4096})
            .has_value());
    auto shown = *world::Query<world::Read<Pose2D>>::resolve(*kSchema);
    auto perceived = *world::Query<world::Read<Aim>, world::Read<Perception>>::resolve(*kSchema);
    std::mt19937_64 random{seed};
    const auto kOneIn = [&random](std::uint64_t many) {
        return random() % many == 0;
    };
    // By the number of the input: where the client showed each, by its place in
    // `all`.
    std::map<int, std::map<int, double>> showed;
    std::vector<std::map<std::uint64_t, double>> was(kAll);
    Wandered counted;
    world::TickIndex tick{1000};
    for (int step = 0; step < 3600; ++step) {
        clock.advance(MonotonicDuration{8'333'333});
        replication->pump(server, tick);
        // What the server casts at, for the input of this tick.
        perceived.forEach(server, [&](world::EntityHandle, const Aim& aim, const Perception& seen) {
            const auto kShown = showed.find(static_cast<int>(aim.x));
            if (kShown == showed.end() || seen.baseTick == 0 || seen.viewer == 0 || step < 120) {
                return;
            }
            for (const auto& [each, x] : kShown->second) {
                const auto kLate = replication->lateStatesSeen(seen, all[static_cast<std::size_t>(each)]);
                const world_replication::StatesSeen kStates =
                    kLate.has_value() ? *kLate : replication->statesSeen(seen);
                const auto& kWas = was[static_cast<std::size_t>(each)];
                const auto kFrom = kWas.find(kStates.from);
                const auto kTo = kWas.find(kStates.from + kStates.ticks);
                if (kFrom == kWas.end() || (kStates.fraction != 0 && kTo == kWas.end())) {
                    continue;
                }
                const double kCast =
                    kStates.fraction == 0
                        ? kFrom->second
                        : kFrom->second + ((kTo->second - kFrom->second) * (kStates.fraction / 65536.0));
                ++counted.looks;
                counted.late += kLate.has_value() ? 1 : 0;
                counted.apart += std::abs(kCast - x) > 0.05 ? 1 : 0;
                counted.furthest = std::max(counted.furthest, std::abs(kCast - x));
            }
            showed.erase(kShown);
        });
        for (int each = 0; each < kAll; ++each) {
            Pose2D& pose = *server.get(all[static_cast<std::size_t>(each)], kPose);
            const bool kMoves = each < kCoaches + kRiders || step % 240 < 120;
            pose.x = kMoves ? static_cast<double>(tick.value) : pose.x;
        }
        for (int each = kCoaches; each < kCoaches + kRiders; ++each) {
            const world::EntityHandle kRider = all[static_cast<std::size_t>(each)];
            if (!kOneIn(60)) {
                continue;
            }
            const auto kCoach = static_cast<int>(random() % kCoaches);
            const physics2d::Attach2D kSeat{.parent = all[static_cast<std::size_t>(kCoach)],
                                            .y = static_cast<float>(each - kCoach)};
            if (server.has(kRider, kAttach) && kOneIn(2)) {
                RAWFRAME_EXPECT(server.remove(kRider, kAttach).has_value());
            } else if (server.has(kRider, kAttach)) {
                *server.get(kRider, kAttach) = kSeat;
            } else {
                RAWFRAME_EXPECT(server.insert(kRider, kAttach, kSeat).has_value());
            }
        }
        for (int each = 0; each < kAll; ++each) {
            was[static_cast<std::size_t>(each)][tick.value] = server.get(all[static_cast<std::size_t>(each)], kPose)->x;
        }
        RAWFRAME_EXPECT(schedule.runTick(server, tick, *world::TickRate::of(60)).has_value());
        client->pump();
        clock.advance(MonotonicDuration{8'333'334});
        client->pump();
        if (!client->admitted()) {
            continue;
        }
        const Aim kAim{.x = static_cast<double>(step)};
        shown.forEach(mirror, [&](world::EntityHandle, const Pose2D& pose) {
            showed[step][static_cast<int>(std::lround(pose.y)) - 1] = pose.x;
        });
        RAWFRAME_EXPECT(client->submitInput(std::as_bytes(std::span{&kAim, 1})).has_value());
    }
    counted.workedOut = client->statistics().posesWorkedOut;
    return counted;
}

} // namespace

RAWFRAME_TEST(WhoComesAndGoesIsCastAtWhereTheyWereShown) {
    for (const std::uint32_t kLoss : {0U, 50'000U}) {
        const Wandered kWandered = wander(kLoss, 2);
        std::printf("%u lost of a million: %d looks, %d of them late, %d apart, the furthest by %.2f ticks\n",
                    kLoss,
                    kWandered.looks,
                    kWandered.late,
                    kWandered.apart,
                    kWandered.furthest);
        RAWFRAME_EXPECT(kWandered.looks > 100'000 && kWandered.late > kWandered.looks / 4 &&
                        kWandered.workedOut > 1000);
        // What was lost the server hears of a moment later, and what the client
        // did meanwhile by an attachment it never got, not at all.
        RAWFRAME_EXPECT(kWandered.apart <= (kLoss > 0 ? kWandered.looks / 100 : 0));
    }
}

RAWFRAME_TEST(AShotHitsWhatJumpedWhereThePlayerSawIt) {
    // Held to what the client's interpolation really showed: the target goes
    // on and jumps, and every shot finds it to the centimeter where it was
    // shown, on its way or before a jump, also with a state every third tick
    // and with one datagram in twenty lost.
    for (const std::uint32_t kLoss : {0U, 50'000U}) {
        const Played kPlayed = play({.jumping = true, .statePeriod = 3, .lossPerMillion = kLoss});
        std::printf("%u lost of a million: %d shots, %d to the centimeter, %d of them now\n",
                    kLoss,
                    kPlayed.shots.shots,
                    kPlayed.shots.exact,
                    kPlayed.shots.present);
        RAWFRAME_EXPECT(kPlayed.shots.shots > 120 && kPlayed.shots.exact == kPlayed.shots.shots);
        RAWFRAME_EXPECT(kPlayed.physics.rewindsClamped == 0);
    }
    // One that answers for few states, or says so, is not taken back over the
    // gaps between them: no more than two lost in a row are passed over.
    const Played kSilent = play({.jumping = true, .statePeriod = 3, .lossPerMillion = 500'000});
    std::printf("few answered for: %d shots, at most %llu ticks before the moment seen\n",
                kSilent.shots.shots,
                static_cast<unsigned long long>(kSilent.shots.furthest));
    RAWFRAME_EXPECT(kSilent.shots.shots > 20 && kSilent.shots.furthest < 9);
}

RAWFRAME_TEST(AMomentIsClaimedNoFurtherBackThanTheLinkIsLong) {
    // On a link of a tick or two, a client that shows, or says it shows, all
    // of it fifty ticks ago from its first command on.
    const Played kPlayed = play({.latencyMilliseconds = 5, .behind = 50});
    std::printf("fifty ticks claimed: %d shots, at most %llu ticks back\n",
                kPlayed.shots.shots,
                static_cast<unsigned long long>(kPlayed.shots.oldest));
    RAWFRAME_EXPECT(kPlayed.shots.shots > 100 && kPlayed.shots.oldest < 20);
    // Nor does one get there by naming its commands for ticks far ahead, whose
    // shots wait for them.
    const Played kAhead = play({.latencyMilliseconds = 5, .behind = 50, .ahead = 24});
    std::printf("and named 24 ticks ahead: %d shots, at most %llu ticks back\n",
                kAhead.shots.shots,
                static_cast<unsigned long long>(kAhead.shots.oldest));
    RAWFRAME_EXPECT(kAhead.shots.shots > 100 && kAhead.shots.oldest < 20);
}

RAWFRAME_TEST(WhatAClientWasNeverSentIsNotTakenBack) {
    const Played kPlayed = play({.unseen = true});
    const Shots& kShots = kPlayed.shots;
    // Cast back without the gate, the target is where it was; through the
    // gate, it is where it is now, as a client that never saw it would have
    // to shoot at.
    RAWFRAME_EXPECT(kShots.shots > 120);
    RAWFRAME_EXPECT(kShots.rewoundNotNow > kShots.shots * 9 / 10);
    RAWFRAME_EXPECT(kShots.gatedAsNow == kShots.shots);
    RAWFRAME_EXPECT(kPlayed.replication.perceptionsClamped == 0);
}
