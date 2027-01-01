#pragma once

// A Host driven from a window's frames: the process's one
// window, whose raw input the Host's participants get as the player's
// devices (`rawframe.input.feed`), and each frame every Host iteration due,
// then what they asked the player's gamepads to feel. The window's
// surface is lent too (`rawframe.window.surfaces`), read in each
// frame before the Host runs, for the device to present to; and the local
// players' views (`rawframe.view.player_views`), told the window's
// size each frame, for the presentation to write and the sample to read,
// and what the UI takes of the pointer (`rawframe.view.ui_pointing`),
// which the UI answers and each player's input asks as a press begins.
// The window system owns the loop on every platform, so a desktop client
// and a page run the same program: `window::run` returns when it stops on
// a desktop, and at once on the web, where the page's frames go on.
//
//   window.width, window.height   the window's size, logical pixels
//                                 (1280 by 720)
//   window.x, window.y            its content's place on the screen, either naming it;
//                                 where the system places it otherwise

#include "rawframe/host/host.h"
#include "rawframe/input/feed.h"
#include "rawframe/input_window/bridge.h"
#include "rawframe/result/result.h"
#include "rawframe/ui/access.h"
#include "rawframe/view/asides.h"
#include "rawframe/view/clipboard.h"
#include "rawframe/view/closing.h"
#include "rawframe/view/control.h"
#include "rawframe/view/covering.h"
#include "rawframe/view/cursor.h"
#include "rawframe/view/dialogs.h"
#include "rawframe/view/dropping.h"
#include "rawframe/view/headset.h"
#include "rawframe/view/locales.h"
#include "rawframe/view/navigation.h"
#include "rawframe/view/players.h"
#include "rawframe/view/pointing.h"
#include "rawframe/view/preview.h"
#include "rawframe/view/showing.h"
#include "rawframe/view/typing.h"
#include "rawframe/window/surfaces.h"
#include "rawframe/window/windows.h"
#include "rawframe/window_host/pen.h"
#include "rawframe/world_kest/loading_picture.h"
#include "rawframe/world_tooling/forwarding.h"

#include <array>
#include <atomic>
#include <deque>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace rawframe::window_host {

struct WindowHostSettings {
    std::string title = "Rawframe";
    /// What else the host lends its participants beside the player's
    /// devices (a page's sound), each outliving the WindowHost.
    std::vector<composition::LentCapability> lent;
    /// The camera an authoring preview looks through, if the host shows
    /// one: a left press while it looks is kept as the ray it makes.
    /// It outlives the WindowHost.
    view::PreviewCamera* preview = nullptr;
    /// Input to act on as the window's, before the window's own, if the
    /// host shows a preview an editor plays in its viewport. It
    /// outlives the WindowHost.
    world_tooling::Injection* injection = nullptr;
    /// The window's icon, its images' pixels outliving the WindowHost;
    /// none for the platform's own. A configuration's
    /// `window.icon` is shown instead.
    std::vector<window::IconImage> icon;
};

class WindowHost final : public window::Program {
public:
    /// `request` and what it points to outlive the WindowHost; its lent
    /// capabilities are replaced by the player's devices and the settings'.
    explicit WindowHost(const host::HostRequest& request, WindowHostSettings settings = {});

    result::Status start(window::Windows& windows) override;
    window::FrameOutcome frame(window::Windows& windows) override;
    void stop(window::Windows& windows, const result::Status& status) override;

    /// The window it shows; none before it starts.
    [[nodiscard]] window::WindowId window() const noexcept {
        return window_;
    }

    /// How the Host ended, or nothing while it runs or when it never did.
    [[nodiscard]] std::optional<host::HostExit> exit() const noexcept {
        return exit_;
    }

private:
    window::FrameOutcome end();
    /// Asks the platform for text input, at the caret, while a UI field
    /// holds focus, and to stop when none does.
    void followTextInput(window::Windows& windows);
    /// Carries out the cursor the game asked for (`rawframe.view.cursor`)
    /// when it changes, shown free and plain while the UI holds focus
    /// or a field takes the keyboard.
    void followCursor(window::Windows& windows);
    /// A capture the platform refused until a press (the web's pointer
    /// lock) is asked again at the next press.
    void takeCursor(window::Windows& windows, const window::Event& event);
    /// The UI's readers told what changed, the window's scale and, on X11,
    /// its place first; on Android, Windows, and macOS, read once a
    /// client asks, for each view, its root handed to the window.
    void followAccess(window::Windows& windows);
    /// The window made hidden shown, over the whole screen where it was made so.
    [[nodiscard]] result::Status show(window::Windows& windows);

