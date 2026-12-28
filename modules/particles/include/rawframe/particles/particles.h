#pragma once

// Particles, trails, and beams on a client:
// the component triad as C++ reads it, and what each view's frame draws of
// them: the particles of the emitters that reach the view, simulated on the
// particle clock, and the ribbons trails and beams make. The scene and the canvas
// both draw through this, one accounting for 2D and 3D; a device draws
// what it gives. Client only: a server carries the components as plain
// values and links none of this.

#include "rawframe/diagnostics/emitter.h"
#include "rawframe/diagnostics/record.h"
#include "rawframe/vfx/vfx.h"
#include "rawframe/world/entity.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

namespace rawframe::particles {

using Vector = std::array<float, 3>;

/// `rawframe.model.ParticleEmitter` as C++ reads it.
struct ParticleEmitter {
    std::uint64_t material = 0;
    float rate = 0;
    float lifetime = 0;
    float speed = 0;
    float spread = 0;
    float radius = 0;
    float sizeStart = 0;
    float sizeEnd = 0;
    std::uint32_t colorStart = 0xFFFFFFFF;
    std::uint32_t colorEnd = 0xFFFFFFFF;
    float accelerationX = 0;
    float accelerationY = 0;
    float accelerationZ = 0;
    float drag = 0;
    float variation = 0;
    std::uint32_t bursts = 0;
    std::uint32_t burstCount = 0;
    std::uint32_t seed = 0;
    float inherit = 0;
    std::uint32_t columns = 0;
    std::uint32_t rows = 0;
    float streak = 0;
};

/// `rawframe.model.Trail` as C++ reads it.
struct Trail {
    std::uint64_t material = 0;
    float lifetime = 0;
    float spacing = 0;
    float widthStart = 0;
    float widthEnd = 0;
    std::uint32_t colorStart = 0xFFFFFFFF;
    std::uint32_t colorEnd = 0xFFFFFFFF;
};

/// `rawframe.model.Beam` as C++ reads it.
struct Beam {
    std::uint64_t material = 0;
    float toX = 0;
    float toY = 0;
    float toZ = 0;
    float bendX = 0;
    float bendY = 0;
    float bendZ = 0;
    std::uint32_t segments = 0;
    float widthStart = 0;
    float widthEnd = 0;
    std::uint32_t colorStart = 0xFFFFFFFF;
    std::uint32_t colorEnd = 0xFFFFFFFF;
    float textureLength = 0;
    float textureSpeed = 0;
};

/// `rawframe.model.Vfx` as C++ reads it: the document it plays, whether it
/// does, and how many of the document's first four parameters it gives a
/// value, and those.
struct VfxPlayer {
    std::uint64_t vfx = 0;
    bool playing = false;
    std::uint32_t restarts = 0;
    std::uint32_t seed = 0;
    std::uint32_t given = 0;
    std::array<float, 4> values{};
};

/// The components' types in the engine's Kest library, and their fields as
/// C++ reads them, by name and offset, in order: what a host checks a
/// game's program lays them out as before it reads one.
inline constexpr std::string_view kEmitterType = "rawframe.model.ParticleEmitter";
inline constexpr std::string_view kTrailType = "rawframe.model.Trail";
inline constexpr std::string_view kBeamType = "rawframe.model.Beam";
inline constexpr std::string_view kVfxType = "rawframe.model.Vfx";
using Field = std::pair<std::string_view, std::size_t>;
[[nodiscard]] std::span<const Field> emitterFields() noexcept;
[[nodiscard]] std::span<const Field> trailFields() noexcept;
[[nodiscard]] std::span<const Field> beamFields() noexcept;
[[nodiscard]] std::span<const Field> vfxFields() noexcept;

/// An emitter, trail, or beam as an extract stage copies it out of the
/// World: its entity and which of the game's components of its kind it
/// is, its values, where its entity's pose puts it, and (an emitter's) the
/// way it emits, its pose's +Y.
struct EmitterInstance {
    world::EntityHandle entity;
    std::uint32_t component = 0;
    ParticleEmitter emitter;
    std::array<double, 3> position{};
    Vector way{0, 1, 0};
};
template <typename Ribbon> struct RibbonInstance {
    world::EntityHandle entity;
    std::uint32_t component = 0;
    Ribbon ribbon;
    std::array<double, 3> position{};
};
using TrailInstance = RibbonInstance<Trail>;
using BeamInstance = RibbonInstance<Beam>;

/// An effect an entity plays, as an extract stage copies it out: its pose's
/// place and turn, a unit quaternion; and how fast it goes, in meters a second,
/// nought where its World does not say. One that starts warm has come that way.
struct VfxInstance {
    world::EntityHandle entity;
    std::uint32_t component = 0;
    VfxPlayer player;
    std::array<double, 3> position{};
    std::array<float, 4> rotation{0, 0, 0, 1};
    Vector velocity{};
};

/// The documents of the effects a game's components name, by the identity
/// they name each by.
using Documents = std::map<std::uint64_t, std::shared_ptr<const vfx::Vfx>>;

/// A particle a frame draws, as the device reads it: where it is relative
/// to the eye and its size (meters); its color and alpha (linear); its
/// velocity (meters a second) and how far through its life it is, nought to
/// one; its flipbook's cell; where it is across the body its emitter's
/// particles make, for a lit one, each axis from minus one to one of 127ths,
/// 1.25 times its edge, and its own radius in the body's, two of 127ths; how
/// deep in it the sun and the sky above are hidden
/// from it, as optical depths (halves), the sun by a finer or a coarser map,
/// the third, whose other is nought, both where the body casts no shadow, and
/// all nought for an unlit one; and its
/// turn about the eye's way (radians, a half).
struct ParticleRecord {
    std::array<float, 3> place{};
    float size = 0;
    std::array<float, 4> color{1, 1, 1, 1};
    std::array<float, 3> velocity{};
    float through = 0;
    std::uint32_t cell = 0;
    std::array<std::int8_t, 4> body{};
    std::array<std::uint16_t, 3> cover{};
    std::uint16_t angle = 0;

