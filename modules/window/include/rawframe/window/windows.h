#pragma once

// The windows of a client process and the loop that runs them.
// `run` hands the process's main thread to the window system. On desktops
// that call returns when the program stops; where the platform owns the
// loop (the web, mobile) it drives the same calls. The program cannot tell
// the two apart, so a client host iterates its Host once per frame and
// never blocks in one.
//
// Every change to a window is a request: the call returns its id at once,
// the platform's answer arrives later as notifications and then a
// RequestCompleted record. Nothing here calls back into the program except
// `run` itself, and only between frames.

#include "rawframe/result/result.h"
#include "rawframe/window/events.h"
#include "rawframe/window/handles.h"

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace rawframe::window {

enum class CursorMode : std::uint8_t {
    Visible,
    Hidden,
    /// Locked and hidden; RawPointerDelta records report the motion.
    Captured,
    Confined,
    ConfinedHidden
};

/// The system's cursor images.
enum class CursorShape : std::uint8_t {
    Default,
    Text,
    Pointer,
    Crosshair,
    Move,
    ResizeEastWest,
    ResizeNorthSouth,
    ResizeNortheastSouthwest,
    ResizeNorthwestSoutheast,
    NotAllowed,
    Wait,
    Progress
};

struct WindowSettings {
    /// UTF-8, at most the title limit.
    std::string title;
    LogicalSize size{.width = 1280, .height = 720};
    Mode mode = Mode::Windowed;
    bool visible = true;
    bool resizable = true;
    /// What it shows where it holds no picture, 0xRRGGBB in sRGB, until
    /// `requestBackground`: black unless the program knows what its first will
    /// be. Wayland shows no window before that, and on Android the activity's
    /// theme decides.
    std::uint32_t background = 0;
    /// The window it belongs to, or none: an owned window stays above its
    /// owner and is destroyed with it, as an editor's panels apart are.
    WindowId owner{};
};

/// What the program has been told about a window so far: the values of the
/// notifications drained until now, never a guess at the platform's state.
struct WindowState {
    LogicalSize size;
    PixelSize pixelSize;
    float scale = 0;
    Position position;
    Mode mode = Mode::Windowed;
    /// WindowCreated was drained.
    bool created = false;
    bool visible = false;
    bool focused = false;
    bool occluded = false;
    /// Between SurfaceLost and SurfaceRestored.
    bool surfaceLost = false;
    /// The window accepts text (a TextInput request answered done).
    bool textInput = false;
    /// An input method composes.
    bool composing = false;
    /// The monitor that shows most of the window, zero before the platform
    /// says.
    MonitorId monitor;
    /// One more at creation and at each SurfaceRestored.
    std::uint32_t surfaceGeneration = 0;
    /// What the platform's own bars and the screen's cutouts cover of the
    /// window, a phone's notch and home indicator: nought where nothing
    /// does.
    Insets safeArea;
    /// The part of the window an on-screen keyboard covers, in logical
    /// pixels; empty while none shows.
    Rect virtualKeyboard;
};

/// What a text field takes, which picks an on-screen keyboard's layout.
enum class InputPurpose : std::uint8_t {
    Text,
    Number,
    Email,
    Password,
    Url
};

/// What the platform tells now of the monitor showing a window, for its
/// HDR capability record: whether it reports HDR facts at
/// all, whether HDR output is on, its peak luminance, and the luminance it
/// shows SDR white at, in nits, nought where it does not tell. Facts may
/// lag the platform's events: they are read again, never kept.
struct DisplayFacts {
    bool reported = false;
    bool hdrOn = false;
    float peakNits = 0;
    float sdrWhiteNits = 0;
    friend constexpr bool operator==(const DisplayFacts&, const DisplayFacts&) noexcept = default;
};

/// The named limits. Each is a hard ceiling: a
/// request past one is refused with OverLimit, and discrete input past its
/// queue becomes InputStateReset. The values are the Maul Window defaults
/// until a presentation profile names its own.
struct Limits {
    std::uint16_t windows = 8;
    std::uint16_t requestsPerWindow = 32;
    std::uint16_t notificationsPerWindow = 256;
    std::uint16_t titleBytes = 1024;
    /// Per window and per class (discrete, motion, raw deltas, wheel).
    std::uint16_t inputPerWindow = 256;
    std::uint16_t textBytesPerWindow = 4096;
    std::uint16_t monitors = 16;
    std::uint16_t gamepads = 8;
    std::uint16_t droppedFiles = 256;
    std::uint32_t dropBytes = 1u << 20;
};

struct Platform;

/// An image of a window's icon: RGBA with straight alpha, 8 bits a
/// channel, rows from the top, at most 256 pixels a side.
struct IconImage {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::span<const std::uint8_t> pixels;
};

/// A file dialog to show: what it chooses, its title, the absolute
/// folder it opens in, the name a save offers, and the kinds of file it
/// offers, each a name and its extensions without dots joined by ';'; all
/// empty for the platform's own.
struct FileDialog {
    enum class Kind : std::uint8_t {
        Open,
        OpenMany,
        Save,
        Folder
    };
    Kind kind = Kind::Open;
    std::string title;
    std::string folder;
    std::string name;
    std::vector<std::pair<std::string, std::string>> filters;
};

/// What a file dialog chose.
struct DialogFiles {
    /// Absolute paths, as validated UTF-8.
    std::vector<std::string> paths;
    /// Some chosen files were left out: the platform could not give them
    /// as paths.
    bool truncated = false;
};

/// The running window system, lent to the program for the length of one
/// of its calls. Main thread only, as every call of the program is.
class Windows {
public:
    Windows(const Windows&) = delete;
    Windows& operator=(const Windows&) = delete;

    /// Creates a window. Its id is good at once; WindowCreated follows when
    /// the platform has made it, then the request's completion.
    [[nodiscard]] result::Result<WindowId> create(const WindowSettings& settings);

    /// Destroys a window at once, after the program released its surfaces:
    /// the id goes stale, its requests complete as cancelled, and
    /// WindowDestroyed follows. Its undrained records are dropped.
    [[nodiscard]] result::Status destroy(WindowId window);

    [[nodiscard]] result::Result<WindowState> state(WindowId window) const;

    /// The window's native handles for its current surface generation:
    /// State while it has no surface (before WindowCreated, and between
    /// SurfaceLost and SurfaceRestored). For the seam to the device only
    /// (`Surfaces`), never to be kept past the generation.
    [[nodiscard]] result::Result<HandleBundle> handles(WindowId window) const;
    /// What the platform tells now of the monitor showing most of `window`;
    /// none known before it says which monitor, and for one gone.
    [[nodiscard]] DisplayFacts display(WindowId window) const;
    /// The languages the person prefers, as the system has them: BCP 47 tags,
    /// the most preferred first, separated by commas; empty where it says none.
    [[nodiscard]] std::string preferredLocales() const;

    [[nodiscard]] result::Result<RequestId> requestTitle(WindowId window, std::string_view title);
    /// Answered by Resized and PixelSizeChanged with what the platform
    /// chose, which may differ.
    [[nodiscard]] result::Result<RequestId> requestSize(WindowId window, LogicalSize size);
    /// Wayland lets no program place its windows and answers Unsupported.
    [[nodiscard]] result::Result<RequestId> requestPosition(WindowId window, Position position);
    [[nodiscard]] result::Result<RequestId> requestMode(WindowId window, Mode mode);
    [[nodiscard]] result::Result<RequestId> requestVisible(WindowId window, bool visible);
    [[nodiscard]] result::Result<RequestId> requestFocus(WindowId window);
    [[nodiscard]] result::Result<RequestId> requestCursorMode(WindowId window, CursorMode mode);
    /// One of the system's cursor images over the window, in place of an
    /// image cursor until one is asked for again.
    [[nodiscard]] result::Result<RequestId> requestCursorShape(WindowId window, CursorShape shape);
    /// A cursor made from `images` over the window: the cursor at scale 1
    /// first, then the same at higher scales, larger, at most four and 128
    /// pixels a side, its hotspot in the first image's pixels from its top
    /// left. The window keeps it until another image or a shape is asked
    /// for, or the window goes. iOS answers Unsupported.
    [[nodiscard]] result::Result<RequestId> requestCursorImage(WindowId window,
                                                               std::span<const IconImage> images,
                                                               std::uint32_t hotspotX,
                                                               std::uint32_t hotspotY);
    /// While a window accepts text, input methods compose into it and the
    /// keys they consume make no key records.
    [[nodiscard]] result::Result<RequestId> requestTextInput(WindowId window, bool enabled);
    /// Where the window's caret is, which places the input method's
    /// candidate list; the window keeps it while text input is off and on
    /// again. Ask again to move it.
    [[nodiscard]] result::Result<RequestId> requestTextInputCaret(WindowId window, Rect caret);
    /// Shows or hides the on-screen keyboard over a window, laid out for
    /// what the field takes, where the platform has one; others answer
    /// Unsupported. The window state's `virtualKeyboard` says what it
    /// covers.
    [[nodiscard]] result::Result<RequestId>
    requestVirtualKeyboard(WindowId window, bool visible, InputPurpose purpose = InputPurpose::Text);
    /// Hands the platform's accessibility clients the root of the window's
    /// tree, which the program's adapter implements, or none: on
    /// Android an `AccessibilityNodeProvider`'s global reference, kept by
    /// the window while it is the root. X11, Wayland, and the web take no
    /// root and answer Unsupported.
    [[nodiscard]] result::Result<RequestId> requestAccessibilityRoot(WindowId window, void* root);
    /// Shows the platform's file dialog over `window`: the window
    /// stays live and frames go on; its completion is Done with the paths
    /// chosen, which `dialogFiles` reads until the next dialog completes,
    /// Cancelled when the user closes it, and Unsupported where there are
    /// no paths (the web).
    [[nodiscard]] result::Result<RequestId> requestFileDialog(WindowId window, const FileDialog& dialog);
    /// The window's icon, as its title bar, the taskbar, and the window
    /// switcher show it, at most four images, each platform taking the
    /// nearest; none for the platform's own. The web and Wayland
    /// compositors without toplevel icons answer Unsupported.
    [[nodiscard]] result::Result<RequestId> requestIcon(WindowId window, std::span<const IconImage> images);
    /// What the window shows where it holds no picture, as
    /// `WindowSettings::background`, which this takes the place of. Android and
    /// Wayland answer Unsupported.
    [[nodiscard]] result::Result<RequestId> requestBackground(WindowId window, std::uint32_t background);
    /// What a file dialog completed Done with.
    [[nodiscard]] result::Result<DialogFiles> dialogFiles(RequestId request) const;
    /// Puts UTF-8 `text` on the clipboard, and asks for the clipboard's
    /// text, which `clipboardText` reads once the read completes Done:
    /// later on the web, where the browser may ask the user first,
    /// and only for a focused window on Wayland.
    [[nodiscard]] result::Result<RequestId> requestClipboardWrite(WindowId window, std::string_view text);
    [[nodiscard]] result::Result<RequestId> requestClipboardRead(WindowId window);
    [[nodiscard]] result::Result<std::string> clipboardText(RequestId request) const;

    /// Runs a gamepad's motors, the heavy low-frequency one and the light
    /// high-frequency one, each from nought to one, for `milliseconds` or
    /// until asked again: the latest wins, and nought milliseconds stops
    /// them. Unsupported for a gamepad without motors, Stale for one gone.
    [[nodiscard]] result::Status rumble(GamepadId gamepad, float low, float high, std::uint32_t milliseconds);

    /// Every stick and trigger of each mapped gamepad as it stands now, as the
    /// record that would tell it: one that does not move tells nothing, so this
    /// is how it is known after what was held was let go of, or records were
    /// not acted on.
    [[nodiscard]] std::vector<Event> gamepadAxes() const;

    /// Takes the next record in the order the platform gave them, across
    /// windows; nothing once the frame's records are drained. A frame drains
    /// them all, or the next frame starts behind.
    [[nodiscard]] std::optional<Event> next();

private:
    friend struct Platform;
    /// Lets go of the image cursor `window` keeps, if any.
    void releaseCursor(WindowId window) noexcept;
    explicit Windows(Platform& platform) noexcept : platform_(&platform) {
    }

    Platform* platform_;
};

enum class FrameOutcome : std::uint8_t {
    Continue,
    Stop
};

/// A client as the window system runs it.
class Program {
public:
    virtual ~Program() = default;

    /// Once, when the platform allows windows. A failure skips the frames
    /// and goes to stop with it.
    [[nodiscard]] virtual result::Status start(Windows& windows) = 0;
    /// Once a frame: drains the records, then does the frame's work.
    [[nodiscard]] virtual FrameOutcome frame(Windows& windows) = 0;
    /// Once at the end, with start's failure or success; the windows still
    /// exist.
    virtual void stop(Windows& windows, const result::Status& status) = 0;
};

/// A message the platform shows in a box of its own, which waits for the
/// person to close it: one a program shows where it can draw nothing
/// of its own, before any window or without a device to draw one with.
struct Message {
    enum class Kind : std::uint8_t {
        Information,
        Warning,
        Error
    };
    std::string title;
    std::string text;
    Kind kind = Kind::Error;
};

/// Shows `message` and returns once it is closed: on the main thread only.
/// Unsupported where the platform has no box to show (Android, a Linux
/// without zenity or kdialog); invalid for text that is not UTF-8, holds a
/// NUL, or passes 512 bytes of title or 8,192 of text.
[[nodiscard]] result::Status showMessage(const Message& message);

struct RunSettings {
    Limits limits;
};

/// Runs a program on the platform's window system: start, the frames until
/// one asks to stop, then stop. Fails with Platform when there is no window
/// system to reach, OverLimit when the limits' storage cannot be had,
/// Invalid for a zero limit, and with start's failure. On the web it
/// returns success once start succeeded, while the page's frames run the
/// program on: the program outlives its stop, where its cleanup belongs.
/// Never from inside a running program.
[[nodiscard]] result::Status run(Program& program, const RunSettings& settings);

#if defined(__ANDROID__)
/// What an Android program runs. There the platform starts a program, not a
/// `main` that calls run: Maul Window's activity asks for it when the first
/// activity is created, and runs it as run would. The
/// program outlives every activity and the call that gave it.
struct AndroidStart {
    /// None for a program that cannot run: its activity finishes.
    Program* program = nullptr;
    RunSettings settings;
};

/// Defined by the program's own library, once in a process: what the
/// window module hands Maul Window's activity.
[[nodiscard]] AndroidStart androidStart() noexcept;
#endif

} // namespace rawframe::window
