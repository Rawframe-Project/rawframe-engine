// Avoidance: agents steering round each other and round obstacles by
// ORCA, the same velocities in any order, layers they pass through, and
// settings, agents and obstacles out of range refused.

#include "rawframe/navigation/avoidance.h"
#include "rawframe/navigation/errors.h"
#include "rawframe/test/test.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <span>
#include <vector>

using namespace rawframe;
using namespace rawframe::navigation;

namespace {

/// Two agents walking at each other along x, a metre a second, each half a
/// meter round, stepped until they would have met and passed.
struct HeadOn {
    std::array<AvoidingAgent, 2> agents{
        AvoidingAgent{
            .position = {.x = -4, .y = 0}, .preferred = {.x = 1, .y = 0}, .radius = 0.5, .maxSpeed = 1.5, .id = 1},
        AvoidingAgent{
            .position = {.x = 4, .y = 0}, .preferred = {.x = -1, .y = 0}, .radius = 0.5, .maxSpeed = 1.5, .id = 2}};
    double closest = 100;

    void walk(Avoidance& avoidance, int steps) {
        std::array<Ground, 2> velocities{};
        for (int step = 0; step < steps; ++step) {
            RAWFRAME_EXPECT(avoidance.avoid(agents, 0.1, velocities).has_value());
            for (std::size_t at = 0; at < agents.size(); ++at) {
                agents[at].velocity = velocities[at];
                agents[at].position.x += velocities[at].x * 0.1;
                agents[at].position.y += velocities[at].y * 0.1;
            }
            closest = std::min(
                closest,
                std::hypot(agents[0].position.x - agents[1].position.x, agents[0].position.y - agents[1].position.y));
        }
    }
};

/// Where an agent walking east along x from x = -4 got to, and the nearest
/// it came to the origin.
struct Walked {
    double x = 0;
    double nearest = 100;
};

/// An agent walking east along x from x = -4 at a meter a second, stepped
/// for long enough to pass x = 4 with `obstacles` in the way.
Walked walkPast(Avoidance& avoidance, std::span<const AvoidingObstacle> obstacles, std::uint32_t ignores = 0) {
    std::array<AvoidingAgent, 1> agent{AvoidingAgent{.position = {.x = -4, .y = 0},
                                                     .preferred = {.x = 1, .y = 0},
                                                     .radius = 0.5,
                                                     .maxSpeed = 1.5,
                                                     .id = 1,
                                                     .ignores = ignores}};
    std::array<Ground, 1> velocity{};
    Walked walked;
    for (int step = 0; step < 120; ++step) {
        RAWFRAME_EXPECT(avoidance.avoid(agent, 0.1, velocity, obstacles).has_value());
        agent[0].velocity = velocity[0];
        agent[0].position.x += velocity[0].x * 0.1;
        agent[0].position.y += velocity[0].y * 0.1;
        walked.nearest = std::min(walked.nearest, std::hypot(agent[0].position.x, agent[0].position.y));
    }
    walked.x = agent[0].position.x;
    return walked;
}

} // namespace

RAWFRAME_TEST(AgentsWalkingAtEachOtherPassWithoutTouching) {
    auto avoidance = Avoidance::create({});
    RAWFRAME_EXPECT(avoidance.has_value());
    if (!avoidance.has_value()) {
        return;
    }
    HeadOn walked;
    walked.walk(**avoidance, 120);
    // Never closer than their radii, and each past where the other began.
    RAWFRAME_EXPECT(walked.closest >= 0.99);
    RAWFRAME_EXPECT(walked.agents[0].position.x > 3 && walked.agents[1].position.x < -3);

    // Alone, an agent keeps its preferred velocity, its maximum held.
    const std::array<AvoidingAgent, 1> kAlone{
        AvoidingAgent{.position = {}, .preferred = {.x = 3, .y = 4}, .radius = 0.5, .maxSpeed = 2.5, .id = 7}};
    std::array<Ground, 1> velocity{};
    RAWFRAME_EXPECT((*avoidance)->avoid(kAlone, 0.1, velocity).has_value());
    RAWFRAME_EXPECT(std::abs(std::hypot(velocity[0].x, velocity[0].y) - 2.5) < 1e-6);
}

RAWFRAME_TEST(TheSameAgentsGiveTheSameVelocitiesInAnyOrder) {
    auto avoidance = *Avoidance::create({});
    std::vector<AvoidingAgent> agents;
    for (int at = 0; at < 12; ++at) {
        const double kTurn = at * 0.5235987755982988;
        agents.push_back(AvoidingAgent{.position = {.x = 5 * std::cos(kTurn), .y = 5 * std::sin(kTurn)},
                                       .preferred = {.x = -std::cos(kTurn), .y = -std::sin(kTurn)},
                                       .radius = 0.4,
                                       .maxSpeed = 1.2,
                                       .id = static_cast<std::uint64_t>(at + 1)});
    }
    std::vector<Ground> forward(agents.size());
    RAWFRAME_EXPECT(avoidance->avoid(agents, 0.1, forward).has_value());
    std::vector<AvoidingAgent> reversed{agents.rbegin(), agents.rend()};
    std::vector<Ground> backward(agents.size());
    RAWFRAME_EXPECT(avoidance->avoid(reversed, 0.1, backward).has_value());
    for (std::size_t at = 0; at < agents.size(); ++at) {
        const Ground& kOther = backward[agents.size() - 1 - at];
        RAWFRAME_EXPECT(forward[at].x == kOther.x && forward[at].y == kOther.y);
    }
}

