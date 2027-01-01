#pragma once

// The components of `rawframe.model` as C++ reads them: the
// records a game's Kest program lays out, checked against its layout when
// its scene loads, which the scene's CPU half (scene.h) copies out of a
// World.

#include "rawframe/wind/wind.h"
#include "rawframe/world/entity.h"

#include <cstdint>

namespace rawframe::render_scene {

/// `rawframe.model.Model` as C++ reads it; checked against the program's
/// layout when a game's scene loads.
struct Model {
    std::uint64_t mesh = 0;
    float scaleX = 1;
    float scaleY = 1;
    float scaleZ = 1;
    std::uint32_t color = 0xFFFFFFFF;
    std::uint64_t material = 0;
    /// Meters along the pose's own up the mesh is drawn from it.
    float lift = 0;
};

/// `rawframe.model.Casting` as C++ reads it: how an entity's models cast
/// shadows, one of `Casts`.
struct Casting {
    std::uint32_t kind = 0;
};

enum class Casts : std::uint8_t {
    /// As models do that say nothing of it.
    Seen,
    /// Drawn, and in no shadow.
    Nothing,
    /// In the shadows, and drawn nowhere.
    Unseen,
    /// In neither, and named for a view to come as if it were shown.
    Hidden
};

/// `rawframe.model.Placed` as C++ reads it: where an entity's
/// models are drawn in place of its pose, while placed.
struct Placed {
    bool placed = false;
    double x = 0;
    double y = 0;
    double z = 0;
};

/// `rawframe.model.Turned` as C++ reads it: a place and a turn on top of
/// where an entity's models would be drawn, in that one's own axes; a turn of
/// all noughts is none.
struct Turned {
    float x = 0;
    float y = 0;
    float z = 0;
    float qx = 0;
    float qy = 0;
    float qz = 0;
    float qw = 0;
};

/// `rawframe.model.Tracked` as C++ reads it: where an entity's
/// models are drawn each frame the headset shows its `hand` (1 the left,
/// 2 the right), moved by `x`, `y`, and `z`.
struct Tracked {
    std::uint32_t hand = 0;
    double x = 0;
    double y = 0;
    double z = 0;
};

/// `rawframe.model.Camera` as C++ reads it.
struct Camera {
    float offsetX = 0;
    float offsetY = 0;
    float offsetZ = 0;
    float yaw = 0;
    float pitch = 0;
    float fovY = 0;
    float near = 0;
    float exposure = 0;
    std::uint32_t tonemapper = 0;
    /// What the offsets are from: the pose, the World's origin, or what the
    /// camera rides on.
    std::uint32_t anchor = 0;
    float roll = 0;
};

/// `rawframe.model.FIXED`: a camera placed in the World.
inline constexpr std::uint32_t kCameraFixed = 1;
/// `rawframe.model.RIDE`: a camera placed and turned in its entity's axes.
inline constexpr std::uint32_t kCameraRide = 2;

/// `rawframe.model.Coming` as C++ reads it: a camera's place and lens.
struct Coming {
    float offsetX = 0;
    float offsetY = 0;
    float offsetZ = 0;
    float yaw = 0;
    float pitch = 0;
    float fovY = 0;
    std::uint32_t anchor = 0;
    float roll = 0;
};

/// `rawframe.model.View` as C++ reads it: the render
/// texture its entity's camera draws into, its order among the views
/// naming it, and the update it asks for, where the texture is drawn on
/// demand.
struct View {
    std::uint64_t target = 0;
    std::int32_t order = 0;
    std::uint32_t request = 0;
};

/// The closed tonemapper set, as a camera names it: AgX with the light's own
/// color given back, the default; AgX; Khronos PBR Neutral; linear, for measuring; and ACES, by
/// Stephen Hill's fit of its reference and output transforms.
enum class Tonemapper : std::uint8_t {
    Natural = 0,
    PbrNeutral = 1,
    Linear = 2,
    Aces = 3,
    Agx = 4
};

/// `rawframe.model.AmbientOcclusion` as C++ reads it.
struct AmbientOcclusion {
    float radius = 0;
    float intensity = 0;
};

/// `rawframe.model.Bloom` as C++ reads it.
struct Bloom {
    float intensity = 0;
    float threshold = 0;
};

/// `rawframe.model.LocalExposure` as C++ reads it.
struct LocalExposure {
    float shadows = 0;
    float highlights = 0;
};

/// `rawframe.model.ScreenSpaceReflections` as C++ reads it.
struct ScreenSpaceReflections {
    float distance = 0;
};

/// `rawframe.model.MotionBlur` as C++ reads it.
struct MotionBlur {
    float shutter = 0;
};

/// `rawframe.model.DepthOfField` as C++ reads it.
struct DepthOfField {
    float focus = 0;
    float aperture = 0;
};

/// `rawframe.model.ContactShadows` as C++ reads it.
struct ContactShadows {
    float length = 0;
};

/// `rawframe.model.Clearance` as C++ reads it.
struct Clearance {
    float radius = 0;
    float height = 0;
    float settle = 0;
    std::uint64_t collisionClass = 0;
};

/// `rawframe.model.Grading` as C++ reads it.
struct Grading {
    float slopeR = 1;
    float slopeG = 1;
    float slopeB = 1;
    float offsetR = 0;
    float offsetG = 0;
    float offsetB = 0;
    float powerR = 1;
    float powerG = 1;
    float powerB = 1;
    float saturation = 1;
    float contrast = 1;
    float temperature = 0;
    float tint = 0;
    /// A grading table, a game texture; nought for none.
    std::uint64_t table = 0;
};

/// `rawframe.model.AutoExposure` as C++ reads it.
struct AutoExposure {
    float minimum = 0;
    float maximum = 0;
    float brighten = 0;
    float darken = 0;
    /// On top of what the hour has (`heldTo` in `meter.slang`), unless there are two
    /// ends or it is `flat`.
    float compensation = 0;
    float low = 0;
    float high = 0;
    /// How much more the middle of the picture counts.
    float centered = 0;
    /// The metered EV100 at and under which `darkCompensation` holds, and that
    /// from which `compensation` does; one compensation where the second is
    /// not above the first.
    float dark = 0;
    float bright = 0;
    float darkCompensation = 0;
    /// Every hour as bright as the meter's gray, before the compensations.
    bool flat = false;

