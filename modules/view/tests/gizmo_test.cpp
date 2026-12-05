// The gizmo's one definition: its parts and tools by their names, its size
// kept on the screen, its axes turned with it, and the part a ray picks,
// each shape where it is drawn, the kinds in their order, and a part
// along the sight or seen edge-on left out.

#include "rawframe/test/test.h"
#include "rawframe/view/gizmo.h"

#include <array>
#include <cmath>
#include <numbers>

using namespace rawframe;
using view::GizmoPart;
using view::GizmoTool;

namespace {

using Point = std::array<double, 3>;

bool near(double a, double b, double within = 1e-9) {
    return std::abs(a - b) <= within;
}

/// The part a ray from `eye` through `aimed` picks of `tool`'s gizmo.
GizmoPart picked(GizmoTool tool, const view::GizmoFrame& frame, const Point& eye, const Point& aimed) {
    return view::gizmoPick(tool, frame, eye, {aimed[0] - eye[0], aimed[1] - eye[1], aimed[2] - eye[2]});
}

} // namespace

RAWFRAME_TEST(AGizmosPartsAndToolsGoByTheirNames) {
    for (std::uint8_t at = 1; at <= static_cast<std::uint8_t>(GizmoPart::ScaleZ); ++at) {
        const auto kPart = static_cast<GizmoPart>(at);
        RAWFRAME_EXPECT(view::gizmoPartNamed(view::gizmoPartName(kPart)) == kPart);
    }
    RAWFRAME_EXPECT(view::gizmoPartName(GizmoPart::PlaneXZ) == "xz" &&
                    view::gizmoPartName(GizmoPart::RingY) == "ring_y");
    RAWFRAME_EXPECT(view::gizmoPartName(GizmoPart::None).empty());
    RAWFRAME_EXPECT(!view::gizmoPartNamed("").has_value() && !view::gizmoPartNamed("ring").has_value());
    for (const GizmoTool kTool : {GizmoTool::None, GizmoTool::Move, GizmoTool::Rotate, GizmoTool::Scale}) {
        RAWFRAME_EXPECT(view::gizmoToolNamed(view::gizmoToolName(kTool)) == kTool);
    }
    RAWFRAME_EXPECT(!view::gizmoToolNamed("axes").has_value());
}

RAWFRAME_TEST(AGizmoKeepsItsSizeOnTheScreen) {
    // Ten meters off through a quarter turn's field: the view is twenty
    // meters high there, and an axis a share of it.
    RAWFRAME_EXPECT(near(view::gizmoScale({0, 0, 0}, {0, 0, 10}, 90), 20 * view::kGizmoShare));
    RAWFRAME_EXPECT(near(view::gizmoScale({1, 2, 3}, {1, 2, 23}, 90), 2 * view::gizmoScale({0, 0, 0}, {0, 0, 10}, 90)));
    RAWFRAME_EXPECT(view::gizmoScale({0, 0, 0}, {0, 0, 10}, 0) == 0 &&
                    view::gizmoScale({0, 0, 0}, {0, 0, 10}, 180) == 0);
    RAWFRAME_EXPECT(view::gizmoScale({0, 0, 0}, {0, 0, 0}, 60) == 0);
}

RAWFRAME_TEST(AGizmosToolShowsItsOwnParts) {
    RAWFRAME_EXPECT(
        view::gizmoShows(GizmoTool::Move, GizmoPart::AxisX) && view::gizmoShows(GizmoTool::Move, GizmoPart::PlaneXY) &&
        view::gizmoShows(GizmoTool::Move, GizmoPart::Center) && !view::gizmoShows(GizmoTool::Move, GizmoPart::RingY));
    RAWFRAME_EXPECT(view::gizmoShows(GizmoTool::Rotate, GizmoPart::RingZ) &&
                    !view::gizmoShows(GizmoTool::Rotate, GizmoPart::Center));
    RAWFRAME_EXPECT(view::gizmoShows(GizmoTool::Scale, GizmoPart::ScaleY) &&
                    view::gizmoShows(GizmoTool::Scale, GizmoPart::Center) &&
                    !view::gizmoShows(GizmoTool::Scale, GizmoPart::AxisY));
    RAWFRAME_EXPECT(!view::gizmoShows(GizmoTool::None, GizmoPart::Center));
}

