#pragma once

// The components 2D physics reads and writes. An entity with a
// Body2D, a Pose2D, and a Velocity2D has a body in the physics world; gameplay
// reads the committed pose and velocity, and changes the body by writing
// them, which the next step takes as a teleport (the body made again there)
// or a new velocity; by writing an Impulse2D, which the next step applies
// once and clears; or, for a kinematic body, by setting a Target2D, which
// the next step moves it to. A body
// whose entity also has a Contact2D is told after each step what it touches
// and what overlaps it. Units are meters,
// seconds, kilograms, and radians.
//
// Layouts are fixed and plain, so a script declares the same structs (the
// Kest ones are rawframe.physics2d's) and each field table below says what
// a matching declaration holds.

#include "rawframe/physics/ground.h"
#include "rawframe/physics/joint.h"
#include "rawframe/physics/motion.h"
#include "rawframe/schema/layout.h"
#include "rawframe/schema/stable_id.h"
#include "rawframe/world/entity.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace rawframe::physics2d {

enum class Shape : std::uint8_t {
    /// `width` is the radius.
    Circle = 0,
    /// `width` and `height` are half the sides.
    Box = 1,
    /// Upright: `width` is the radius and `height` half the distance
    /// between the two centers.
    Capsule = 2,
    /// Static only: the solid tiles of the tilemap its entity's Tiles2D
    /// names, one box for each row's run of them, the map's top-left on
    /// the body's pose. `width` and `height` are unused.
    Tiles = 3,
};

/// How the body is made. Changing any of it makes the body again, from the
/// current pose and velocity.
struct Body2D {
    static constexpr schema::ComponentTypeId kComponentTypeId =
        schema::ComponentTypeId::fromText("d0ae39a2-4803-4ee0-9d45-1980875324d0");
    static constexpr std::string_view kComponentName = "rawframe.physics2d.body";

    std::uint8_t motion = 0;
    std::uint8_t shape = 0;
    bool fixedRotation = false;
    /// Continuous collision against other bodies, for the fast.
    bool bullet = false;
    /// Detects what overlaps it and pushes nothing (a trigger zone).
    bool sensor = false;
    /// In a contact between two dynamic bodies, the side with the higher
    /// dominance is not pushed by the lower: a vehicle or a character
    /// that light crates must not shove. Static and kinematic bodies
    /// outrank every dynamic one; joints are unaffected. Nought is the
    /// default.
    std::int8_t dominance = 0;
    /// Its collision class's durable identity (physics.h); nought is none.
    std::uint64_t collisionClass = 0;
    float width = 0;
    float height = 0;
    float density = 0;
    float friction = 0;
    float restitution = 0;
    float linearDamping = 0;
    float angularDamping = 0;
};

/// Where the body is: its origin, and its rotation as a unit complex number
/// (cosine and sine). A rotation of (0, 0) is taken as none.
struct Pose2D {
    static constexpr schema::ComponentTypeId kComponentTypeId =
        schema::ComponentTypeId::fromText("fdf0050d-881c-4451-b541-754c67d1bbf8");
    static constexpr std::string_view kComponentName = "rawframe.physics2d.pose";

    double x = 0;
    double y = 0;
    float c = 0;
    float s = 0;
};

/// Meters a second, and radians a second.
struct Velocity2D {
    static constexpr schema::ComponentTypeId kComponentTypeId =
        schema::ComponentTypeId::fromText("c87b8379-f398-4de8-8e8e-0eb69124c5f8");
    static constexpr std::string_view kComponentName = "rawframe.physics2d.velocity";

    float x = 0;
    float y = 0;
    float angular = 0;
};

/// Newton seconds through the center of mass, and an angular impulse, for
/// the next step only.
struct Impulse2D {
    static constexpr schema::ComponentTypeId kComponentTypeId =
        schema::ComponentTypeId::fromText("4df62be9-e5a3-4a65-8c89-b8690b6bd079");
    static constexpr std::string_view kComponentName = "rawframe.physics2d.impulse";

