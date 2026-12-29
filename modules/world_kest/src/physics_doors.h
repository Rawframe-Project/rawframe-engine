#pragma once

// The doors rawframe.physics2d's and rawframe.physics3d's Kest modules ask
// for, for the server's game and for a predicting client alike.

#include "rawframe/kest/doors.h"
#include "rawframe/physics2d/physics.h"
#include "rawframe/physics3d/physics.h"
#include "rawframe/world_kest/kest_systems.h"
#include "rawframe/world_replication/perception.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>
#include <vector>

namespace rawframe::world_kest {

/// The last questions of a system's run that many bodies answer. A program asks
/// for one body at a time, by its index: going over them all asks the physics
/// once, and is charged once. The physics stands still while a system runs, so the
/// answers hold until the run ends. Nothing is held outside one.
class HeldAnswers final : public KestStaging {
public:
    struct Answer {
        /// The door and all it was asked but the index.
        std::vector<std::byte> question;
        std::vector<world::EntityHandle> found;
        std::vector<physics2d::RayHit2D> hits2d;
        std::vector<physics3d::RayHit3D> hits3d;
        std::uint64_t asked = 0;
    };

    void begin(world::SystemContext& context) noexcept override;
    void end(bool kept) noexcept override;

    /// The answer to `question`, and whether it is held; else the one asked for
    /// the longest ago, to be answered anew. Good until the next.
    [[nodiscard]] std::pair<Answer*, bool> of(std::span<const std::byte> question);

private:
    void forget() noexcept;

    /// As many as questions asked within one another's loops.
    std::array<Answer, 4> answers_;
    std::uint64_t asked_ = 0;
    bool running_ = false;
};

/// What the doors answer from, set by their owner as it changes: the physics
/// asked, of the game's dimensions (the doors refuse while it is null), and
/// on a server, whom each connection was sent, which gates rays cast back to
/// what a player saw. `held` is told of each system's run (`KestStaging`).
struct PhysicsDoorContext {
    const physics2d::Physics2DQueries* queries = nullptr;
    const physics3d::Physics3DQueries* queries3d = nullptr;
    const world_replication::InterestHistory* interest = nullptr;
    HeldAnswers held;
};

/// Adds `castRay`, `castRayAt`, `castRayAmong`, `castRayAtAmong`, `poseAt`,
/// `entered`, `exited`,
/// `castRayEach`, `castShape`, `castShapeEach` and `overlapShape` of `Physics2D`, with
/// `castCircle` and `overlapCircle`, or, for 3 `dimensions`, those of
/// `Physics3D`, with `castSphere` and `overlapSphere`, answered from
/// `context` as it is when a program calls one. `context` must outlive every
/// machine started with the table. None is marked safe, so untrusted code may
/// call none of them.
[[nodiscard]] result::Status
addPhysicsDoors(kest::DoorTable& doors, std::uint8_t dimensions, const PhysicsDoorContext* context);

} // namespace rawframe::world_kest
