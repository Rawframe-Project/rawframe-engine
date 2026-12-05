#include "rawframe/view/gizmo.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>

namespace rawframe::view {

namespace {

using Point = std::array<double, 3>;

constexpr std::array<std::string_view, 14> kPartNames = {
    "", "x", "y", "z", "yz", "xz", "xy", "center", "ring_x", "ring_y", "ring_z", "scale_x", "scale_y", "scale_z"};
constexpr std::array<std::string_view, 4> kToolNames = {"none", "move", "rotate", "scale"};

Point minus(const Point& a, const Point& b) noexcept {
    return {a[0] - b[0], a[1] - b[1], a[2] - b[2]};
}

double dot(const Point& a, const Point& b) noexcept {
    return (a[0] * b[0]) + (a[1] * b[1]) + (a[2] * b[2]);
}

Point cross(const Point& a, const Point& b) noexcept {
    return {(a[1] * b[2]) - (a[2] * b[1]), (a[2] * b[0]) - (a[0] * b[2]), (a[0] * b[1]) - (a[1] * b[0])};
}

/// `v` turned by the unit quaternion `q` (x, y, z, w): v + 2w(u x v) +
/// 2u x (u x v), u its vector part.
Point turned(const std::array<double, 4>& q, const Point& v) noexcept {
    const Point kU = {q[0], q[1], q[2]};
    const Point kT = cross(kU, v);
    const Point kTwice = {2 * kT[0], 2 * kT[1], 2 * kT[2]};
    const Point kOuter = cross(kU, kTwice);
    return {v[0] + (q[3] * kTwice[0]) + kOuter[0],
            v[1] + (q[3] * kTwice[1]) + kOuter[1],
            v[2] + (q[3] * kTwice[2]) + kOuter[2]};
}

/// `q` made a unit, identity for one of no length.
std::array<double, 4> unit(const std::array<double, 4>& q) noexcept {
    const double kLength = std::sqrt((q[0] * q[0]) + (q[1] * q[1]) + (q[2] * q[2]) + (q[3] * q[3]));
    if (!(kLength > 0) || !std::isfinite(kLength)) {
        return {0, 0, 0, 1};
    }
    return {q[0] / kLength, q[1] / kLength, q[2] / kLength, q[3] / kLength};
}

/// The axis (0 to 2) a part belongs to, none for the center and none.
std::optional<std::size_t> axisOf(GizmoPart part) noexcept {
    switch (part) {
    case GizmoPart::AxisX:
    case GizmoPart::PlaneYZ:
    case GizmoPart::RingX:
    case GizmoPart::ScaleX:
        return 0;
    case GizmoPart::AxisY:
    case GizmoPart::PlaneXZ:
    case GizmoPart::RingY:
    case GizmoPart::ScaleY:
        return 1;
    case GizmoPart::AxisZ:
    case GizmoPart::PlaneXY:
    case GizmoPart::RingZ:
    case GizmoPart::ScaleZ:
        return 2;
    default:
        return std::nullopt;
    }
}

Point unitAxis(std::size_t axis) noexcept {
    Point made{};
    made[axis] = 1;
    return made;
}

/// A ray in gizmo units: from `from`, along `along` a unit long.
struct Ray {
    Point from{};
    Point along{};
};

/// How far a ray passes from the piece `a` to `b`, its nearest point
/// ahead of its start.
double passes(const Ray& ray, const Point& a, const Point& b) noexcept {
    const Point kPiece = minus(b, a);
    const Point kFrom = minus(ray.from, a);
    const double kPieceLength = dot(kPiece, kPiece);
    const double kAcross = dot(ray.along, kPiece);
    const double kRayFrom = dot(ray.along, kFrom);
    const double kPieceFrom = dot(kPiece, kFrom);
    const auto kOnPiece = [&](double share) {
        return Point{a[0] + (share * kPiece[0]), a[1] + (share * kPiece[1]), a[2] + (share * kPiece[2])};
    };
    // The piece's share at the nearest points, held to the piece; the
    // ray's there, held ahead of its start; and, where that held it, the
    // piece's nearest its start.
    const double kApart = kPieceLength - (kAcross * kAcross);
    double share = kApart > 1e-12 * kPieceLength ? (kPieceFrom - (kAcross * kRayFrom)) / kApart : 0;
    share = std::clamp(share, 0.0, 1.0);
    double ahead = dot(ray.along, minus(kOnPiece(share), ray.from));
    if (ahead < 0) {
        ahead = 0;
        share = kPieceLength > 0 ? std::clamp(kPieceFrom / kPieceLength, 0.0, 1.0) : 0;
    }
    const Point kGap = minus(Point{ray.from[0] + (ahead * ray.along[0]),
                                   ray.from[1] + (ahead * ray.along[1]),
                                   ray.from[2] + (ahead * ray.along[2])},
                             kOnPiece(share));
    return std::sqrt(dot(kGap, kGap));
}

/// How far a ray passes from a box `half` each way about `middle`: nought
/// where it goes through it, else how far its point nearest the middle
/// lies outside it; infinite where that point is behind it.
double passesBox(const Ray& ray, const Point& middle, double half) noexcept {
    // Through it: the slabs' intervals overlap ahead of the start.
    double enter = 0;
    double leave = std::numeric_limits<double>::infinity();
    for (std::size_t axis = 0; axis < 3; ++axis) {
        const double kLow = middle[axis] - half - ray.from[axis];
        const double kHigh = middle[axis] + half - ray.from[axis];
        if (std::abs(ray.along[axis]) < 1e-12) {
            if (kLow > 0 || kHigh < 0) {
                leave = -1;
            }
            continue;
        }
        const double kA = kLow / ray.along[axis];
        const double kB = kHigh / ray.along[axis];
        enter = std::max(enter, std::min(kA, kB));
        leave = std::min(leave, std::max(kA, kB));
    }
    if (enter <= leave) {
        return 0;
    }
    const double kAhead = dot(minus(middle, ray.from), ray.along);
    if (kAhead < 0) {
        return std::numeric_limits<double>::infinity();
    }
    double outside = 0;
    for (std::size_t axis = 0; axis < 3; ++axis) {
        const double kGap = std::abs(ray.from[axis] + (kAhead * ray.along[axis]) - middle[axis]) - half;
        outside += kGap > 0 ? kGap * kGap : 0;
    }
    return std::sqrt(outside);
}

/// How far a ray passes from a plane's square, across `axis`: nought where
/// it crosses the plane in it, else how far that crossing lies from it;
/// infinite where it crosses behind its start or runs along the plane.
double passesSquare(const Ray& ray, std::size_t axis) noexcept {
    if (std::abs(ray.along[axis]) < 1e-9) {
        return std::numeric_limits<double>::infinity();
    }
    const double kAhead = -ray.from[axis] / ray.along[axis];
    if (kAhead < 0) {
        return std::numeric_limits<double>::infinity();
    }
    double outside = 0;
    for (std::size_t other = 0; other < 3; ++other) {
        if (other == axis) {
            continue;
        }
        const double kAt = ray.from[other] + (kAhead * ray.along[other]);
        const double kGap = std::max(kGizmoPlaneFrom - kAt, kAt - kGizmoPlaneTo);
        outside += kGap > 0 ? kGap * kGap : 0;
    }
    return std::sqrt(outside);
}

/// How far a ray passes from the ring across `axis`, piece by piece as it
/// is drawn.
double passesRing(const Ray& ray, std::size_t axis) noexcept {
    const std::size_t kU = (axis + 1) % 3;
    const std::size_t kV = (axis + 2) % 3;
    const auto kOn = [&](std::size_t piece) {
        const double kAngle = 2 * std::numbers::pi * static_cast<double>(piece) / static_cast<double>(kGizmoRingPieces);
        Point made{};
        made[kU] = kGizmoRingRadius * std::cos(kAngle);
        made[kV] = kGizmoRingRadius * std::sin(kAngle);
        return made;
    };
    double nearest = std::numeric_limits<double>::infinity();
    for (std::size_t piece = 0; piece < kGizmoRingPieces; ++piece) {
        nearest = std::min(nearest, passes(ray, kOn(piece), kOn(piece + 1)));
    }
    return nearest;
}

} // namespace

std::string_view gizmoPartName(GizmoPart part) noexcept {
    const auto kAt = static_cast<std::size_t>(part);
    return kAt < kPartNames.size() ? kPartNames[kAt] : "";
}

std::optional<GizmoPart> gizmoPartNamed(std::string_view name) noexcept {
    const auto kFound = std::ranges::find(kPartNames, name);
    if (name.empty() || kFound == kPartNames.end()) {
        return std::nullopt;
    }
    return static_cast<GizmoPart>(kFound - kPartNames.begin());
}

std::string_view gizmoToolName(GizmoTool tool) noexcept {
    const auto kAt = static_cast<std::size_t>(tool);
    return kAt < kToolNames.size() ? kToolNames[kAt] : "";
}

std::optional<GizmoTool> gizmoToolNamed(std::string_view name) noexcept {
    const auto kFound = std::ranges::find(kToolNames, name);
    if (kFound == kToolNames.end()) {
        return std::nullopt;
    }
    return static_cast<GizmoTool>(kFound - kToolNames.begin());
}

double gizmoScale(const std::array<double, 3>& at, const std::array<double, 3>& eye, double fieldOfView) noexcept {
    if (!(fieldOfView > 0) || !(fieldOfView < 180)) {
        return 0;
    }
    const Point kApart = minus(at, eye);
    const double kDistance = std::sqrt(dot(kApart, kApart));
    if (!std::isfinite(kDistance)) {
        return 0;
    }
    return kDistance * 2 * std::tan(fieldOfView * std::numbers::pi / 360) * kGizmoShare;
}

bool gizmoShows(GizmoTool tool, GizmoPart part) noexcept {
    switch (tool) {
    case GizmoTool::Move:
        return part >= GizmoPart::AxisX && part <= GizmoPart::Center;
    case GizmoTool::Rotate:
        return part >= GizmoPart::RingX && part <= GizmoPart::RingZ;
    case GizmoTool::Scale:
        return part == GizmoPart::Center || (part >= GizmoPart::ScaleX && part <= GizmoPart::ScaleZ);
    default:
        return false;
    }
}

std::array<double, 3> gizmoAxis(GizmoPart part, const GizmoFrame& frame) noexcept {
    const std::optional<std::size_t> kAxis = axisOf(part);
    if (!kAxis.has_value()) {
        return {0, 0, 0};
    }
    return turned(unit(frame.turn), unitAxis(*kAxis));
}

std::array<double, 3> gizmoPlace(const GizmoFrame& frame, const std::array<double, 3>& local) noexcept {
    const Point kTurned = turned(unit(frame.turn), local);
    return {frame.at[0] + (frame.scale * kTurned[0]),
            frame.at[1] + (frame.scale * kTurned[1]),
            frame.at[2] + (frame.scale * kTurned[2])};
}

bool gizmoSeen(GizmoPart part, const GizmoFrame& frame, const std::array<double, 3>& sight) noexcept {
    const double kLength = std::sqrt(dot(sight, sight));
    const Point kAxis = gizmoAxis(part, frame);
    if (!(kLength > 0) || !std::isfinite(kLength) || dot(kAxis, kAxis) == 0) {
        return true;
    }
    const double kAlong = std::abs(dot(kAxis, sight)) / kLength;
    switch (part) {
    case GizmoPart::AxisX:
    case GizmoPart::AxisY:
    case GizmoPart::AxisZ:
    case GizmoPart::ScaleX:
    case GizmoPart::ScaleY:
    case GizmoPart::ScaleZ:
        return kAlong < kGizmoAlongSight;
    case GizmoPart::PlaneYZ:
    case GizmoPart::PlaneXZ:
    case GizmoPart::PlaneXY:
        return kAlong > kGizmoEdgeOn;
    default:
        return true;
    }
}

GizmoPart gizmoPick(GizmoTool tool,
                    const GizmoFrame& frame,
                    const std::array<double, 3>& origin,
                    const std::array<double, 3>& toward) noexcept {
    const double kLength = std::sqrt(dot(toward, toward));
    if (!(frame.scale > 0) || !std::isfinite(frame.scale) || !(kLength > 0) || !std::isfinite(kLength)) {
        return GizmoPart::None;
    }
    // The ray in gizmo units: from the gizmo's center, along its axes.
    const std::array<double, 4> kTurn = unit(frame.turn);
    const std::array<double, 4> kBack = {-kTurn[0], -kTurn[1], -kTurn[2], kTurn[3]};
    const Point kFrom = turned(kBack, minus(origin, frame.at));
    const Point kAlong = turned(kBack, toward);
    const Ray kRay{.from = {kFrom[0] / frame.scale, kFrom[1] / frame.scale, kFrom[2] / frame.scale},
                   .along = {kAlong[0] / kLength, kAlong[1] / kLength, kAlong[2] / kLength}};
    // Each kind in its order, the nearest of the first any is near.
    struct Near {
        GizmoPart part = GizmoPart::None;
        double by = std::numeric_limits<double>::infinity();
    };
    std::array<Near, 5> kinds{};
    const Point kSight = minus(frame.at, origin);
    const auto kOffer = [&](std::size_t kind, GizmoPart part, double by) {
        if (gizmoShows(tool, part) && by <= kGizmoReach && by < kinds[kind].by && gizmoSeen(part, frame, kSight)) {
            kinds[kind] = Near{.part = part, .by = by};
        }
    };
    constexpr std::array<GizmoPart, 3> kArrows = {GizmoPart::AxisX, GizmoPart::AxisY, GizmoPart::AxisZ};
    constexpr std::array<GizmoPart, 3> kCubes = {GizmoPart::ScaleX, GizmoPart::ScaleY, GizmoPart::ScaleZ};
    constexpr std::array<GizmoPart, 3> kPlanes = {GizmoPart::PlaneYZ, GizmoPart::PlaneXZ, GizmoPart::PlaneXY};
    constexpr std::array<GizmoPart, 3> kRings = {GizmoPart::RingX, GizmoPart::RingY, GizmoPart::RingZ};
    for (std::size_t axis = 0; axis < 3; ++axis) {
        const Point kAxis = unitAxis(axis);
        const auto kAlongAxis = [&kAxis](double at) {
            return Point{kAxis[0] * at, kAxis[1] * at, kAxis[2] * at};
        };
        // A cone, as its axis less its radius; a cube.
        kOffer(0,
               kArrows[axis],
               std::max(passes(kRay, kAlongAxis(kGizmoConeFrom), kAlongAxis(1)) - kGizmoConeRadius, 0.0));
        kOffer(0, kCubes[axis], passesBox(kRay, kAlongAxis(kGizmoCubeAt), kGizmoCubeHalf));
        kOffer(1, kPlanes[axis], passesSquare(kRay, axis));
        kOffer(3, kArrows[axis], passes(kRay, kAlongAxis(kGizmoShaftFrom), kAlongAxis(kGizmoConeFrom)));
        kOffer(3, kCubes[axis], passes(kRay, kAlongAxis(kGizmoShaftFrom), kAlongAxis(kGizmoCubeAt - kGizmoCubeHalf)));
        kOffer(4, kRings[axis], passesRing(kRay, axis));
    }
    kOffer(2, GizmoPart::Center, passesBox(kRay, Point{0, 0, 0}, kGizmoCenterHalf));
    for (const Near& kKind : kinds) {
        if (kKind.part != GizmoPart::None) {
            return kKind.part;
        }
    }
    return GizmoPart::None;
}

} // namespace rawframe::view

