#include "handles.h"

#include <cmath>
#include <optional>

namespace rawframe::authoring_session {

namespace {

double dot(const Point& a, const Point& b) noexcept {
    return (a[0] * b[0]) + (a[1] * b[1]) + (a[2] * b[2]);
}

/// How far along the line of `axis` through `mark` a ray points: the
/// line's point nearest the ray. None for a ray along the line, or one
/// that points farther than ten kilometers.
std::optional<double>
alongAxis(const Point& mark, std::size_t axis, const Point& origin, const Point& toward) noexcept {
    const Point kFrom = {origin[0] - mark[0], origin[1] - mark[1], origin[2] - mark[2]};
    const double kLength = dot(toward, toward);
    const double kAcross = toward[axis];
    const double kRayFrom = dot(toward, kFrom);
    const double kApart = kLength - (kAcross * kAcross);
    if (!(kLength > 0) || kApart <= 1e-12 * kLength) {
        return std::nullopt;
    }
    const double kLine = ((kLength * kFrom[axis]) - (kAcross * kRayFrom)) / kApart;
    if (!std::isfinite(kLine) || std::abs(kLine) > 1e4) {
        return std::nullopt;
    }
    return kLine;
}

/// Where a ray from `origin`, as far and which way as `toward`, meets the
/// level plane through `mark`, ahead within its reach; none where it does
/// not.
std::optional<Point> levelPoint(const Point& mark, const Point& origin, const Point& toward) noexcept {
    if (std::abs(toward[1]) <= 1e-12) {
        return std::nullopt;
    }
    const double kAlong = (mark[1] - origin[1]) / toward[1];
    if (!(kAlong > 0) || kAlong > 1) {
        return std::nullopt;
    }
    return Point{origin[0] + (kAlong * toward[0]), mark[1], origin[2] + (kAlong * toward[2])};
}

/// Whether a drag of `part` moves what the gizmo stands on (`movedRecord`).
bool drags(view::GizmoPart part) noexcept {
    return part == view::GizmoPart::AxisX || part == view::GizmoPart::AxisY || part == view::GizmoPart::AxisZ ||
           part == view::GizmoPart::RingY;
}

document::Value pointValue(const Point& point) {
    document::Value numbers = document::Value::array();
    for (const double kEach : point) {
        numbers.push(document::Value::real(kEach));
    }
    return numbers;
}

} // namespace

view::GizmoFrame gizmoFrameOf(const Point& mark, const Seen& seen) noexcept {
    return view::GizmoFrame{.at = mark, .scale = view::gizmoScale(mark, seen.eye, seen.fieldOfView)};
}

view::GizmoPart partUnder(
    const Point& mark, view::GizmoTool tool, const Seen& seen, const Point& origin, const Point& toward) noexcept {
    return view::gizmoPick(tool, gizmoFrameOf(mark, seen), origin, toward);
}

std::optional<Handle> grabbedHandle(
    const Point& mark, view::GizmoTool tool, const Seen& seen, const Point& origin, const Point& toward) noexcept {
    const view::GizmoFrame kFrame = gizmoFrameOf(mark, seen);
    const view::GizmoPart kPart = view::gizmoPick(tool, kFrame, origin, toward);
    if (!drags(kPart)) {
        return std::nullopt;
    }
    return Handle{.part = kPart, .frame = kFrame, .origin = origin, .toward = toward};
}

document::Value markRecord(const std::optional<Point>& at, view::GizmoTool tool, view::GizmoPart lit) {
    document::Value mark = document::Value::object();
    mark.add("kind", document::Value::string("tooling.mark"));
    mark.add("id", document::Value::integer(0));
    mark.add("at", at.has_value() ? pointValue(*at) : document::Value{});
    mark.add("tool", document::Value::string(std::string{view::gizmoToolName(tool)}));
    if (lit != view::GizmoPart::None) {
        mark.add("lit", document::Value::string(std::string{view::gizmoPartName(lit)}));
    }
    return mark;
}

document::Value movedRecord(const std::string& scene,
                            const std::string& source,
                            const Handle& grabbed,
                            const Point& origin,
                            const Point& toward) {
    document::Value moved = document::Value::object();
    moved.add("scene", document::Value::string(scene));
    moved.add("source", document::Value::string(source));
    const Point& kMark = grabbed.frame.at;
    if (grabbed.part == view::GizmoPart::AxisX || grabbed.part == view::GizmoPart::AxisY ||
        grabbed.part == view::GizmoPart::AxisZ) {
        const auto kAxis = static_cast<std::size_t>(grabbed.part) - static_cast<std::size_t>(view::GizmoPart::AxisX);
        const std::optional<double> kFrom = alongAxis(kMark, kAxis, grabbed.origin, grabbed.toward);
        const std::optional<double> kTo = alongAxis(kMark, kAxis, origin, toward);
        if (!kFrom.has_value() || !kTo.has_value()) {
            return document::Value{};
        }
        Point by{};
        by.at(kAxis) = *kTo - *kFrom;
        moved.add("how", document::Value::string(kAxis == 1 ? "height" : "move"));
        moved.add("by", pointValue(by));
        return moved;
    }
    if (grabbed.part != view::GizmoPart::RingY) {
        return document::Value{};
    }
    const std::optional<Point> kFrom = levelPoint(kMark, grabbed.origin, grabbed.toward);
    const std::optional<Point> kTo = levelPoint(kMark, origin, toward);
    if (!kFrom.has_value() || !kTo.has_value()) {
        return document::Value{};
    }
    moved.add("how", document::Value::string("turn"));
    moved.add("by", pointValue(Point{(*kTo)[0] - (*kFrom)[0], 0, (*kTo)[2] - (*kFrom)[2]}));
    moved.add("from", pointValue(*kFrom));
    moved.add("to", pointValue(*kTo));
    return moved;
}

} // namespace rawframe::authoring_session