    float x = 0;
    float y = 0;
    float angular = 0;
};

/// Where a kinematic body is to be after the next step (its
/// kinematic target): the step chooses the velocities that carry it there,
/// so what it meets on the way is pushed, never jumped over as a teleport
/// would. Applied once while `set`, which the step clears; a body that is
/// not kinematic ignores it. A rotation of two noughts is none.
struct Target2D {
    static constexpr schema::ComponentTypeId kComponentTypeId =
        schema::ComponentTypeId::fromText("3c4ab1c1-49f4-4d96-8b26-ebe3e62e5271");
    static constexpr std::string_view kComponentName = "rawframe.physics2d.target";

    double x = 0;
    double y = 0;
    float c = 0;
    float s = 0;
    bool set = false;
};

/// What a body touched and what overlapped it, written by every step: counts
/// now and for this step, the other body of the hardest contact begun this
/// step (its closing speed, and the normal from this body toward it), and
/// the first body that began to overlap it this step. Of several that began
/// in the same step, the first is the one whose shape comes first in
/// Maul2D's shape order: the order bodies were made, until a shape slot a
/// removed body freed is taken again. An entity field is the null entity
/// when nothing began. Overlaps are counted on both sides: on the sensor
/// and on what is inside it.
struct Contact2D {
    static constexpr schema::ComponentTypeId kComponentTypeId =
        schema::ComponentTypeId::fromText("1f84d21a-eff7-400e-95f0-a45d96deaa07");
    static constexpr std::string_view kComponentName = "rawframe.physics2d.contact";

    std::uint32_t touching = 0;
    std::uint32_t began = 0;
    std::uint32_t ended = 0;
    std::uint32_t overlapping = 0;
    std::uint32_t entered = 0;
    std::uint32_t exited = 0;
    world::EntityHandle hit;
    float hitSpeed = 0;
    float hitNormalX = 0;
    float hitNormalY = 0;
    world::EntityHandle visitor;
};

/// What a ray found: the closest body along it, where, the surface's normal
/// there, and how far along the ray (0 at its origin, 1 at its end). A ray
/// that starts inside a body hits it `inside`, at its origin, with no normal.
/// A ray cast back in time hits a body `discontinuous` when the body has no
/// unbroken trail back to then (made or teleported since), and so was tried
/// where it is now. Not a component: a value a query answers.
struct RayHit2D {
    bool hit = false;
    bool inside = false;
    bool discontinuous = false;
    world::EntityHandle entity;
    double x = 0;
    double y = 0;
    float normalX = 0;
    float normalY = 0;
    float fraction = 0;
};

/// The character controller: an entity with a Body2D (kinematic,
/// an upright capsule) and a Character2D is moved by trace and slide rather
/// than by velocity alone. Gameplay writes the Velocity2D it wants this
/// tick, gravity and all; the step moves the body as far along it as the
/// world allows, sliding along what it meets, climbing steps, and leaves in
/// Velocity2D the velocity it moved with. The world's solid bodies stop it,
/// by its Body2D's collision class; other characters never do. Standing on
/// a body that moves (a platform, a lift, a crate), it is carried with the
/// point it stands on, swept as its own move is, and moved along, not
/// turned. As it leaves that body, by a jump or over an edge, it goes on at the
/// speed the body had at its feet, `groundSpeed`, as far as it `keeps` it.
/// Neither is in the Velocity2D it leaves, so gameplay that keeps its velocity
/// from tick to tick never gathers it. Nothing about it
/// is random or timed, so a predicting client moves its own character
/// exactly as the server does wherever the same things are in its way. Its
/// layout has padding after `ground` and `keeps`.
struct Character2D {
    static constexpr schema::ComponentTypeId kComponentTypeId =
        schema::ComponentTypeId::fromText("edfb6a6b-7640-4204-9ff7-d1e07b4fcac8");
    static constexpr std::string_view kComponentName = "rawframe.physics2d.character";