    friend bool operator==(const ParticleRecord&, const ParticleRecord&) = default;
};
static_assert(sizeof(ParticleRecord) == 64, "the particles' shader reads a particle as 64 bytes");

/// How far from a lit particle's middle its corners ask what reaches them of the
/// sun (meters): from the corner over as wide a disc as light goes about in its
/// body, as `sunAbout` in particle.slang does. What shades the sun there has to
/// be in its shadows, in view or not.
[[nodiscard]] float asksAbout(const ParticleRecord& record) noexcept;

/// What the air eats of an emitter's particles in a frame, as its document
/// has it; how many meters the cube of its billows' noise is across; and where
/// the eye is in those cubes, nought to two, after which it is all the same
/// again. The noise goes along with the smoke. `gone` is how far its smaller billows have gone on over the great
/// ones, in cubes of their own, nought to one.
struct WearDraw {
    vfx::Wear wear;
    float across = 1;
    std::array<float, 3> eye{};
    float gone = 0;

    friend bool operator==(const WearDraw&, const WearDraw&) = default;
};

/// The lit bodies of a view whose thicknesses are told apart.
inline constexpr std::uint32_t kBodyChannels = 4;

/// The square a body's picture toward the sun covers, facing the sun: its
/// middle relative to the eye, and its width in meters; nought where no sun
/// shines on it.
struct SunSquare {
    std::array<float, 3> middle{};
    float width = 0;