    friend bool operator==(const AutoExposure&, const AutoExposure&) = default;
};

/// `rawframe.model.Sun` as C++ reads it.
struct Sun {
    float directionX = 0;
    float directionY = -1;
    float directionZ = 0;
    float illuminance = 0;
    std::uint32_t color = 0xFFFFFFFF;
    /// The angle its disc spans, in radians.
    float angle = 0;
    /// Its light above the air, in lux; nought where the game names none.
    float above = 0;
};

using wind::Wind;
using wind::WindSource;

/// `rawframe.model.Sky` as C++ reads it.
struct Sky {
    float luminance = 0;
    std::uint32_t color = 0xFFFFFFFF;
    std::uint32_t ground = 0;
    std::uint64_t environment = 0;
};

/// `rawframe.model.SkyLight` as C++ reads it.
struct SkyLight {
    float share = 1;
    float luminance = 0;
    std::uint32_t above = 0xFFFFFFFF;
    std::uint32_t below = 0xFFFFFFFF;
};

/// `rawframe.model.SkyChange` as C++ reads it.
struct SkyChange {
    std::uint64_t environment = 0;
    float share = 0;
};

/// `rawframe.model.ClearSky` as C++ reads it.
struct ClearSky {
    float haze = 0;
};

/// `rawframe.model.SunShadows` as C++ reads it.
struct SunShadows {
    float distance = 0;
    float first = 0;
};

/// `rawframe.model.SunDisc` as C++ reads it.
struct SunDisc {
    float share = 0;
    float halo = 0;
    float spread = 0;
};

/// `rawframe.model.Stars` as C++ reads it.
struct Stars {
    float luminance = 0;
    float twinkle = 0;
    std::uint32_t count = 0;
};

/// `rawframe.model.Clouds` as C++ reads it.
struct Clouds {
    float cover = 0;
    float streaks = 0;
    float size = 0;
    float height = 0;
    float windX = 0;
    float windZ = 0;
    float bearing = 0;
    float sunlight = 0;
    std::uint32_t color = 0xFFFFFFFF;
};

/// `rawframe.model.Fog` as C++ reads it.
struct Fog {
    float visibility = 0;
    float depth = 0;
    float mist = 0;
    float mistDepth = 0;
    float height = 0;
    float start = 0;
    std::uint32_t color = 0xFFFFFFFF;
    float glow = 0;
};

/// `rawframe.model.Decal` as C++ reads it.
struct Decal {
    float halfX = 0;
    float halfY = 0;
    float halfZ = 0;
    std::uint32_t color = 0xFFFFFFFF;
    std::uint64_t texture = 0;
    /// The texture bending the normals it covers, nought for none; the
    /// roughness it lays, nought for the surface's.
    std::uint64_t normal = 0;
    float roughness = 0;
};

/// `rawframe.model.PostProcess` as C++ reads it.
struct PostProcess {
    std::uint64_t material = 0;
    float weight = 0;
};

/// `rawframe.model.Mirror` as C++ reads it.
struct Mirror {
    float resolution = 0;
    float reach = 0;
    float smallest = 0;
    std::uint32_t withoutLayer = 0;
    float waves = 0;
    std::uint32_t priority = 0;
};

/// `rawframe.model.ReflectionProbe` as C++ reads it.
struct ReflectionProbe {
    float halfX = 0;
    float halfY = 0;
    float halfZ = 0;
    float intensity = 0;
    std::uint32_t priority = 0;
    std::uint64_t environment = 0;
};

/// `rawframe.model.Walls` as C++ reads it, beside a probe: whether no lamp shines
/// through its box's sides.
struct Walls {
    bool closed = false;
};

/// `rawframe.model.Crossing` as C++ reads it, beside a lamp: whether it shines
/// through the sides of closed boxes, as one in a window.
struct Crossing {
    bool crosses = false;
};

/// `rawframe.model.Cover` as C++ reads it.
struct Cover {
    std::uint64_t cover = 0;
    /// The share of its clumps left out.
    float thinned = 0;
};

/// `rawframe.model.LightVolume` as C++ reads it.
struct LightVolume {
    std::uint64_t volume = 0;
};

/// `rawframe.model.Stand` as C++ reads it.
struct Stand {
    std::uint64_t stand = 0;
};

/// `rawframe.spline.Point` as C++ reads it.
struct SplinePoint {
    world::EntityHandle spline;
    std::uint32_t index = 0;
};

/// `rawframe.model.PointLight` as C++ reads it.
struct PointLight {
    float lumens = 0;
    float range = 0;
    std::uint32_t color = 0xFFFFFFFF;
    /// Whether it casts shadows, within the view's budget.
    bool shadows = false;
    /// How large what burns is, a ball's, in meters.
    float radius = 0;
    /// How much of what burns a model shows, whose mirror image stands for it.
    float drawn = 0;
};

/// `rawframe.model.SpotLight` as C++ reads it.
struct SpotLight {
    float lumens = 0;
    float range = 0;
    float inner = 0;
    float outer = 0;
    std::uint32_t color = 0xFFFFFFFF;
    bool shadows = false;
    float radius = 0;
    float drawn = 0;
};

} // namespace rawframe::render_scene
