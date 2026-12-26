// A view's geometry: the eye's axes, the perspective and
// orthographic verbs each the other's inverse, an eye aimed at a point,
// every failure one of the closed set, and the view modes by
// their names, as the overlays are.

#include "rawframe/test/test.h"
#include "rawframe/view/dropping.h"
#include "rawframe/view/preview.h"
#include "rawframe/view/tooling.h"
#include "rawframe/view/view.h"

#include <array>
#include <cmath>
#include <limits>

using namespace rawframe;
using view::Failure;

namespace {

bool near(double a, double b, double within = 1e-3) {
    return std::abs(a - b) <= within;
}

} // namespace

RAWFRAME_TEST(TheEyesAxesFollowItsAim) {
    const view::Axes kStraight = view::axesOf(0, 0);
    RAWFRAME_EXPECT(near(kStraight.forward[2], -1) && near(kStraight.right[0], 1) && near(kStraight.up[1], 1));
    // A quarter turn looks along -X; straight up is kept short of it.
    const view::Axes kTurned = view::axesOf(1.5707964F, 0);
    RAWFRAME_EXPECT(near(kTurned.forward[0], -1) && near(kTurned.right[2], -1));
    RAWFRAME_EXPECT(view::axesOf(0, 3.0F).forward[1] < 1.0F);
}

RAWFRAME_TEST(AnEyeLookingAtATargetFacesIt) {
    // From above and behind a point, the view's forward runs to it.
    const std::array<double, 3> kEye{3, 4, 5};
    const std::array<double, 3> kTarget{1, 1, -1};
    const auto kView = view::lookingAt(kEye, kTarget, 1.0F);
    RAWFRAME_EXPECT(kView.has_value());
    if (kView.has_value()) {
        const view::Axes kAxes = view::axesOf(kView->yaw, kView->pitch);
        const double kLength = std::sqrt(4.0 + 9.0 + 36.0);
        RAWFRAME_EXPECT(near(kAxes.forward[0], -2 / kLength) && near(kAxes.forward[1], -3 / kLength) &&
                        near(kAxes.forward[2], -6 / kLength) && kView->eye == kEye && kView->fovY == 1.0F);
    }
    // At its target, or not finite: none.
    RAWFRAME_EXPECT(!view::lookingAt(kEye, kEye, 1.0F).has_value());
    RAWFRAME_EXPECT(!view::lookingAt({std::nan(""), 0, 0}, kTarget, 1.0F).has_value());
}

RAWFRAME_TEST(PerspectivePickingAndProjectionAreInverse) {
    const view::Perspective kView{.eye = {10, 2, -5}, .yaw = 0.4F, .pitch = -0.3F, .fovY = 1.0F, .near = 0.1F};
    const view::ViewSize kSize{.width = 1280, .height = 720};
    // The middle looks along the eye's forward.
    const auto kMiddle = view::pointToRay(kView, kSize, 640, 360);
    const view::Axes kAxes = view::axesOf(kView.yaw, kView.pitch);
    RAWFRAME_EXPECT(kMiddle.has_value() && near(kMiddle->direction[0], kAxes.forward[0]) &&
                    near(kMiddle->direction[1], kAxes.forward[1]) && near(kMiddle->direction[2], kAxes.forward[2]));
    // A point picked, then a World point along its ray, shows where it was
    // picked, at the depth it lies.
    for (const auto& [kX, kY] : {std::pair{0.0F, 0.0F}, std::pair{1280.0F, 720.0F}, std::pair{300.0F, 500.0F}}) {
        const auto kRay = view::pointToRay(kView, kSize, kX, kY);
        RAWFRAME_EXPECT(kRay.has_value());
        if (!kRay.has_value()) {
            continue;
        }
        const std::array<double, 3> kFar = {kRay->origin[0] + (kRay->direction[0] * 20.0),
                                            kRay->origin[1] + (kRay->direction[1] * 20.0),
                                            kRay->origin[2] + (kRay->direction[2] * 20.0)};
        const auto kShown = view::worldToPoint(kView, kSize, kFar);
        RAWFRAME_EXPECT(kShown.has_value() && near(kShown->x, kX, 0.05) && near(kShown->y, kY, 0.05) &&
                        kShown->depth > 1);
    }
    // The top of the view is up.
    const auto kAbove = view::worldToPoint(kView,
                                           kSize,
                                           {kView.eye[0] + (kAxes.forward[0] * 5) + kAxes.up[0],
                                            kView.eye[1] + (kAxes.forward[1] * 5) + kAxes.up[1],
                                            kView.eye[2] + (kAxes.forward[2] * 5) + kAxes.up[2]});
    RAWFRAME_EXPECT(kAbove.has_value() && kAbove->y < 360 && near(kAbove->x, 640, 0.05) && near(kAbove->depth, 5));
}

