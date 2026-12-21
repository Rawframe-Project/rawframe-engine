#include "rawframe/view/tooling.h"

#include <cmath>
#include <numbers>
#include <span>

namespace rawframe::view {

bool PreviewTooling::look(const std::optional<world_tooling::Look>& look) {
    if (!look.has_value()) {
        camera.look(std::nullopt);
        return true;
    }
    const std::optional<Perspective> kView =
        lookingAt(look->eye, look->target, static_cast<float>(look->fieldOfView * std::numbers::pi / 180));
    if (!kView.has_value()) {
        return false;
    }
    camera.look(kView);
    // Orbited about what it was told to look at.
    camera.aim(
        std::hypot(look->target[0] - look->eye[0], look->target[1] - look->eye[1], look->target[2] - look->eye[2]));
    return true;
}

bool PreviewTooling::mark(const std::optional<std::array<double, 3>>& at, std::uint8_t lit, std::uint8_t handles) {
    if (!at.has_value()) {
        camera.mark(std::nullopt);
        return true;
    }
    // The older mark's word, its axes Move's gizmo and its ring Rotate's,
    // until the tooling names the gizmo's tool and parts.
    const GizmoTool kTool = (handles & kMarkAxes) != 0   ? GizmoTool::Move
                            : (handles & kMarkRing) != 0 ? GizmoTool::Rotate
                                                         : GizmoTool::None;
    GizmoPart part = GizmoPart::None;
    if (lit >= static_cast<std::uint8_t>(MarkPart::X) && lit <= static_cast<std::uint8_t>(MarkPart::Z)) {
        part = static_cast<GizmoPart>(static_cast<std::uint8_t>(GizmoPart::AxisX) + lit - 1);
    } else if (lit == static_cast<std::uint8_t>(MarkPart::Ring)) {
        part = GizmoPart::RingY;
    }
    camera.mark(GizmoMark{.at = *at, .tool = kTool}, part);
    return true;
}

bool PreviewTooling::paths(const std::vector<std::vector<std::array<double, 3>>>& paths) {
    camera.showPaths(paths);
    return true;
}

bool PreviewTooling::outlines(
    const std::vector<std::pair<std::array<float, 3>, std::vector<std::array<double, 6>>>>& outlines) {
    std::vector<Outline> shown;
    for (const auto& [kColor, kBoxes] : outlines) {
        shown.push_back(Outline{.color = kColor, .boxes = kBoxes});
    }
    camera.showOutlines(std::move(shown));
    return true;
}

std::optional<world_tooling::Clicked> PreviewTooling::clicked() const {
    const std::optional<Ray>& kRay = camera.lastClick();
    const std::optional<Ray>& kPointing = camera.pointing();
    if (!kRay.has_value() && !kPointing.has_value() && camera.wheel() == 0 && camera.fly() == 0 &&
        camera.orbit() == std::array<double, 2>{} && camera.look() == std::array<double, 2>{} &&
        camera.flights() == 0) {
        return std::nullopt;
    }
    // A thousand metres along the press's direction: past anything a
    // scene an author edits holds.
    constexpr double kReach = 1000;
    world_tooling::Clicked made{.count = camera.clicks(),
                                .modifiers = camera.clickModifiers(),
                                .wheel = camera.wheel(),
                                .orbit = camera.orbit(),
                                .look = camera.look(),
                                .fly = camera.fly()};
    if (camera.flights() != 0 && camera.looking().has_value()) {
        made.flights = camera.flights();
        made.flownEye = camera.looking()->eye;
        made.flownTarget = pivotOf(*camera.looking(), camera.flight());
    }
    if (kRay.has_value()) {
        made.origin = kRay->origin;
        made.toward = {kRay->direction[0] * kReach, kRay->direction[1] * kReach, kRay->direction[2] * kReach};
    }
    if (kPointing.has_value()) {
        made.pointing = true;
        made.pointOrigin = kPointing->origin;
        made.pointToward = {
            kPointing->direction[0] * kReach, kPointing->direction[1] * kReach, kPointing->direction[2] * kReach};
    }
    made.calledOff = camera.calledOff();
    if (const std::optional<Ray>& kRelease = camera.lastRelease(); kRelease.has_value()) {
        made.released = camera.releases();
        made.releaseOrigin = kRelease->origin;
        made.releaseToward = {
            kRelease->direction[0] * kReach, kRelease->direction[1] * kReach, kRelease->direction[2] * kReach};
    }
    return made;
}

bool PreviewTooling::input(const std::vector<world_tooling::WindowInput>& events) {
    injection.inject(events);
    return true;
}

bool PreviewTooling::hide(const std::vector<std::uint32_t>& layers) {
    camera.hide(layers);
    return true;
}

bool PreviewTooling::hold(const std::optional<world_tooling::Held>& held) {
    if (!held.has_value()) {
        camera.hold(std::nullopt);
        return true;
    }
    camera.hold(HeldPose{.slot = held->slot, .generation = held->generation, .at = held->at, .turn = held->turn});
    return true;
}

bool PreviewTooling::split(const std::vector<world_tooling::Look>& others) {
    std::vector<Perspective> made;
    for (const world_tooling::Look& kOther : others) {
        const std::optional<Perspective> kView =
            lookingAt(kOther.eye, kOther.target, static_cast<float>(kOther.fieldOfView * std::numbers::pi / 180));
        if (!kView.has_value()) {
            return false;
        }
        made.push_back(*kView);
    }
    camera.split(std::move(made));
    return true;
}

bool PreviewTooling::overlay(const std::vector<std::string>& overlays) {
    std::uint8_t bits = 0;
    for (const std::string& kName : overlays) {
        const std::optional<Overlay> kOverlay = overlayNamed(kName);
        if (!kOverlay.has_value()) {
            return false;
        }
        bits |= static_cast<std::uint8_t>(*kOverlay);
    }
    camera.overlay(bits);
    return true;
}

bool PreviewTooling::viewMode(std::string_view mode) {
    const std::optional<ViewMode> kMode = viewModeNamed(mode);
    if (kMode.has_value()) {
        camera.show(*kMode);
    }
    return kMode.has_value();
}

std::optional<world_tooling::DrawnFrame> PreviewTooling::drawn(bool steps) const {
    // Asked, the frames' passes are timed from now on.
    camera.askTimes();
    // A frame with no scene in it (a 2D game's) has its passes' times and
    // no figures.
    if (camera.descriptions() == 0 && camera.passTimings().empty()) {
        return std::nullopt;
    }
    world_tooling::DrawnFrame made{.frames = camera.descriptions()};
    for (const FrameFigure& kFigure : camera.figures()) {
        made.figures.emplace_back(std::string{kFigure.name}, kFigure.value);
    }
    for (const PassTiming& kPass : camera.passTimings()) {
        made.passes.emplace_back(kPass.pass, kPass.nanoseconds);
    }
    for (const FrameStep& kStep : steps ? camera.steps() : std::span<const FrameStep>{}) {
        made.steps.push_back(world_tooling::DrawnStep{.pass = std::string{kStep.pass},
                                                      .mesh = kStep.mesh,
                                                      .material = kStep.material,
                                                      .instances = kStep.instances});
    }
    return made;
}

} // namespace rawframe::view
