#pragma once

// The components 3D physics reads and writes, as physics2d's are
// for 2D: an entity with a Body3D, a Pose3D, and a Velocity3D has a body in
// the physics world; gameplay reads the committed pose and velocity, and
// changes the body by writing them, which the next step takes as a teleport
// (the body made again there) or a new velocity; by writing an Impulse3D,
// which the next step applies once and clears; or, for a kinematic body, by
// setting a Target3D, which the next step moves it to. A body whose
// entity also has a Contact3D is told after each step what it touches and
// what overlaps it. Meters, seconds, kilograms, and radians; y is up.
//
// Layouts are fixed and plain, so a script declares the same structs (the
// Kest ones are rawframe.physics3d's) and each field table below says what
// a matching declaration holds.

#include "rawframe/physics/joint.h"
#include "rawframe/physics/motion.h"
#include "rawframe/schema/layout.h"
#include "rawframe/schema/stable_id.h"
#include "rawframe/world/entity.h"

#include <cstdint>
#include <span>
#include <string_view>

namespace rawframe::physics3d {

enum class Shape : std::uint8_t {
    /// `width` is the radius.
    Sphere = 0,
    /// `width`, `height`, and `depth` are half the sides along x, y, and z.
    Box = 1,
    /// Upright: `width` is the radius and `height` half the distance
    /// between the two centers.
    Capsule = 2,
    /// Upright: `width` is the radius and `height` half the height; a prism
    /// of sixteen sides.
    Cylinder = 3,
    /// Static only: the triangles of the mesh its entity's Mesh3D names, at
    /// the body's pose, facing out counter-clockwise. `width`, `height`,
    /// and `depth` are unused. As a sensor it has no inside to be in: it
    /// stops nothing and tells of no one, and rays, sweeps and overlaps meet
    /// it, as they would the surface of a river.
    Mesh = 4,
};

/// How the body is made. Changing any of it makes the body again, from the
/// current pose and velocity.
struct Body3D {
    static constexpr schema::ComponentTypeId kComponentTypeId =
        schema::ComponentTypeId::fromText("7629734c-ff2d-4081-8a30-0be42f65b566");
    static constexpr std::string_view kComponentName = "rawframe.physics3d.body";

    std::uint8_t motion = 0;
    std::uint8_t shape = 0;
    /// Turns about no axis: an upright character, a crate that must not tip.
    bool fixedRotation = false;
    /// Continuous collision against dynamic bodies too, for the fast.
    bool bullet = false;
    /// Detects what overlaps it and pushes nothing (a trigger zone).
    bool sensor = false;
    /// In a contact between two dynamic bodies, the side with the higher
    /// dominance is not pushed by the lower: a vehicle or a character
    /// that light crates must not shove. Static and kinematic bodies
    /// outrank every dynamic one; joints are unaffected. Nought is the
    /// default.
    std::int8_t dominance = 0;
    /// Its collision class's durable identity (rawframe.physics); nought is
    /// none.
    std::uint64_t collisionClass = 0;
    float width = 0;
    float height = 0;
    float depth = 0;
    /// Kilograms a cubic meter; nought is one.
    float density = 0;
    float friction = 0;
    float restitution = 0;
    float linearDamping = 0;
    float angularDamping = 0;
};

/// Where the body is: its origin, and its rotation as a unit quaternion. A
/// rotation of all noughts is taken as none.
struct Pose3D {
    static constexpr schema::ComponentTypeId kComponentTypeId =
        schema::ComponentTypeId::fromText("f6e10233-61bd-47ac-a8ba-1306428c84cd");
    static constexpr std::string_view kComponentName = "rawframe.physics3d.pose";

    double x = 0;
    double y = 0;
    double z = 0;
    float qx = 0;
    float qy = 0;
    float qz = 0;
    float qw = 0;
};

/// Meters a second, and radians a second about each world axis.
struct Velocity3D {
    static constexpr schema::ComponentTypeId kComponentTypeId =
        schema::ComponentTypeId::fromText("41a43405-0551-42d3-8fa2-a07054a3108a");
    static constexpr std::string_view kComponentName = "rawframe.physics3d.velocity";