RAWFRAME_TEST(SettingsAndAgentsOutOfRangeAreRefused) {
    RAWFRAME_EXPECT(!Avoidance::create({.maximumAgents = 0}).has_value());
    RAWFRAME_EXPECT(!Avoidance::create({.neighbours = 257}).has_value());
    auto avoidance = *Avoidance::create({.maximumAgents = 1});
    std::array<Ground, 2> velocities{};
    const std::array<AvoidingAgent, 2> kTwo{AvoidingAgent{.id = 1}, AvoidingAgent{.position = {.x = 2}, .id = 2}};
    RAWFRAME_EXPECT(!avoidance->avoid(kTwo, 0.1, velocities).has_value());
    const std::array<AvoidingAgent, 1> kNoRadius{AvoidingAgent{.radius = 0, .id = 1}};
    std::array<Ground, 1> one{};
    RAWFRAME_EXPECT(!avoidance->avoid(kNoRadius, 0.1, one).has_value());
    // One velocity for each agent.
    RAWFRAME_EXPECT(!avoidance->avoid(std::span{kNoRadius}, 0.1, std::span{velocities}).has_value());
}

RAWFRAME_TEST(AnAgentGoesRoundAnObstacleUnlessItsLayersPassThrough) {
    auto avoidance = Avoidance::create({});
    RAWFRAME_EXPECT(avoidance.has_value());
    if (!avoidance.has_value()) {
        return;
    }
    // A post a meter round at the origin, on layer 2: gone round, never
    // closer than its radius and the agent's.
    const std::vector<AvoidingObstacle> kPost = {
        AvoidingObstacle{.points = {{.x = 0, .y = 0}}, .radius = 1, .id = 1, .layers = 2}};
    const Walked kRound = walkPast(**avoidance, kPost);
    RAWFRAME_EXPECT(kRound.nearest >= 1.45 && kRound.x > 3);
    // A square stone two meters across, counterclockwise, its face square
    // to the agent: kept out of, the agent stopping before the face, as
    // avoidance only keeps clear and a path goes round.
    const std::vector<AvoidingObstacle> kStone = {AvoidingObstacle{
        .points = {{.x = -1, .y = -1}, {.x = 1, .y = -1}, {.x = 1, .y = 1}, {.x = -1, .y = 1}}, .id = 2}};
    const Walked kStopped = walkPast(**avoidance, kStone);
    RAWFRAME_EXPECT(kStopped.nearest >= 1.45 && kStopped.x <= -1.45);
    // An agent passing through layer 2 walks straight through the post.
    const Walked kThrough = walkPast(**avoidance, kPost, 2);
    RAWFRAME_EXPECT(kThrough.nearest < 0.1 && kThrough.x > 3);

    // Two agents head on, one passing through the other's layer: it walks
    // straight, and the other takes the whole avoidance, so they still
    // never touch.
    HeadOn walked;
    walked.agents[0].layers = 1;
    walked.agents[1].layers = 4;
    walked.agents[1].ignores = 1;
    walked.walk(**avoidance, 120);
    RAWFRAME_EXPECT(walked.closest >= 0.99);
    RAWFRAME_EXPECT(std::abs(walked.agents[1].position.y) < 1e-9);
}

RAWFRAME_TEST(ObstaclesOutOfRangeAreRefused) {
    RAWFRAME_EXPECT(!Avoidance::create({.obstacleNeighbours = 0}).has_value());
    RAWFRAME_EXPECT(!Avoidance::create({.maximumObstaclePoints = 1048577}).has_value());
    auto avoidance = *Avoidance::create({.maximumObstaclePoints = 3});
    const std::array<AvoidingAgent, 1> kOne{AvoidingAgent{.preferred = {.x = 1}, .id = 1}};
    std::array<Ground, 1> velocity{};
    const auto kRefused = [&](const std::vector<AvoidingObstacle>& obstacles, NavigationError error) {
        const result::Status kAvoided = avoidance->avoid(kOne, 0.1, velocity, obstacles);
        RAWFRAME_EXPECT(!kAvoided.has_value() && kAvoided.error().code() == code(error));
    };
    // More points than the settings hold, an obstacle with none, a circle
    // with no radius, a polygon wound clockwise, and a point not finite.
    kRefused({AvoidingObstacle{.points = {{.x = 2}, {.x = 3}}, .id = 1},
              AvoidingObstacle{.points = {{.x = 5}, {.x = 6}}, .id = 2}},
             NavigationError::Limit);
    kRefused({AvoidingObstacle{.id = 1}}, NavigationError::Invalid);
    kRefused({AvoidingObstacle{.points = {{.x = 2}}, .id = 1}}, NavigationError::Invalid);
    kRefused({AvoidingObstacle{.points = {{.x = 2, .y = 1}, {.x = 3, .y = 1}, {.x = 3, .y = -1}}, .id = 1}},
             NavigationError::Invalid);
    kRefused({AvoidingObstacle{.points = {{.x = std::nan("")}}, .radius = 1, .id = 1}}, NavigationError::Invalid);
}