    /// The least upward a surface's normal may be and still be ground: its
    /// y, from 0 to 1 (0.7 stands on slopes up to about 45 degrees).
    float groundNormal = 0;
    /// A character that was on ground and now is not is stepped down to
    /// ground within this far below it, so walking down slopes and stairs
    /// keeps it on them; nought never.
    float snap = 0;
    /// Written by every step: the Ground it is on, and the normal of what it
    /// stands on or slides along (nought in the air). Numbers only, so the
    /// component replicates and a client predicts it; a ray down finds the
    /// entity underfoot.
    std::uint8_t ground = 0;
    float groundNormalX = 0;
    float groundNormalY = 0;
    /// The tallest step a grounded character walking into it climbs in one
    /// move (a stair's riser, a curb), at most its own height; nought climbs
    /// none.
    float stepHeight = 0;
    /// What it weighs, in kilograms, when it pushes: walking into a dynamic
    /// body that weighs at most `pushRatio` times as much, it brings the body
    /// up to its own speed (slower, as the body is heavier than it), with no
    /// more than `pushForce` newtons. Both go by the ground that carries it.
    /// Heavier bodies, ground it stands on, and every body while its mass or the
    /// ratio is nought, only stop it.
    float mass = 0;
    float pushRatio = 0;
    /// The half length of the capsule's segment it wants, below its Body2D's
    /// height to crouch; nought, or more than the height, stands. It changes
    /// with its feet where they are. Shrinking always happens; growing waits,
    /// a tick at a time, until the taller capsule overlaps nothing but
    /// ground.
    float stance = 0;
    /// Written by every step: the half length its capsule has now.
    float stanceHeight = 0;
    /// The most newtons it pushes a body with; nought is the 500 a person can.
    float pushForce = 0;
    /// What it keeps in the air of the speed of the ground it left, a
    /// physics::Keeps: all, what of it is level, or nothing.
    std::uint8_t keeps = 0;
    /// Written by every step, in meters a second: on ground that moves, how
    /// fast that goes at its feet; in the air, what it keeps of that, less what
    /// it ran into since. It ends on ground that stands.
    float groundSpeedX = 0;
    float groundSpeedY = 0;
};

/// What presses a character where it has no room to give way, as a lift that
/// comes down on it or a wall that runs it against another: written by every
/// step on an entity that also has a Character2D. `depth` is how deep, in
/// meters, what it touches is in its capsule after it moved, nought while it has
/// room, and `by` the entity whose body that is, the deepest that moves before
/// any that stands. It is not pushed through what it is pressed against, as long
/// as that goes no further in a tick than about its radius; the game says what
/// the pressing does. The server's alone to ask, since it names an entity.
struct Pressed2D {
    static constexpr schema::ComponentTypeId kComponentTypeId =
        schema::ComponentTypeId::fromText("4935885f-bb00-4d98-9db8-a30c8a25308a");
    static constexpr std::string_view kComponentName = "rawframe.physics2d.pressed";

    world::EntityHandle by;
    float depth = 0;
};

