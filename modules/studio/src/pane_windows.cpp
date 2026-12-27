// A pane shown apart: the author tears a dock's pane out into a
// window of its own, as a large editor's panels are, its tab's context
// menu's "Open panel in a window" or its tab dragged out of the window. It
// shows there until that window is closed, then goes back to its dock. Its
// window's place and size are kept, and it opens so again.

#include "shell.h"

#include <algorithm>
#include <array>
#include <string>

namespace rawframe::studio {

void ShellParticipant::tearOut(Dock pane) {
    pane = dockOwner(pane);
    if (docking_.windows == nullptr || !movable(pane) || std::ranges::contains(docking_.torn, pane, &TornPane::pane)) {
        return;
    }
    // One pane always stays under the scene.
    const auto kLeftBelow = [this](Dock other) {
        return !dockedRight(other) && !std::ranges::contains(docking_.torn, other, &TornPane::pane);
    };
    if (kLeftBelow(pane) && std::ranges::count_if(kMovablePanes, kLeftBelow) <= 1) {
        ++refused_;
        say("one panel stays under the scene");
        return;
    }
    // The dock showing it shows another.
    if (docking_.shown.has_value() && dockOwner(*docking_.shown) == pane) {
        showRight(false);
    }
    if (dockOwner(dockShown_) == pane) {
        const auto kNext = std::ranges::find_if(kMovablePanes, [&](Dock other) {
            return other != pane && kLeftBelow(other);
        });
        showDock(*kNext);
    }
    const ui::Node kColumn = paneNode(pane);
    auto root = box(std::nullopt,
                    ui::Layout{.width = ui::share(1), .height = ui::share(1), .direction = ui::Direction::Column},
                    kBackground);
    if (!root.has_value() || !tree_->detach(kColumn).has_value() || !tree_->attach(*root, kColumn).has_value()) {
        return;
    }
    const std::uint64_t kKey = docking_.nextKey++;
    docking_.torn.push_back(TornPane{.pane = pane, .key = kKey, .root = *root});
    arrangeTabs();
    lightTabs();
    const std::string kName{tabOf(pane)};
    auto kept = std::ranges::find(preferences_.apartPanels, kName, &ApartPanel::name);
    if (kept == preferences_.apartPanels.end()) {
        if (preferences_.apartPanels.size() >= kMostApartPanels) {
            preferences_.apartPanels.erase(preferences_.apartPanels.begin());
        }
        kept = preferences_.apartPanels.insert(preferences_.apartPanels.end(), ApartPanel{.name = kName});
        keepPreferences();
    }
    docking_.windows->open(kKey, kName + " - Rawframe Studio", kept->width, kept->height, kept->place);
    // What it shows is read in from now, as a dock's shown pane is.
    showDock(pane);
    emitter_.log(diagnostics::Severity::Info,
                 kDocked,
                 "a panel docked",
                 {diagnostics::field("panel", std::string_view{kName}),
                  diagnostics::field("side", std::string_view{"apart"}),
                  diagnostics::field("right", static_cast<std::uint64_t>(docking_.right.size()))});
    say(kName + " opened in a window");
}

void ShellParticipant::followAsides(double seconds) {
    docking_.asides.clear();
    if (docking_.windows == nullptr) {
        return;
    }
    using Kind = view::WindowAsides::Happened::Kind;
    for (const view::WindowAsides::Happened& kHappened : docking_.windows->take()) {
        const auto kTorn = std::ranges::find(docking_.torn, kHappened.key, &TornPane::key);
        if (kTorn == docking_.torn.end()) {
            continue;
        }
        const float kX = kHappened.x * laidOutPerPointer();
        const float kY = kHappened.y * laidOutPerPointer();
        switch (kHappened.kind) {
        case Kind::Opened:
            kTorn->window = kHappened.window;
            break;
        case Kind::Moved:
            kTorn->pointer = {kX, kY};
            break;
        case Kind::Pressed: {
            // Pressed where it lands in the pane, as in the window; a
            // secondary press chooses the row it met and opens the context
            // menu there, in the pane's window.
            // A primary press holds what it met as one in Studio's window
            // does, an asset's card to be let go over the scene there,
            // where it is in that window.
            if (released_) {
                followSplitter();
            }
            kTorn->pointer = {kX, kY};
            docking_.pressedApart = kTorn->key;
            pressedAt_ = {kHappened.mainX * laidOutPerPointer(), kHappened.mainY * laidOutPerPointer()};
            heldEntity_.reset();
            browser_.held.reset();
            const bool kMoving = beforePress();
            const auto kHit = tree_->hit(kTorn->root, kX, kY);
            if (kHit.has_value() && kHit->node.has_value() && (!kHappened.secondary || choosable(*kHit->node))) {
                pointerPress_ = !kHappened.secondary;
                pressOn(*kHit->node, kMoving);
                pointerPress_ = false;
            }
            if (kHappened.secondary) {
                showContext(kX, kY);
            }
            break;
        }
        case Kind::Wheeled:
            static_cast<void>(tree_->layOut(kTorn->root,
                                            static_cast<float>(kTorn->width) / scale_,
                                            static_cast<float>(kTorn->height) / scale_,
                                            seconds));
            static_cast<void>(tree_->wheel(
                kTorn->root, kTorn->pointer[0], kTorn->pointer[1], kHappened.deltaX, kHappened.deltaY, seconds));
            break;
        case Kind::Placed: {
            // Kept as Studio ends.
            const auto kKept = std::ranges::find(preferences_.apartPanels, tabOf(kTorn->pane), &ApartPanel::name);
            if (kKept != preferences_.apartPanels.end() && kHappened.width > 0 && kHappened.height > 0) {
                kKept->width = kHappened.width;
                kKept->height = kHappened.height;
                kKept->place = std::array<float, 2>{kHappened.x, kHappened.y};
            }
            break;
        }
        case Kind::Closed: {
            // Back to its dock, shown there, and no longer opened apart.
            const Dock kPane = kTorn->pane;
            std::erase_if(preferences_.apartPanels, [&](const ApartPanel& kApart) {
                return kApart.name == tabOf(kPane);
            });
            keepPreferences();
            closeAside(kHappened.key);
            arrangeTabs();
            showDock(kPane);
            say(std::string{tabOf(kPane)} + " back in its dock");
            break;
        }
        case Kind::Released:
            // Let go inside the pane apart, there; else where it is over
            // Studio's window.
            released_ = true;
            docking_.releasedApart.reset();
            if (kX >= 0 && kY >= 0 && kX < static_cast<float>(kTorn->width) / scale_ &&
                kY < static_cast<float>(kTorn->height) / scale_) {
                docking_.releasedApart.emplace(kTorn->key, std::array<float, 2>{kX, kY});
            }
            releasedAt_ =
                std::array<float, 2>{kHappened.mainX * laidOutPerPointer(), kHappened.mainY * laidOutPerPointer()};
            break;
        case Kind::CalledOff:
            callOffPress(kTorn->key);
            break;
        case Kind::Left:
            break;
        }
    }
    for (TornPane& torn : docking_.torn) {
        if (torn.window == 0 || torn.width == 0 || torn.height == 0 ||
            !tree_
                 ->layOut(torn.root,
                          static_cast<float>(torn.width) / scale_,
                          static_cast<float>(torn.height) / scale_,
                          seconds)
                 .has_value()) {
            continue;
        }
        torn.list = {};
        if (tree_->draw(torn.root, scale_, torn.list).has_value()) {
            if (edit_ != nullptr) {
                static_cast<void>(edit_->decorate(torn.root, torn.list));
            }
            docking_.asides.push_back(Aside{.window = torn.window, .drawn = &torn.list});
        }
    }
}

void ShellParticipant::closeAside(std::uint64_t key) {
    // What is held from it is let go of first: nothing more is heard of that
    // press. A drop still to be taken may open another pane or close this one.
    callOffPress(key);
    const auto kTorn = std::ranges::find(docking_.torn, key, &TornPane::key);
    if (kTorn == docking_.torn.end()) {
        return;
    }
    // A menu or a list of choices opened in it goes with it.
    if (popup_.has_value() && tree_->placeOf(kTorn->root, *popup_).has_value()) {
        closePopup();
    }
    static_cast<void>(tree_->detach(paneNode(kTorn->pane)));
    static_cast<void>(tree_->remove(kTorn->root));
    if (docking_.windows != nullptr) {
        docking_.windows->close(key);
    }
    docking_.torn.erase(kTorn);
}

void ShellParticipant::closeAsides() {
    while (!docking_.torn.empty()) {
        closeAside(docking_.torn.back().key);
    }
    docking_.asides.clear();
}

void ShellParticipant::reopenAsides() {
    // The panels shown apart as Studio last ended open so again.
    for (const ApartPanel& kApart : std::vector<ApartPanel>{preferences_.apartPanels}) {
        if (const std::optional<Dock> kPane = dockOf(kApart.name); kPane.has_value()) {
            tearOut(*kPane);
        }
    }
}

std::span<const ui::UiFrames::Aside> ShellParticipant::asides() const noexcept {
    return docking_.asides;
}

void ShellParticipant::resizeAside(std::uint64_t window, std::uint32_t width, std::uint32_t height) noexcept {
    const auto kTorn = std::ranges::find(docking_.torn, window, &TornPane::window);
    if (kTorn != docking_.torn.end() && width != 0 && height != 0) {
        kTorn->width = width;
        kTorn->height = height;
    }
}

} // namespace rawframe::studio
