#pragma once

// A UI tree as assistive technology reads it (the push
// tree): from a root's subtree Maul UI builds updates of the nodes
// that changed, each whole, the focus with every one, and they are handed
// to the platform's adapter, AT-SPI's on Linux, or to a copy of the tree
// where no adapter is built. Nothing is built for a root until an access is
// made for it, and nothing after it is destroyed. Main thread only, as the
// tree's other calls are.

#include "rawframe/composition/participant.h"
#include "rawframe/result/result.h"
#include "rawframe/ui/tree.h"

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace rawframe::ui {

enum class AccessPlatform : std::uint8_t {
    /// A copy of the tree and no platform: tests, and platforms whose
    /// adapter this build leaves out.
    Copy,
    /// AT-SPI's accessibility bus (Linux): the address AT_SPI_BUS_ADDRESS
    /// names, else the one the session bus gives.
    Atspi,
    /// Android's accessibility framework: a node provider for the
    /// view `AccessSettings::host` names, which the window gives as its
    /// root.
    Android,
    /// UI Automation (Windows): providers for the window
    /// `AccessSettings::host` names, the root's answering the window's
    /// WM_GETOBJECT.
    Uia,
    /// NSAccessibility (macOS): elements under the view
    /// `AccessSettings::host` names, the root its child.
    AppKit,
    /// UIAccessibility (iOS): elements under the view
    /// `AccessSettings::host` names, the root its container.
    UiKit,
    /// The page's elements (the web): one per shown node in the
    /// element over the canvas `AccessSettings::selector` names, which the
    /// browser gives its clients. None are built until a screen reader's
    /// user presses the hidden button the adapter puts there first.
    Aria
};

struct AccessSettings {
    AccessPlatform platform = AccessPlatform::Copy;
    /// The application's name, as AT-SPI lists it.
    std::string application = "Rawframe";
    /// Device pixels a UI pixel; AppKit's and UIKit's points, which a UI
    /// pixel is; the page's CSS pixels for ARIA.
    float scale = 1;
    /// Where the window's client area is on the screen, in device pixels,
    /// where the platform says (X11); none where it does not (Wayland).
    std::optional<std::array<std::int32_t, 2>> place;
    /// The most nodes the platform's copy holds.
    std::uint32_t nodes = 4096;
    /// Android's: the main thread's `JNIEnv*`.
    void* env = nullptr;
    /// What the tree lies in, its origin the tree's: Android's
    /// `android.view.View` (a `jobject`), the Win32 window (an `HWND`),
    /// AppKit's `NSView`, or UIKit's `UIView`; the access holds a reference
    /// of its own where the
    /// platform counts them.
    void* host = nullptr;
    /// ARIA's: the CSS selector of the element over the canvas.
    std::string selector;
};

/// What a screen reader asked of a node, for the UI's owner to do as
/// its own input would: a press, as a pointer's or navigation's, and focus,
/// as navigation's; in a field, its selection set and a range of its text
/// replaced, as typing does: a browser's screen reader types into the
/// page's own field, which hands each edit on. Scrolls the tree does itself.
struct AccessRequest {
    enum class Kind : std::uint8_t {
        Press,
        Focus,
        Select,
        Replace
    };
    Kind kind = Kind::Press;
    Node node;
    /// Bytes into the field's text: Select's selection, the caret at
    /// `focus`; Replace's range, either way round.
    std::uint32_t anchor = 0;
    std::uint32_t focus = 0;
    /// What Replace puts there, UTF-8.
    std::string text;
    friend bool operator==(const AccessRequest&, const AccessRequest&) = default;
};

/// What is read of a window before its UI is: a game that loads, as one
/// indicator over the whole window, or the window's name alone.
struct AccessWaiting {
    std::string name;
    /// How far it is, from nought to one; none where nothing loads.
    std::optional<float> share;
    /// The window, in its logical pixels.
    float width = 0;
    float height = 0;
    friend bool operator==(const AccessWaiting&, const AccessWaiting&) = default;
};

/// Whether this build has `platform`'s adapter.
[[nodiscard]] bool accessBuilt(AccessPlatform platform) noexcept;

class Access {
public:
    /// `root`'s subtree of `tree`, read from now on; `tree` outlives it.
    /// Refused (`Unavailable`) where the platform cannot be reached, as a
    /// machine with no accessibility bus.
    [[nodiscard]] static result::Result<std::unique_ptr<Access>>
    create(Tree& tree, Node root, const AccessSettings& settings);
    /// One that reads no tree yet.
    [[nodiscard]] static result::Result<std::unique_ptr<Access>> create(const AccessSettings& settings);

    Access(const Access&) = delete;
    Access& operator=(const Access&) = delete;
    /// No longer read: the root stops building updates.
    ~Access();

    /// `root`'s subtree of `tree` from now on, in place of what was read.
    [[nodiscard]] result::Status read(Tree& tree, Node root);
    /// No tree from now on, before the one read goes.
    void leave() noexcept;
    /// `waiting` is read alone, focused so that it is told as it begins, and
    /// nothing of the tree, until it is none.
    [[nodiscard]] result::Status wait(std::optional<AccessWaiting> waiting);

    /// What changed in the subtree since the last update handed on, and
    /// the platform's messages answered; once a frame, after the tree's
    /// changes for it.
    [[nodiscard]] result::Status update();
    /// The window's scale and place changed.
    [[nodiscard]] result::Status setScale(float scale);
    void setPlace(std::array<std::int32_t, 2> place) noexcept;

    /// The tree as the platform was last given it, one node a line, as
    /// Maul UI writes it: what a screen reader reads.
    [[nodiscard]] std::string written() const;

    /// The node the platform was last told holds focus, none for the root.
    [[nodiscard]] std::optional<Node> focused() const;

    /// The root the window hands the platform's clients, where the
    /// platform takes one, which lives while the access does: Android's
    /// node provider, UI Automation's root provider, AppKit's root
    /// element; none for AT-SPI and a copy.
    [[nodiscard]] void* root() const noexcept;

    /// What screen readers asked since last taken, oldest first.
    [[nodiscard]] std::vector<AccessRequest> takeRequests();
    /// A request as a platform gives it: one of a node the tree holds is
    /// kept for its owner, a scroll is done, anything else is refused.
    /// Whether it was taken. Platforms call it while they are updated;
    /// tests, to play a screen reader.
    bool ask(const AccessRequest& request);

    struct State;

private:
    explicit Access(std::unique_ptr<State> state) noexcept;
    std::unique_ptr<State> state_;
};

/// Where a window's UI is read for assistive technology: the program
/// that runs the window lends it to its Host as `rawframe.ui.access`, the
/// participant whose tree is the window's UI seats its tree there, and the
/// program opens it when the platform is to be told and updates it each
/// frame, after its Host's iterations, on the same thread. The access it
/// makes goes with the tree when the tree leaves, so it never outlives it,
/// but where something is waited for.
class AccessSeat {
public:
    AccessSeat() = default;
    AccessSeat(const AccessSeat&) = delete;
    AccessSeat& operator=(const AccessSeat&) = delete;

    /// The UI's side: `root`'s subtree of `tree` is the window's, read once
    /// the seat is open; the access made then, if it was, is answered.
    /// `tree` stays until `leave`.
    [[nodiscard]] result::Status seat(Tree& tree, Node root);
    /// The UI's side, before its tree goes: no longer read.
    void leave() noexcept;
    /// The UI's side: each of the tree's pixels is `factor` of the
    /// window's logical ones, as an editor's own interface scale makes it;
    /// the program's scale is told the platform times it.
    [[nodiscard]] result::Status setTreeScale(float factor);

    /// The program's side: the window is read with `settings` from the time
    /// a tree is seated, or now when one is; what the seated tree's access
    /// answered, as `seat` does.
    [[nodiscard]] result::Status open(const AccessSettings& settings);
    /// The program's side: while there is a `waiting` it is read alone, with
    /// or without a tree seated, and nothing is asked of the UI's owner. The
    /// same access goes on to the tree after it, so what a screen reader holds
    /// of the window stays good.
    [[nodiscard]] result::Status wait(std::optional<AccessWaiting> waiting);
    /// The program's side, once a frame: what changed, handed on.
    [[nodiscard]] result::Status update();
    [[nodiscard]] result::Status setScale(float scale);
    void setPlace(std::array<std::int32_t, 2> place) noexcept;

    /// The access being read, none before one is made.
    [[nodiscard]] const Access* access() const noexcept {
        return access_.get();
    }
    [[nodiscard]] Access* access() noexcept {
        return access_.get();
    }
    /// The UI's side: what screen readers asked since last taken.
    [[nodiscard]] std::vector<AccessRequest> takeRequests();

    /// What came of making the tree's access: read from when nothing is
    /// waited for any more.
    struct Outcome {
        bool read = false;
        /// Why it is not read.
        std::string reason;
    };
    /// The UI's side: what came of it the last time, once each; the program
    /// may open the seat long after the tree was seated.
    [[nodiscard]] std::optional<Outcome> takeOutcome() noexcept;

private:
    [[nodiscard]] result::Status make();
    /// `waiting_` in the tree's pixels.
    [[nodiscard]] std::optional<AccessWaiting> shownWaiting() const;

    Tree* tree_ = nullptr;
    Node root_;
    /// As the program gave them, its scale not yet times the tree's.
    std::optional<AccessSettings> settings_;
    float treeScale_ = 1;
    std::unique_ptr<Access> access_;
    std::optional<AccessWaiting> waiting_;
    std::optional<Outcome> outcome_;
};

inline constexpr composition::Capability<AccessSeat> kAccessSeat{"rawframe.ui.access"};

} // namespace rawframe::ui