    float x = 0;
    float y = 0;
    float z = 0;
    float angularX = 0;
    float angularY = 0;
    float angularZ = 0;
};

/// Newton seconds through the center of mass, and an angular impulse, for
/// the next step only.
struct Impulse3D {
    static constexpr schema::ComponentTypeId kComponentTypeId =
        schema::ComponentTypeId::fromText("1ba8257a-7c20-4e86-84b7-0df30972c3b9");
    static constexpr std::string_view kComponentName = "rawframe.physics3d.impulse";

    float x = 0;
    float y = 0;
    float z = 0;
    float angularX = 0;
    float angularY = 0;
    float angularZ = 0;
};

/// Where a kinematic body is to be after the next step (its
/// kinematic target): the step chooses the velocities that carry it there,
/// so what it meets on the way is pushed, never jumped over as a teleport
/// would. Applied once while `set`, which the step clears; a body that is
/// not kinematic ignores it. A rotation of all noughts is none.
struct Target3D {
    static constexpr schema::ComponentTypeId kComponentTypeId =
        schema::ComponentTypeId::fromText("b024f026-ac70-420e-9296-b28a86618962");
    static constexpr std::string_view kComponentName = "rawframe.physics3d.target";

    double x = 0;
    double y = 0;
    double z = 0;
    float qx = 0;
    float qy = 0;
    float qz = 0;
    float qw = 0;
    bool set = false;
};

/// What a body touched and what overlapped it, written by every step: counts
/// now and for this step, `touching` of those that hold it or push it, where
/// `began` and `ended` also count an edge that it passes within millimeters; the other body of the hardest hit this
/// step, its closing speed, and the normal from this body toward it; and the first body that began to overlap it this
/// step. An entity field is the null entity when nothing began. Overlaps are counted on both sides: on the sensor and
/// on what is inside it.
struct Contact3D {
    static constexpr schema::ComponentTypeId kComponentTypeId =
        schema::ComponentTypeId::fromText("f8cec8db-03a1-4289-9748-6e82f36e778b");
    static constexpr std::string_view kComponentName = "rawframe.physics3d.contact";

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
    float hitNormalZ = 0;
    world::EntityHandle visitor;
};

/// What a ray or a sweep found: the closest body along it, where, the
/// surface's normal there, and how far along (0 at its origin, 1 at its
/// end). A ray meets only surfaces it arrives at from outside: one that
/// starts inside a body passes out of it unaware. A sweep that starts inside
/// a body meets it `inside`, at its start, with no normal. A ray cast back in
/// time hits a body `discontinuous` when the body has no unbroken trail back
/// to then, and so was tried where it is now. `material` is what a body of
/// shape Mesh is of there, by the identity its mesh's part or its terrain's
/// strongest layer names; nought where they name none, and for any other
/// shape. Not a component: a value a query answers.
struct RayHit3D {
    bool hit = false;
    bool inside = false;
    bool discontinuous = false;
    world::EntityHandle entity;
    double x = 0;
    double y = 0;
    double z = 0;
    float normalX = 0;
    float normalY = 0;
    float normalZ = 0;
    float fraction = 0;
    std::uint64_t material = 0;
};

/// The character controller in three dimensions, as physics2d's
/// Character2D in two: an entity with a Body3D (kinematic, an upright
/// capsule) and a Character3D is moved by trace and slide. Gameplay writes
/// the Velocity3D it wants this tick, gravity and all; the step moves the
/// body as far along it as the world allows, sliding along what it meets,
/// climbing steps, and leaves in Velocity3D the velocity it moved with. The
/// world's solid bodies stop it, by its Body3D's collision class; other
/// characters never do. Standing on a body that moves (a platform, a lift, a
/// crate), it is carried with the point it stands on, swept as its own move
/// is, and moved along, not turned. As it leaves that body, by a jump or over
/// an edge, it goes on at the speed the body had at its feet, `groundSpeed`, as
/// far as it `keeps` it. Neither is in the Velocity3D it leaves, so gameplay
/// that keeps its velocity from tick to tick never gathers it. Numbers only, so it replicates and a client predicts it;
/// a ray down finds the entity underfoot. Its layout has padding after `ground` and `keeps`.
struct Character3D {
    static constexpr schema::ComponentTypeId kComponentTypeId =
        schema::ComponentTypeId::fromText("86a75d11-95b0-42d6-af49-cabc15fdf340");
    static constexpr std::string_view kComponentName = "rawframe.physics3d.character";

