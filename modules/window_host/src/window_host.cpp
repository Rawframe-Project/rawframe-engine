#include "rawframe/window_host/window_host.h"

#include "icon.h"
#include "rawframe/base/hex64.h"
#include "rawframe/base/platform.h"
#include "rawframe/input_kest/sources.h"
#include "rawframe/window/errors.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <iterator>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#if defined(__ANDROID__)
#include <android/native_activity.h>
#endif

#if defined(__APPLE__)
#include <TargetConditionals.h>
#endif

namespace rawframe::window_host {

namespace {

/// The accessibility an Apple system's view takes: UIKit's on iOS,
/// AppKit's on macOS.
#if defined(__APPLE__) && TARGET_OS_IPHONE
constexpr ui::AccessPlatform kAppleAccess = ui::AccessPlatform::UiKit;
#else
constexpr ui::AccessPlatform kAppleAccess = ui::AccessPlatform::AppKit;
#endif

/// Whether who sees the game is at it, whatever its window says of the focus: iOS
/// tells of none, and a page's canvas has it only once it is clicked on, while a
/// page nobody sees runs no frames.
#if (defined(__APPLE__) && TARGET_OS_IPHONE) || defined(__EMSCRIPTEN__)
constexpr bool kAlwaysInFront = true;
#else
constexpr bool kAlwaysInFront = false;
#endif

/// Whoever draws with a tablet beside the keyboard holds the pen as a mouse; on glass
/// one touches with it.
#if (defined(__APPLE__) && TARGET_OS_IPHONE) || defined(__ANDROID__)
constexpr Pen::As kPenAs = Pen::As::Finger;
#else
constexpr Pen::As kPenAs = Pen::As::Mouse;
#endif

/// How the window stands, `played` one with the focus. That another lies over the whole
/// of it says nothing: a player at a browser still hears their game, and not every system
/// tells. Nor does a window that is not visible: X11 hides a minimized one, and with some
/// desktops one that is left on another of them.
composition::Shown shownOf(const window::WindowState& state, bool played) noexcept {
    if (played) {
        return composition::Shown::InFront;
    }
    return state.mode == window::Mode::Minimized ? composition::Shown::Minimized : composition::Shown::Behind;
}

// The most iterations one frame runs to catch up: a window hidden for a
// while is not replayed in one frame.
constexpr int kMostIterationsPerFrame = 4;
// The longest a frame runs further iterations, about one display refresh.
// Input waits for the whole frame, on a phone on the thread the system
// times (Android calls an app not responding after five seconds), so a
// frame whose iterations are slow runs one and returns: the next frame
// runs the next, and the Host drops what it cannot catch up.
constexpr auto kLongestCatchingUp = std::chrono::milliseconds{16};
// The longest a desktop frame waits for the Host, since nothing else paces
// a window that draws nothing: input waits no longer than this to be seen.
// A page's frames are paced by the browser and never wait.
[[maybe_unused]] constexpr auto kLongestWait = std::chrono::milliseconds{4};
// The most iterations the events after a key wait for the players' input
// to read it: a few world ticks at any rate a game runs.
constexpr int kMostIterationsAwaited = 16;

// USB HID keyboard usages of the keys a text field takes.
constexpr std::uint16_t kUsageA = 0x04;
constexpr std::uint16_t kUsageEnter = 0x28;
constexpr std::uint16_t kUsageEscape = 0x29;
constexpr std::uint16_t kUsageBackspace = 0x2A;
constexpr std::uint16_t kUsageTab = 0x2B;
constexpr std::uint16_t kUsageHome = 0x4A;
constexpr std::uint16_t kUsageDelete = 0x4C;
constexpr std::uint16_t kUsageEnd = 0x4D;
constexpr std::uint16_t kUsageRight = 0x4F;
constexpr std::uint16_t kUsageLeft = 0x50;
constexpr std::uint16_t kUsageDown = 0x51;
constexpr std::uint16_t kUsageUp = 0x52;
constexpr std::uint16_t kUsageKeypadEnter = 0x58;
constexpr std::uint16_t kUsageF11 = 0x44;
// And the keys a chord may end in: the letters, the digits one to
// nine and nought, and the function keys one to twelve.
constexpr std::uint16_t kUsageZ = 0x1D;
constexpr std::uint16_t kUsage1 = 0x1E;
constexpr std::uint16_t kUsage0 = 0x27;
constexpr std::uint16_t kUsageF1 = 0x3A;
constexpr std::uint16_t kUsageF12 = 0x45;

bool held(const window::Key& key, window::Modifier modifier) noexcept {
    return (key.modifiers & static_cast<std::uint16_t>(modifier)) != 0;
}

/// What a key going down does to a text field, if anything: Control or
/// Option goes by word, Shift extends the selection, and Control or Command
/// with A selects everything.
std::optional<view::Typing> typingOf(const window::Key& key) {
    const bool kShortcut = held(key, window::Modifier::Control) || held(key, window::Modifier::Meta);
    view::Typing typing{.kind = view::Typing::Kind::Key,
                        .extend = held(key, window::Modifier::Shift),
                        .word = held(key, window::Modifier::Control) || held(key, window::Modifier::Alt)};
    switch (key.usage) {
    case kUsageBackspace:
        typing.key = view::TypingKey::Backspace;
        break;
    case kUsageDelete:
        typing.key = view::TypingKey::Delete;
        break;
    case kUsageLeft:
        typing.key = view::TypingKey::Left;
        break;
    case kUsageRight:
        typing.key = view::TypingKey::Right;
        break;
    case kUsageUp:
        typing.key = view::TypingKey::Up;
        break;
    case kUsageDown:
        typing.key = view::TypingKey::Down;
        break;
    case kUsageHome:
        typing.key = view::TypingKey::Home;
        break;
    case kUsageEnd:
        typing.key = view::TypingKey::End;
        break;
    case kUsageEnter:
    case kUsageKeypadEnter:
        typing.key = view::TypingKey::Submit;
        break;
    case kUsageTab:
        typing.key = view::TypingKey::Next;
        break;
    case kUsageEscape:
        typing.key = view::TypingKey::Dismiss;
        break;
    case kUsageA:
        if (!kShortcut) {
            return std::nullopt;
        }
        typing.key = view::TypingKey::SelectAll;
        break;
    default:
        return std::nullopt;
    }
    return typing;
}

/// A key going down as a chord, if it is one: a letter or a digit
/// with Control or Command, Command read as Control so a shortcut is one
/// name on every desktop, or a function key with any modifiers but F11,
/// which the window keeps for its full screen. Control or Command with A
/// stays the field's select all.
std::optional<view::Typing> chordOf(const window::Key& key) {
    const bool kControl = held(key, window::Modifier::Control) || held(key, window::Modifier::Meta);
    std::string name;
    if (key.usage >= kUsageF1 && key.usage <= kUsageF12 && key.usage != kUsageF11) {
        name = "F" + std::to_string(key.usage - kUsageF1 + 1);
    } else if (kControl && key.usage > kUsageA && key.usage <= kUsageZ) {
        name = std::string(1, static_cast<char>('A' + (key.usage - kUsageA)));
    } else if (kControl && key.usage >= kUsage1 && key.usage <= kUsage0) {
        name = key.usage == kUsage0 ? "0" : std::string(1, static_cast<char>('1' + (key.usage - kUsage1)));
    } else {
        return std::nullopt;
    }
    const std::string kHeld = std::string{kControl ? "Ctrl+" : ""} +
                              (held(key, window::Modifier::Shift) ? "Shift+" : "") +
                              (held(key, window::Modifier::Alt) ? "Alt+" : "");
    return view::Typing{.kind = view::Typing::Kind::Chord, .text = kHeld + name};
}

/// A window's record as typing for the field that holds focus, if it is
/// any: a key that edits, typed or committed text, or a composition.
/// A letter going down with no modifier, as a chord of its capital.
std::optional<view::Typing> letterOf(const window::Event& event) {
    if (event.kind != window::EventKind::KeyDown || event.key.usage < kUsageA || event.key.usage > kUsageZ ||
        held(event.key, window::Modifier::Control) || held(event.key, window::Modifier::Meta) ||
        held(event.key, window::Modifier::Alt) || held(event.key, window::Modifier::Shift) || event.key.repeat) {
        return std::nullopt;
    }
    return view::Typing{.kind = view::Typing::Kind::Chord,
                        .text = std::string(1, static_cast<char>('A' + (event.key.usage - kUsageA)))};
}

std::optional<view::Typing> typingOf(const window::Event& event) {
    switch (event.kind) {
    case window::EventKind::KeyDown:
        if (auto chord = chordOf(event.key); chord.has_value()) {
            return chord;
        }
        return typingOf(event.key);
    case window::EventKind::TextInput:
        return view::Typing{.kind = view::Typing::Kind::Text, .text = event.text};
    case window::EventKind::ImePreedit: {
        view::Typing typing{.kind = view::Typing::Kind::Composition, .text = event.text, .caret = event.preedit.caret};
        // The platform tells its selection; it is drawn as the part being
        // converted, the rest as still to convert.
        if (event.preedit.selectionEnd > event.preedit.selectionStart) {
            typing.spans.push_back(view::TypingSpan{.start = event.preedit.selectionStart,
                                                    .length = event.preedit.selectionEnd - event.preedit.selectionStart,
                                                    .style = view::TypingSpan::Style::Target});
        }
        return typing;
    }
    default:
        return std::nullopt;
    }
}

/// Whether the window forgot with `event` all that was held in it, whose
/// releases no longer come. A gamepad's reset is of no window.
bool forgets(const window::Event& event) noexcept {
    return event.kind == window::EventKind::InputStateReset && event.window.valid();
}

/// A window's event as a preview's input, at the window's own points;
/// none for one a preview does not read.
std::optional<world_tooling::WindowInput> previewInputOf(const window::Event& event) {
    using Kind = world_tooling::WindowInput::Kind;
    const auto kButton = [&event]() -> std::optional<std::uint8_t> {
        switch (event.pointer.button) {
        case window::MouseButton::Left:
            return 0;
        case window::MouseButton::Right:
            return 1;
        case window::MouseButton::Middle:
            return 2;
        default:
            return std::nullopt;
        }
    };
    switch (event.kind) {
    case window::EventKind::ButtonDown:
    case window::EventKind::ButtonUp:
        if (const std::optional<std::uint8_t> kPressed = kButton(); kPressed.has_value()) {
            return world_tooling::WindowInput{.kind = event.kind == window::EventKind::ButtonDown ? Kind::Press
                                                                                                  : Kind::Release,
                                              .x = event.pointer.position.x,
                                              .y = event.pointer.position.y,
                                              .button = *kPressed,
                                              .modifiers = event.pointer.modifiers};
        }
        return std::nullopt;
    case window::EventKind::CursorMoved:
        return world_tooling::WindowInput{.kind = Kind::Move,
                                          .x = event.pointer.position.x,
                                          .y = event.pointer.position.y,
                                          .modifiers = event.pointer.modifiers};
    case window::EventKind::CursorLeft:
        // X11 and macOS say the pointer left while a button held keeps it
        // the window's: its moves and its release still come, so nothing
        // held ends here.
        if (event.pointer.buttons != 0) {
            return std::nullopt;
        }
        return world_tooling::WindowInput{.kind = Kind::Leave};
    case window::EventKind::FocusLost:
        return world_tooling::WindowInput{.kind = Kind::Leave};
    case window::EventKind::InputStateReset:
        return forgets(event) ? std::optional{world_tooling::WindowInput{.kind = Kind::Leave}} : std::nullopt;
    case window::EventKind::Wheel:
        return world_tooling::WindowInput{.kind = Kind::Wheel, .deltaX = event.motion.x, .deltaY = event.motion.y};
    case window::EventKind::KeyDown:
    case window::EventKind::KeyUp:
        return world_tooling::WindowInput{.kind =
                                              event.kind == window::EventKind::KeyDown ? Kind::KeyDown : Kind::KeyUp,
                                          .usage = event.key.usage,
                                          .repeat = event.key.repeat,
                                          .modifiers = event.key.modifiers};
    default:
        return std::nullopt;
    }
}

/// The layout an on-screen keyboard takes for a field of `kind`.
window::InputPurpose purposeOf(view::KeyboardKind kind) noexcept {
    switch (kind) {
    case view::KeyboardKind::Text:
        return window::InputPurpose::Text;
    case view::KeyboardKind::Number:
        return window::InputPurpose::Number;
    case view::KeyboardKind::Email:
        return window::InputPurpose::Email;
    case view::KeyboardKind::Password:
        return window::InputPurpose::Password;
    case view::KeyboardKind::Url:
        return window::InputPurpose::Url;
    }
    return window::InputPurpose::Text;
}

/// An editor's input as the window's own record, for `window`.
std::optional<window::Event> windowEventOf(const world_tooling::WindowInput& given, window::WindowId window) {
    window::Event made{.window = window};
    made.pointer.position = {.x = given.x, .y = given.y};
    made.pointer.modifiers = given.modifiers;
    made.pointer.button = given.button == 1   ? window::MouseButton::Right
                          : given.button == 2 ? window::MouseButton::Middle
                                              : window::MouseButton::Left;
    switch (given.kind) {
    case world_tooling::WindowInput::Kind::Move:
        made.kind = window::EventKind::CursorMoved;
        made.pointer.button = window::MouseButton::None;
        break;
    case world_tooling::WindowInput::Kind::Press:
        made.kind = window::EventKind::ButtonDown;
        made.pointer.clicks = 1;
        break;
    case world_tooling::WindowInput::Kind::Release:
        made.kind = window::EventKind::ButtonUp;
        break;
    case world_tooling::WindowInput::Kind::Wheel:
        made.kind = window::EventKind::Wheel;
        made.motion = {.x = given.deltaX, .y = given.deltaY};
        break;
    case world_tooling::WindowInput::Kind::KeyDown:
    case world_tooling::WindowInput::Kind::KeyUp:
        made.kind = given.kind == world_tooling::WindowInput::Kind::KeyDown ? window::EventKind::KeyDown
                                                                            : window::EventKind::KeyUp;
        made.key = {.usage = given.usage,
                    .meaning = window::kNamedKey | given.usage,
                    .modifiers = given.modifiers,
                    .repeat = given.repeat};
        break;
    case world_tooling::WindowInput::Kind::Text:
        made.kind = window::EventKind::TextInput;
        made.text = given.text;
        break;
    case world_tooling::WindowInput::Kind::Leave:
        made.kind = window::EventKind::CursorLeft;
        break;
    }
    return made;
}

} // namespace

bool WindowHost::asFinger(window::Event& event) noexcept {
    // One finger, its id as a platform's are: stable from down to up.
    constexpr std::uint64_t kFinger = 1;
    switch (event.kind) {
    case window::EventKind::ButtonDown:
    case window::EventKind::ButtonUp:
        if (event.pointer.button != window::MouseButton::Left) {
            return false;
        }
        fingerDown_ = event.kind == window::EventKind::ButtonDown;
        event.touch = window::Touch{.id = kFinger, .position = event.pointer.position};
        event.kind = fingerDown_ ? window::EventKind::TouchDown : window::EventKind::TouchUp;
        return true;
    case window::EventKind::CursorMoved:
        if (!fingerDown_) {
            return false;
        }
        event.touch = window::Touch{.id = kFinger, .position = event.pointer.position};
        event.kind = window::EventKind::TouchMoved;
        return true;
    case window::EventKind::CursorLeft:
        if (!fingerDown_) {
            return false;
        }
        fingerDown_ = false;
        event.touch = window::Touch{.id = kFinger};
        event.kind = window::EventKind::TouchCancelled;
        return true;
    case window::EventKind::CursorEntered:
    case window::EventKind::Wheel:
        return false;
    case window::EventKind::InputStateReset:
        fingerDown_ = fingerDown_ && !forgets(event);
        return true;
    default:
        return true;
    }
}

bool WindowHost::forwarded(const window::Event& event) {
    if (!forwarding_.area().has_value()) {
        forwardedPress_ = false;
        forwardedOver_ = false;
        return false;
    }
    const std::array<float, 4> kArea = *forwarding_.area();
    const float kX = event.pointer.position.x - kArea[0];
    const float kY = event.pointer.position.y - kArea[1];
    const auto kButton = [&event]() -> std::uint8_t {
        return event.pointer.button == window::MouseButton::Right    ? 1
               : event.pointer.button == window::MouseButton::Middle ? 2
                                                                     : 0;
    };
    switch (event.kind) {
    case window::EventKind::ButtonDown:
        if (!forwarding_.pressed(event.pointer.position.x, event.pointer.position.y)) {
            return false;
        }
        forwardedPress_ = true;
        forwarding_.give({.kind = world_tooling::WindowInput::Kind::Press,
                          .x = kX,
                          .y = kY,
                          .button = kButton(),
                          .modifiers = event.pointer.modifiers});
        return true;
    case window::EventKind::ButtonUp:
        // A press handed over is let go there too, wherever it ends.
        if (!forwardedPress_) {
            return false;
        }
        forwardedPress_ = false;
        forwarding_.give({.kind = world_tooling::WindowInput::Kind::Release,
                          .x = kX,
                          .y = kY,
                          .button = kButton(),
                          .modifiers = event.pointer.modifiers});
        return true;
    case window::EventKind::CursorMoved: {
        const bool kOver = forwarding_.over(event.pointer.position.x, event.pointer.position.y);
        if (kOver || forwardedPress_) {
            forwardedOver_ = kOver;
            forwarding_.give({.kind = world_tooling::WindowInput::Kind::Move,
                              .x = kX,
                              .y = kY,
                              .modifiers = event.pointer.modifiers});
            return true;
        }
        if (std::exchange(forwardedOver_, false)) {
            forwarding_.give({.kind = world_tooling::WindowInput::Kind::Leave});
        }
        return false;
    }
    case window::EventKind::FocusLost:
    case window::EventKind::InputStateReset:
        if (event.kind == window::EventKind::InputStateReset && !forgets(event)) {
            return false;
        }
        // Another window took the pointer, as an alt-tab or a system menu
        // does during a drag: the platform lets the press go without a
        // release. The viewport is told the pointer left, so the editor
        // calls off what the press held, and what moves after is no longer
        // its. The window still hears of it.
        if (std::exchange(forwardedPress_, false)) {
            forwardedOver_ = false;
            forwarding_.give({.kind = world_tooling::WindowInput::Kind::Leave});
        }
        return false;
    case window::EventKind::Wheel:
        if (!forwardedOver_) {
            return false;
        }
        forwarding_.give(
            {.kind = world_tooling::WindowInput::Kind::Wheel, .deltaX = event.motion.x, .deltaY = event.motion.y});
        return true;
    case window::EventKind::KeyDown:
    case window::EventKind::KeyUp:
        // Held only: a key goes down there while a press is, and up there
        // whenever it went down there.
        if (!forwarding_.focused() ||
            (forwarding_.keysOnlyWhileHeld() && event.kind == window::EventKind::KeyDown && !forwardedPress_)) {
            return false;
        }
        forwarding_.give({.kind = event.kind == window::EventKind::KeyDown ? world_tooling::WindowInput::Kind::KeyDown
                                                                           : world_tooling::WindowInput::Kind::KeyUp,
                          .usage = event.key.usage,
                          .repeat = event.key.repeat,
                          .modifiers = event.key.modifiers});
        return true;
    case window::EventKind::TextInput:
        if (forwarding_.keysOnlyWhileHeld() && !forwardedPress_) {
            return false;
        }
        if (!forwarding_.focused() || event.text.empty() || event.text.size() > world_tooling::kMostText) {
            return forwarding_.focused();
        }
        forwarding_.give({.kind = world_tooling::WindowInput::Kind::Text, .text = event.text});
        return true;
    default:
        return false;
    }
}

bool WindowHost::coveredFrom(const window::Event& event) {
    switch (event.kind) {
    case window::EventKind::CursorMoved:
        pointerCovered_ = event;
        return true;
    case window::EventKind::GamepadAxisMoved:
        axesUntold_ = true;
        return true;
    case window::EventKind::CursorLeft:
    case window::EventKind::FocusLost:
    case window::EventKind::InputStateReset:
        pointerCovered_.reset();
        return false;
    case window::EventKind::KeyDown:
    case window::EventKind::TextInput:
    case window::EventKind::ImePreedit:
    case window::EventKind::ButtonDown:
    case window::EventKind::Wheel:
    case window::EventKind::RawPointerDelta:
    case window::EventKind::TouchDown:
    case window::EventKind::TouchMoved:
    case window::EventKind::GamepadButtonDown:
        return true;
    default:
        return false;
    }
}

WindowHost::WindowHost(const host::HostRequest& request, WindowHostSettings settings)
    : request_(request), settings_(std::move(settings)), pen_(kPenAs) {
    lent_.push_back(composition::LentCapability{input_kest::kFeed.name, composition::provideAs(feed_)});
    lent_.push_back(composition::LentCapability{window::kSurfaces.name, composition::provideAs(surfaces_)});
    lent_.push_back(composition::LentCapability{view::kPlayerViews.name, composition::provideAs(views_)});
    lent_.push_back(composition::LentCapability{view::kUiPointing.name, composition::provideAs(pointing_)});
    lent_.push_back(composition::LentCapability{world_tooling::kForwarding.name, composition::provideAs(forwarding_)});
    lent_.push_back(composition::LentCapability{view::kUiTyping.name, composition::provideAs(typing_)});
    lent_.push_back(composition::LentCapability{view::kUiNavigation.name, composition::provideAs(navigation_)});
    lent_.push_back(composition::LentCapability{ui::kAccessSeat.name, composition::provideAs(access_)});
    lent_.push_back(composition::LentCapability{view::kHeadsetAway.name, composition::provideAs(away_)});
    lent_.push_back(composition::LentCapability{view::kCovering.name, composition::provideAs(covering_)});
    lent_.push_back(composition::LentCapability{view::kPreferredLocales.name, composition::provideAs(locales_)});
    lent_.push_back(composition::LentCapability{world_kest::kLoadingPlace.name, composition::provideAs(loading_)});
    lent_.push_back(composition::LentCapability{view::kFilesDropped.name, composition::provideAs(dropped_)});
    lent_.push_back(composition::LentCapability{view::kFileDialogs.name, composition::provideAs(dialogs_)});
    lent_.push_back(composition::LentCapability{view::kClipboard.name, composition::provideAs(clipboard_)});
    lent_.push_back(composition::LentCapability{view::kWindowClosing.name, composition::provideAs(closing_)});
    lent_.push_back(composition::LentCapability{view::kWindowShowing.name, composition::provideAs(showing_)});
    lent_.push_back(composition::LentCapability{view::kWindowAsides.name, composition::provideAs(asides_)});
    lent_.push_back(composition::LentCapability{view::kCursor.name, composition::provideAs(cursor_)});
    lent_.insert(lent_.end(), settings_.lent.begin(), settings_.lent.end());
    if (settings_.injection != nullptr) {
        settings_.injection->refuseWhile([this] {
            return covering_.covers();
        });
    }
    request_.lent = lent_;
    request_.suspended = &suspended_;
    request_.shown = &shown_;
}

result::Status WindowHost::start(window::Windows& windows) {
    // The window's size and place, logical pixels: a player's
    // choice, or a tool's keeping a game it plays beside its own.
    window::WindowSettings made{.title = settings_.title};
    std::optional<window::Position> place;
    if (const composition::Configuration* kConfiguration = request_.configuration) {
        RAWFRAME_TRY_ASSIGN(const std::uint64_t kWidth, kConfiguration->unsignedInteger("window.width", 1280));
        RAWFRAME_TRY_ASSIGN(const std::uint64_t kHeight, kConfiguration->unsignedInteger("window.height", 720));
        RAWFRAME_TRY_ASSIGN(const std::uint64_t kX, kConfiguration->unsignedInteger("window.x", 0));
        RAWFRAME_TRY_ASSIGN(const std::uint64_t kY, kConfiguration->unsignedInteger("window.y", 0));
        // A machine's gamepads may be left out, as a player who plays with
        // none keeps one lying there from moving them, or a test keeps the
        // pads another program made.
        RAWFRAME_TRY_ASSIGN(gamepads_, kConfiguration->truth("input.gamepads", true));
        RAWFRAME_TRY_ASSIGN(gamepadsUnfocused_, kConfiguration->truth("input.gamepads_unfocused", false));
        // A game made for touch tried with a mouse.
        RAWFRAME_TRY_ASSIGN(touchFromMouse_, kConfiguration->truth("input.touch_from_mouse", false));
        // A player who plays on the whole screen.
        RAWFRAME_TRY_ASSIGN(const bool kFullscreen, kConfiguration->truth("window.fullscreen", false));
        if (kFullscreen) {
            made.mode = window::Mode::BorderlessFullscreen;
        }
        // An editor opened as an application, its window as large as the
        // screen lets it.
        RAWFRAME_TRY_ASSIGN(const bool kMaximized, kConfiguration->truth("window.maximized", false));
        if (kMaximized && !kFullscreen) {
            made.mode = window::Mode::Maximized;
        }
        made.size = {.width = static_cast<float>(kWidth), .height = static_cast<float>(kHeight)};
        // Kept hidden, as an editor keeps a game it shows in its own
        // viewport, the pictures streamed to it.
        RAWFRAME_TRY_ASSIGN(made.visible, kConfiguration->truth("window.visible", true));
        // Or hidden until what draws in it asks, so a program that finds
        // nothing to draw with never stands as a blank window.
        RAWFRAME_TRY_ASSIGN(showWhenAsked_, kConfiguration->truth("window.shown_when_asked", false));
        if (showWhenAsked_ && made.visible) {
            made.visible = false;
        } else {
            showWhenAsked_ = false;
        }
        // An editor's viewport, its camera flown here.
        RAWFRAME_TRY_ASSIGN(const bool kFlying, kConfiguration->truth("preview.flight", false));
        control_.fly(kFlying);
        // An editor's edited World, its picture standing while time alone
        // moves it.
        RAWFRAME_TRY_ASSIGN(const bool kEdited, kConfiguration->truth("preview.edited", false));
        if (settings_.preview != nullptr) {
            settings_.preview->showEdited(kEdited);
        }
        // What it shows until the loading is drawn, as an export gives it: the
        // ground of that.
        if (const auto kColor = kConfiguration->text("window.background")) {
            const auto kRead = kColor->size() == 7 && kColor->front() == '#'
                                   ? base::parseHex64(std::string(10, '0') + std::string{kColor->substr(1)})
                                   : std::nullopt;
            if (!kRead.has_value()) {
                return std::unexpected<result::Error>{
                    result::fail(result::ErrorClass::InvalidArgument,
                                 window::kWindowDomain,
                                 code(window::WindowError::Invalid),
                                 "a window's background is # and six lowercase hexadecimal digits, #rrggbb")
                        .error()
                        .withContext("key", "window.background")
                        .withContext("value", *kColor)};
            }
            made.background = static_cast<std::uint32_t>(*kRead);
            loadingColor_ = made.background != 0;
        }
        // A game's own name over its window, as an export gives it.
        if (const auto kTitle = kConfiguration->text("window.title")) {
            made.title = std::string{*kTitle};
        }
        // And its own icon, as an export gives it too, over the
        // program's.
        if (const auto kIcon = kConfiguration->path("window.icon")) {
            RAWFRAME_TRY_ASSIGN(std::vector<IconSide> sides, readIcon(*kIcon, request_.files));
            iconPixels_.clear();
            iconPixels_.reserve(sides.size());
            settings_.icon.clear();
            for (IconSide& each : sides) {
                const std::vector<std::uint8_t>& kPixels = iconPixels_.emplace_back(std::move(each.pixels));
                settings_.icon.push_back(window::IconImage{.width = each.side, .height = each.side, .pixels = kPixels});
            }
        }
        if (kConfiguration->text("window.x").has_value() || kConfiguration->text("window.y").has_value()) {
            place = window::Position{.x = static_cast<float>(kX), .y = static_cast<float>(kY)};
        }
    }
    // The UI is read by a screen reader unless `ui.accessibility` says not.
    if (const composition::Configuration* kConfiguration = request_.configuration) {
        RAWFRAME_TRY_ASSIGN(accessible_, kConfiguration->truth("ui.accessibility", true));
    }
    accessName_ = made.title.empty() ? std::string{"Rawframe"} : made.title;
    // Windows' readers ask a window for its tree as it shows, and one that has
    // none then stays silent to them (`readBeforeShown_`).
    readBeforeShown_ = accessible_ && ui::accessBuilt(ui::AccessPlatform::Uia);
    const bool kShown = std::exchange(made.visible, made.visible && !readBeforeShown_);
    asked_ = made.size;
    hidden_ = !made.visible;
    fullscreen_ = made.mode == window::Mode::BorderlessFullscreen;
    RAWFRAME_TRY_ASSIGN(const window::WindowId kWindow, windows.create(made));
    if (place.has_value()) {
        static_cast<void>(windows.requestPosition(kWindow, *place));
    }
    surfaces_.watch(kWindow);
    window_ = kWindow;
    if (readBeforeShown_) {
        followAccess(windows);
        if (kShown) {
            RAWFRAME_TRY(show(windows));
        }
    }
    if (const auto kState = windows.state(window_); kState.has_value()) {
        inFront_ = kAlwaysInFront || kState->focused;
    }
    // Its own icon, where the program has one; a platform that shows
    // none answers so, which changes nothing.
    if (!settings_.icon.empty()) {
        static_cast<void>(windows.requestIcon(window_, settings_.icon));
    }
    // Where the platform has a bus for it, AT-SPI's; the participant whose
    // tree is the window's seats it, and says whether it is read.
    if (accessible_ && ui::accessBuilt(ui::AccessPlatform::Atspi)) {
        accessPlatform_ = ui::AccessPlatform::Atspi;
        RAWFRAME_TRY(access_.open({.platform = ui::AccessPlatform::Atspi, .application = accessName_}));
    }
    // A page's elements over the canvas, made now: they wait behind
    // the adapter's hidden button until a screen reader's user presses it.
    // A UI pixel is a CSS pixel, as it is AppKit's point.
    if (accessible_ && ui::accessBuilt(ui::AccessPlatform::Aria)) {
        const auto kHandles = windows.handles(kWindow);
        const auto* kCanvas = kHandles.has_value() ? std::get_if<window::CanvasHandles>(&kHandles->handles) : nullptr;
        if (kCanvas != nullptr && !kCanvas->accessibility.empty()) {
            accessPlatform_ = ui::AccessPlatform::Aria;
            RAWFRAME_TRY(access_.open({.platform = ui::AccessPlatform::Aria, .selector = kCanvas->accessibility}));
        }
    }
    bridge_.emplace(feed_);
    locales_.tags = windows.preferredLocales();
    host_ = std::make_unique<host::Host>(request_);
    return {};
}

result::Status WindowHost::show(window::Windows& windows) {
    RAWFRAME_TRY(windows.requestVisible(window_, true));
    hidden_ = false;
    // One made hidden comes up in the mode it was made with, which is not
    // tried of the full screen on macOS: asked for again.
    if (fullscreen_) {
        static_cast<void>(windows.requestMode(window_, window::Mode::BorderlessFullscreen));
    }
    return {};
}

window::FrameOutcome WindowHost::frame(window::Windows& windows) {
    // An editor asking to close is a press on the close button.
    bool closing = closing_.asked();
    if (showing_.asked() && std::exchange(showWhenAsked_, false)) {
        static_cast<void>(show(windows));
    }
    const bool kWasSuspended = suspended_.load(std::memory_order_relaxed);
    // The touch screen's halves split the window as it is now.
    if (const auto kState = windows.state(window_); kState.has_value()) {
        bridge_->resize(kState->size.width);
        // One that a headset shows is played however its window stands, and one that is
        // kept hidden is shown elsewhere, as an editor's viewport is.
        shown_.store(shownOf(*kState, inFront_ || away_.shown() || hidden_), std::memory_order_release);
    }
    // Not until the players' input has read the key that ended the last
    // reading: a frame may come before the host is due, and an iteration
    // may run no world tick, and the keys after it would then be read in
    // the same tick after all.
    // What an editor's viewport handed this preview is acted on first,
    // as the window's.
    // Kept until acted on: a frame that waits on the players' reading acts
    // on none.
    // An editor's file dialogs shown over the window; one the
    // window cannot show is answered unsupported at once.
    for (view::FileDialogs::Asked& asked : dialogs_.asked()) {
        const window::FileDialog kDialog{
            .kind = asked.kind == view::FileDialogs::Kind::OpenMany ? window::FileDialog::Kind::OpenMany
                    : asked.kind == view::FileDialogs::Kind::Save   ? window::FileDialog::Kind::Save
                    : asked.kind == view::FileDialogs::Kind::Folder ? window::FileDialog::Kind::Folder
                                                                    : window::FileDialog::Kind::Open,
            .title = std::move(asked.title),
            .folder = std::move(asked.folder),
            .filters = std::move(asked.filters)};
        if (auto shown = windows.requestFileDialog(window_, kDialog); shown.has_value()) {
            dialogsShown_.emplace_back(*shown, asked.ticket);
        } else {
            dialogs_.answered(view::FileDialogs::Answer{.ticket = asked.ticket, .unsupported = true});
        }
    }
    followAsides(windows);
    followClipboard(windows);
    if (settings_.injection != nullptr) {
        for (const world_tooling::WindowInput& kEach : settings_.injection->take()) {
            if (std::optional<window::Event> made = windowEventOf(kEach, window_); made.has_value()) {
                injected_.push_back(std::move(*made));
            }
        }
    }
    // The game's own pictures may be dark where its loading is light.
    if (loadingColor_ && covering_.told() && !covering_.covers()) {
        loadingColor_ = false;
        static_cast<void>(windows.requestBackground(window_, 0));
    }
    // Where the pointer is once the game is no longer covered.
    if (!covering_.covers() && pointerCovered_.has_value()) {
        injected_.push_front(*std::exchange(pointerCovered_, std::nullopt));
    }
    // A headset put on or taken off.
    followGamepads(windows);
    while (!awaitingRead_) {
        // The platform tells a stick or a trigger only as it changes.
        if (axesUntold_ && !covering_.covers()) {
            axesUntold_ = false;
            std::vector<window::Event> axes = windows.gamepadAxes();
            injected_.insert(injected_.begin(), std::move_iterator{axes.begin()}, std::move_iterator{axes.end()});
        }
        std::optional<window::Event> event;
        if (!injected_.empty()) {
            event = std::move(injected_.front());
            injected_.pop_front();
        } else {
            event = windows.next();
        }
        if (!event.has_value()) {
            break;
        }
        if (event->window == window_ &&
            (event->kind == window::EventKind::FocusGained || event->kind == window::EventKind::FocusLost)) {
            inFront_ = kAlwaysInFront || event->kind == window::EventKind::FocusGained;
        }
        const bool kHeldByGame =
            event->window == window_ && cursorMode_ == window::CursorMode::Captured && !cursorRefused_;
        if (std::vector<window::Event> made = pen_.played(*event, kHeldByGame); !made.empty()) {
            injected_.insert(injected_.begin(), std::move_iterator{made.begin()}, std::move_iterator{made.end()});
            continue;
        }
        if (aside(windows, *event)) {
            continue;
        }
        // What lands on an editor's viewport is the game's it shows.
        if (forwarded(*event)) {
            continue;
        }
        if (touchFromMouse_ && !asFinger(*event)) {
            continue;
        }
        closing = closing || event->kind == window::EventKind::CloseRequested;
        if (event->kind == window::EventKind::Suspending || event->kind == window::EventKind::Resumed) {
            platformSuspended_ = event->kind == window::EventKind::Suspending;
        }
        accessAsked_ = accessAsked_ || event->kind == window::EventKind::AccessibilityRequested;
        // Whether a field takes text, told among the keys: a key
        // typed into a field is never a gated action's, even when the
        // field lets go before the input next reads.
        if (typing_.editing() != toldEditing_) {
            toldEditing_ = typing_.editing();
            feed_.textEditing(toldEditing_);
        }
        if (!gamepads_ &&
            (event->kind == window::EventKind::GamepadAdded || event->kind == window::EventKind::GamepadRemoved ||
             event->kind == window::EventKind::GamepadButtonDown || event->kind == window::EventKind::GamepadButtonUp ||
             event->kind == window::EventKind::GamepadAxisMoved)) {
            continue;
        }
        // The platform tells of them whichever window has the focus: played
        // without it, a pad would play this game and the one in front.
        if (!hearsGamepads() &&
            (event->kind == window::EventKind::GamepadButtonDown || event->kind == window::EventKind::GamepadButtonUp ||
             event->kind == window::EventKind::GamepadAxisMoved)) {
            continue;
        }
        // F11, or Alt and Enter, puts the window on the whole screen and back:
        // the window's, never a game's action.
        if (event->kind == window::EventKind::KeyDown && !event->key.repeat &&
            (event->key.usage == kUsageF11 ||
             (event->key.usage == kUsageEnter &&
              (event->key.modifiers & static_cast<std::uint16_t>(window::Modifier::Alt)) != 0))) {
            const auto kState = windows.state(window_);
            const bool kWhole = kState.has_value() && kState->mode == window::Mode::BorderlessFullscreen;
            static_cast<void>(
                windows.requestMode(window_, kWhole ? window::Mode::Windowed : window::Mode::BorderlessFullscreen));
            continue;
        }
        // A preview's input moves its camera, picks and points there; a
        // flown preview's is its camera's alone.
        if (settings_.preview != nullptr) {
            if (const auto kInput = previewInputOf(*event);
                kInput.has_value() &&
                control_.take(*settings_.preview,
                              *kInput,
                              view::ViewSize{.width = views_.window().width, .height = views_.window().height})) {
                continue;
            }
        }
        if (covering_.covers() && coveredFrom(*event)) {
            continue;
        }
        bridge_->take(*event);
        // All that was held was let go of, and only a press made anew counts
        // again; a stick or a trigger does as the window has the focus.
        if (event->kind == window::EventKind::InputStateReset || event->kind == window::EventKind::FocusLost) {
            axesUntold_ = axesUntold_ || hearsGamepads();
        } else if (event->kind == window::EventKind::FocusGained) {
            axesUntold_ = true;
        }
        takeCursor(windows, *event);
        if (clipboardRead(windows, *event)) {
            continue;
        }
        // A file dialog's choice, for the editor that asked.
        if (event->kind == window::EventKind::RequestCompleted &&
            event->completion.kind == window::RequestKind::FileDialog) {
            if (const auto kShown = std::ranges::find(
                    dialogsShown_, event->completion.request, &std::pair<window::RequestId, std::uint64_t>::first);
                kShown != dialogsShown_.end()) {
                const window::Outcome kOutcome = event->completion.outcome;
                view::FileDialogs::Answer answer{
                    .ticket = kShown->second,
                    .unsupported = kOutcome == window::Outcome::Unsupported,
                    .failure = kOutcome == window::Outcome::Failed     ? view::FileDialogs::Failure::Failed
                               : kOutcome == window::Outcome::Denied   ? view::FileDialogs::Failure::Denied
                               : kOutcome == window::Outcome::TooLarge ? view::FileDialogs::Failure::TooMany
                                                                       : view::FileDialogs::Failure::None};
                if (kOutcome == window::Outcome::Done) {
                    if (auto chosen = windows.dialogFiles(event->completion.request); chosen.has_value()) {
                        answer.paths = std::move(chosen->paths);
                        answer.truncated = chosen->truncated;
                    } else {
                        answer.failure = view::FileDialogs::Failure::Failed;
                    }
                }
                dialogs_.answered(std::move(answer));
                dialogsShown_.erase(kShown);
            }
        }
        // Files dropped from outside, for an editor.
        if (event->kind == window::EventKind::FilesDropped) {
            dropped_.dropped(view::FilesDropped::Drop{
                .x = event->position.x, .y = event->position.y, .paths = event->paths, .truncated = event->truncated});
        }
        // Where the mouse is, for what the UI shows under it, where a
        // press went down, for the field that takes the keyboard,
        // and the wheel turned there, for what scrolls.
        if (event->kind == window::EventKind::ButtonDown) {
            // With the keys held, which an editor reads.
            const std::uint16_t kHeld = event->pointer.modifiers;
            const auto kHolds = [kHeld](window::Modifier modifier) {
                return (kHeld & static_cast<std::uint16_t>(modifier)) != 0;
            };
            // The first press after a reset may come with no move before it.
            pointing_.pointAt(event->pointer.position.x, event->pointer.position.y);
            pointing_.pressed(
                event->pointer.position.x,
                event->pointer.position.y,
                view::UiPointing::Held{.control = kHolds(window::Modifier::Control) || kHolds(window::Modifier::Meta),
                                       .shift = kHolds(window::Modifier::Shift),
                                       .secondary = event->pointer.button == window::MouseButton::Right});
        } else if (event->kind == window::EventKind::TouchDown || event->kind == window::EventKind::TouchMoved ||
                   event->kind == window::EventKind::TouchUp || event->kind == window::EventKind::TouchCancelled) {
            // A finger is the pointer while it touches.
            using Touching = view::UiPointing::Touching;
            const Touching kTouching = event->kind == window::EventKind::TouchDown    ? Touching::Down
                                       : event->kind == window::EventKind::TouchMoved ? Touching::Moved
                                       : event->kind == window::EventKind::TouchUp    ? Touching::Up
                                                                                      : Touching::Cancelled;
            pointing_.touched(kTouching, event->touch.id, event->touch.position.x, event->touch.position.y);
        } else if (event->kind == window::EventKind::ButtonUp) {
            pointing_.released();
        }
        if (event->kind == window::EventKind::Wheel) {
            pointing_.wheeled(event->motion.x, event->motion.y);
        }
        if (event->kind == window::EventKind::CursorMoved) {
            pointing_.pointAt(event->pointer.position.x, event->pointer.position.y);
        } else if (event->kind == window::EventKind::CursorLeft || event->kind == window::EventKind::FocusLost) {
            pointing_.left();
        } else if (forgets(*event)) {
            pointing_.calledOff();
        }
        // A field holding focus takes what is typed; the keys still
        // reach the players' input, whose gated actions they no longer move.
        // A chord goes to the UI whether or not a field holds focus, and
        // Delete with none holding it is one: what is chosen goes.
        // So is a letter alone with none holding it, an editor's F framing
        // what is chosen; a game's UI holds no such chord.
        std::optional<view::Typing> typed = typingOf(*event);
        if (typed.has_value() && !typing_.editing() && typed->kind == view::Typing::Kind::Key &&
            typed->key == view::TypingKey::Delete) {
            typed = view::Typing{.kind = view::Typing::Kind::Chord, .text = "Delete"};
        }
        // As is Escape, an editor's dialog or menu closed by it.
        if (typed.has_value() && !typing_.editing() && typed->kind == view::Typing::Kind::Key &&
            typed->key == view::TypingKey::Dismiss) {
            typed = view::Typing{.kind = view::Typing::Kind::Chord, .text = "Escape"};
        }
        // And Control-A, an editor's Select All, which stays the field's
        // while one holds focus.
        if (typed.has_value() && !typing_.editing() && typed->kind == view::Typing::Kind::Key &&
            typed->key == view::TypingKey::SelectAll) {
            typed = view::Typing{.kind = view::Typing::Kind::Chord, .text = "Ctrl+A"};
        }
        if (!typed.has_value() && !typing_.editing()) {
            typed = letterOf(*event);
        }
        if (typed.has_value() && (typing_.editing() || typed->kind == view::Typing::Kind::Chord)) {
            typing_.type(*typed);
        }
        // A key pressed while the UI is navigated and no field holds the
        // keyboard may move focus or give a field the keyboard, which the
        // iterations do; the events after it wait for the next frame, so a
        // key typed after one that gave a field the keyboard reaches that
        // field however many a slow frame gathers. So may a key
        // pressed while navigation reaches a node but is not entered: the
        // game's sample may enter it, after the frame's navigation is
        // done, and a key after it would find navigation not yet entered.
        if (event->kind == window::EventKind::KeyDown && !typing_.editing() &&
            (navigation_.focused() || navigation_.reachable())) {
            awaitingRead_ = true;
            iterationsAwaited_ = 0;
            break;
        }
    }
    if (closing) {
        return end();
    }
    // The flown preview's view moved by what the input asked, at the
    // frame's pace.
    if (control_.flying() && settings_.preview != nullptr) {
        const execution::MonotonicInstant kNow = clock_.now();
        const double kSeconds = flown_.has_value() ? static_cast<double>((kNow - *flown_).nanoseconds) / 1e9 : 0.0;
        flown_ = kNow;
        settings_.preview->fly(kSeconds, static_cast<double>(asked_.height));
    }
    surfaces_.update(windows);
    if (const auto kState = windows.state(window_); kState.has_value()) {
        // A window kept hidden is told no size: it is the size it was
        // asked to be, as an editor's viewport is.
        const bool kSized = kState->size.width > 0 && kState->size.height > 0;
        views_.window({.width = kSized ? kState->size.width : asked_.width,
                       .height = kSized ? kState->size.height : asked_.height});
        views_.safeArea({.top = kState->safeArea.top,
                         .right = kState->safeArea.right,
                         .bottom = kState->safeArea.bottom,
                         .left = kState->safeArea.left});
    }
    // The platform's `suspending` comes in a frame of its own, after which
    // frames pause (Maul Window's mobile backends): the Host runs in it,
    // due or not, so its participants hear of it before then. A
    // headset's session tells its own as an iteration runs, heard
    // from the next.
    suspended_.store(platformSuspended_ || away_.away(), std::memory_order_release);
    const bool kTold = suspended_.load(std::memory_order_relaxed) != kWasSuspended;
    // After the first, only iterations due when the frame began, and only
    // while it is short: one made due by the frame's own slow work waits
    // for the next frame, with the input that came meanwhile.
    const execution::MonotonicInstant kBegan = clock_.now();
    const auto kCatchingUp = [&](int ran) {
        if (ran == 0) {
            return kBegan >= host_->due() || kTold;
        }
        const execution::MonotonicDuration kSpent = clock_.now() - kBegan;
        return ran < kMostIterationsPerFrame && host_->due() <= kBegan &&
               std::chrono::nanoseconds{kSpent.nanoseconds} < kLongestCatchingUp;
    };
    for (int ran = 0; kCatchingUp(ran); ++ran) {
        if (!host_->iterate()) {
            return end();
        }
        ++iterations_;
        suspended_.store(platformSuspended_ || away_.away(), std::memory_order_release);
        if (awaitingRead_ && (feed_.waiting() == 0 || ++iterationsAwaited_ >= kMostIterationsAwaited)) {
            awaitingRead_ = false;
        }
    }
    followAccess(windows);
    // What the iterations asked the player's gamepads to feel: nothing while
    // they play something else.
    followGamepads(windows);
    bridge_->feel(windows, hearsGamepads());
    followTextInput(windows);
    followCursor(windows);
#if RAWFRAME_THREADS
    const execution::MonotonicDuration kUntilDue = host_->due() - clock_.now();
    const auto kWait =
        std::min<std::chrono::nanoseconds>(std::chrono::nanoseconds{kUntilDue.nanoseconds}, kLongestWait);
    sleeper_.sleep(execution::MonotonicDuration{kWait.count()});
#endif
    return window::FrameOutcome::Continue;
}

void WindowHost::followGamepads(window::Windows& windows) {
    if (hearsGamepads() == std::exchange(heardGamepads_, hearsGamepads())) {
        return;
    }
    if (heardGamepads_) {
        axesUntold_ = true;
    } else {
        feed_.releaseAll();
        bridge_->still(windows);
    }
}

void WindowHost::followAccess(window::Windows& windows) {
    // A platform whose clients ask for the window's tree (Android, Windows,
    // macOS) is read once one first asks, so nothing is built where no
    // screen reader runs, and again for each view the window shows in,
    // as Android's changes with the activity. On Windows a tree of the name
    // alone stands there from before the window shows until one asks.
    if (accessible_ && (accessAsked_ || readBeforeShown_)) {
        const auto kHandles = windows.handles(window_);
        const auto kState = windows.state(window_);
        std::optional<ui::AccessSettings> settings;
        if (kHandles.has_value() && kState.has_value() && kState->scale > 0) {
#if defined(__ANDROID__)
            if (const auto* kAndroid = std::get_if<window::AndroidHandles>(&kHandles->handles)) {
                settings = ui::AccessSettings{.platform = ui::AccessPlatform::Android,
                                              .scale = kState->scale,
                                              .env = static_cast<ANativeActivity*>(kAndroid->activity)->env,
                                              .host = kAndroid->view};
            }
#endif
            if (const auto* kWin32 = std::get_if<window::Win32Handles>(&kHandles->handles)) {
                settings = ui::AccessSettings{
                    .platform = ui::AccessPlatform::Uia, .scale = kState->scale, .host = kWin32->window};
            } else if (const auto* kApple = std::get_if<window::AppleHandles>(&kHandles->handles)) {
                // AppKit and UIKit measure in points, which a UI pixel is.
                settings = ui::AccessSettings{.platform = kAppleAccess, .scale = 1, .host = kApple->view};
            }
        }
        if (settings.has_value() && settings->host != nullptr && settings->host != accessView_ &&
            ui::accessBuilt(settings->platform)) {
            accessView_ = settings->host;
            accessScale_ = settings->scale;
            accessPlatform_ = settings->platform;
            static_cast<void>(access_.open(*settings));
        }
    }
    // Until the player sees the game, how far its loading is is all there is
    // to read, from the first picture on: its UI starts long after that.
    std::optional<ui::AccessWaiting> waiting;
    if (const auto kState = windows.state(window_);
        kState.has_value() && (covering_.covers() || (readBeforeShown_ && !accessAsked_))) {
        waiting = ui::AccessWaiting{.name = accessName_,
                                    .share = covering_.covers() ? std::optional{covering_.share()} : std::nullopt,
                                    .width = kState->size.width,
                                    .height = kState->size.height};
    }
    static_cast<void>(access_.wait(std::move(waiting)));
    // The root the window hands its clients follows the access, made or
    // gone; only a platform that takes one has one.
    void* const kRoot = access_.access() != nullptr ? access_.access()->root() : nullptr;
    if (kRoot != accessRoot_ && windows.requestAccessibilityRoot(window_, kRoot).has_value()) {
        accessRoot_ = kRoot;
    }
    if (access_.access() == nullptr) {
        return;
    }
    if (const auto kState = windows.state(window_); kState.has_value() && kState->scale > 0) {
        if (accessPlatform_ != kAppleAccess && accessPlatform_ != ui::AccessPlatform::Aria &&
            kState->scale != accessScale_ && access_.setScale(kState->scale).has_value()) {
            accessScale_ = kState->scale;
        }
        // X11 says where a window is, in its pixels, and AT-SPI's screen is
        // the X screen; Wayland says not, and the window is its own screen.
        const auto kHandles = windows.handles(window_);
        if (kHandles.has_value() && std::holds_alternative<window::XcbHandles>(kHandles->handles)) {
            const std::array<std::int32_t, 2> kPlace = {
                static_cast<std::int32_t>(std::lround(kState->position.x * kState->scale)),
                static_cast<std::int32_t>(std::lround(kState->position.y * kState->scale))};
            if (kPlace != accessPlace_) {
                access_.setPlace(kPlace);
                accessPlace_ = kPlace;
            }
        }
    }
    // A platform that refuses an update leaves the UI as it was last read;
    // the game plays on.
    static_cast<void>(access_.update());
}

void WindowHost::followTextInput(window::Windows& windows) {
    // A phone's on-screen keyboard while a field edits, laid out for what it
    // takes, and let go when editing stops; asked for again as the player taps
    // the field again, since one they closed stays closed until then; what it
    // covers, each frame, so the field is kept clear of it. A platform without one answers
    // Unsupported, and covers nothing.
    const std::optional<view::KeyboardKind> kKeyboard =
        typing_.editing() ? std::optional{typing_.keyboard()} : std::nullopt;
    if (kKeyboard != keyboard_ || (kKeyboard.has_value() && typing_.asked() != keyboardAsked_)) {
        static_cast<void>(windows.requestVirtualKeyboard(
            window_, kKeyboard.has_value(), purposeOf(kKeyboard.value_or(view::KeyboardKind::Text))));
        keyboard_ = kKeyboard;
        keyboardAsked_ = typing_.asked();
    }
    if (const auto kState = windows.state(window_); kState.has_value()) {
        const window::Rect& kCovered = kState->virtualKeyboard;
        typing_.cover(
            kCovered.width > 0 && kCovered.height > 0
                ? std::optional{view::UiTyping::Caret{kCovered.x, kCovered.y, kCovered.width, kCovered.height}}
                : std::nullopt);
    }
    const std::optional<view::UiTyping::Caret> kCaret = typing_.editing() ? typing_.caret() : std::nullopt;
    if (kCaret == textInput_) {
        return;
    }
    // A platform without text input refuses; its keys still edit, and the
    // requests are not repeated until the caret moves. Text input is asked
    // for only as editing starts or stops, so moving the caret leaves the
    // input method's composition alone.
    if (kCaret.has_value()) {
        static_cast<void>(windows.requestTextInputCaret(
            window_,
            window::Rect{.x = (*kCaret)[0], .y = (*kCaret)[1], .width = (*kCaret)[2], .height = (*kCaret)[3]}));
    }
    if (kCaret.has_value() != textInput_.has_value()) {
        static_cast<void>(windows.requestTextInput(window_, kCaret.has_value()));
    }
    textInput_ = kCaret;
}

void WindowHost::stop(window::Windows& /*windows*/, const result::Status& /*status*/) {
    if (host_ != nullptr && !exit_.has_value()) {
        exit_ = host_->stop();
    }
}

window::FrameOutcome WindowHost::end() {
    exit_ = host_->stop();
    return window::FrameOutcome::Stop;
}

} // namespace rawframe::window_host
