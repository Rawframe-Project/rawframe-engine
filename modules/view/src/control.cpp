#include "rawframe/view/control.h"

namespace rawframe::view {

namespace {

using Input = world_tooling::WindowInput;

constexpr std::uint8_t kLeft = 0;
constexpr std::uint8_t kRight = 1;
constexpr std::uint8_t kMiddle = 2;
constexpr std::uint16_t kShift = 1;
constexpr std::uint16_t kAlt = 4;
// HID's usages of the keys that fly, and of the two Shift keys.
constexpr std::uint16_t kW = 0x1A;
constexpr std::uint16_t kA = 0x04;
constexpr std::uint16_t kS = 0x16;
constexpr std::uint16_t kD = 0x07;
constexpr std::uint16_t kQ = 0x14;
constexpr std::uint16_t kE = 0x08;
constexpr std::uint16_t kLeftShift = 0xE1;
constexpr std::uint16_t kRightShift = 0xE5;

} // namespace

std::optional<Ray> previewRayAt(const PreviewCamera& camera, ViewSize size, float x, float y) noexcept {
    if (!camera.looking().has_value()) {
        return std::nullopt;
    }
    const Region kRegion = previewRegion(camera.others().size() + 1, 0);
    const float kLeftEdge = kRegion.left * size.width;
    const float kTop = kRegion.top * size.height;
    const ViewSize kSize{.width = kRegion.width * size.width, .height = kRegion.height * size.height};
    if (x < kLeftEdge || y < kTop || x >= kLeftEdge + kSize.width || y >= kTop + kSize.height) {
        return std::nullopt;
    }
    const auto kRay = pointToRay(*camera.looking(), kSize, x - kLeftEdge, y - kTop);
    return kRay.has_value() ? std::optional<Ray>{*kRay} : std::nullopt;
}

bool PreviewControl::take(PreviewCamera& camera, const Input& input, ViewSize size) {
    // Gone from the view, it points at nothing, looking or not.
    if (input.kind == Input::Kind::Leave) {
        camera.pointed(std::nullopt);
        letGo(camera);
    }
    if (!camera.looking().has_value()) {
        orbiting_.reset();
        return false;
    }
    // A flown preview's input is its camera's alone.
    if (flying_ && flight(camera, input)) {
        return true;
    }
    // Where an author clicked, as a ray, and where the press was let go,
    // for a drag.
    if (input.kind == Input::Kind::Press && input.button == kLeft) {
        if (const auto kRay = previewRayAt(camera, size, input.x, input.y); kRay.has_value()) {
            camera.clicked(*kRay, input.modifiers);
        }
    } else if (input.kind == Input::Kind::Release && input.button == kLeft) {
        if (const auto kRay = previewRayAt(camera, size, input.x, input.y); kRay.has_value()) {
            camera.released(*kRay);
        } else {
            // Let go outside the view: no place to move or choose to.
            camera.callOff();
        }
    }
    move(camera, input);
    // Where it points, so the handle under it is drawn lit.
    if (input.kind == Input::Kind::Move) {
        camera.pointed(previewRayAt(camera, size, input.x, input.y));
    }
    return false;
}

void PreviewControl::letGo(PreviewCamera& camera) noexcept {
    camera.callOff();
    turning_.reset();
    panning_.reset();
    altOrbiting_.reset();
    orbiting_.reset();
    modifiers_ = 0;
    // What the drags have turned so far stays; the keys fly no more.
    Steering& steering = camera.steering();
    steering = Steering{.turn = steering.turn, .pan = steering.pan, .orbit = steering.orbit, .wheel = steering.wheel};
}

bool PreviewControl::flight(PreviewCamera& camera, const Input& input) {
    Steering& steering = camera.steering();
    const std::array<float, 2> kAt{input.x, input.y};
    switch (input.kind) {
    case Input::Kind::Press:
        if (input.button == kRight) {
            turning_ = kAt;
            return true;
        }
        if (input.button == kMiddle) {
            panning_ = kAt;
            return true;
        }
        if (input.button == kLeft && (input.modifiers & kAlt) != 0) {
            altOrbiting_ = kAt;
            return true;
        }
        // A left press picks and drags, as it does in any preview.
        return false;
    case Input::Kind::Release:
        if (input.button == kRight) {
            turning_.reset();
            // The keys fly only while it is held.
            steering = Steering{.turn = steering.turn, .pan = steering.pan, .orbit = steering.orbit};
            return true;
        }
        if (input.button == kMiddle) {
            panning_.reset();
            return true;
        }
        if (input.button == kLeft && altOrbiting_.has_value()) {
            altOrbiting_.reset();
            return true;
        }
        return false;
    case Input::Kind::Move: {
        const auto kCarry = [&kAt](std::optional<std::array<float, 2>>& from, std::array<double, 2>& into) {
            if (from.has_value()) {
                into[0] += kAt[0] - (*from)[0];
                into[1] += kAt[1] - (*from)[1];
                from = kAt;
            }
        };
        kCarry(turning_, steering.turn);
        kCarry(panning_, steering.pan);
        kCarry(altOrbiting_, steering.orbit);
        // The pointer still points, for the handle lit under it.
        return false;
    }
    case Input::Kind::Wheel:
        // The wheel turned away is positive; toward the author counts so
        // here. With the right button held, it sets the speed.
        (turning_.has_value() ? steering.speedWheel : steering.wheel) += -input.deltaY;
        return true;
    case Input::Kind::KeyDown:
    case Input::Kind::KeyUp: {
        const bool kDown = input.kind == Input::Kind::KeyDown;
        bool* held = nullptr;
        switch (input.usage) {
        case kW:
            held = &steering.forward;
            break;
        case kA:
            held = &steering.left;
            break;
        case kS:
            held = &steering.back;
            break;
        case kD:
            held = &steering.right;
            break;
        case kQ:
            held = &steering.down;
            break;
        case kE:
            held = &steering.up;
            break;
        case kLeftShift:
        case kRightShift:
            steering.faster = kDown;
            return turning_.has_value();
        default:
            return false;
        }
        // Flown only while the right button turns, else the key is the
        // editor's (W, E, R choose a tool).
        if (!turning_.has_value()) {
            *held = false;
            return false;
        }
        *held = kDown;
        return true;
    }
    default:
        return false;
    }
}

void PreviewControl::move(PreviewCamera& camera, const Input& input) {
    // A wheel's input names no modifiers, so the last a key or the pointer
    // told are kept.
    if (input.kind == Input::Kind::KeyDown || input.kind == Input::Kind::KeyUp) {
        modifiers_ = input.modifiers;
        // A Shift key's own input may tell the modifiers before it, so it
        // is read by its place.
        if (input.usage == kLeftShift || input.usage == kRightShift) {
            modifiers_ = input.kind == Input::Kind::KeyDown ? static_cast<std::uint16_t>(modifiers_ | kShift)
                                                            : static_cast<std::uint16_t>(modifiers_ & ~kShift);
        }
    } else if (input.kind == Input::Kind::Move || input.kind == Input::Kind::Press ||
               input.kind == Input::Kind::Release) {
        modifiers_ = input.modifiers;
    }
    // With Shift held, freelook's: the view turned about its eye and flown
    // along.
    const bool kFree = (modifiers_ & kShift) != 0;
    if (input.kind == Input::Kind::Wheel) {
        if (kFree) {
            camera.flown(-input.deltaY);
        } else {
            camera.wheeled(-input.deltaY);
        }
    } else if (input.kind == Input::Kind::Press && input.button == kRight) {
        orbiting_ = std::array<float, 2>{input.x, input.y};
    } else if (input.kind == Input::Kind::Release && input.button == kRight) {
        orbiting_.reset();
    } else if (input.kind == Input::Kind::Move && orbiting_.has_value()) {
        const double kAcross = input.x - (*orbiting_)[0];
        const double kUp = input.y - (*orbiting_)[1];
        if (kFree) {
            camera.looked(kAcross, kUp);
        } else {
            camera.orbited(kAcross, kUp);
        }
        orbiting_ = std::array<float, 2>{input.x, input.y};
    }
}

} // namespace rawframe::view