    /// The least upward a surface's normal may be and still be ground: its
    /// y, from 0 to 1 (0.7 stands on slopes up to about 45 degrees).
    float groundNormal = 0;
    /// A character that was on ground and now is not is stepped down to
    /// ground within this far below it, or onto the edge of a step whose
    /// tread is, so that it never leaves the ground down stairs; nought never.
    float snap = 0;
    /// Written by every step: the physics::Ground it is on, and the normal of
    /// what it stands on or slides along (nought in the air).
    std::uint8_t ground = 0;
    float groundNormalX = 0;
    float groundNormalY = 0;
    float groundNormalZ = 0;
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
    /// The half length of the capsule's segment it wants, below its Body3D's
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
    float groundSpeedZ = 0;
};

/// What presses a character where it has no room to give way, as a lift that
/// comes down on it or a wall that runs it against another: written by every
/// step on an entity that also has a Character3D. `depth` is how deep, in
/// meters, what it touches is in its capsule after it moved, nought while it has
/// room, and `by` the entity whose body that is, the deepest that moves before
/// any that stands. It is not pushed through what it is pressed against, as long
/// as that goes no further in a tick than about its radius; the game says what
/// the pressing does. The server's alone to ask, since it names an entity.
struct Pressed3D {
    static constexpr schema::ComponentTypeId kComponentTypeId =
        schema::ComponentTypeId::fromText("ebcd8258-0f25-4ca2-86b5-f617d4db799f");
    static constexpr std::string_view kComponentName = "rawframe.physics3d.pressed";

    world::EntityHandle by;
    float depth = 0;
};

/// Which of the physics settings' meshes or stands a body of Shape::Mesh is made of,
/// by the identity the game gives it. Changing it makes the body again.
struct Mesh3D {
    static constexpr schema::ComponentTypeId kComponentTypeId =
        schema::ComponentTypeId::fromText("d8f9e868-d5ee-4230-9379-0abeab4018b7");
    static constexpr std::string_view kComponentName = "rawframe.physics3d.mesh";

    std::uint64_t mesh = 0;
};

/// The joint: an entity with a Joint3D holds two bodies' entities together,
/// per axis of the joint's frame. The frame sits at each body's anchor, its z
/// along the body's axis (all noughts is +z), and each of its three linear and
/// three angular axes is locked, free, or limited, in meters and radians.
/// Fixed, hinge, slider, and ball joints are settings of these
/// (rawframe.physics3d's `fixed`, `hinge`, `slider`, and `ball`). One motor
/// may drive one axis that moves, at `motorSpeed` with at most `motorEffort`.
/// At most one angular axis may be limited, and then the other two are both
/// locked or both free. At least one of the bodies is dynamic. A joint that
/// cannot be made (a body without one, values out of range, a field that is
/// not a number, or an anchor so far from a body that its mass is lost beside
/// its turning, some hundred thousand times the body's size) waits: it is tried
/// again in every step, and made once it can be, as when its bodies stand as it
/// needs them or another joint goes that took its room. One that has both its
/// bodies is named once in the log, `joint_refused`, with its field at fault.
/// Changing it, or remaking either body, makes it again. Past `breakForce`
/// newtons or `breakTorque` newton meters of reaction (nought: never) it
/// breaks: the step writes `broken`, and a broken joint stays unmade until
/// gameplay writes `broken` false. All this is the generic kind; `kind`
/// (physics::JointKind) makes it a distance joint (a rope, a rod, a spring), a
/// wheel, a pulley, or a gear instead, each between the same anchors and axes
/// (a wheel's suspension along `axisA`, its axle along `axisB`; a gear's spins
/// about them). With `springHertz`, the
/// generic kind springs each linear axis not locked toward `springLength`
/// along it, and one angular axis (the limited one, a hinge's free one, or a
/// ball's twist about the axis) back to the joint frames meeting.
struct Joint3D {
    static constexpr schema::ComponentTypeId kComponentTypeId =
        schema::ComponentTypeId::fromText("963bf147-4afe-4047-9b33-bdf528bf026a");
    static constexpr std::string_view kComponentName = "rawframe.physics3d.joint";