    friend bool operator==(const SunSquare&, const SunSquare&) = default;
};

/// The texels a side of that picture. The square moves by whole ones and its
/// width goes by steps, so that none slides under what it shows.
inline constexpr std::uint32_t kSunTexels = 128;

/// An emitter a frame draws: its material's place among the view's
/// materials; its particles among the frame's, at least one, in the order to
/// draw; its flipbook's columns and rows, one each for none; and the
/// seconds of each particle's past drawn as its streak, nought for none,
/// with what its past is told from: the shortest life its particles have
/// (seconds), so no streak starts before its particle's birth, their
/// constant acceleration (meters a second squared), and their drag (a
/// second).
struct EmitterDraw {
    std::uint32_t material = 0;
    std::uint32_t first = 0;
    std::uint32_t count = 0;
    std::uint32_t columns = 1;
    std::uint32_t rows = 1;
    float streak = 0;
    float lifetime = 0;
    std::array<float, 3> acceleration{};
    float drag = 0;
    /// Whether light falls on it: its particles know their body and what
    /// light is left them.
    bool lit = false;
    /// Whether it is lit as a surface (`Falls::Surface`).
    bool surface = false;
    /// Whether it is a haze that hides nothing (`Falls::Glow`).
    bool glows = false;
    /// The share of the light on such a surface that comes out behind it.
    float subsurfaceWeight = 0;
    /// How thick a whole puff of it is, in free paths of light, where it is no
    /// picture (`vfx::Emitter::thickness`); a surface's body's, on the mean.
    float thickness = vfx::kUsualPuff;
    /// Which of `kBodyChannels` its body's thickness is told apart in: the
    /// same for as long as the body is lit, and shared by two only where more
    /// bodies are lit than there are.
    std::uint32_t channel = 0;
    /// What its body's picture toward the sun covers, all of the body's.
    SunSquare sun;
    std::optional<WearDraw> wear;

    friend bool operator==(const EmitterDraw&, const EmitterDraw&) = default;
};

/// A point of a ribbon a frame draws: where it is relative to the
/// eye, how wide it is there (meters), its color and alpha there (linear),
/// and its texture's coordinate along the ribbon.
struct RibbonPoint {
    std::array<float, 3> place{};
    float width = 0;
    std::array<float, 4> color{1, 1, 1, 1};
    float along = 0;

    friend bool operator==(const RibbonPoint&, const RibbonPoint&) = default;
};

/// A ribbon a frame draws, a trail's or a beam's: its material's
/// place among the view's materials, and its points among the frame's, at
/// least two.
struct Ribbon {
    std::uint32_t material = 0;
    std::uint32_t first = 0;
    std::uint32_t count = 0;

    friend bool operator==(const Ribbon&, const Ribbon&) = default;
};

/// The limit points, profile values: the emitters a view draws, the effects
/// it plays, and the particles it draws, over all of both; the particles an
/// emitter holds alive, those it spawns a second, and the seconds one lives
/// (a trail's points' too); the
/// trails and beams a view draws, the points a trail keeps, and the
/// segments a beam is cut into; and the speed of an emitter, meters a
/// second, past which it is taken to have jumped: its particles inherit
/// nothing of a teleport, which would fling them.
struct Limits {
    std::size_t maximumEmitters = 64;
    std::size_t maximumEffects = 64;
    std::uint32_t maximumParticles = 65536;
    std::uint32_t maximumParticlesPerEmitter = 4096;
    float maximumParticleRate = 1000;
    float maximumParticleLifetime = 20;
    std::size_t maximumRibbons = 64;
    std::uint32_t maximumTrailPoints = 256;
    std::uint32_t maximumBeamSegments = 64;
    float maximumInheritedSpeed = 100;
    /// What the lit effects of a view may spend a frame on their particles
    /// hiding the light from one another, in cells of their covers: at the
    /// very most some three and a half milliseconds of a desktop's processor.
    std::uint64_t maximumCoverCells = 4'194'304;
    /// The most draws a view's emitters may take in all the passes they are
    /// drawn in (`joinTurns`): what one view alone may, with what each draw
    /// binds a sixth of the bytes a frame's commands may be. Views that share a
    /// frame have an even part each, whichever of them are drawn, so a view's
    /// order hangs on nothing but its own particles.
    std::size_t maximumDraws = 1024;
};

/// The shadow the body of an effect's lit particles casts, as the device
/// reads it: a square map facing the sun, its corner relative to the eye at
/// the body's part nearest the sun, its two edges, and the way from there to
/// the farthest part; and its first cell among the frame's, and its cells a
/// side, along the first edge and then the second.
struct BodyShadow {
    std::array<float, 4> corner{};
    std::array<float, 4> edgeX{};
    std::array<float, 4> edgeY{};
    std::array<float, 4> away{};
    std::uint32_t first = 0;
    std::uint32_t size = 0;
    std::array<std::uint32_t, 2> none{};

