#pragma once

// The view a scene is drawn from: a camera's place, its lens, its picture and
// what it asks of it, a headset's eyes, and the matrices of them.

#include "rawframe/physics3d/components.h"
#include "rawframe/render_scene/components.h"
#include "rawframe/render_scene/draw.h"
#include "rawframe/view/headset.h"
#include "rawframe/view/preview.h"
#include "rawframe/view/view.h"

#include <array>
#include <cstdint>
#include <optional>
#include <vector>

namespace rawframe::render_scene {

/// The view as the queue stage takes it: the eye's place, its direction
/// and lens, and the view's aspect.
struct SceneCamera {
    std::array<double, 3> eye{0, 0, 0};
    /// Between a headset's eyes, where this is one of them: what a limit
    /// gives by distance goes by it, so both are given alike.
    std::optional<std::array<double, 3>> head;
    /// Radians about +Y (nought looks along -Z), and above the ground.
    float yaw = 0;
    float pitch = 0;
    float fovY = 1;
    float near = 0.1F;
    /// EV100.
    float exposure = 15;
    float aspect = 16.0F / 9.0F;
    /// How many lines of pixels its picture is drawn in, before it is scaled to fit:
    /// by them each mesh's level is chosen, off by no more than half a line.
    float lines = 1080;
    /// The exposure metered from what the view sees, starting from
    /// `exposure`, if the camera asks; and the seconds since the
    /// frame before, on the Host's timeline.
    std::optional<AutoExposure> metering;
    /// The camera's grading, if it asks.
    std::optional<Grading> grading;
    /// The camera's ambient occlusion, if it asks.
    std::optional<AmbientOcclusion> occlusion;
    /// The camera's bloom, if it asks.
    std::optional<Bloom> bloom;
    /// The camera's local exposure, if it asks.
    std::optional<LocalExposure> localExposure;
    /// The camera's screen-space reflections, if it asks.
    std::optional<ScreenSpaceReflections> reflections;
    /// The camera's motion blur, if it asks.
    std::optional<MotionBlur> motionBlur;
    /// The camera's depth of field, if it asks.
    std::optional<DepthOfField> depthOfField;
    /// The camera's contact shadows, if it asks.
    std::optional<ContactShadows> contactShadows;
    /// The camera's tonemapper, as its component numbers it: another
    /// number is the default.
    std::uint32_t tonemapper = 0;
    /// The camera's post processes, in the game's order.
    std::vector<PostProcess> postProcesses;
    float elapsed = 0;
    /// How often the entity it is on was put somewhere instead of going there
    /// (world::Jumps): another count than the frame before's is a cut. None for
    /// a camera that does not go with its entity: to go over to such a one or
    /// back is no jump.
    std::optional<std::uint32_t> jumps;
    /// The eye's own turn in the World's axes, a unit quaternion (x, y, z,
    /// w), rolled as a head is: a headset's eye, or a camera that leans, for
    /// which `yaw` and `pitch` say no more than where it looks; none for the
    /// eye `yaw` and `pitch` aim.
    std::optional<std::array<float, 4>> orientation;
    /// How an editor's preview draws the scene.
    view::ViewMode mode = view::ViewMode::Lit;
};

/// A camera's view (World axes to the eye's, about the eye) and its
/// projection (reversed-Z, the far plane at infinity), column-major, from
/// its aim, lens, and aspect: what the scene draws by, and what picking
/// agrees with.
struct CameraMatrices {
    Matrix view{};
    Matrix projection{};
};
[[nodiscard]] CameraMatrices matricesOf(const SceneCamera& camera) noexcept;

/// Where a headset's hands are in the World this frame, the left
/// then the right; none for one not located.
using HandsInWorld = std::array<std::optional<std::array<double, 3>>, 2>;

/// A headset's eye's view of a player's camera: the camera the eye
/// sees through, the size its picture is drawn at, and where that picture
/// lies over the eye's image (left, top, width, height in the image's
/// pixels).
struct EyeView {
    SceneCamera camera;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::array<float, 4> viewport{};
};

/// `eye`'s view of `player`'s camera: the camera the play space's origin
/// and heading (its yaw; its pitch is the head's, never the camera's), the
/// eye placed and turned in it by the headset, seen through a frustum as
/// wide each way as the eye's widest angle, at a size whose part over the
/// image has the image's pixels (at most 4096 a side); none for an eye
/// whose angles see nothing or whose image has no size.
[[nodiscard]] std::optional<EyeView> eyeViewOf(const SceneCamera& player, const view::HeadsetEye& eye);

/// A camera's view geometry for picking: its eye, aim,
/// and lens; the view's size is the caller's.
[[nodiscard]] view::Perspective perspectiveOf(const SceneCamera& camera) noexcept;

/// Where a camera puts the eye in the World and how it is turned there.
struct CameraPlace {
    std::array<double, 3> eye{};
    float yaw = 0;
    float pitch = 0;
    /// None for an eye that stands upright, which `yaw` and `pitch` aim.
    std::optional<std::array<float, 4>> orientation;
};

/// A camera's place: its offsets from `pose`, from the origin when it is
/// fixed, or in `pose`'s own axes when it rides, by which its aim is then too;
/// none when its entity has no pose and it is not fixed. An eye that leans
/// has an orientation, and the yaw and pitch it looks along with that.
[[nodiscard]] std::optional<CameraPlace> placeOf(const Camera& camera, const physics3d::Pose3D* pose) noexcept;

} // namespace rawframe::render_scene