RAWFRAME_TEST(OrthographicPickingAndProjectionAreInverse) {
    const view::Orthographic kView{.middle = {3, -2}, .height = 18};
    const view::ViewSize kSize{.width = 640, .height = 360};
    const auto kCorner = view::pointToWorld(kView, kSize, 0, 0);
    RAWFRAME_EXPECT(kCorner.has_value() && near((*kCorner)[0], 3 - 16) && near((*kCorner)[1], -2 + 9));
    const auto kBack = view::worldToPoint(kView, kSize, {5.5, 1});
    const auto kPicked =
        view::pointToWorld(kView, kSize, kBack.value_or(view::ViewPoint{}).x, kBack.value_or(view::ViewPoint{}).y);
    RAWFRAME_EXPECT(kBack.has_value() && kPicked.has_value() && near((*kPicked)[0], 5.5) && near((*kPicked)[1], 1) &&
                    kBack->depth == 0);
}

RAWFRAME_TEST(EveryFailureIsOneOfTheClosedSet) {
    constexpr float kNaN = std::numeric_limits<float>::quiet_NaN();
    const view::Perspective kView;
    const view::ViewSize kSize{.width = 100, .height = 100};
    RAWFRAME_EXPECT(view::pointToRay(kView, {}, 1, 1).error() == Failure::NoViewSize);
    RAWFRAME_EXPECT(view::pointToRay(kView, kSize, kNaN, 1).error() == Failure::NotFinite);
    RAWFRAME_EXPECT(view::pointToRay(view::Perspective{.fovY = 0}, kSize, 1, 1).error() == Failure::SeesNothing);
    RAWFRAME_EXPECT(view::pointToRay(view::Perspective{.near = 0}, kSize, 1, 1).error() == Failure::SeesNothing);
    RAWFRAME_EXPECT(view::worldToPoint(kView, kSize, std::array<double, 3>{0, 0, 5}).error() == Failure::BehindNear);
    RAWFRAME_EXPECT(view::worldToPoint(kView, kSize, std::array<double, 3>{0, 0, -0.05}).error() ==
                    Failure::BehindNear);
    RAWFRAME_EXPECT(
        view::worldToPoint(view::Perspective{.eye = {kNaN, 0, 0}}, kSize, std::array<double, 3>{0, 0, -5}).error() ==
        Failure::NotFinite);
    // A finite place past what a float holds, and a point whose ray would have
    // no direction.
    RAWFRAME_EXPECT(view::worldToPoint(kView, kSize, std::array<double, 3>{1e39, 0, -5}).error() == Failure::NotFinite);
    RAWFRAME_EXPECT(view::worldToPoint(kView, kSize, std::array<double, 3>{0, 0, -1e39}).error() == Failure::NotFinite);
    RAWFRAME_EXPECT(view::worldToPoint(view::Orthographic{}, kSize, std::array<double, 2>{1e39, 0}).error() ==
                    Failure::NotFinite);
    RAWFRAME_EXPECT(view::pointToRay(kView, kSize, 3e38F, 1).error() == Failure::NotFinite &&
                    view::pointToRay(kView, kSize, 1e30F, 1).error() == Failure::NotFinite);
    RAWFRAME_EXPECT(view::pointToWorld(view::Orthographic{.height = 0}, kSize, 1, 1).error() == Failure::SeesNothing);
    RAWFRAME_EXPECT(view::pointToWorld(view::Orthographic{}, {.width = 10, .height = 0}, 1, 1).error() ==
                    Failure::NoViewSize);
}

