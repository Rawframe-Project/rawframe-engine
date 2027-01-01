#pragma once

#include "rawframe/mesh/mesh.h"
#include "rawframe/render/air.h"
#include "rawframe/render_scene/scene.h"

#include <array>
#include <span>
#include <vector>

namespace rawframe::render_scene_gpu {

/// One column-major matrix, as a cascade's view is written.
using Matrix4 = std::array<float, 16>;

/// A vertex as the scene's pipelines read it, in the two streams a cooked
/// mesh has them in: its position; and its normal and tangent, folded, with
/// its texture coordinates.
constexpr std::uint32_t kPositionBytes = sizeof(mesh::Vector3);
constexpr std::uint32_t kShadingBytes = sizeof(mesh::Shading);

/// The frame's view and light as the scene's shaders read them (std140).
struct FrameBlock {
    std::array<float, 16> viewProjection{};
    std::array<float, 4> toSun{};
    /// The sun's light, and its width.
    std::array<float, 4> sun{};
    /// The sky's light as the surfaces take it.
    std::array<float, 4> sky{};
    std::array<float, 4> exposure{};
    /// The eye's forward; each cascade's far end and texel; the cascades,
    /// the shadows' distance, a cascade's side, and their filter's
    /// class.
    std::array<float, 4> forward{};
    std::array<float, 4> cascadeFar{};
    std::array<float, 4> cascadeTexel{};
    std::array<float, 4> shadow{};
    std::array<Matrix4, 4> cascades{};
    /// The clusters' tiles across and down, their slices, and the lights;
    /// their near end, and the slices over the log of their far over near.
    std::array<float, 4> clusterGrid{};
    std::array<float, 4> clusterDepth{};
    /// The view and projection without the jitter, and the frame before's
    /// taking this frame's places.
    Matrix4 unjittered{};
    Matrix4 previous{};
    /// The ground's luminance below the horizon, as the surfaces take it.
    std::array<float, 4> ground{};
    /// The sky's picture: its levels, nought for none; and the
    /// irradiance over π it gives, per unit of the sky's light, as nine
    /// spherical harmonics' coefficients.
    std::array<float, 4> environment{};
    std::array<std::array<float, 4>, 9> irradiance{};
    /// One where the view's ambient occlusion is on, and how far this frame
    /// moves the noise that shares the pixels out between two levels of a
    /// plant, a share of its whole range; one where its screen-space
    /// reflections are; where its contact shadows are, with what they mark a
    /// pixel's roughness by; and where it draws decals, with how many probes
    /// lie before its own in their buffer.
    std::array<float, 4> occlusion{};
    std::array<float, 4> reflections{};
    std::array<float, 4> contact{};
    std::array<float, 4> decals{};
    /// The eye's place in the World's axes, and the presented World's time
    /// in seconds, now and the frame before, each its whole seconds
    /// and the fraction left.
    std::array<float, 4> eye{};
    std::array<float, 4> time{};
    /// The World's wind, now and the frame before: its velocity along X and
    /// Z, its gust and the gusts' size; and its drift, now and the frame
    /// before.
    std::array<float, 4> wind{};
    std::array<float, 4> windBefore{};
    std::array<float, 4> drift{};
    /// The view's turn from the World's axes to the eye's, which a
    /// material's transform reads.
    Matrix4 view{};
    /// How an editor's preview draws: nought lit, one unlit, two
    /// normals.
    std::array<float, 4> mode{};
    /// In a mirror's picture, the plane of its surface from the mirror's eye:
    /// its normal, and how far before the eye it is, nought in any other.
    std::array<float, 4> mirror{};
    /// What reaches every surface besides from straight up and from straight
    /// down.
    std::array<float, 4> above{};
    std::array<float, 4> below{};
    /// The plane of the surface that is the view's own mirror, as `mirror` has
    /// one from the other side; nought for none.
    std::array<float, 4> mirroring{};
    /// The planes of the mirrors asked about, drawn or at rest, as `mirroring`
    /// has one, and how high the waves of each go.
    std::array<std::array<float, 4>, 8> mirrorsAsked{};
    std::array<float, 8> mirrorsWaves{};
    /// The edge of what stands about the eye against the sky
    /// (`SceneFrame::skyline`), four ways a row; nought all round without one.
    std::array<std::array<float, 4>, render_scene::kSkylineWays / 4> skyline{};
    /// What stands under that edge gives back of the sky's light, and of the sun's
    /// where it faces it (`landInto`).
    std::array<float, 4> land{};
    std::array<float, 4> landInSun{};
    /// The air between the eye and everything it sees.
    render::AirBlock air{};
};
static_assert(sizeof(FrameBlock) == 4160, "the scene's shaders read the frame as 4160 bytes");

/// A shadow square's view as the shadow's shaders read it (std140): the
/// cascade's or the light's view and projection, then the frame's eye and
/// time and wind, where a material that moves its vertices moves them; and
/// the frame's view and its view and projection unjittered, which a
/// material's transform reads as the scene's does.
struct CasterBlock {
    Matrix4 viewProjection{};
    std::array<float, 4> eye{};
    std::array<float, 4> time{};
    std::array<float, 4> wind{};
    std::array<float, 4> drift{};
    Matrix4 view{};
    Matrix4 clip{};
};
static_assert(sizeof(CasterBlock) == 256, "the shadow's shaders read a square's view as 256 bytes");

/// A point or spot light as the scene's shaders read it (std430).
struct LightBlock {
    std::array<float, 4> placeRange{};
    std::array<float, 4> intensity{};
    std::array<float, 4> direction{};
    std::array<float, 4> cone{};
    /// Its first square of the shadows' atlas and how many.
    std::array<float, 4> shadow{};
};
static_assert(sizeof(LightBlock) == 80, "the scene's shaders read a light as 80 bytes");

/// A square of the punctual shadows' atlas as the scene's shaders read it
/// (std430): where it lies and its side as fractions of the atlas,
/// and its near plane; the light's axes, with how wide it sees; and the
/// light's place, with a texel's width a meter ahead.
struct SlotBlock {
    std::array<float, 4> rect{};
    std::array<float, 4> right{};
    std::array<float, 4> up{};
    std::array<float, 4> forward{};
    std::array<float, 4> position{};
};
static_assert(sizeof(SlotBlock) == 80, "the scene's shaders read a shadow square as 80 bytes");

/// The exposure the device holds: its EV100 and the factor it
/// scales light by, 1 / (1.2 * 2^EV100); and, once metered, that factor over
/// the one of the frame it was metered from.
struct ExposureBlock {
    std::array<float, 4> value{};
};

/// The exposure `ev100` sets, as the device holds it.
ExposureBlock exposureOf(float ev100) noexcept;

/// What the metering's steps read: the bounds and rates (minimum,
/// maximum, brighten, darken); the fractions left out, the compensation,
/// and the seconds since the frame before; and whether to go at once, and
/// how much more the middle counts.
struct MeterBlock {
    std::array<float, 4> bounds{};
    std::array<float, 4> fractions{};
    std::array<float, 4> snap{};
    std::array<float, 4> dusk{};
};

/// The frame's metering as its steps read it.
MeterBlock meterOf(const render_scene::SceneFrame& frame) noexcept;

/// The metering's histogram: its bins, the first for no light.
inline constexpr std::uint32_t kHistogramBins = 128;

/// What the picture's pass reads (std140): the camera's grade, the
/// white balance's rows; the slope, with the saturation; the offset, with
/// the contrast; the power, with one when it grades at all; and its
/// tonemapper: its number, and the factor that keeps middle grey
/// where AgX puts it.
struct PictureBlock {
    std::array<std::array<float, 4>, 3> balance{};
    std::array<float, 4> slope{};
    std::array<float, 4> offset{};
    std::array<float, 4> power{};
    std::array<float, 4> tonemapper{};
    /// The bloom's share, and one over its chain's levels.
    std::array<float, 4> bloom{};
    /// One where the picture is dithered; one where its colors are
    /// looked up in the grading table; one where it is graded only; one where
    /// table and tonemapper are read from the volume of colors.
    std::array<float, 4> display{};
    /// One where each place is lifted or lowered by the local exposure.
    std::array<float, 4> local{};
};
static_assert(sizeof(PictureBlock) == 160, "the picture's shader reads its block as 160 bytes");

/// The frame's grade and tonemapper as the picture's pass reads them.
PictureBlock pictureOf(const render_scene::SceneFrame& frame) noexcept;

/// Where the eye is on one size of one of the clouds' noises: its grid's cell,
/// which starts over past 2 to the 32nd, and how far within it.
struct CloudCell {
    std::array<std::uint32_t, 2> cell{};
    std::array<float, 2> within{};
};

/// The clouds as the sky's pass reads them (std140, `clouds.slang`): what
/// their heaps and streaks begin at in their noises, how far the heaps are
/// above the eye in heaps, and one where there are any; the way the streaks
/// are drawn out, and how far they are above the eye; what heaps and streaks give
/// back of the sun's light, and of the sky's; and where the eye is on every size of
/// every noise.
struct CloudBlock {
    std::array<float, 4> cover{};
    std::array<float, 4> along{};
    std::array<float, 4> sun{};
    std::array<float, 4> high{};
    std::array<float, 4> around{};
    std::array<CloudCell, 22> cells{};
};
static_assert(sizeof(CloudBlock) == 432, "the shaders read the clouds as 432 bytes");

/// The clouds of the frame its models are drawn with `block`.
CloudBlock cloudsOf(const render_scene::SceneFrame& frame, const FrameBlock& block) noexcept;

/// What the sky's pass reads: its light in candela per square meter.
struct SkyBlock {
    std::array<float, 4> light{};
    /// The sky's picture's levels, nought for none; where a point
    /// of the target looks, the jittered view's inverse; and the view
    /// unjittered and the frame before's, for the picture's motion.
    std::array<float, 4> environment{};
    /// The ground's light, below the horizon of a sky with no picture; with one, by what
    /// the picture's own ground is darkened under clouds.
    std::array<float, 4> ground{};
    Matrix4 toDirection{};
    Matrix4 unjittered{};
    Matrix4 previous{};
    /// The way to the sun and the tangent of half its angle; its disc's
    /// light, w one where there is a disc or a glow; and its glow's, w one
    /// over the radians it falls to 1/e across.
    std::array<float, 4> toSun{};
    std::array<float, 4> disc{};
    std::array<float, 4> halo{};
    /// The stars: the brightest's light, the cells along a cube's edge, one
    /// a star, how much they flicker, and the time, wound back.
    std::array<float, 4> stars{0, 1, 0, 0};
    /// The clouds over it, and the air it is seen through.
    CloudBlock clouds{};
    render::AirBlock air{};
};
static_assert(sizeof(SkyBlock) == 3376, "the sky's shaders read it as 3376 bytes");

/// The sky as the frame looks at it, given the block its models are drawn
/// with; all but the air.
SkyBlock skyOf(const render_scene::SceneFrame& frame, const FrameBlock& block, const Matrix4& toDirection) noexcept;

/// What the temporal pass reads: whether the picture before may be
/// reused.
struct TemporalBlock {
    std::array<float, 4> state{};
};

/// The frame's view and light as the scene's shaders read them, for a
/// target of `width` by `height`: the jitter moves the picture by its
/// fraction of a pixel right and down.
FrameBlock blockOf(const render_scene::SceneFrame& frame, std::uint32_t width, std::uint32_t height) noexcept;

/// The sky's light under its clouds. A face turned up has all that comes through them
/// and all they give: with the sky's color, in the clear one's place, what goes the ways
/// the sky's picture in `block` is light, and by itself, from straight above, the rest.
struct UnderClouds {
    std::array<float, 3> sky{0, 0, 0};
    std::array<float, 3> above{0, 0, 0};
};
[[nodiscard]] UnderClouds underClouds(const render_scene::SceneLights& lights, const FrameBlock& block) noexcept;

/// The color of the air in a sky's picture, per unit of its light: a light
/// the same every way, and one about the way to the sun by the air's own
/// phase (`air.slang`), whose mean over the ways is one.
struct Horizon {
    std::array<float, 3> around{};
    std::array<float, 3> sun{};
};

/// The air a frame is seen through as the shaders read it: it scatters
/// `block`'s sun, and the mean of its sky's and its ground's light; or,
/// under a sky's picture, it is the color `horizon` found in it, since the
/// air there scatters the same sun already.
render::AirBlock
airBlockOf(const render_scene::SceneFrame& frame, const FrameBlock& block, const Horizon& horizon) noexcept;

/// The same air as the sky is seen through: a picture of the sky was taken
/// through its haze, so only the mist lies over it.
render::AirBlock skyAirOf(render::AirBlock air, bool pictured) noexcept;

/// The frame's lights as the shaders read them, never none: a buffer bound
/// is never empty.
std::vector<LightBlock> lightsOf(const render_scene::SceneFrame& frame);
/// Whether a probe of `frame` is a closed room (`SceneProbe::room`).
bool hasClosedRooms(const render_scene::SceneFrame& frame) noexcept;

/// The frame's squares of the punctual shadows' atlas as the shaders read
/// them, never none.
std::vector<SlotBlock> slotsOf(const render_scene::SceneFrame& frame);

/// The bytes of a mesh's color and values as the vertex stage reads them
/// (painted.slang); nought for a mesh with neither.
std::uint64_t paintBytesOf(const mesh::Extent& mesh) noexcept;

/// They themselves: which of them it has, then each vertex's, one after
/// another.
std::vector<std::uint32_t> paintOf(const mesh::Mesh& made);

} // namespace rawframe::render_scene_gpu