RAWFRAME_TEST(AGizmosAxesTurnWithIt) {
    const view::GizmoFrame kLevel{};
    const Point kX = view::gizmoAxis(GizmoPart::PlaneYZ, kLevel);
    RAWFRAME_EXPECT(kX[0] == 1 && kX[1] == 0 && kX[2] == 0);
    RAWFRAME_EXPECT(view::gizmoAxis(GizmoPart::RingY, kLevel)[1] == 1);
    const Point kNone = view::gizmoAxis(GizmoPart::Center, kLevel);
    RAWFRAME_EXPECT(kNone[0] == 0 && kNone[1] == 0 && kNone[2] == 0);
    // A quarter turn about Y takes X to -Z; a turn not a unit long is one.
    const double kHalf = std::sqrt(0.5);
    const view::GizmoFrame kTurned{.turn = {0, 2 * kHalf, 0, 2 * kHalf}};
    const Point kTurnedX = view::gizmoAxis(GizmoPart::ScaleX, kTurned);
    RAWFRAME_EXPECT(near(kTurnedX[0], 0) && near(kTurnedX[1], 0) && near(kTurnedX[2], -1));
    // A point along its X, two meters a unit, from its place.
    const view::GizmoFrame kPlaced{.at = {1, 2, 3}, .turn = kTurned.turn, .scale = 2};
    const Point kTip = view::gizmoPlace(kPlaced, {1, 0, 0});
    RAWFRAME_EXPECT(near(kTip[0], 1) && near(kTip[1], 2) && near(kTip[2], 1));
}

RAWFRAME_TEST(ARayPicksThePartItPassesWhereItIsDrawn) {
    // Two meters a unit, seen from ahead, a little right and above.
    const view::GizmoFrame kFrame{.at = {10, 1, -5}, .scale = 2};
    const Point kEye = {16, 6, 15};
    const auto kAt = [&kFrame](double x, double y, double z) {
        return Point{kFrame.at[0] + (2 * x), kFrame.at[1] + (2 * y), kFrame.at[2] + (2 * z)};
    };
    // Move: the X arrow's cone and shaft, the square between X and Y, the
    // center; nothing beside them, and nothing behind the eye.
    RAWFRAME_EXPECT(picked(GizmoTool::Move, kFrame, kEye, kAt(0.92, 0, 0)) == GizmoPart::AxisX);
    RAWFRAME_EXPECT(picked(GizmoTool::Move, kFrame, kEye, kAt(0.5, 0, 0)) == GizmoPart::AxisX);
    RAWFRAME_EXPECT(picked(GizmoTool::Move, kFrame, kEye, kAt(0, 0.6, 0)) == GizmoPart::AxisY);
    RAWFRAME_EXPECT(picked(GizmoTool::Move, kFrame, kEye, kAt(0.31, 0.31, 0)) == GizmoPart::PlaneXY);
    RAWFRAME_EXPECT(picked(GizmoTool::Move, kFrame, kEye, kAt(0.31, 0, 0.31)) == GizmoPart::PlaneXZ);
    RAWFRAME_EXPECT(picked(GizmoTool::Move, kFrame, kEye, kAt(0, 0, 0)) == GizmoPart::Center);
    RAWFRAME_EXPECT(picked(GizmoTool::Move, kFrame, kEye, kAt(0.7, 0.7, 0)) == GizmoPart::None);
    RAWFRAME_EXPECT(view::gizmoPick(GizmoTool::Move, kFrame, kEye, {6, 5, 20}) == GizmoPart::None);
    // Rotate: a ring where only it passes, and not its center.
    const double kOut = view::kGizmoRingRadius * std::sqrt(0.5);
    RAWFRAME_EXPECT(picked(GizmoTool::Rotate, kFrame, kEye, kAt(kOut, 0, kOut)) == GizmoPart::RingY);
    RAWFRAME_EXPECT(picked(GizmoTool::Rotate, kFrame, kEye, kAt(0, kOut, kOut)) == GizmoPart::RingX);
    RAWFRAME_EXPECT(picked(GizmoTool::Rotate, kFrame, kEye, kAt(kOut, kOut, 0)) == GizmoPart::RingZ);
    RAWFRAME_EXPECT(picked(GizmoTool::Rotate, kFrame, kEye, kAt(0, 0, 0)) == GizmoPart::None);
    // Scale: a cube, its shaft, the center; Move's square is not Scale's.
    RAWFRAME_EXPECT(picked(GizmoTool::Scale, kFrame, kEye, kAt(0.9, 0, 0)) == GizmoPart::ScaleX);
    RAWFRAME_EXPECT(picked(GizmoTool::Scale, kFrame, kEye, kAt(0, 0.5, 0)) == GizmoPart::ScaleY);
    RAWFRAME_EXPECT(picked(GizmoTool::Scale, kFrame, kEye, kAt(0, 0, 0)) == GizmoPart::Center);
    RAWFRAME_EXPECT(picked(GizmoTool::Scale, kFrame, kEye, kAt(0.31, 0.31, 0)) == GizmoPart::None);
    // None shows nothing to pick; a frame of no scale has nothing.
    RAWFRAME_EXPECT(picked(GizmoTool::None, kFrame, kEye, kAt(0, 0, 0)) == GizmoPart::None);
    RAWFRAME_EXPECT(picked(GizmoTool::Move, view::GizmoFrame{.scale = 0}, kEye, {0, 0, 0}) == GizmoPart::None);
}