    host::HostRequest request_;
    WindowHostSettings settings_;
    input::Feed feed_;
    window::Surfaces surfaces_;
    view::PlayerViews views_;
    view::UiPointing pointing_;
    /// What lands on the area an editor shows a game over, handed to it:
    /// whether the press held was handed over, and whether the
    /// pointer is over the area.
    world_tooling::Forwarding forwarding_;
    /// An editor's input to act on as the window's, oldest first.
    std::deque<window::Event> injected_;
    /// The size the window was asked to be.
    window::LogicalSize asked_;
    bool forwardedPress_ = false;
    bool forwardedOver_ = false;
    /// Whether `event` was handed over, in place of acted on.
    bool forwarded(const window::Event& event);
    /// Told while a loading's screen covers the game, and the last record of
    /// where the pointer went meanwhile. What a player lets go of still arrives.
    view::Covering covering_;
    view::PreferredLocales locales_;
    /// Whether the window still has the color of the game's loading, which goes
    /// once that covers it no more, or says that it never will.
    bool loadingColor_ = false;
    world_kest::LoadingPlace loading_;
    std::optional<window::Event> pointerCovered_;
    /// Whether the sticks and triggers are to be read again: what was held was
    /// let go of, or the game was covered.
    bool axesUntold_ = false;
    /// Whether `event` is withheld while the game is covered.
    bool coveredFrom(const window::Event& event);
    view::UiTyping typing_;
    view::UiNavigation navigation_;
    /// Where the window's UI is read for assistive technology, and
    /// the scale and place it was last told.
    ui::AccessSeat access_;
    float accessScale_ = 1;
    std::optional<std::array<std::int32_t, 2>> accessPlace_;
    /// Whether `ui.accessibility` lets the UI be read, whether a client
    /// asked for the window's tree, the platform and the view the access
    /// was made for, and the root last handed to the window.
    bool accessible_ = true;
    bool accessAsked_ = false;
    /// Whether the window has a tree of its name alone before it shows, for a
    /// reader that looks then and not again.
    bool readBeforeShown_ = false;
    /// What a screen reader calls the window's loading.
    std::string accessName_;
    ui::AccessPlatform accessPlatform_ = ui::AccessPlatform::Copy;
    void* accessView_ = nullptr;
    void* accessRoot_ = nullptr;
    /// Whether the feed was last told a field takes text.
    bool toldEditing_ = false;
    /// Whether a key ended a frame's reading and the players' input has
    /// not read it yet: the events after it wait until it has.
    bool awaitingRead_ = false;
    /// Iterations run while it waited, so a game whose input reads nothing
    /// does not hold its events for ever.
    int iterationsAwaited_ = 0;
    /// Whether the players' gamepads play: `input.gamepads`, true unless
    /// told false.
    bool gamepads_ = true;
    /// Whether the window has the focus, and whether they play without it too:
    /// `input.gamepads_unfocused`, false unless told true.
    bool inFront_ = false;
    bool gamepadsUnfocused_ = false;
    /// Whether they were heard when last looked at.
    bool heardGamepads_ = false;
    /// Whether the player is at this game: its window in front, or a headset
    /// showing it.
    [[nodiscard]] bool hearsGamepads() const noexcept {
        return inFront_ || gamepadsUnfocused_ || away_.shown();
    }
    /// Lets go of what is held on them, and stills them, as they are heard no
    /// more; has their sticks read as they are again.
    void followGamepads(window::Windows& windows);
    /// Whether the mouse is played as a finger, `input.touch_from_mouse`,
    /// and whether that finger touches.
    bool touchFromMouse_ = false;
    bool fingerDown_ = false;
    /// `event` made a finger's where the mouse plays one; whether it is
    /// still acted on, a touch screen having no hover or other buttons.
    bool asFinger(window::Event& event) noexcept;
    /// A pen's records, made the mouse's or a finger's before anything reads them.
    Pen pen_;
    /// What the preview's input does to its camera: flown as an editor's
    /// viewport camera where `preview.flight` says so, the input then the
    /// preview's and the game hearing none of it; and when it was last
    /// flown.
    view::PreviewControl control_;
    std::optional<execution::MonotonicInstant> flown_;
    /// The caret the platform was last asked for text input at, none while
    /// it was not asked.
    std::optional<view::UiTyping::Caret> textInput_;
    /// The on-screen keyboard last asked for, by the kind the field took;
    /// none while it was let go.
    std::optional<view::KeyboardKind> keyboard_;
    /// What the UI said it was asked by then (`UiTyping::asked`).
    std::uint64_t keyboardAsked_ = 0;
    /// The cursor the game asks for, and what of it the window was last
    /// asked: its revision, whether the UI's focus freed it, the mode,
    /// whether the mode's request was refused, and that request.
    view::Cursor cursor_;
    std::uint64_t cursorShown_ = 0;
    bool cursorFree_ = false;
    bool cursorAsked_ = false;
    window::CursorMode cursorMode_ = window::CursorMode::Visible;
    bool cursorRefused_ = false;
    window::RequestId cursorRequest_{};
    window::WindowId window_;
    /// From the platform's `suspending` until its `resumed`, and
    /// while a headset shows the person nothing.
    bool platformSuspended_ = false;
    view::HeadsetAway away_;
    /// Files dropped on the window, held for an editor.
    view::FilesDropped dropped_;
    /// An editor's file dialogs: asked, shown over the window, and
    /// each request's ticket until it completes.
    view::FileDialogs dialogs_;
    view::WindowClosing closing_;
    /// An editor's windows beside this one: each key and window
    /// open, and each closed, its surface let go, until an iteration has
    /// run since and it is destroyed.
    view::WindowAsides asides_;
    std::vector<std::pair<std::uint64_t, window::WindowId>> asideWindows_;
    std::vector<std::pair<window::WindowId, std::uint64_t>> asidesClosed_;
    std::uint64_t iterations_ = 0;
    /// What an editor asked of its asides acted on.
    void followAsides(window::Windows& windows);
    /// Whether `event` was an aside's and taken as one: its pointer's and
    /// its closing; its keys are the window's typing.
    bool aside(const window::Windows& windows, const window::Event& event);
    /// An editor's clipboard: what it writes put there, and each
    /// read's request kept with its ticket until it completes.
    view::Clipboard clipboard_;
    std::vector<std::pair<window::RequestId, std::uint64_t>> clipboardReads_;
    void followClipboard(window::Windows& windows);
    /// Whether `event` completed a clipboard read, answered to the editor.
    bool clipboardRead(const window::Windows& windows, const window::Event& event);
    /// Lent where the window waits hidden until asked.
    view::WindowShowing showing_;
    bool showWhenAsked_ = false;
    /// It was made hidden and not shown since.
    bool hidden_ = false;
    /// It was made to fill the screen.
    bool fullscreen_ = false;
    std::vector<std::pair<window::RequestId, std::uint64_t>> dialogsShown_;
    /// The pixels of the icon `window.icon` names.
    std::vector<std::vector<std::uint8_t>> iconPixels_;
    /// Either, as the Host's frames tell its participants.
    std::atomic<bool> suspended_{false};
    std::atomic<composition::Shown> shown_{composition::Shown::InFront};
    std::vector<composition::LentCapability> lent_;
    std::optional<input_window::Bridge> bridge_;
    std::unique_ptr<host::Host> host_;
    execution::SteadyClock clock_;
    /// What the loop waits on between iterations: precise on Windows,
    /// where a plain sleep of 4 ms takes 15.6.
    execution::Sleeper sleeper_;
    std::optional<host::HostExit> exit_;
};

} // namespace rawframe::window_host
