#include "rawframe/window_host/window_host.h"

#include <vector>

namespace rawframe::window_host {

namespace {

window::CursorMode toWindow(view::CursorMode mode) noexcept {
    switch (mode) {
    case view::CursorMode::Hidden:
        return window::CursorMode::Hidden;
    case view::CursorMode::Captured:
        return window::CursorMode::Captured;
    case view::CursorMode::Confined:
        return window::CursorMode::Confined;
    case view::CursorMode::ConfinedHidden:
        return window::CursorMode::ConfinedHidden;
    case view::CursorMode::Visible:
        break;
    }
    return window::CursorMode::Visible;
}

window::CursorShape toWindow(view::CursorShape shape) noexcept {
    // The two lists are in one order, the system's.
    return static_cast<window::CursorShape>(shape);
}

} // namespace

void WindowHost::followCursor(window::Windows& windows) {
    // The UI's focus, or a field's, frees the cursor whatever the game
    // asked, so it never stays captured or hidden over a menu.
    const bool kFree = navigation_.focused() || typing_.editing();
    if (cursorAsked_ && cursor_.revision == cursorShown_ && kFree == cursorFree_) {
        return;
    }
    if (kFree || cursor_.images.empty()) {
        static_cast<void>(
            windows.requestCursorShape(window_, kFree ? window::CursorShape::Default : toWindow(cursor_.shape)));
    } else {
        std::vector<window::IconImage> images;
        images.reserve(cursor_.images.size());
        for (const view::CursorImage& kImage : cursor_.images) {
            images.push_back(
                window::IconImage{.width = kImage.width, .height = kImage.height, .pixels = kImage.pixels});
        }
        // An image the window refuses leaves the shape.
        if (!windows.requestCursorImage(window_, images, cursor_.hotspotX, cursor_.hotspotY).has_value()) {
            static_cast<void>(windows.requestCursorShape(window_, toWindow(cursor_.shape)));
        }
    }
    const window::CursorMode kMode = kFree ? window::CursorMode::Visible : toWindow(cursor_.mode);
    if (!cursorAsked_ || kMode != cursorMode_) {
        if (const auto kAsked = windows.requestCursorMode(window_, kMode); kAsked.has_value()) {
            cursorRequest_ = *kAsked;
        }
        cursorMode_ = kMode;
        cursorRefused_ = false;
    }
    cursorAsked_ = true;
    cursorShown_ = cursor_.revision;
    cursorFree_ = kFree;
}

void WindowHost::takeCursor(window::Windows& windows, const window::Event& event) {
    if (event.kind == window::EventKind::RequestCompleted && event.completion.request == cursorRequest_ &&
        event.completion.kind == window::RequestKind::CursorMode) {
        cursorRefused_ = event.completion.outcome == window::Outcome::Denied;
        return;
    }
    // A browser grants the pointer lock only in answer to a press: the
    // capture it refused is asked again at the player's next one.
    if (event.kind == window::EventKind::ButtonDown && cursorRefused_ && cursorMode_ == window::CursorMode::Captured) {
        cursorRefused_ = false;
        if (const auto kAsked = windows.requestCursorMode(window_, cursorMode_); kAsked.has_value()) {
            cursorRequest_ = *kAsked;
        }
    }
}

} // namespace rawframe::window_host
