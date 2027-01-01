#pragma once

// The step's bodies as it keeps them between steps, shared by the module's
// parts: private to the module, as Maul2D is.

#include "rawframe/physics/motion.h"
#include "rawframe/physics/rewind.h"
#include "rawframe/physics2d/components.h"
#include "rawframe/tilemap/tilemap.h"
#include "rawframe/wind/wind.h"
#include "rawframe/world/query.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <map>
#include <maul2d/maul2d.h>
#include <optional>
#include <utility>
#include <vector>

namespace rawframe::physics2d {

/// Bit for bit, so a value written back is told from any other, NaNs and
/// signed noughts included. Only for the components without padding:
/// Pose2D, Velocity2D, and Impulse2D.
template <typename T> [[nodiscard]] bool same(const T& left, const T& right) noexcept {
    return std::memcmp(&left, &right, sizeof(T)) == 0;
}

/// Field by field: a Body2D has padding, which holds whatever it holds.
[[nodiscard]] inline bool same(const Body2D& left, const Body2D& right) noexcept {
    const auto kBits = [](float value) {
        return std::bit_cast<std::uint32_t>(value);
    };
    return left.motion == right.motion && left.shape == right.shape && left.fixedRotation == right.fixedRotation &&
           left.bullet == right.bullet && left.sensor == right.sensor && left.dominance == right.dominance &&
           left.collisionClass == right.collisionClass && kBits(left.width) == kBits(right.width) &&
           kBits(left.height) == kBits(right.height) && kBits(left.density) == kBits(right.density) &&
           kBits(left.friction) == kBits(right.friction) && kBits(left.restitution) == kBits(right.restitution) &&
           kBits(left.linearDamping) == kBits(right.linearDamping) &&
           kBits(left.angularDamping) == kBits(right.angularDamping);
}

[[nodiscard]] inline bool finite(float value) noexcept {
    return std::isfinite(value);
}

/// Whether a body can be made of these: sizes positive, the rest finite and
/// in range. Tiles have no sizes of their own, no mass, and no inside: a
/// tiles body is static and not a sensor.
[[nodiscard]] inline bool makeable(const Body2D& body, const Pose2D& pose, const Velocity2D& velocity) noexcept {
    const bool kTiles = body.shape == static_cast<std::uint8_t>(Shape::Tiles);
    const bool kShape = body.shape == static_cast<std::uint8_t>(Shape::Circle) ||
                        body.shape == static_cast<std::uint8_t>(Shape::Box) ||
                        body.shape == static_cast<std::uint8_t>(Shape::Capsule);
    const bool kHeight = body.shape == static_cast<std::uint8_t>(Shape::Circle) ||
                         (body.shape == static_cast<std::uint8_t>(Shape::Box) && body.height > 0) ||
                         (body.shape == static_cast<std::uint8_t>(Shape::Capsule) && body.height >= 0);
    const bool kSized = kTiles ? body.motion == static_cast<std::uint8_t>(physics::Motion::Static) && !body.sensor
                               : kShape && body.width > 0 && kHeight && finite(body.width) && finite(body.height);
    return body.motion <= static_cast<std::uint8_t>(physics::Motion::Dynamic) && kSized && body.density >= 0 &&
           finite(body.density) && body.friction >= 0 && finite(body.friction) && body.restitution >= 0 &&
           body.restitution <= 1 && body.linearDamping >= 0 && finite(body.linearDamping) && body.angularDamping >= 0 &&
           finite(body.angularDamping) && std::isfinite(pose.x) && std::isfinite(pose.y) && finite(pose.c) &&
           finite(pose.s) && finite(velocity.x) && finite(velocity.y) && finite(velocity.angular);
}

[[nodiscard]] inline m2Rot rotationOf(const Pose2D& pose) noexcept {
    return pose.c == 0 && pose.s == 0 ? m2Rot{1, 0} : m2Rot{pose.c, pose.s};
}

/// One entity's body, and what the last step wrote, to tell gameplay's
/// writes from its own.
struct Mapped {
    m2BodyId body{};
    m2ShapeId shape{};
    /// The sensor twin of a body whose class triggers with another.
    m2ShapeId trigger{};
    /// A tiles body's shapes past its first, and the tilemap it was made
    /// of.
    std::vector<m2ShapeId> pieces;
    std::uint64_t tilemap = 0;
    /// How far from its origin any of its shapes reaches.
    double reach = 0;
    physics::PosesKept<Pose2D> kept;
    bool refused = false;
    /// Made as a character's, which character queries do not see.
    bool character = false;
    /// A capsule's half length as made: its Body2D's height, or a
    /// character's stance.
    float halfHeight = 0;
    /// What a character stands on as it moves this tick, and the point it
    /// comes to by its own move, in that body's frame and in the world.
    m2BodyId riding{};
    m2Vec2 ridingAt{0, 0};
    m2Pos2 ridden{0, 0};
    /// How far it goes in this step by the speed it keeps of ground it left.
    m2Vec2 drift{0, 0};
    /// Its own velocity, where the step sees it go with what carries it too.
    std::optional<m2Vec2> own;
    Body2D made;
    Pose2D pose;
    Velocity2D velocity;
    /// How the air sped it up in the last step it was awake in, in meters a
    /// second squared (AirDrag2D).
    wind::Vec air{};
};

struct Row {
    world::EntityHandle entity;
    const Body2D* body = nullptr;
    world::Cell<Pose2D> pose;
    world::Cell<Velocity2D> velocity;
    Character2D* character = nullptr;
    const Tiles2D* tiles = nullptr;
};

/// The half length a row's capsule is made with: a character's stance
/// while it is below its Body2D's height, else that height.
[[nodiscard]] inline float halfHeightOf(const Row& row) noexcept {
    const float kHeight = row.body->height;
    if (row.character != nullptr && row.character->stanceHeight > 0 && row.character->stanceHeight < kHeight) {
        return row.character->stanceHeight;
    }
    return kHeight;
}

/// The tilemap a row's Tiles2D names, nought for none.
[[nodiscard]] inline std::uint64_t tilemapOf(const Row& row) noexcept {
    return row.tiles != nullptr ? row.tiles->tilemap : 0;
}

[[nodiscard]] inline bool sameBody(m2BodyId left, m2BodyId right) noexcept {
    return left.index1 == right.index1 && left.generation == right.generation;
}

/// How far from its origin any of a body's shape reaches, for a shape with
/// sizes of its own.
[[nodiscard]] inline double reachOf(const Body2D& body) noexcept {
    const double kWidth = body.width;
    const double kHeight = body.height;
    switch (static_cast<Shape>(body.shape)) {
    case Shape::Circle:
        return kWidth;
    case Shape::Box:
        return std::sqrt((kWidth * kWidth) + (kHeight * kHeight));
    case Shape::Capsule:
        return kWidth + kHeight;
    case Shape::Tiles:
        break;
    }
    return 0;
}

/// How far from the map's top-left, a tiles body's origin, any of its runs
/// reaches.
[[nodiscard]] inline double reachOf(const std::vector<tilemap::SolidRun>& runs) noexcept {
    double most = 0;
    for (const tilemap::SolidRun& kRun : runs) {
        for (const double kX : {kRun.left, kRun.left + kRun.width}) {
            for (const double kY : {kRun.top, kRun.top - kRun.height}) {
                most = std::max(most, std::sqrt((kX * kX) + (kY * kY)));
            }
        }
    }
    return most;
}

/// Whose each live shape is, by its index; the generation tells a reused
/// index from the shape an event names.
using ShapeOwners = std::map<std::uint32_t, std::pair<std::uint32_t, world::EntityHandle>>;

} // namespace rawframe::physics2d