namespace rawframe::view {

namespace {

/// `ray` with `toward` a unit long; none for one of no length or not
/// finite.
std::optional<GizmoRay> unitRay(const GizmoRay& ray) noexcept {
    const double kLength = std::sqrt(dot(ray.toward, ray.toward));
    if (!(kLength > 0) || !std::isfinite(kLength) || !std::isfinite(dot(ray.from, ray.from))) {
        return std::nullopt;
    }
    return GizmoRay{.from = ray.from,
                    .toward = {ray.toward[0] / kLength, ray.toward[1] / kLength, ray.toward[2] / kLength}};
}

/// How far along the line through `at` along the unit `axis` its point
/// nearest `ray` lies; none where the two run along each other, or where
/// the ray's nearest point is behind its start.
std::optional<double> alongLine(const Point& at, const Point& axis, const GizmoRay& ray) noexcept {
    const Point kApartFrom = minus(at, ray.from);
    const double kAcross = dot(axis, ray.toward);
    const double kApart = 1 - (kAcross * kAcross);
    if (!(kApart > 1e-9)) {
        return std::nullopt;
    }
    const double kOnAxis = dot(axis, kApartFrom);
    const double kOnRay = dot(ray.toward, kApartFrom);
    if ((kOnRay - (kAcross * kOnAxis)) / kApart < 0) {
        return std::nullopt;
    }
    return ((kAcross * kOnRay) - kOnAxis) / kApart;
}

/// Where `ray` crosses the plane through `at` across the unit `normal`;
/// none where it runs along the plane or crosses it behind its start.
std::optional<Point> crossing(const Point& at, const Point& normal, const GizmoRay& ray) noexcept {
    const double kAcross = dot(normal, ray.toward);
    if (std::abs(kAcross) < 1e-9) {
        return std::nullopt;
    }
    const double kAhead = dot(normal, minus(at, ray.from)) / kAcross;
    if (kAhead < 0) {
        return std::nullopt;
    }
    return Point{ray.from[0] + (kAhead * ray.toward[0]),
                 ray.from[1] + (kAhead * ray.toward[1]),
                 ray.from[2] + (kAhead * ray.toward[2])};
}

Point scaled(const Point& v, double by) noexcept {
    return {v[0] * by, v[1] * by, v[2] * by};
}

} // namespace

std::optional<GizmoDragged> gizmoDrag(
    GizmoTool tool, GizmoPart part, const GizmoFrame& frame, const GizmoRay& pressed, const GizmoRay& now) noexcept {
    const std::optional<GizmoRay> kPressed = unitRay(pressed);
    const std::optional<GizmoRay> kNow = unitRay(now);
    if (!gizmoShows(tool, part) || !(frame.scale > 0) || !std::isfinite(frame.scale) ||
        !std::isfinite(dot(frame.at, frame.at)) || !kPressed.has_value() || !kNow.has_value()) {
        return std::nullopt;
    }
    const Point kAxis = gizmoAxis(part, frame);
    // Nearer the center than a millionth of a gizmo unit, a ring's angle
    // or a cube's ratio has no answer.
    const double kLeast = 1e-6 * frame.scale;
    GizmoDragged dragged;
    switch (part) {
    case GizmoPart::AxisX:
    case GizmoPart::AxisY:
    case GizmoPart::AxisZ: {
        const std::optional<double> kFrom = alongLine(frame.at, kAxis, *kPressed);
        const std::optional<double> kTo = alongLine(frame.at, kAxis, *kNow);
        if (!kFrom.has_value() || !kTo.has_value()) {
            return std::nullopt;
        }
        dragged.by = scaled(kAxis, *kTo - *kFrom);
        return dragged;
    }
    case GizmoPart::PlaneYZ:
    case GizmoPart::PlaneXZ:
    case GizmoPart::PlaneXY: {
        const std::optional<Point> kFrom = crossing(frame.at, kAxis, *kPressed);
        const std::optional<Point> kTo = crossing(frame.at, kAxis, *kNow);
        if (!kFrom.has_value() || !kTo.has_value()) {
            return std::nullopt;
        }
        dragged.by = minus(*kTo, *kFrom);
        return dragged;
    }
    case GizmoPart::Center: {
        // The plane facing the view as it was pressed, kept for the drag.
        const std::optional<Point> kFrom = crossing(frame.at, kPressed->toward, *kPressed);
        const std::optional<Point> kTo = crossing(frame.at, kPressed->toward, *kNow);
        if (!kFrom.has_value() || !kTo.has_value()) {
            return std::nullopt;
        }
        const Point kBy = minus(*kTo, *kFrom);
        if (tool == GizmoTool::Move) {
            dragged.by = kBy;
            return dragged;
        }
        // The view's right: across its sight and the World's up, or, seen
        // straight up or down, the up a view turned that far has.
        Point right = cross(kPressed->toward, Point{0, 1, 0});
        if (dot(right, right) < 1e-12) {
            right = cross(kPressed->toward, Point{0, 0, kPressed->toward[1] > 0 ? 1.0 : -1.0});
        }
        const double kRight = dot(kBy, right) / std::sqrt(dot(right, right)) / frame.scale;
        const double kFactor = std::pow(kGizmoScaleByUnit, kRight);
        if (!(kFactor > 0) || !std::isfinite(kFactor)) {
            return std::nullopt;
        }
        dragged.scale = {kFactor, kFactor, kFactor};
        return dragged;
    }
    case GizmoPart::RingX:
    case GizmoPart::RingY:
    case GizmoPart::RingZ: {
        const std::optional<Point> kFrom = crossing(frame.at, kAxis, *kPressed);
        const std::optional<Point> kTo = crossing(frame.at, kAxis, *kNow);
        if (!kFrom.has_value() || !kTo.has_value()) {
            return std::nullopt;
        }
        const Point kWas = minus(*kFrom, frame.at);
        const Point kIs = minus(*kTo, frame.at);
        if (!(std::sqrt(dot(kWas, kWas)) > kLeast) || !(std::sqrt(dot(kIs, kIs)) > kLeast)) {
            return std::nullopt;
        }
        const double kHalf = std::atan2(dot(kAxis, cross(kWas, kIs)), dot(kWas, kIs)) / 2;
        const double kSine = std::sin(kHalf);
        dragged.turn = {kAxis[0] * kSine, kAxis[1] * kSine, kAxis[2] * kSine, std::cos(kHalf)};
        return dragged;
    }
    case GizmoPart::ScaleX:
    case GizmoPart::ScaleY:
    case GizmoPart::ScaleZ: {
        const std::optional<double> kFrom = alongLine(frame.at, kAxis, *kPressed);
        const std::optional<double> kTo = alongLine(frame.at, kAxis, *kNow);
        if (!kFrom.has_value() || !kTo.has_value() || !(std::abs(*kFrom) > kLeast)) {
            return std::nullopt;
        }
        const double kFactor = *kTo / *kFrom;
        if (!(kFactor > 0) || !std::isfinite(kFactor)) {
            return std::nullopt;
        }
        dragged.scale[axisOf(part).value_or(0)] = kFactor;
        return dragged;
    }
    default:
        return std::nullopt;
    }
}

} // namespace rawframe::view
