#pragma once

// A visual effect (the `particles.vfx` document): the emitters it
// plays together, and for each how its particles are born, move, meet
// things, and show, with the parameters a game turns while it plays. Read
// and checked, never executed: what a client's particles play and a cook
// checks are the same. Not an Effect, which is an event a predicted system
// emits.
//
// Lengths are in meters, times in seconds, angles in radians, and colors
// 0xRRGGBBAA, sRGB. A place or a way is in the effect's own space, which
// its entity's pose places and turns, but where a field says `world`.

#include "rawframe/base/bits128.h"
#include "rawframe/result/result.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace rawframe::vfx {

/// The resource an effect is cooked into: its document, checked, as it was
/// written.
inline constexpr base::Bits128 kVfxType = base::parseBits128Hex("fc4b0588f16a8b38b81ccadc2e42fb08").value;
inline constexpr std::string_view kVfxRepresentation = "rawframe.vfx.document";

using Vector = std::array<float, 3>;

/// A number a game turns while the effect plays, by its machine name.
struct Parameter {
    std::string name;
    float value = 0;

    friend bool operator==(const Parameter&, const Parameter&) = default;
};

/// A key of a curve: a value at a time, nought to one through what the
/// curve is over. Between two keys it runs straight.
struct Key {
    float time = 0;
    float value = 0;

    friend bool operator==(const Key&, const Key&) = default;
};

/// A value drawn for each particle, evenly from the least to the most;
/// times a parameter's value, by its place among the effect's, where it
/// names one.
struct Drawn {
    float minimum = 0;
    float maximum = 0;
    std::optional<std::uint32_t> parameter;

    friend bool operator==(const Drawn&, const Drawn&) = default;
};

/// Particles born at once: how many, drawn each time, at a time of each of
/// the emitter's loops, and again every `interval`, `cycles` times in all
/// (nought for as long as the loop runs).
struct Burst {
    float time = 0;
    std::uint32_t minimum = 0;
    std::uint32_t maximum = 0;
    std::uint32_t cycles = 1;
    float interval = 1;

    friend bool operator==(const Burst&, const Burst&) = default;
};

enum class ShapeKind : std::uint8_t {
    Point,
    /// About the way +X, `length` long.
    Line,
    /// `radius` about +Y.
    Circle,
    Sphere,
    /// A sphere's half above its middle.
    Hemisphere,
    Box,
    /// From a circle of `radius`, opening by `angle` as it goes `length`
    /// along +Y.
    Cone
};

/// Where particles are born: a shape about `at`, anywhere within `depth` of
/// its surface, as a share of its size (one is anywhere in it).
struct Shape {
    ShapeKind kind = ShapeKind::Point;
    Vector at{};
    float radius = 0;
    float length = 0;
    Vector half{};
    float angle = 0;
    float depth = 1;

    friend bool operator==(const Shape&, const Shape&) = default;
};

enum class Heading : std::uint8_t {
    /// Within `spread` of `way`.
    Way,
    /// Straight off its shape's surface.
    Surface,
    /// Away from its shape's middle.
    Outward
};

enum class ForceKind : std::uint8_t {
    /// Drags particles toward the velocity `vector`, `strength` of the
    /// difference a second.
    Wind,
    /// The same toward the wind the game sets.
    GameWind,
    /// Pulls toward `at`, `strength` at `radius` from it and beyond that as
    /// the square of the distance falls; pushes away below nought.
    Attractor,
    /// Turns about the way `vector` through `at`, and pulls in by `pull`.
    Vortex,
    /// Swirls them, never bunching: a field of noise `frequency` cycles a
    /// meter, in `octaves`, moving at `vector`.
    Turbulence
};

/// What acts on an emitter's particles besides gravity and drag. `reach`
/// fades it to nothing that far from `at`; nought is everywhere.
struct Force {
    ForceKind kind = ForceKind::Wind;
    bool world = false;
    /// One for all the particles; times a parameter's value, by its place,
    /// where it names one.
    float strength = 0;
    std::optional<std::uint32_t> strengthParameter;
    Vector vector{};
    Vector at{};
    float radius = 1;
    float pull = 0;
    float frequency = 1;
    std::uint32_t octaves = 1;
    float reach = 0;