RAWFRAME_TEST(ViewModesGoByTheirNames) {
    RAWFRAME_EXPECT(view::viewModeNamed("lit") == view::ViewMode::Lit);
    RAWFRAME_EXPECT(view::viewModeNamed("unlit") == view::ViewMode::Unlit);
    RAWFRAME_EXPECT(view::viewModeNamed("normals") == view::ViewMode::Normals);
    RAWFRAME_EXPECT(!view::viewModeNamed("Lit").has_value() && !view::viewModeNamed("").has_value());
}

RAWFRAME_TEST(OverlaysGoByTheirNames) {
    RAWFRAME_EXPECT(view::overlayNamed("colliders") == view::Overlay::Colliders);
    RAWFRAME_EXPECT(view::overlayNamed("lights") == view::Overlay::Lights);
    RAWFRAME_EXPECT(!view::overlayNamed("Lights").has_value() && !view::overlayNamed("").has_value());
}

// Files dropped on a window held for an editor, oldest first, the oldest
// let go past the most held.
RAWFRAME_TEST(DroppedFilesAreTakenOldestFirst) {
    view::FilesDropped dropped;
    RAWFRAME_EXPECT(!dropped.take().has_value());
    for (std::size_t at = 0; at < view::FilesDropped::kMostHeld + 2; ++at) {
        dropped.dropped(view::FilesDropped::Drop{.x = static_cast<float>(at), .paths = {"/a/" + std::to_string(at)}});
    }
    const auto kFirst = dropped.take();
    RAWFRAME_EXPECT(kFirst.has_value() && kFirst->x == 2 && kFirst->paths == std::vector<std::string>{"/a/2"});
}

RAWFRAME_TEST(ToolingLooksThroughThePreviewsCamera) {
    view::PreviewTooling tooling;
    // A look is the camera's view, orbited about its target.
    RAWFRAME_EXPECT(tooling.look(world_tooling::Look{.eye = {0, 0, 10}, .target = {0, 0, 0}, .fieldOfView = 60}));
    RAWFRAME_EXPECT(tooling.camera.looking().has_value());
    // One that looks nowhere is refused, and none stops looking.
    RAWFRAME_EXPECT(!tooling.look(world_tooling::Look{.eye = {1, 2, 3}, .target = {1, 2, 3}, .fieldOfView = 60}));
    RAWFRAME_EXPECT(tooling.look(std::nullopt) && !tooling.camera.looking().has_value());
    // Overlays and view modes by their names, an unknown name refused
    // whole.
    RAWFRAME_EXPECT(tooling.overlay({"grid", "lights"}));
    RAWFRAME_EXPECT(tooling.camera.overlays() == (static_cast<std::uint8_t>(view::Overlay::Grid) |
                                                  static_cast<std::uint8_t>(view::Overlay::Lights)));
    RAWFRAME_EXPECT(!tooling.overlay({"grid", "fog"}));
    RAWFRAME_EXPECT(tooling.viewMode("normals") && tooling.camera.mode() == view::ViewMode::Normals);
    RAWFRAME_EXPECT(!tooling.viewMode("x-ray") && tooling.camera.mode() == view::ViewMode::Normals);
    // Nothing pressed or moved: nothing clicked.
    RAWFRAME_EXPECT(!tooling.clicked().has_value());
}
