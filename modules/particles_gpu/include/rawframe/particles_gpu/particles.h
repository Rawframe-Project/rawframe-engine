#pragma once

// The particles, trails, and beams on the device: what a view's accounting
// gives (`rawframe.particles`) drawn the same way by the scene and the
// canvas. An upload of the frame's particles, points and materials, and a
// pass drawing the ribbons, then each emitter's particles, over the host's
// picture, each with its material, hidden and faded by the depth the host
// gives. Its shaders and pipelines are asked for the first frame that draws
// any, in the host's picture's format; the frames until the device answers
// draw none.
//
// The host names the open frame's resources as `render::requestKey` names
// ids, so Maul RHI stays behind the rendering cluster's sources.

#include "rawframe/particles/particles.h"
#include "rawframe/render/air.h"
#include "rawframe/render/device.h"
#include "rawframe/render/frame.h"
#include "rawframe/result/result.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <span>

namespace rawframe::particles_gpu {

/// A room of its own light, as the shaders read it (std140): its box's middle
/// relative to the eye, its half sides, and its turn; and the light in it, as
/// `LightBlock::around` has the open's.
struct RoomBlock {
    std::array<float, 4> place{};
    std::array<float, 4> extent{};
    std::array<float, 4> turn{0, 0, 0, 1};
    std::array<std::array<float, 4>, 4> around{};
};
static_assert(sizeof(RoomBlock) == 112, "the particles' shaders read a room as 112 bytes");

/// The light a lit particle takes, as the shaders read it (std140), in
/// physical units: the way to the sun, and how many cascades its shadow map
/// has (nought for no shadows); its illuminance, and how far its shadows go;
/// the luminance from all around, what a surface takes whichever way it
/// faces, and what one facing +X, +Y or +Z takes more; the eye's forward; each
/// cascade's far end; the cascades' projections (column-major); the
/// rooms with a light of their own in place of that from all around, in the
/// order a point takes them, as many as the first of `around` has in its
/// fourth; and the grid the view's lamps are listed by (`Lamps`), how many across,
/// down and ahead, and how many lamps, nought for none; where its slices
/// begin, and what they go by; where the eye is on the far land's map, in
/// texels, the texels a meter, and its height over the map's base; and the sun's
/// width, the meters between two of the map's texels, how much of the sun's disc is
/// over the horizon, and one where there is a map.
struct LightBlock {
    std::array<float, 4> toSun{0, 1, 0, 0};
    std::array<float, 4> sun{};
    std::array<std::array<float, 4>, 4> around{};
    std::array<float, 4> forward{};
    std::array<float, 4> cascadeFar{};
    std::array<std::array<float, 16>, 4> cascades{};
    std::array<RoomBlock, 32> rooms{};
    std::array<float, 4> clusterGrid{};
    std::array<float, 4> clusterDepth{};
    std::array<float, 4> land{};
    std::array<float, 4> landSun{};
};
static_assert(sizeof(LightBlock) == 4032, "the particles' shaders read the light as 4032 bytes");

/// The view as the shaders read it (std140): its projection of the
/// World relative to the eye (column-major); the eye's right and up in the
/// World's axes; and the near plane, and one where the view is flat, facing
/// straight down its forward (a canvas's), and which side of the panes is drawn,
/// one for what lies past them, two for what is nearer, nought where there are
/// none: `Particles` fills that.
struct ViewBlock {
    std::array<float, 16> viewProjection{};
    std::array<float, 4> right{};
    std::array<float, 4> up{};
    std::array<float, 4> lens{};
    /// The air the particles are seen through; none on a canvas.
    render::AirBlock air{};
    /// The light on the emitters it falls on (`particles::EmitterDraw::lit`).
    LightBlock light{};
    /// How far ahead of the eye each lit body ends, a channel each; nought for
    /// none. `Particles` fills it from what it draws.
    std::array<float, 4> bodyFar{};
};
static_assert(sizeof(ViewBlock) == 6800, "the particles' shaders read the view as 6800 bytes");

/// A material as the shaders read it (std140): its color, a constant
/// plus a constant times its texture's color (its alpha in the fourth);
/// its emission, a constant plus a constant times its emission texture's
/// color; each texture's scale and offset; and its flags.
struct MaterialBlock {
    std::array<float, 4> color{1, 1, 1, 1};
    std::array<float, 4> colorTexture{};
    std::array<float, 4> emission{};
    std::array<float, 4> emissionTexture{};
    std::array<float, 4> baseMap{1, 1, 0, 0};
    std::array<float, 4> emissionMap{1, 1, 0, 0};
    std::array<float, 4> normalMap{1, 1, 0, 0};
    /// The flags, and the bits of how far its normal texture bends.
    std::array<std::uint32_t, 4> flags{};
};
static_assert(sizeof(MaterialBlock) == 128, "the particles' shaders read a material as 128 bytes");

/// A material's flags: its texture's alpha shapes it (else a particle is
/// a soft disc, a ribbon soft along its sides); it multiplies what is
/// behind; it is drawn over everything, nothing hiding it; its normal
/// texture bends the light on a lit particle.
inline constexpr std::uint32_t kShapedByTexture = 1;
inline constexpr std::uint32_t kMultiplies = 2;
inline constexpr std::uint32_t kOverEverything = 4;
inline constexpr std::uint32_t kBentByTexture = 8;

/// How a material blends over what is behind, as the canvas set
/// has it: over it, its coverage hiding it; added to it; or multiplying
/// it. The scene's are all over.
enum class Blend : std::uint8_t {
    Over,
    Add,
    Multiply
};
inline constexpr std::size_t kBlends = 3;

/// A texture as the host holds it this frame: the texture and its
/// sampler, each named as `render::requestKey` names ids.
struct BoundTexture {
    std::uint64_t texture = 0;
    std::uint64_t sampler = 0;
};

/// A material as the device draws it: its block, its blend, and its
/// textures for its color, its emission and its normal (any texture where
/// `kBentByTexture` is not set).
struct Material {
    MaterialBlock block;
    Blend blend = Blend::Over;
    BoundTexture color;
    BoundTexture emission;
    BoundTexture normal;
};

/// The picture the host draws into: the scene's light, in half floats, or
/// the canvas's picture, eight sRGB bits a channel.
enum class Target : std::uint8_t {
    Light,
    Picture
};

/// The view's lamps as its surfaces read them: their shadows (a depth), and the
/// buffers of those shadows' squares (80 bytes each), of the lamps (80 bytes each),
/// of each cluster's first index and count, and of the indices.
struct Lamps {
    struct Buffer {
        std::uint64_t key = 0;
        std::uint64_t bytes = 0;
    };
    std::uint64_t map = 0;
    Buffer squares;
    Buffer lamps;
    Buffer ranges;
    Buffer indices;
};

/// The far land's two maps: how high its shadow reaches, and how high it is, both
/// in meters over the base that `LightBlock::land` goes by.
struct LandMaps {
    std::uint64_t reaches = 0;
    std::uint64_t heights = 0;
};

/// The panes that the host draws after `Particles::declare`: their nearest depth
/// (reversed-Z, nought where none is). What lies nearer than that is left out, and
/// drawn by `declareNearer` in the part of the view where the host says that there
/// may be some: least and most across, then up, each from -1 to 1 (least x, least
/// y, most x, most y).
struct Panes {
    std::uint64_t depth = 0;
    std::optional<std::array<float, 4>> nearer;
};

/// What a frame's draws take from the host, each named as
/// `render::requestKey` names ids: the picture they draw over, kept; the
/// exposure (a buffer whose second number multiplies the emission), or
/// none for one; and the depth they are hidden by and fade into
/// (reversed-Z, its depth aspect sampled), or none for nought, hiding
/// nothing; the sun's shadow map (a depth, its cascades two by two), or
/// none where `LightBlock` names no cascade; the far land's maps, or none
/// where it names none; the lamps, or none where
/// `LightBlock` names none; the panes, or none; and the region of the picture they draw in, its left, top, width, and
/// height in pixels (a local player's in split-screen), or none for the whole.
struct Drawing {
    std::uint64_t picture = 0;
    /// How wide and high the picture is, in pixels: a lit body is put together
    /// beside it, in one as large.
    std::array<std::uint32_t, 2> size{1, 1};
    std::optional<std::uint64_t> exposure;
    std::optional<std::uint64_t> depth;
    std::optional<std::uint64_t> sunMap;
    std::optional<LandMaps> land;
    std::optional<Lamps> lamps;
    std::optional<Panes> panes;
    std::optional<std::array<std::uint32_t, 4>> region;
    /// The most to upload of the emitters and ribbons (`uploadBytesOf`).
    std::uint64_t uploadBytes = std::numeric_limits<std::uint64_t>::max();
    /// The open frame, whose timed passes the drawing is one of, as
    /// `particles`; none to leave it untimed.
    render::Frame* timed = nullptr;
};

/// The bytes the emitters and ribbons of `frame` upload where they may take
/// `most`: the ribbons whole or not at all, then the emitters' particles,
/// the nearest emitter's first and its nearest first.
[[nodiscard]] std::uint64_t uploadBytesOf(const particles::Frame& frame, std::uint64_t most);

/// The particles, trails, and beams on the device. It keeps nothing of
/// them from frame to frame.
class Particles {
public:
    /// On `device`, which must be ready and outlive this, drawing into a
    /// picture of `target`'s format.
    [[nodiscard]] static result::Result<std::unique_ptr<Particles>> create(render::Device& device, Target target);
    /// On `device`, which must be `sharing`'s, drawing into a picture of
    /// its format with its shaders and pipelines, so the device
    /// compiles them once.
    [[nodiscard]] static result::Result<std::unique_ptr<Particles>> create(render::Device& device,
                                                                           const Particles& sharing);