    friend bool operator==(const Force&, const Force&) = default;
};

enum class ColliderKind : std::uint8_t {
    /// Everything above the plane through `at` that `normal` points up from.
    Plane,
    Sphere,
    Box
};

struct Collider {
    ColliderKind kind = ColliderKind::Plane;
    bool world = false;
    /// Kept inside a sphere or a box, not outside it.
    bool inside = false;
    Vector at{};
    Vector normal{0, 1, 0};
    float radius = 0;
    Vector half{};

    friend bool operator==(const Collider&, const Collider&) = default;
};

/// How particles meet the colliders: the share of their speed they bounce
/// back with, the share of their speed along it they lose, the share of
/// the life they have left it takes (one ends them), and their radius.
struct Collision {
    float bounce = 0;
    float friction = 0;
    float lifeLoss = 0;
    float radius = 0;
    std::vector<Collider> colliders;

    friend bool operator==(const Collision&, const Collision&) = default;
};

enum class Event : std::uint8_t {
    Birth,
    Death,
    Collision
};

/// An emitter whose particles are born of another's: so many, drawn, for
/// each of its particles that was born, died, or collided, there and then,
/// with that share of its velocity.
struct From {
    std::uint32_t emitter = 0;
    Event event = Event::Death;
    std::uint32_t minimum = 1;
    std::uint32_t maximum = 1;
    float inherit = 0;
    bool color = false;

    friend bool operator==(const From&, const From&) = default;
};

/// A key of a color over life: a color, and what its light is times, its
/// opacity left alone.
struct ColorKey {
    float time = 0;
    std::uint32_t color = 0xFFFFFFFF;
    float brightness = 1;

    friend bool operator==(const ColorKey&, const ColorKey&) = default;
};

/// What the air eats of an emitter's particles as they age, the thin parts
/// first: how much at birth and how much at death, one being all of it; the
/// share of its life after which it goes from the one to the other, one being
/// never; and how large its largest billows are, in meters.
struct Wear {
    float from = 0;
    float to = 1;
    float after = 0;
    float scale = 0;

    /// How much is eaten `through` its life, nought to one.
    [[nodiscard]] float at(float through) const noexcept {
        const float kGone = through > after ? (through - after) / (1 - after) : 0;
        return from + ((to - from) * kGone);
    }

    friend bool operator==(const Wear&, const Wear&) = default;
};

/// How thick a puff is that says nothing of it, and the least and the most one
/// can say.
inline constexpr float kUsualPuff = 5.3F;
inline constexpr double kThinnestPuff = 0.1;
inline constexpr double kThickestPuff = 100;

/// An emitter of an effect.
struct Emitter {
    std::string name;
    /// The game's material its particles are drawn with; nought for the
    /// engine's own.
    std::uint64_t material = 0;
    /// The most of its particles alive at once.
    std::uint32_t capacity = 0;
    /// Whether its particles move with the effect, not apart from it once
    /// born.
    bool attached = false;

    /// Particles a second, and a meter the effect goes, both times a
    /// parameter's value, by its place among the effect's, where it names
    /// one; its bursts; and those born of another emitter's. What multiplies
    /// the first over each loop, and the second over each stretch of the way
    /// the effect goes, `stretch` meters long from where it starts.
    float rate = 0;
    std::vector<Key> rateOverLoop;
    float ratePerMeter = 0;
    float stretch = 0;
    std::vector<Key> rateOverStretch;
    std::optional<std::uint32_t> rateParameter;
    std::vector<Burst> bursts;
    std::optional<From> from;
    /// When it starts, how long one of its loops is (nought for one without
    /// end), and how many it makes (nought for ever).
    float delay = 0;
    float duration = 0;
    std::uint32_t loops = 0;

