#include "gizmo.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <numbers>
#include <vector>

namespace rawframe::render_scene {

namespace {

using Point = std::array<double, 3>;
using Color = std::array<float, 4>;

/// The pieces a cone's round is made of.
constexpr std::size_t kConePieces = 16;

Point minus(const Point& a, const Point& b) noexcept {
    return {a[0] - b[0], a[1] - b[1], a[2] - b[2]};
}

Point plus(const Point& a, const Point& b) noexcept {
    return {a[0] + b[0], a[1] + b[1], a[2] + b[2]};
}

Point times(const Point& a, double by) noexcept {
    return {a[0] * by, a[1] * by, a[2] * by};
}

double dot(const Point& a, const Point& b) noexcept {
    return (a[0] * b[0]) + (a[1] * b[1]) + (a[2] * b[2]);
}

Point cross(const Point& a, const Point& b) noexcept {
    return {(a[1] * b[2]) - (a[2] * b[1]), (a[2] * b[0]) - (a[0] * b[2]), (a[0] * b[1]) - (a[1] * b[0])};
}

Point axisPoint(std::size_t axis, double at) noexcept {
    Point made{};
    made[axis] = at;
    return made;
}

/// A part's pieces, and how far it is from the eye, which orders it.
struct Part {
    double distance = 0;
    std::vector<OverlayPiece> pieces;
};

/// Makes a part's pieces from points in gizmo units.
class Builder {
public:
    Builder(const view::GizmoFrame& frame, const Point& eye) noexcept : frame_(frame), eye_(eye) {
    }

    [[nodiscard]] Point world(const Point& local) const noexcept {
        return view::gizmoPlace(frame_, local);
    }

    [[nodiscard]] double distance(const Point& local) const noexcept {
        const Point kApart = minus(world(local), eye_);
        return std::sqrt(dot(kApart, kApart));
    }

    [[nodiscard]] std::array<float, 3> aboutEye(const Point& local) const noexcept {
        const Point kApart = minus(world(local), eye_);
        return {static_cast<float>(kApart[0]), static_cast<float>(kApart[1]), static_cast<float>(kApart[2])};
    }

    void line(Part& part, const Point& from, const Point& to, const Color& color, float width) const {
        part.pieces.push_back(OverlayPiece{.points = {aboutEye(from), aboutEye(to), aboutEye(to)},
                                           .color = color,
                                           .width = width});
    }

    /// A face of a solid about `inside`, left out where it is turned from
    /// the eye, and shaded by how squarely it faces it.
    void face(Part& part, const std::array<Point, 3>& corners, const Point& inside, const Color& color) const {
        const Point kA = world(corners[0]);
        const Point kB = world(corners[1]);
        const Point kC = world(corners[2]);
        Point normal = cross(minus(kB, kA), minus(kC, kA));
        const Point kMiddle = times(plus(plus(kA, kB), kC), 1.0 / 3);
        if (dot(normal, minus(kMiddle, world(inside))) < 0) {
            normal = times(normal, -1);
        }
        const Point kToEye = minus(eye_, kMiddle);
        const double kLengths = std::sqrt(dot(normal, normal) * dot(kToEye, kToEye));
        if (!(kLengths > 0)) {
            return;
        }
        const double kFacing = dot(normal, kToEye) / kLengths;
        if (kFacing <= 0) {
            return;
        }
        const auto kShade = static_cast<float>(0.55 + (0.45 * kFacing));
        part.pieces.push_back(
            OverlayPiece{.points = {aboutEye(corners[0]), aboutEye(corners[1]), aboutEye(corners[2])},
                         .color = {color[0] * kShade, color[1] * kShade, color[2] * kShade, color[3]},
                         .width = 0});
    }

    /// A flat triangle, seen from either side and unshaded.
    void flat(Part& part, const std::array<Point, 3>& corners, const Color& color) const {
        part.pieces.push_back(
            OverlayPiece{.points = {aboutEye(corners[0]), aboutEye(corners[1]), aboutEye(corners[2])},
                         .color = color,
                         .width = 0});
    }

    /// A box `half` each way about `middle`, along the gizmo's axes.
    void box(Part& part, const Point& middle, double half, const Color& color) const {
        for (std::size_t axis = 0; axis < 3; ++axis) {
            const Point kU = axisPoint((axis + 1) % 3, half);
            const Point kV = axisPoint((axis + 2) % 3, half);
            for (const double kSide : {-half, half}) {
                const Point kOn = plus(middle, axisPoint(axis, kSide));
                const std::array<Point, 4> kCorners = {minus(minus(kOn, kU), kV),
                                                       minus(plus(kOn, kU), kV),
                                                       plus(plus(kOn, kU), kV),
                                                       plus(minus(kOn, kU), kV)};
                face(part, {kCorners[0], kCorners[1], kCorners[2]}, middle, color);
                face(part, {kCorners[0], kCorners[2], kCorners[3]}, middle, color);
            }
        }
    }