    world::EntityHandle a;
    world::EntityHandle b;
    float anchorAX = 0;
    float anchorAY = 0;
    float anchorAZ = 0;
    float anchorBX = 0;
    float anchorBY = 0;
    float anchorBZ = 0;
    float axisAX = 0;
    float axisAY = 0;
    float axisAZ = 0;
    float axisBX = 0;
    float axisBY = 0;
    float axisBZ = 0;
    float linearLowerX = 0;
    float linearLowerY = 0;
    float linearLowerZ = 0;
    float linearUpperX = 0;
    float linearUpperY = 0;
    float linearUpperZ = 0;
    float angularLowerX = 0;
    float angularLowerY = 0;
    float angularLowerZ = 0;
    float angularUpperX = 0;
    float angularUpperY = 0;
    float angularUpperZ = 0;
    float motorSpeed = 0;
    float motorEffort = 0;
    float breakForce = 0;
    float breakTorque = 0;
    /// physics::JointAxis each.
    std::uint8_t linearX = 0;
    std::uint8_t linearY = 0;
    std::uint8_t linearZ = 0;
    std::uint8_t angularX = 0;
    std::uint8_t angularY = 0;
    std::uint8_t angularZ = 0;
    /// Nought for none; 1 to 3 drive linear x, y, z, and 4 to 6 angular.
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
    double groundAZ = 0;
    double groundBX = 0;
    double groundBY = 0;
    double groundBZ = 0;
};

/// A typed relation: an entity with an Attach3D and a Pose3D
/// and no body follows `parent`, whose Pose3D it takes at the offset here,
/// in the parent's frame, after every step. A rotation of all noughts is
/// taken as none. Attachments chain, parents before children; one whose
/// parent has no pose, or that is its own ancestor, or that has a body
/// (whose pose is the physics world's) is left where it is. One that names
/// itself is attached to nothing. One let out in a tick, or given another
/// parent or place, is there as that tick ends.
struct Attach3D {
    static constexpr schema::ComponentTypeId kComponentTypeId =
        schema::ComponentTypeId::fromText("488b47cb-ae24-4d20-b8c7-bbc9a8176743");
    static constexpr std::string_view kComponentName = "rawframe.physics3d.attach";

    world::EntityHandle parent;
    float x = 0;
    float y = 0;
    float z = 0;
    float qx = 0;
    float qy = 0;
    float qz = 0;
    float qw = 0;
};

/// Where what is attached by `attach` is, its parent at `parent`.
[[nodiscard]] Pose3D placed(const Pose3D& parent, const Attach3D& attach) noexcept;
/// What a client shows `along` of the way from one state to the next
/// (world_replication's interpolation), its rotation not made unit.
[[nodiscard]] Pose3D blended(const Pose3D& from, const Pose3D& to, double along) noexcept;

/// A force and a torque that act on a dynamic body through every step while
/// the entity holds them, unlike an Impulse3D, which acts once: a thruster,
/// a sail, a hovering drone. Newtons and newton meters, in the world's frame,
/// or in the body's when `local`, turning with it. `atPoint` applies the
/// force at `point`, in the body's frame, rather than through the center of
/// mass, so that it turns the body too. A body that is not dynamic, and a
/// value that is not finite or is past 1e20, take none of it.
struct Force3D {
    static constexpr schema::ComponentTypeId kComponentTypeId =
        schema::ComponentTypeId::fromText("22e2129d-00bd-44e7-b6b8-3287c0d1ad16");
    static constexpr std::string_view kComponentName = "rawframe.physics3d.force";

