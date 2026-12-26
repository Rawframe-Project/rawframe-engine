#pragma once

// Avoidance: agents steering round each other and round obstacles by
// velocity obstacles (ORCA), over Maul Nav's own. It works on the ground plane, a 3D
// World's (x, z) or a 2D World's (x, y), in meters and seconds, and needs no
// navmesh: a navmesh says where to go, avoidance how to get by on the way.
// The same agents give the same velocities in any order, on every target.

#include "rawframe/result/result.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace rawframe::navigation {

/// A point or a velocity on the ground plane.
struct Ground {
    double x = 0;
    double y = 0;
};

/// An agent as the World has it this step.
struct AvoidingAgent {
    Ground position;
    /// Its velocity now, as avoidance last gave it.
    Ground velocity;
    /// Where it would go, in meters a second. Who limits how fast an agent
    /// speeds up or turns limits this, from `velocity`, and not what avoidance
    /// gives: agents limited after it overlap in a dense crossing.
    Ground preferred;
    /// More than nought.
    double radius = 0.5;
    /// At least nought.
    double maxSpeed = 1;
    /// More than nought: of each avoidance between two agents, one takes the
    /// other's priority over the sum of both.
    double priority = 1;
    /// Orders neighbours at equal distances; ids should differ.
    std::uint64_t id = 0;
    /// The groups it belongs to, a bit each; nought for none.
    std::uint32_t layers = 0;
    /// The groups it passes through: it does not avoid an agent or an
    /// obstacle whose layers share a bit with these, and takes the whole
    /// avoidance of an agent that passes through it. Nought avoids all.
    std::uint32_t ignores = 0;
};

/// Something agents steer round, taking the whole avoidance: one point and
/// a radius (a circle), two points (a segment), or three or more
/// counterclockwise (a polygon agents stay out of). A moving one goes at
/// its velocity, without turning. Avoidance only keeps agents clear: one
/// heading square into a face stops before it, and a path takes it round.
struct AvoidingObstacle {
    std::vector<Ground> points;
    /// A circle's, more than nought; nought for two points or more.
    double radius = 0;
    Ground velocity;
    /// Orders obstacles at equal distances; ids should differ.
    std::uint64_t id = 0;
    /// The groups it belongs to, as an agent's.
    std::uint32_t layers = 0;
};

struct AvoidanceSettings {
    /// Agents at most, 1 to 1,048,576.
    std::size_t maximumAgents = 4096;
    /// Neighbours each agent avoids, the nearest first, 1 to 256.
    std::size_t neighbours = 10;
    /// How far each agent looks for neighbours, in meters.
    double neighbourDistance = 10;
    /// How far ahead agents avoid each other, in seconds.
    double timeHorizon = 2;
    /// Obstacle points at most in one step, a circle counting as one,
    /// nought to 1,048,576.
    std::size_t maximumObstaclePoints = 4096;
    /// Obstacle edges or circles each agent avoids, the nearest first, 1 to
    /// 256.
    std::size_t obstacleNeighbours = 16;
    /// How far ahead agents avoid obstacles, in seconds.
    double obstacleTimeHorizon = 2;
};

class Avoidance {
public:
    /// Refuses (`InvalidArgument`) settings out of range.
    [[nodiscard]] static result::Result<std::unique_ptr<Avoidance>> create(const AvoidanceSettings& settings);

    Avoidance(const Avoidance&) = delete;
    Avoidance& operator=(const Avoidance&) = delete;
    ~Avoidance();

    /// Each agent's velocity for a step of `seconds`, in `velocities`, the
    /// agents' order: the one nearest its preferred velocity, no faster than
    /// its maximum, that keeps clear of `obstacles` within the obstacle
    /// horizon and of the other agents within the time horizon if they do
    /// their share, but for those its layers pass through. Refuses
    /// (`InvalidArgument`) an agent or an obstacle out of range or not
    /// finite, or a polygon not counterclockwise, and (`ResourceExhausted`)
    /// more agents or obstacle points than the settings allow.
    [[nodiscard]] result::Status avoid(std::span<const AvoidingAgent> agents,
                                       double seconds,
                                       std::span<Ground> velocities,
                                       std::span<const AvoidingObstacle> obstacles = {});

    struct State;

private:
    explicit Avoidance(std::unique_ptr<State> state) noexcept;
    std::unique_ptr<State> state_;
};

} // namespace rawframe::navigation