/// The joint in two dimensions, physics3d's Joint3D on the reduced axis set:
/// an entity with a Joint2D holds two bodies' entities together along the
/// linear x and y and the angular axis of its frame. The frame sits at each
/// body's anchor, its x along `axis` in `a`'s frame (all noughts is +x). Every
/// axis is locked, free, or limited, in meters and radians from where the
/// bodies are when it is made. What it can be is closed: all locked (a weld),
/// only the angle moving (a hinge), only one linear axis moving (a slider), or
/// all free (the two only stop colliding); any other is refused. One motor may
/// drive the axis that moves. At least one of the bodies is dynamic. A joint
/// that cannot be made (a body without one, values out of range, a field that
/// is not a number) waits: it is tried again in every step, and made once it can
/// be, as when another joint goes that took its room. One that has both its
/// bodies is named once in the log, `joint_refused`, with its field at fault.
/// Changing it, or making either body again, makes it again. Past `breakForce`
/// newtons or `breakTorque` newton meters of reaction (nought: never) it
/// breaks: the step writes `broken`, and a broken joint stays unmade until
/// gameplay writes `broken` false. All this is the generic kind; `kind`
/// (physics::JointKind) makes it a distance joint (a rope, a rod, a spring), a
/// wheel (its suspension along `axis`), a pulley, or a gear instead, between
/// the same anchors. A hinge's spring pulls its angle back to where it was
/// made, and a slider's its travel.
struct Joint2D {
    static constexpr schema::ComponentTypeId kComponentTypeId =
        schema::ComponentTypeId::fromText("217eaf04-507b-4d94-b363-2c8bf99f4174");
    static constexpr std::string_view kComponentName = "rawframe.physics2d.joint";

    world::EntityHandle a;
    world::EntityHandle b;
    float anchorAX = 0;
    float anchorAY = 0;
    float anchorBX = 0;
    float anchorBY = 0;
    float axisX = 0;
    float axisY = 0;
    float linearLowerX = 0;
    float linearLowerY = 0;
    float linearUpperX = 0;
    float linearUpperY = 0;
    float angularLower = 0;
    float angularUpper = 0;
    float motorSpeed = 0;
    float motorEffort = 0;
    float breakForce = 0;
    float breakTorque = 0;
    /// physics::JointAxis each.
    std::uint8_t linearX = 0;
    std::uint8_t linearY = 0;
    std::uint8_t angular = 0;
    /// Nought for none; 1 and 2 drive linear x and y, and 3 the angle.
    std::uint8_t motor = 0;
    /// Whether the two bodies still collide with each other.
    bool collideConnected = false;
    bool broken = false;
    /// physics::JointKind, and what the kinds other than generic read.
    std::uint8_t kind = 0;
    float minLength = 0;
    float maxLength = 0;
    float springHertz = 0;
    float springDampingRatio = 0;
    float springLength = 0;
    float ratio = 0;
    double groundAX = 0;
    double groundAY = 0;
    double groundBX = 0;
    double groundBY = 0;
};

/// physics3d's Attach3D in two dimensions: an entity with an Attach2D and a
/// Pose2D and no body follows `parent`, whose Pose2D it takes at the offset
/// here, in the parent's frame, after every step. The rotation is a cosine
/// and a sine, all noughts as none. Attachments chain, parents before
/// children; one whose parent has no pose, or that is its own ancestor, or
/// that has a body is left where it is. One that names itself is attached to
/// nothing. One let out in a tick, or given another parent or place, is there
/// as that tick ends.
struct Attach2D {
    static constexpr schema::ComponentTypeId kComponentTypeId =
        schema::ComponentTypeId::fromText("57e25807-df70-452f-8798-ab3a1137e1f0");
    static constexpr std::string_view kComponentName = "rawframe.physics2d.attach";

    world::EntityHandle parent;
    float x = 0;
    float y = 0;
    float c = 0;
    float s = 0;
};

/// Where what is attached by `attach` is, its parent at `parent`.
[[nodiscard]] Pose2D placed(const Pose2D& parent, const Attach2D& attach) noexcept;
/// What a client shows `along` of the way from one state to the next
/// (world_replication's interpolation), its rotation not made unit.
[[nodiscard]] Pose2D blended(const Pose2D& from, const Pose2D& to, double along) noexcept;

/// Which of the physics settings' tilemaps a body of Shape::Tiles is made
/// of, by the identity the game's `tilemap` line gives it. Changing
/// it makes the body again.
struct Tiles2D {
    static constexpr schema::ComponentTypeId kComponentTypeId =
        schema::ComponentTypeId::fromText("a16b2ceb-e06a-4958-9bf1-c07952aec05e");
    static constexpr std::string_view kComponentName = "rawframe.physics2d.tiles";