    friend bool operator==(const BodyShadow&, const BodyShadow&) = default;
};
static_assert(sizeof(BodyShadow) == 80, "the shader that casts a body's shadow reads it as 80 bytes");

/// The body's optical depth at a cell of its shadow, and that times how far
/// along its way it stands on the mean, nought to one (halves).
using ShadowCell = std::array<std::uint16_t, 2>;

/// The most bodies of a view that cast a shadow.
inline constexpr std::size_t kMostBodyShadows = 8;

/// A particle in the order a frame draws them in: its place among the frame's
/// records, its emitter's among the emitters, and how far ahead of the eye it
/// is, in meters.
struct Turn {
    std::uint32_t record = 0;
    std::uint32_t emitter = 0;
    float ahead = 0;

    friend bool operator==(const Turn&, const Turn&) = default;
};

/// Why an emitter or an effect that should play does not in a frame, what is
/// least worth telling first.
enum class LeftOut : std::uint8_t {
    /// Others warmed up in this frame: it waits for one of the next. No fault.
    WarmsLater,
    /// What it is told or where it is is not sound, or its document is not there.
    Unsound,
    /// It has its room, but what is still in the air is in it: it waits.
    WaitsForRoom,
    /// Others have all the particles that the view may hold.
    NoRoom,
    /// More play nearer to the eye than the view may play.
    PastTheLimit,
    /// The simulation could not be made, or not started.
    NotStarted,
};

[[nodiscard]] std::string_view textOf(LeftOut why) noexcept;

/// What a view's frame draws of them: the emitters with particles that
/// reach the view, at most the limit and as many past it that spawn no more,
/// farthest first by where the emitters are, so one drawn after another
/// covers it; their particles, each
/// emitter's farthest first (oldest first in a flat view); the emitters
/// left out (not sound, or past the limit), those held to a limit point
/// (their rate, life, particles, or speed), and the particles left out:
/// what a burst has no room for. What is in the air stays until its life
/// ends: at its own limit and the view's an emitter's births are held back,
/// the nearest emitters given their room first, one with less left than it
/// needs thinned, and one past the view's limits or turned off showing what
/// it has until that is gone; one with nothing in the air, or past twice the
/// view's number, is left out at once.
/// Then the trails and beams that reach the view as ribbons, farthest
/// first, at most the limit, and their points; those left out (not sound,
/// or past the limit); and those held to a limit point (a trail's points,
/// or a beam's segments).
struct Frame {
    std::vector<EmitterDraw> emitters;
    /// Those of the lit bodies among them that do not reach the view: not
    /// drawn, and their bodies' others lie in their shade.
    std::vector<EmitterDraw> unseen;
    std::vector<ParticleRecord> records;
    /// The emitters' particles farthest first, whichever emitter's they are, but
    /// for what the limit on draws puts together (`joinTurns`); and after them
    /// those of the lit bodies, which are put together in any order (`gathers`),
    /// a material after another. Empty where the emitters follow one another: in
    /// a flat view, and where there is one.
    std::vector<Turn> order;
    /// The shadows of the lit bodies that are largest as seen, in view or
    /// not, and their cells.
    std::vector<BodyShadow> shadows;
    std::vector<ShadowCell> shadowCells;
    std::size_t emittersLeftOut = 0;
    /// How many of them only wait to warm up.
    std::size_t emittersWarmLater = 0;
    /// The first of them whose reason is the most worth telling.
    struct NotDrawn {
        world::EntityHandle entity;
        /// Its place among the components of its kind.
        std::uint32_t component = 0;
        /// An effect of a document, or an emitter.
        bool effect = false;
        LeftOut why = LeftOut::Unsound;
        friend bool operator==(const NotDrawn&, const NotDrawn&) = default;
    };
    std::optional<NotDrawn> firstLeftOut;
    std::size_t emittersHeld = 0;
    std::size_t particlesLeftOut = 0;
    std::vector<Ribbon> ribbons;
    std::vector<RibbonPoint> ribbonPoints;
    std::size_t ribbonsLeftOut = 0;
    std::size_t ribbonsHeld = 0;
    /// The lit effects whose particles hide no light from one another, as
    /// the view's cover cells went to ones larger as seen.
    std::size_t bodiesUncovered = 0;

