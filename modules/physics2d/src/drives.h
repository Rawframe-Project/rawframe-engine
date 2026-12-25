#pragma once

// Constant forces (components.h's Force2D), the air's drag (AirDrag2D) and
// align drives (Align2D):
// what the step does to bodies every tick before it steps, private to the
// module, as Maul2D is.

#include "rawframe/physics2d/components.h"
#include "rawframe/physics2d/physics.h"
#include "rawframe/schema/registry.h"
#include "rawframe/wind/wind.h"
#include "rawframe/world/query.h"
#include "rawframe/world/world.h"

#include <map>
#include <maul2d/maul2d.h>
#include <optional>
#include <utility>
#include <vector>

namespace rawframe::physics2d {

/// An entity whose made body is dynamic, that body, and how the air sped it up
/// in the last step it was awake in.
struct DynamicBody {
    world::EntityHandle entity;
    m2BodyId body{};
    wind::Vec* air = nullptr;
};
/// In entity order.
using DynamicBodies = std::vector<DynamicBody>;

/// One entity's drive: the motor joint pulling its body toward a
/// kinematic anchor that sits at the target, or nothing while refused.
struct Aligned {
    m2BodyId anchor{};
    m2JointId joint{};
    m2BodyId body{};
    Align2D made;
    bool refused = false;
};

/// Whether two drives pull alike, wherever they aim, and whether they aim
/// alike.
[[nodiscard]] bool sameSpring(const Align2D& left, const Align2D& right) noexcept;
[[nodiscard]] bool sameAim(const Align2D& left, const Align2D& right) noexcept;

class Drives {
public:
    [[nodiscard]] static result::Result<Drives> resolve(const schema::SchemaRegistry& registry);

    /// What the step must declare it reads.
    [[nodiscard]] std::vector<schema::ComponentRuntimeId> reads() const;

    /// Every Force2D applied to its entity's body for the next step of
    /// `seconds`, the drag of `air` (none where it stands) on every body with
    /// an AirDrag2D, and every align drive made, aimed, or taken away to match
    /// its Align2D.
    void apply(world::World& world,
               m2World* physics,
               const DynamicBodies& bodies,
               const wind::Field* air,
               float seconds,
               Physics2DStatistics& statistics);

    /// The align drives made so far, by their entities.
    [[nodiscard]] const std::map<world::EntityHandle, Aligned>& aligned() const noexcept {
        return aligned_;
    }
    void restore(std::map<world::EntityHandle, Aligned>&& aligned) noexcept {
        aligned_ = std::move(aligned);
    }

private:
    void push(world::World& world, m2World* physics, const DynamicBodies& bodies, Physics2DStatistics& statistics);
    void drag(world::World& world,
              m2World* physics,
              const DynamicBodies& bodies,
              const wind::Field* air,
              float seconds,
              Physics2DStatistics& statistics);
    void align(world::World& world, m2World* physics, const DynamicBodies& bodies, Physics2DStatistics& statistics);
    static void remove(m2World* physics, Aligned& aligned) noexcept;

    std::optional<world::Query<world::Read<Force2D>>> forces_;
    std::optional<world::Query<world::Read<Align2D>>> aligns_;
    std::optional<world::Query<world::Read<AirDrag2D>>> drags_;
    std::vector<std::pair<world::EntityHandle, const Force2D*>> forceRows_;
    std::vector<std::pair<world::EntityHandle, const Align2D*>> alignRows_;
    std::map<world::EntityHandle, Aligned> aligned_;
};

} // namespace rawframe::physics2d
