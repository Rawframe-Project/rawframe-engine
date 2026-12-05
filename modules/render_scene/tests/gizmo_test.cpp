// The gizmo a scene shows: drawn over the picture as its tool's parts
// where `view/gizmo.h` puts them, at its size on the screen, the farthest
// first, the part under the pointer wider; each part picked where it is
// drawn; and nothing for none or a tool that shows none. And the ground's grid it shows, asked of its frames.

#include "rawframe/render_scene/scene.h"
#include "rawframe/test/test.h"
#include "rawframe/view/gizmo.h"
#include "scene_rig.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <numbers>
#include <optional>
#include <string>

using namespace rawframe;
using namespace rawframe::render_scene;
using namespace rawframe::render_scene::test_rig;
using view::GizmoMark;
using view::GizmoPart;
using view::GizmoTool;

namespace {

constexpr float kQuarter = std::numbers::pi_v<float> / 2;

std::size_t lines(const SceneFrame& frame) {
    return static_cast<std::size_t>(std::ranges::count_if(frame.overlay, [](const OverlayPiece& piece) {
        return piece.width > 0;
    }));
}

double distance(const std::array<float, 3>& point) {
    return std::sqrt((point[0] * point[0]) + (point[1] * point[1]) + (point[2] * point[2]));
}

} // namespace

RAWFRAME_TEST(AGizmoShownIsDrawnOverThePictureAtItsSize) {
    Rig rig;
    // Ahead of an eye far out, a little right and below, seen through a
    // quarter turn: no axis along the sight, no square edge-on.
    const std::array<double, 3> kEye = {1e7, 1, -1e7};
    const std::array<double, 3> kApart = {4, -3, -10};
    const std::array<double, 3> kAt = {kEye[0] + kApart[0], kEye[1] + kApart[1], kEye[2] + kApart[2]};
    rig.scene->showGizmo(GizmoMark{.at = kAt, .tool = GizmoTool::Move});
    const SceneFrame& kMoved = rig.frame({.eye = kEye, .fovY = kQuarter});
    RAWFRAME_EXPECT(!kMoved.overlay.empty() && kMoved.overlay.size() <= kMostOverlayPieces);
    // Three shafts and three squares' four edges are lines; the cones,
    // the squares, and the center box are triangles.
    RAWFRAME_EXPECT(lines(kMoved) == 15);
    // A unit its share of the view's height where it stands; every point
    // within a unit of its center, and the X cone's tip a unit along X.
    const double kUnit = view::gizmoScale(kAt, kEye, 90);
    RAWFRAME_EXPECT(std::abs(kUnit - (distance({4, -3, -10}) * 2 * view::kGizmoShare)) < 1e-6);
    bool within = true;
    bool tip = false;
    for (const OverlayPiece& kPiece : kMoved.overlay) {
        for (const std::array<float, 3>& kPoint : kPiece.points) {
            const std::array<float, 3> kFromCenter = {static_cast<float>(kPoint[0] - kApart[0]),
                                                      static_cast<float>(kPoint[1] - kApart[1]),
                                                      static_cast<float>(kPoint[2] - kApart[2])};
            within = within && distance(kFromCenter) <= (kUnit * 1.001) + 1e-3;
            tip = tip || (std::abs(kFromCenter[0] - kUnit) < 1e-3 && std::abs(kFromCenter[1]) < 1e-3 &&
                          std::abs(kFromCenter[2]) < 1e-3);
        }
    }
    RAWFRAME_EXPECT(within && tip);
    // The farthest first: the first piece no nearer the eye than the last.
    if (!kMoved.overlay.empty()) {
        RAWFRAME_EXPECT(distance(kMoved.overlay.front().points[0]) >= distance(kMoved.overlay.back().points[0]) - 1e-3);
    }
}

RAWFRAME_TEST(AGizmosToolPartsAndItsLitPartAreDrawn) {
    Rig rig;
    const std::array<double, 3> kEye = {1e7, 1, -1e7};
    const std::array<double, 3> kAt = {1e7 + 4, -2, -1e7 - 10};
    // Rotate: three rings of their pieces, the one about Y lit: its
    // pieces wider than the others.
    rig.scene->showGizmo(GizmoMark{.at = kAt, .tool = GizmoTool::Rotate}, GizmoPart::RingY);
    const SceneFrame& kTurned = rig.frame({.eye = kEye, .fovY = kQuarter});
    RAWFRAME_EXPECT(kTurned.overlay.size() == 3 * view::kGizmoRingPieces && lines(kTurned) == kTurned.overlay.size());
    float widest = 0;
    for (const OverlayPiece& kPiece : kTurned.overlay) {
        widest = std::max(widest, kPiece.width);
    }
    const auto kLit = std::ranges::count_if(kTurned.overlay, [widest](const OverlayPiece& piece) {
        return piece.width == widest;
    });
    RAWFRAME_EXPECT(static_cast<std::size_t>(kLit) == view::kGizmoRingPieces);
    // A ring's half beyond the center faint.
    RAWFRAME_EXPECT(std::ranges::any_of(kTurned.overlay, [](const OverlayPiece& piece) {
        return piece.color[3] < 1;
    }));
    // Scale: three shafts, the cubes and the center box.
    rig.scene->showGizmo(GizmoMark{.at = kAt, .tool = GizmoTool::Scale});
    const SceneFrame& kScaled = rig.frame({.eye = kEye, .fovY = kQuarter});
    RAWFRAME_EXPECT(lines(kScaled) == 3 && kScaled.overlay.size() > 3);
    // No tool, and no mark, draw nothing.
    rig.scene->showGizmo(GizmoMark{.at = kAt, .tool = GizmoTool::None});
    RAWFRAME_EXPECT(rig.frame({.eye = kEye, .fovY = kQuarter}).overlay.empty());
    rig.scene->showGizmo(std::nullopt);
    RAWFRAME_EXPECT(rig.frame({.eye = kEye, .fovY = kQuarter}).overlay.empty());
}