    std::uint64_t tilemap = 0;
};

/// A force and a torque that act on a dynamic body through every step while
/// the entity holds them, unlike an Impulse2D, which acts once: a thruster,
/// wind on a sail. Newtons and newton meters, in the world's frame, or in the
/// body's when `local`, turning with it. `atPoint` applies the force at
/// `point`, in the body's frame, rather than through the center of mass, so
/// that it turns the body too. A body that is not dynamic, and a value that
/// is not finite or is past 1e20, take none of it.
struct Force2D {
    static constexpr schema::ComponentTypeId kComponentTypeId =
        schema::ComponentTypeId::fromText("85493536-3958-45b0-97de-603404ed399f");
    static constexpr std::string_view kComponentName = "rawframe.physics2d.force";

    float x = 0;
    float y = 0;
    float torque = 0;
    float pointX = 0;
    float pointY = 0;
    bool local = false;
    bool atPoint = false;
};

/// The drag of the air on a dynamic body, as physics3d's AirDrag3D: `area` is
/// the square meters it holds against the air, the face it shows times its
/// shape's drag coefficient, a meter deep where a game says no other. Of the
/// air it feels what goes in its plane.
struct AirDrag2D {
    static constexpr schema::ComponentTypeId kComponentTypeId =
        schema::ComponentTypeId::fromText("4c81f7e6-0b2d-49a3-b5d8-e72a96c04f1d");
    static constexpr std::string_view kComponentName = "rawframe.physics2d.air_drag";

    float area = 0;
};

/// An align drive: a dynamic body pulled toward a pose in the world (a
/// position, and an angle as a cosine and a sine, all noughts as none) by a
/// spring of `hertz` and `dampingRatio`, within `maxForce` newtons toward the
/// position and `maxTorque` newton meters toward the angle (nought does not
/// pull that way at all). The spring is solved with the bodies, so a stiff
/// one stays stable at any tick rate. A drive that cannot be made (no
/// dynamic body, a frequency not above nought or past 1e5, a damping ratio
/// past 1e4, a budget past 1e20, a pose that is not finite) waits until it
/// or the body changes.
struct Align2D {
    static constexpr schema::ComponentTypeId kComponentTypeId =
        schema::ComponentTypeId::fromText("1cdfa13a-53de-447a-9540-1aa6388c43db");
    static constexpr std::string_view kComponentName = "rawframe.physics2d.align";

    double x = 0;
    double y = 0;
    float c = 0;
    float s = 0;
    float hertz = 0;
    float dampingRatio = 0;
    float maxForce = 0;
    float maxTorque = 0;
};

/// Body2D, Pose2D, Velocity2D, Impulse2D, Target2D, Contact2D, Character2D, Pressed2D,
/// Joint2D, Attach2D, Tiles2D, Force2D, and Align2D, in that order.
/// An entity field appears as its two parts, `<name>.slot` and
/// `<name>.generation`.
[[nodiscard]] std::span<const schema::ComponentLayout> componentLayouts() noexcept;

/// What an overlap query found: how many bodies overlap the shape asked
/// about, and the one at the asked index among them in entity order (the
/// null entity past the last). Not a component: a value a query answers.
struct Overlap2D {
    std::uint32_t count = 0;
    world::EntityHandle entity;
};

/// What is swept through the World or held into it: a shape and its sizes as a
/// Body2D's, of no body. Not a component: a value a query takes.
struct Probe2D {
    std::uint8_t shape = 0;
    float width = 0;
    float height = 0;
    /// A body that is not met, though it is there: the one that asks. None where
    /// it is null.
    world::EntityHandle without;
};

/// RayHit2D, Overlap2D and Probe2D as a script must declare them; their identities
/// are none.
[[nodiscard]] std::span<const schema::ComponentLayout> answerLayouts() noexcept;

} // namespace rawframe::physics2d