    Drawn lifetime;
    Shape shape;
    Heading heading = Heading::Way;
    Vector way{0, 1, 0};
    float spread = 0;
    Drawn speed;
    /// The share of the effect's own velocity a particle sets off with.
    float inherit = 0;
    /// In the World's axes, meters a second squared.
    Vector gravity{};
    float drag = 0;
    std::vector<Force> forces;
    std::optional<Collision> collision;

    /// How it shows: its size across, and that times a curve over its life;
    /// its color, that color's light times its brightness (above one it is
    /// brighter than white, and blooms) and times what a parameter, by its
    /// place, is at its birth where one is named, and both times the colors
    /// over its life; its angle and how fast it turns.
    Drawn size{.minimum = 1, .maximum = 1, .parameter = std::nullopt};
    std::vector<Key> sizeOverLife;
    std::uint32_t color = 0xFFFFFFFF;
    float brightness = 1;
    std::optional<std::uint32_t> brightnessParameter;
    std::vector<ColorKey> colorOverLife;
    Drawn angle;
    Drawn turn;
    /// Its material's flipbook, and how often it runs through its cells
    /// over a life; nought where each particle keeps one, drawn at random.
    std::uint32_t columns = 1;
    std::uint32_t rows = 1;
    float cycles = 1;
    /// The seconds of its past it is drawn as a streak through; nought for
    /// none.
    float streak = 0;
    /// What the air eats of its particles as they age.
    std::optional<Wear> wear;
    /// The share of the light on a leaf's one side that comes out of its
    /// other; for a surface alone.
    float subsurfaceWeight = 0;
    /// How thick one of its puffs is, where light falls on it as on smoke or
    /// the air wears it: how often light is turned on its way through a whole
    /// one's middle, on the mean. It hides and is lit by this, and its opacity
    /// says how much of a whole one there is. What is neither is a picture,
    /// which hides as its opacity says.
    float thickness = kUsualPuff;

    friend bool operator==(const Emitter&, const Emitter&) = default;
};

struct Vfx {
    /// The seconds it has already played when it starts: a chimney smokes
    /// from the first frame it is seen.
    float warmup = 0;
    std::vector<Parameter> parameters;
    std::vector<Emitter> emitters;

    friend bool operator==(const Vfx&, const Vfx&) = default;
};

/// The explicit limit profile of one effect. A value that is times another
/// (a curve's, a parameter's) is within its limit times the largest of it,
/// so what is read here plays: every limit is at most Maul VFX's own.
struct VfxLimits {
    /// Of the sixteen Maul VFX has, three are the ways to the
    /// lights its particles hide from one another.
    std::size_t parameters = 13;
    std::size_t emitters = 16;
    std::size_t bursts = 16;
    std::size_t forces = 8;
    std::size_t colliders = 8;
    std::size_t keys = 32;
    /// The most particles its emitters have alive together, as many as a
    /// view draws; and those a birth, a death or a collision bears.
    std::uint32_t capacity = 65536;
    std::uint32_t bornOfOne = 1024;
    /// Births a second, a meter, and a second by bursts that come again.
    float rate = 100000;
    float ratePerMeter = 10000;
    float burstRate = 1000000;
    float seconds = 3600;
    /// Played through in the frame an effect starts in: the seconds, and
    /// those times the particles its emitters have room for, which is what
    /// they cost (about a tenth of a second at the most).
    float warmup = 30;
    double warmupParticleSeconds = 65536;
    /// The largest length, speed, acceleration, or size.
    float extent = 100000;
    float drag = 1000;
    float brightness = 1000;
    float flipbookCycles = 1000;
};

/// Refuses (`document::DocumentError`, naming the field) what is not a
/// canonical `particles.vfx` document of format version 1 within
/// `limits`: names used once, every value finite and in its range, a
/// parameter or an emitter named that the effect has, and no emitter born of
/// itself, however far round.
[[nodiscard]] result::Result<Vfx> readVfx(std::string_view text, const VfxLimits& limits = {});

} // namespace rawframe::vfx