// Each part is picked where it is drawn: a ray from the eye through the
// middle of each of its pieces, drawn lit, picks it, near and far, through
// a narrow lens and a wide one, for every tool.
RAWFRAME_TEST(EachPartIsPickedWhereItIsDrawn) {
    Rig rig;
    const std::array<double, 3> kAt = {3, 1, -4};
    // Aside and above, along no axis.
    const std::array<double, 3> kFrom = {0.48, 0.6, 0.64};
    std::size_t pieces = 0;
    std::size_t missed = 0;
    for (const double kDistance : {2.0, 20.0, 200.0}) {
        for (const double kDegrees : {30.0, 60.0, 100.0}) {
            const std::array<double, 3> kEye = {
                kAt[0] + (kFrom[0] * kDistance), kAt[1] + (kFrom[1] * kDistance), kAt[2] + (kFrom[2] * kDistance)};
            // Looking at the gizmo.
            const double kAcross = std::hypot(kFrom[0], kFrom[2]);
            const SceneCamera kCamera{.eye = kEye,
                                      .yaw = static_cast<float>(std::atan2(kFrom[0], kFrom[2])),
                                      .pitch = static_cast<float>(-std::atan2(kFrom[1], kAcross)),
                                      .fovY = static_cast<float>(kDegrees * std::numbers::pi / 180),
                                      .aspect = 1};
            const view::GizmoFrame kFrame{
                .at = kAt,
                .scale = view::gizmoScale(kAt, kEye, static_cast<double>(kCamera.fovY) * 180 / std::numbers::pi)};
            for (const GizmoTool kTool : {GizmoTool::Move, GizmoTool::Rotate, GizmoTool::Scale}) {
                for (auto part = static_cast<std::uint8_t>(GizmoPart::AxisX);
                     part <= static_cast<std::uint8_t>(GizmoPart::ScaleZ);
                     ++part) {
                    const auto kPart = static_cast<GizmoPart>(part);
                    if (!view::gizmoShows(kTool, kPart)) {
                        continue;
                    }
                    rig.scene->showGizmo(GizmoMark{.at = kAt, .tool = kTool}, kPart);
                    for (const OverlayPiece& kPiece : rig.frame(kCamera).overlay) {
                        // Its pieces are the lit color's, however shaded.
                        const float kRed = kPiece.color[0];
                        if (!(kRed > 0) || std::abs((kPiece.color[1] / kRed) - 0.78F) > 0.01F ||
                            std::abs((kPiece.color[2] / kRed) - 0.08F) > 0.01F) {
                            continue;
                        }
                        // A line's middle, a triangle's.
                        std::array<double, 3> middle{};
                        for (std::size_t axis = 0; axis < 3; ++axis) {
                            middle.at(axis) =
                                kPiece.width > 0
                                    ? (static_cast<double>(kPiece.points[0].at(axis)) + kPiece.points[1].at(axis)) / 2
                                    : (static_cast<double>(kPiece.points[0].at(axis)) + kPiece.points[1].at(axis) +
                                       kPiece.points[2].at(axis)) /
                                          3;
                        }
                        ++pieces;
                        const GizmoPart kPicked = view::gizmoPick(kTool, kFrame, kEye, middle);
                        if (kPicked != kPart) {
                            ++missed;
                            std::printf("at %g m through %g degrees, %s drawn, %s picked\n",
                                        kDistance,
                                        kDegrees,
                                        std::string{view::gizmoPartName(kPart)}.c_str(),
                                        std::string{view::gizmoPartName(kPicked)}.c_str());
                        }
                    }
                }
            }
        }
    }
    std::printf("%zu pieces drawn lit, %zu picked as another\n", pieces, missed);
    RAWFRAME_EXPECT(pieces > 0 && missed == 0);
}

// The ground's grid shown is asked of each frame from the next, and no
// longer once it is hidden; it adds no lines of the scene's own.
RAWFRAME_TEST(TheGroundsGridShownIsAskedOfEachFrame) {
    Rig rig;
    RAWFRAME_EXPECT(!rig.frame({.eye = {0, 2, 0}, .fovY = kQuarter}).ground);
    rig.scene->showGround(true);
    const SceneFrame& kShown = rig.frame({.eye = {0, 2, 0}, .fovY = kQuarter});
    RAWFRAME_EXPECT(kShown.ground && kShown.overlay.empty());
    rig.scene->showGround(false);
    RAWFRAME_EXPECT(!rig.frame({.eye = {0, 2, 0}, .fovY = kQuarter}).ground);
}