RAWFRAME_TEST(AGizmoTurnedIsPickedAlongItsOwnAxes) {
    // A quarter turn about Y: Scale's X cube lies along -Z.
    const double kHalf = std::sqrt(0.5);
    const view::GizmoFrame kFrame{.at = {0, 0, 0}, .turn = {0, kHalf, 0, kHalf}, .scale = 1};
    const Point kEye = {8, 6, 3};
    RAWFRAME_EXPECT(picked(GizmoTool::Scale, kFrame, kEye, {0, 0, -0.9}) == GizmoPart::ScaleX);
    RAWFRAME_EXPECT(picked(GizmoTool::Scale, kFrame, kEye, {0.9, 0, 0}) == GizmoPart::ScaleZ);
}

RAWFRAME_TEST(APartAlongTheSightOrSeenEdgeOnIsLeftOut) {
    const view::GizmoFrame kFrame{.scale = 1};
    // Looking down Z: its arrow would cover the center, and is left out;
    // the square across Z faces the eye, the two along it are edge-on.
    const Point kAbove = {0, 0, 10};
    RAWFRAME_EXPECT(!view::gizmoSeen(GizmoPart::AxisZ, kFrame, {0, 0, -1}) &&
                    view::gizmoSeen(GizmoPart::AxisX, kFrame, {0, 0, -1}));
    RAWFRAME_EXPECT(view::gizmoSeen(GizmoPart::PlaneXY, kFrame, {0, 0, -1}) &&
                    !view::gizmoSeen(GizmoPart::PlaneXZ, kFrame, {0, 0, -1}) &&
                    !view::gizmoSeen(GizmoPart::PlaneYZ, kFrame, {0, 0, -1}));
    RAWFRAME_EXPECT(view::gizmoSeen(GizmoPart::Center, kFrame, {0, 0, -1}) &&
                    view::gizmoSeen(GizmoPart::RingZ, kFrame, {0, 0, -1}));
    RAWFRAME_EXPECT(picked(GizmoTool::Move, kFrame, kAbove, {0, 0, 0}) == GizmoPart::Center);
    RAWFRAME_EXPECT(picked(GizmoTool::Scale, kFrame, kAbove, {0, 0, 0}) == GizmoPart::Center);
    RAWFRAME_EXPECT(picked(GizmoTool::Move, kFrame, kAbove, {0.31, 0.31, 0}) == GizmoPart::PlaneXY);
}