    float x = 0;
    float y = 0;
    float z = 0;
    float torqueX = 0;
    float torqueY = 0;
    float torqueZ = 0;
    float pointX = 0;
    float pointY = 0;
    float pointZ = 0;
    bool local = false;
    bool atPoint = false;
};

/// The drag of the air on a dynamic body, by the wind where it is and by its
/// own speed: `area` is the square meters it holds against the air, the face
/// it shows times its shape's drag coefficient (about 1 for a box, 0.5 for a
/// ball, 1.4 for a parachute). It acts through the center of mass, so it turns
/// nothing, and brings a body up to the wind's speed and never past it. A body
/// without one feels no air; one that is no number, or not above nought, is
/// none. A body asleep in a steady wind sleeps on, and wakes when the push
/// would speed it up by half a meter a second squared more or less than when
/// it fell asleep.
struct AirDrag3D {
    static constexpr schema::ComponentTypeId kComponentTypeId =
        schema::ComponentTypeId::fromText("b7e0a4d2-85c1-4f36-9a7e-1d64c2f8309b");
    static constexpr std::string_view kComponentName = "rawframe.physics3d.air_drag";

    float area = 0;
};

/// An align drive: a dynamic body pulled toward a pose in the world by a
/// spring of `hertz` and `dampingRatio`, within `maxForce` newtons toward
/// the position and `maxTorque` newton meters toward the rotation (nought
/// does not pull that way at all). Dragging, holding in a hand, a part that
/// springs back into place. The spring is solved with the bodies, so a stiff
/// one stays stable at any tick rate. A rotation of all noughts is taken as
/// none. A drive that cannot be made (no dynamic body, a frequency not above
/// nought or past 1e5, a damping ratio past 1e4, a budget past 1e20, a pose
/// that is not finite) waits until it or the body changes.
struct Align3D {
    static constexpr schema::ComponentTypeId kComponentTypeId =
        schema::ComponentTypeId::fromText("c2f7f1df-fa5d-4444-b783-6eae0104ba28");
    static constexpr std::string_view kComponentName = "rawframe.physics3d.align";

    double x = 0;
    double y = 0;
    double z = 0;
    float qx = 0;
    float qy = 0;
    float qz = 0;
    float qw = 0;
    float hertz = 0;
    float dampingRatio = 0;
    float maxForce = 0;
    float maxTorque = 0;
};

/// Body3D, Pose3D, Velocity3D, Impulse3D, Target3D, Contact3D, Character3D, Pressed3D,
/// Mesh3D, Joint3D, Attach3D, Force3D, Align3D, and AirDrag3D, in that order. An entity field appears as its two parts,
/// `<name>.slot` and
/// `<name>.generation`.
[[nodiscard]] std::span<const schema::ComponentLayout> componentLayouts() noexcept;

/// What an overlap query found: how many bodies overlap the shape asked
/// about, and the one at the asked index among them in entity order (the
/// null entity past the last). Not a component: a value a query answers.
struct Overlap3D {
    std::uint32_t count = 0;
    world::EntityHandle entity;
};

/// What is swept through the World or held into it: a shape and its sizes as a
/// Body3D's, of no body. Not a component: a value a query takes.
struct Probe3D {
    std::uint8_t shape = 0;
    float width = 0;
    float height = 0;
    float depth = 0;
    /// A body that is not met, though it is there: the one that asks. None where
    /// it is null.
    world::EntityHandle without;
};

/// RayHit3D, Overlap3D and Probe3D as a script must declare them; their identities
/// are none.
[[nodiscard]] std::span<const schema::ComponentLayout> answerLayouts() noexcept;

} // namespace rawframe::physics3d