    Particles(const Particles&) = delete;
    Particles& operator=(const Particles&) = delete;
    ~Particles();

    /// Joins the open frame when `frame` draws emitters or ribbons and the
    /// pipelines their materials blend with are made (asked for here the
    /// first time): its passes added, in order: an upload of what it writes,
    /// a depth of nought where `with` gives none, and the drawing over
    /// `with.picture`, reading `materials` (by their places, a place past
    /// them drawing as the first), `view`, and what `with` gives.
    result::Status declare(const particles::Frame& frame,
                           std::span<const Material> materials,
                           const ViewBlock& view,
                           const Drawing& with);

    /// Where `with` named panes and something nearer: that joins the frame, over
    /// what the host has drawn since.
    result::Status declareNearer();

    /// Its passes recorded, in the order they were added; those of `declareNearer`
    /// by `recordNearer`.
    result::Status record();
    result::Status recordNearer();
    /// The open frame was submitted, or dropped (`false`): what it wrote is on the
    /// device only once submitted.
    void ended(bool submitted) noexcept;

    /// Whether the open frame draws any.
    [[nodiscard]] bool enabled() const noexcept;

    /// Whether the open frame leaves some out that wait for a pipeline still
    /// being made, or for their noise.
    [[nodiscard]] bool waits() const noexcept;

    /// The open frame's emitters, particles, and ribbons drawn.
    [[nodiscard]] std::size_t emittersDrawn() const noexcept;
    [[nodiscard]] std::uint64_t particlesDrawn() const noexcept;
    /// Its particles past what it was given to upload.
    [[nodiscard]] std::uint64_t particlesLeftOut() const noexcept;
    [[nodiscard]] std::size_t ribbonsDrawn() const noexcept;

    struct State;

private:
    explicit Particles(std::unique_ptr<State> state) noexcept;
    std::unique_ptr<State> state_;
};

/// The bytes drawing `frame` with `materials` materials writes beside what
/// `uploadBytesOf` counts, at most: its view's block, its exposure and its
/// materials, for its host to name before the frame's uploads are shared
/// (`render::UploadBudget::needs`).
[[nodiscard]] std::uint64_t besideBytesOf(const particles::Frame& frame, std::size_t materials) noexcept;

} // namespace rawframe::particles_gpu