    /// Counts one left out.
    void leaveOut(const NotDrawn& one) noexcept {
        ++emittersLeftOut;
        emittersWarmLater += one.why == LeftOut::WarmsLater ? 1 : 0;
        if (!firstLeftOut.has_value() || firstLeftOut->why < one.why) {
            firstLeftOut = one;
        }
    }

    friend bool operator==(const Frame&, const Frame&) = default;
};

/// Whether an emitter's particles are added up with their body's, in any order.
[[nodiscard]] constexpr bool gathers(const EmitterDraw& draw) noexcept {
    return draw.lit && !draw.surface && !draw.glows && draw.streak <= 0;
}

/// How the particles of an emitter are drawn, for `joinTurns`: those alike in
/// `picture` that follow one another are one run, which is drawn `draws` times,
/// once for each picture it adds to.
struct Drawn {
    std::uint32_t picture = 0;
    std::uint32_t draws = 1;
};

/// Puts `turns`, farthest first, in an order whose runs take at most `most`
/// draws, by how each emitter's are drawn. An order that takes no more stays as
/// it is. Else the way ahead is cut into stretches, in each of which those alike
/// are together: each as long a share of its distance as the next, and no longer
/// than it must be, so what changes places is what lies nearest to one another.
/// Each picture there is takes one run whatever `most` is. Returns the draws.
std::size_t joinTurns(std::vector<Turn>& turns, std::span<const Drawn> emitters, std::size_t most);

/// `frame`, written for one eye, as an eye `offset` meters from that one draws
/// it: every place from there. Which particles there are, their order and
/// their light stay, so it is for a headset's eyes, some centimeters apart.
void moveEye(Frame& frame, const std::array<double, 3>& offset) noexcept;

/// What a view's frames drew and left out of the triad, summed for its
/// host's summary: emitters and ribbons drawn, and what `Frame`
/// counts left out and held.
class Tally {
public:
    /// Adds `frame`'s counts. A frame that leaves out or holds any is told
    /// on `emitter` (`particles_held`, a warning the identity's rate limit
    /// thins): the limit points are a typed event, never a silent
    /// drop. What only waits to warm up is counted and not told.
    void add(const Frame& frame, const diagnostics::Emitter& emitter) noexcept;

    /// Its counts as a summary's fields.
    [[nodiscard]] std::array<diagnostics::Field, 8> fields() const noexcept;

private:
    std::uint64_t emittersDrawn_ = 0;
    std::uint64_t emittersLeftOut_ = 0;
    std::uint64_t emittersHeld_ = 0;
    std::uint64_t particlesLeftOut_ = 0;
    std::uint64_t ribbonsDrawn_ = 0;
    std::uint64_t ribbonsLeftOut_ = 0;
    std::uint64_t ribbonsHeld_ = 0;
    std::uint64_t bodiesUncovered_ = 0;
    bool uncoveredTold_ = false;
};

/// What light falls on, of what is drawn with a material: nothing; a haze,
/// whose particles make one body of all an effect has of them and are lit by
/// where each stands in it; a haze that hides nothing and only shines, lit as
/// one but no part of what its body hides; or a surface, a leaf's or a stone's,
/// each no part of any body, that takes the shade of its effect's haze.
enum class Falls : std::uint8_t {
    Nothing,
    Haze,
    Glow,
    Surface
};

/// A view as the accounting sees it: where its eye is in the World,
/// whether a sphere `radius` meters about a point relative to the eye may
/// be seen, and the way it looks, or none for a flat view (a canvas's),
/// where no particle is behind another.
struct Viewer {
    std::array<double, 3> eye{};
    std::function<bool(const Vector& center, float radius)> sees;
    std::optional<Vector> forward;
    /// The wind at a place in the World, meters a second along its axes, for
    /// the effects whose emitters feel it; none where there is none.
    std::function<Vector(const std::array<double, 3>& place)> wind;
    /// The unit way to the sun; and what light falls on, of what is drawn
    /// with a material, by its place among the view's. Without either,
    /// nothing is lit.
    std::optional<Vector> sun;
    /// Whether that sun has any light: without, nothing is worked out of how
    /// deep a body lies toward it.
    bool sunShines = true;
    std::function<Falls(std::uint32_t material)> lit;
};

struct Placed;

/// One view's particles from frame to frame, simulated by Maul VFX on the
/// client's clock, which the Host's timeline moves, whether or not a device
/// drew the frame before; and what each trail keeps. An emitter's are
/// dropped once it is gone or neither it nor any of its particles is in
/// view.
class Particles {
public:
    /// A view's, whose effects are played from `documents`.
    explicit Particles(Documents documents = {});
    Particles(const Particles&) = delete;
    Particles& operator=(const Particles&) = delete;
    Particles(Particles&&) noexcept;
    Particles& operator=(Particles&&) noexcept;
    ~Particles();

