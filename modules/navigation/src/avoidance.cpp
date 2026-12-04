#include "rawframe/navigation/avoidance.h"

#include "rawframe/navigation/errors.h"

#include <maul-nav/avoidance.h>
#include <string>
#include <vector>

namespace rawframe::navigation {

namespace {

std::unexpected<result::Error> refuse(NavigationError error, std::string_view why) {
    const result::ErrorClass kClass =
        error == NavigationError::Invalid ? result::ErrorClass::InvalidArgument : result::ErrorClass::ResourceExhausted;
    return std::unexpected<result::Error>{result::fail(kClass, kNavigationDomain, code(error), why).error()};
}

result::Status checked(mnavResult outcome, std::string_view why) {
    switch (outcome) {
    case mnav_success:
        return {};
    // Room the navmesh was made with, or memory: more would succeed. A
    // value past a bound Maul Nav publishes is the input's fault.
    case mnav_errorCapacity:
        return refuse(NavigationError::Limit, why);
    default:
        return std::unexpected<result::Error>{
            refuse(NavigationError::Invalid, why).error().withContext("outcome", std::to_string(outcome))};
    }
}

mnavPos2 groundOf(const Ground& ground) noexcept {
    return mnavPos2{.x = ground.x, .y = ground.y};
}

/// A velocity as Maul Nav takes it: binary32, each part rounded once.
mnavVec2 velocityOf(const Ground& velocity) noexcept {
    return mnavVec2{.x = static_cast<float>(velocity.x), .y = static_cast<float>(velocity.y)};
}

} // namespace

struct Avoidance::State {
    mnavAvoidance* set = nullptr;
    std::size_t maximumAgents = 0;
    std::size_t maximumObstaclePoints = 0;
    std::vector<mnavAgent> agents;
    std::vector<mnavVec2> velocities;
    std::vector<mnavPos2> points;
    std::vector<mnavObstacle> obstacles;

    ~State() {
        mnavDestroyAvoidance(set);
    }
};

result::Result<std::unique_ptr<Avoidance>> Avoidance::create(const AvoidanceSettings& settings) {
    if (settings.maximumAgents < 1 || settings.maximumAgents > MNAV_MAX_AVOIDANCE_AGENTS || settings.neighbours < 1 ||
        settings.neighbours > MNAV_MAX_AVOIDANCE_NEIGHBORS ||
        settings.maximumObstaclePoints > MNAV_MAX_AVOIDANCE_VERTICES || settings.obstacleNeighbours < 1 ||
        settings.obstacleNeighbours > MNAV_MAX_AVOIDANCE_NEIGHBORS) {
        return refuse(NavigationError::Invalid,
                      "avoidance holds 1 to 1,048,576 agents and up to 1,048,576 obstacle points, each agent "
                      "avoiding 1 to 256 of each");
    }
    mnavAvoidanceDef def = mnavDefaultAvoidanceDef();
    def.limits.agents = static_cast<std::int32_t>(settings.maximumAgents);
    def.limits.neighbors = static_cast<std::int32_t>(settings.neighbours);
    def.limits.obstacleVertices = static_cast<std::int32_t>(settings.maximumObstaclePoints);
    def.limits.obstacleNeighbors = static_cast<std::int32_t>(settings.obstacleNeighbours);
    def.neighborDistance = settings.neighbourDistance;
    def.timeHorizon = settings.timeHorizon;
    def.obstacleTimeHorizon = settings.obstacleTimeHorizon;
    auto state = std::make_unique<State>();
    RAWFRAME_TRY(checked(mnavCreateAvoidance(&def, &state->set), "avoidance's settings were refused"));
    state->maximumAgents = settings.maximumAgents;
    state->maximumObstaclePoints = settings.maximumObstaclePoints;
    return std::unique_ptr<Avoidance>{new Avoidance{std::move(state)}};
}

Avoidance::Avoidance(std::unique_ptr<State> state) noexcept : state_(std::move(state)) {
}

Avoidance::~Avoidance() = default;

result::Status Avoidance::avoid(std::span<const AvoidingAgent> agents,
                                double seconds,
                                std::span<Ground> velocities,
                                std::span<const AvoidingObstacle> obstacles) {
    State& state = *state_;
    if (velocities.size() != agents.size()) {
        return refuse(NavigationError::Invalid, "one velocity for each agent");
    }
    if (agents.size() > state.maximumAgents) {
        return refuse(NavigationError::Limit, "more agents than avoidance holds");
    }
    state.agents.clear();
    for (const AvoidingAgent& agent : agents) {
        state.agents.push_back(mnavAgent{.position = groundOf(agent.position),
                                         .velocity = velocityOf(agent.velocity),
                                         .preferred = velocityOf(agent.preferred),
                                         .radius = agent.radius,
                                         .maxSpeed = agent.maxSpeed,
                                         .priority = agent.priority,
                                         .id = agent.id,
                                         .layers = agent.layers,
                                         .ignores = agent.ignores});
    }
    // Every point first, so that each obstacle's points stay where they
    // are; counted before a point is held, so none is past the limit.
    std::size_t pointCount = 0;
    for (const AvoidingObstacle& obstacle : obstacles) {
        if (obstacle.points.empty()) {
            return refuse(NavigationError::Invalid, "an obstacle has a point at least");
        }
        pointCount += obstacle.points.size();
        if (pointCount > state.maximumObstaclePoints) {
            return refuse(NavigationError::Limit, "more obstacle points than avoidance holds");
        }
    }
    state.points.clear();
    state.points.reserve(pointCount);
    for (const AvoidingObstacle& obstacle : obstacles) {
        for (const Ground& point : obstacle.points) {
            state.points.push_back(groundOf(point));
        }
    }
    state.obstacles.clear();
    std::size_t first = 0;
    for (const AvoidingObstacle& obstacle : obstacles) {
        state.obstacles.push_back(mnavObstacle{.points = state.points.data() + first,
                                               .pointCount = static_cast<std::int32_t>(obstacle.points.size()),
                                               .radius = obstacle.radius,
                                               .velocity = velocityOf(obstacle.velocity),
                                               .id = obstacle.id,
                                               .layers = obstacle.layers});
        first += obstacle.points.size();
    }
    state.velocities.resize(agents.size());
    RAWFRAME_TRY(checked(mnavAvoidance_Avoid(state.set,
                                             state.agents.data(),
                                             static_cast<std::int32_t>(state.agents.size()),
                                             state.obstacles.data(),
                                             static_cast<std::int32_t>(state.obstacles.size()),
                                             seconds,
                                             state.velocities.data()),
                         "an agent, an obstacle or the step was refused"));
    for (std::size_t at = 0; at < velocities.size(); ++at) {
        velocities[at] = Ground{.x = state.velocities[at].x, .y = state.velocities[at].y};
    }
    return {};
}

} // namespace rawframe::navigation