    /// A cone along `axis` from `kGizmoConeFrom` to one.
    void cone(Part& part, std::size_t axis, const Color& color) const {
        const std::size_t kU = (axis + 1) % 3;
        const std::size_t kV = (axis + 2) % 3;
        const Point kBase = axisPoint(axis, view::kGizmoConeFrom);
        const Point kTip = axisPoint(axis, 1);
        const Point kInside = axisPoint(axis, view::kGizmoConeFrom + ((1 - view::kGizmoConeFrom) / 4));
        const auto kRound = [&](std::size_t at) {
            const double kAngle = 2 * std::numbers::pi * static_cast<double>(at) / static_cast<double>(kConePieces);
            Point made = kBase;
            made[kU] += view::kGizmoConeRadius * std::cos(kAngle);
            made[kV] += view::kGizmoConeRadius * std::sin(kAngle);
            return made;
        };
        for (std::size_t at = 0; at < kConePieces; ++at) {
            face(part, {kRound(at), kRound(at + 1), kTip}, kInside, color);
            face(part, {kBase, kRound(at + 1), kRound(at)}, kInside, color);
        }
    }

private:
    view::GizmoFrame frame_;
    Point eye_;
};

Color opaque(const std::array<float, 3>& color, float alpha = 1) noexcept {
    return {color[0], color[1], color[2], alpha};
}

} // namespace

void addGizmo(SceneFrame& frame,
              const view::GizmoMark& mark,
              view::GizmoPart lit,
              const std::array<double, 3>& eye,
              float fovY) {
    const double kScale = view::gizmoScale(mark.at, eye, static_cast<double>(fovY) * 180 / std::numbers::pi);
    if (!(kScale > 0) || !std::isfinite(kScale)) {
        return;
    }
    const view::GizmoFrame kFrame{.at = mark.at, .turn = mark.turn, .scale = kScale};
    const Builder kMake(kFrame, eye);
    const Point kSight = minus(mark.at, eye);
    const auto kShown = [&](view::GizmoPart part) {
        return view::gizmoShows(mark.tool, part) && view::gizmoSeen(part, kFrame, kSight);
    };
    const auto kColorOf = [&](view::GizmoPart part, const std::array<float, 3>& own) {
        return part == lit ? kGizmoLitColor : own;
    };
    const auto kWidthOf = [&](view::GizmoPart part) {
        return part == lit ? kGizmoLitWidth : kGizmoLineWidth;
    };
    constexpr std::array<view::GizmoPart, 3> kArrows = {
        view::GizmoPart::AxisX, view::GizmoPart::AxisY, view::GizmoPart::AxisZ};
    constexpr std::array<view::GizmoPart, 3> kCubes = {
        view::GizmoPart::ScaleX, view::GizmoPart::ScaleY, view::GizmoPart::ScaleZ};
    constexpr std::array<view::GizmoPart, 3> kPlanes = {
        view::GizmoPart::PlaneYZ, view::GizmoPart::PlaneXZ, view::GizmoPart::PlaneXY};
    constexpr std::array<view::GizmoPart, 3> kRings = {
        view::GizmoPart::RingX, view::GizmoPart::RingY, view::GizmoPart::RingZ};
    std::vector<Part> parts;
    // The eye's side of the gizmo, which a ring's near half is on.
    const Point kToEye = minus(eye, mark.at);
    for (std::size_t axis = 0; axis < 3; ++axis) {
        if (kShown(kArrows[axis])) {
            const view::GizmoPart kPart = kArrows[axis];
            Part& arrow = parts.emplace_back(Part{.distance = kMake.distance(axisPoint(axis, 0.6)), .pieces = {}});
            const Color kColor = opaque(kColorOf(kPart, kGizmoAxisColors[axis]));
            kMake.line(arrow,
                       axisPoint(axis, view::kGizmoShaftFrom),
                       axisPoint(axis, view::kGizmoConeFrom),
                       kColor,
                       kWidthOf(kPart));
            kMake.cone(arrow, axis, kColor);
        }
        if (kShown(kCubes[axis])) {
            const view::GizmoPart kPart = kCubes[axis];
            Part& cube = parts.emplace_back(
                Part{.distance = kMake.distance(axisPoint(axis, view::kGizmoCubeAt)), .pieces = {}});
            const Color kColor = opaque(kColorOf(kPart, kGizmoAxisColors[axis]));
            kMake.line(cube,
                       axisPoint(axis, view::kGizmoShaftFrom),
                       axisPoint(axis, view::kGizmoCubeAt - view::kGizmoCubeHalf),
                       kColor,
                       kWidthOf(kPart));
            kMake.box(cube, axisPoint(axis, view::kGizmoCubeAt), view::kGizmoCubeHalf, kColor);
        }
        if (kShown(kPlanes[axis])) {
            // A square on the two other axes, the color of the axis it is
            // across, filled faintly and edged.
            const view::GizmoPart kPart = kPlanes[axis];
            const std::size_t kU = (axis + 1) % 3;
            const std::size_t kV = (axis + 2) % 3;
            const auto kCorner = [&](double u, double v) {
                Point made{};
                made[kU] = u;
                made[kV] = v;
                return made;
            };
            const std::array<Point, 4> kCorners = {kCorner(view::kGizmoPlaneFrom, view::kGizmoPlaneFrom),
                                                   kCorner(view::kGizmoPlaneTo, view::kGizmoPlaneFrom),
                                                   kCorner(view::kGizmoPlaneTo, view::kGizmoPlaneTo),
                                                   kCorner(view::kGizmoPlaneFrom, view::kGizmoPlaneTo)};
            const double kMiddle = (view::kGizmoPlaneFrom + view::kGizmoPlaneTo) / 2;
            Part& square =
                parts.emplace_back(Part{.distance = kMake.distance(kCorner(kMiddle, kMiddle)), .pieces = {}});
            const std::array<float, 3> kColor = kColorOf(kPart, kGizmoAxisColors[axis]);
            const float kFill = kPart == lit ? 2 * kGizmoSquareAlpha : kGizmoSquareAlpha;
            kMake.flat(square, {kCorners[0], kCorners[1], kCorners[2]}, opaque(kColor, kFill));
            kMake.flat(square, {kCorners[0], kCorners[2], kCorners[3]}, opaque(kColor, kFill));
            for (std::size_t at = 0; at < kCorners.size(); ++at) {
                kMake.line(square, kCorners[at], kCorners[(at + 1) % kCorners.size()], opaque(kColor), kGizmoEdgeWidth);
            }
        }
        if (kShown(kRings[axis])) {
            // Its half beyond the center faint and drawn first, under
            // everything; its near half over the gizmo's middle.
            const view::GizmoPart kPart = kRings[axis];
            const std::size_t kU = (axis + 1) % 3;
            const std::size_t kV = (axis + 2) % 3;
            const auto kOn = [&](std::size_t at) {
                const double kAngle =
                    2 * std::numbers::pi * static_cast<double>(at) / static_cast<double>(view::kGizmoRingPieces);
                Point made{};
                made[kU] = view::kGizmoRingRadius * std::cos(kAngle);
                made[kV] = view::kGizmoRingRadius * std::sin(kAngle);
                return made;
            };
            const double kFar = kMake.distance({0, 0, 0}) + (2 * kScale);
            Part& far = parts.emplace_back(Part{.distance = kFar, .pieces = {}});
            Part near{.distance = kMake.distance({0, 0, 0}), .pieces = {}};
            const std::array<float, 3> kColor = kColorOf(kPart, kGizmoAxisColors[axis]);
            for (std::size_t at = 0; at < view::kGizmoRingPieces; ++at) {
                const Point kMiddle = times(plus(kOn(at), kOn(at + 1)), 0.5);
                const bool kBeyond = dot(minus(kMake.world(kMiddle), mark.at), kToEye) < 0;
                kMake.line(kBeyond ? far : near,
                           kOn(at),
                           kOn(at + 1),
                           opaque(kColor, kBeyond ? kGizmoFarRing : 1),
                           kWidthOf(kPart));
            }
            parts.push_back(std::move(near));
        }
    }
    if (kShown(view::GizmoPart::Center)) {
        Part& center = parts.emplace_back(Part{.distance = kMake.distance({0, 0, 0}), .pieces = {}});
        kMake.box(center,
                  {0, 0, 0},
                  view::kGizmoCenterHalf,
                  opaque(kColorOf(view::GizmoPart::Center, kGizmoCenterColor)));
    }
    // Farthest first, each drawn over those behind it.
    std::ranges::stable_sort(parts, [](const Part& a, const Part& b) {
        return a.distance > b.distance;
    });
    for (const Part& kPart : parts) {
        for (const OverlayPiece& kPiece : kPart.pieces) {
            if (frame.overlay.size() >= kMostOverlayPieces) {
                return;
            }
            frame.overlay.push_back(kPiece);
        }
    }
}

} // namespace rawframe::render_scene