    /// The frame's emitters and ribbons, `elapsed` seconds after the frame
    /// before: every emitter that reaches the view spawns steadily at its
    /// rate, along the way it went, and a burst at the frame's end each time
    /// its `bursts` moved; every trail leaves its points and lets go of the
    /// dead, seen or not; and the nearest of each kind are kept up to the
    /// limits, drawn farthest first. What a game changes of an emitter's
    /// size, color, material, flipbook or streak shows on the particles it
    /// has; the rest on those born after. An emitter out of the view stands,
    /// and seen again it has what it would have by then; where many come back
    /// at once, some follow a few frames later. The nearest effects, up to the
    /// limits, play and are given their room before the emitters: one keeps
    /// playing out of view, and what it left in the air stays when its
    /// entity goes on. `materials` places each material
    /// identity among the view's; one it does not know is the first.
    void update(Frame& frame,
                std::span<const EmitterInstance> emitters,
                std::span<const TrailInstance> trails,
                std::span<const BeamInstance> beams,
                std::span<const VfxInstance> effects,
                const Viewer& viewer,
                const std::map<std::uint64_t, std::uint32_t>& materials,
                const Limits& limits,
                float elapsed);

    /// Nobody saw the view since the last frame, for longer than frames are
    /// apart: with the next, what burst or was told to start over meanwhile is
    /// over, what is steady has what it would have by then, and a trail begins
    /// where it is.
    void rested() noexcept;

private:
    /// A point a trail has left: where in the World, and when on the
    /// particle clock (seconds).
    struct TrailPoint {
        std::array<double, 3> position{};
        double left = 0;
    };

    /// A trail's identity across frames: its entity and which of the game's
    /// components of its kind it is.
    using Key = std::pair<world::EntityHandle, std::uint32_t>;

    /// The lit emitters' particles given their light, body by body.
    void lightBodies(Frame& frame, std::span<Placed> drawn, const Viewer& viewer);
    /// Each lit body's channel: a new one takes the one fewest have, and
    /// none changes while it is lit, which would be seen.
    void giveChannels(std::span<Placed> drawn);
    /// Each channel's square toward the sun, about all of its bodies.
    void faceSun(const Frame& frame, std::span<Placed> drawn, const Viewer& viewer);
    /// The order the frame's particles are drawn in.
    static void giveTurns(Frame& frame, const Viewer& viewer, std::size_t most);
    void makeRibbons(Frame& frame,
                     std::span<const TrailInstance> trails,
                     std::span<const BeamInstance> beams,
                     const Viewer& viewer,
                     const std::map<std::uint64_t, std::uint32_t>& materials,
                     const Limits& limits);

    /// The emitters' simulation, apart so no header above names Maul VFX.
    class Simulation;
    std::unique_ptr<Simulation> simulation_;
    class Playback;
    std::unique_ptr<Playback> playback_;
    double clock_ = 0;
    std::map<Key, std::deque<TrailPoint>> trails_;
    /// The channel of each body that was lit last.
    std::map<std::uint64_t, std::uint32_t> channels_;
    /// Each channel's step of its square's width in the last frame.
    std::array<std::optional<int>, kBodyChannels> sunSteps_{};
};

} // namespace rawframe::particles
