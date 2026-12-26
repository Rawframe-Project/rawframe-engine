#include "rawframe/base/files.h"
#include "shell.h"

#include <utility>

namespace rawframe::studio {

namespace {

/// A splitter's thickness: the gap it stands in.
constexpr float kThickness = 6;

} // namespace

result::Status ShellParticipant::splitter(ui::Node parent, Edge edge) {
    const bool kAcross = edge == Edge::Dock;
    RAWFRAME_TRY_ASSIGN(const ui::Node kSplitter,
                        box(parent,
                            ui::Layout{.width = kAcross ? ui::Dimension{} : ui::pixels(kThickness),
                                       .height = kAcross ? ui::pixels(kThickness) : ui::Dimension{},
                                       .shrink = 0},
                            kBackground));
    // Named, so assistive technology and a test find it by its dock.
    RAWFRAME_TRY(tree_->setName(kSplitter,
                                edge == Edge::Hierarchy   ? "Hierarchy edge"
                                : edge == Edge::Inspector ? "Inspector edge"
                                                          : "Dock edge"));
    splitters_[static_cast<std::size_t>(edge)] = kSplitter;
    return {};
}

void ShellParticipant::followSplitter() {
    // Let go, the dock takes where the pointer ended first: a slow frame
    // may come only after the release, never having seen the last of the
    // drag.
    const bool kReleased = std::exchange(released_, false);
    // An entity row let go after a drag reparents it.
    if (kReleased && heldEntity_.has_value()) {
        dropEntity();
    }
    // And an asset's card onto a folder moves it there.
    if (kReleased && browser_.held.has_value()) {
        dropAsset();
    }
    // And a graph's output onto an input wires them.
    if (kReleased && held_.wiring.has_value()) {
        dropWire();
    }
    // And a graph's card dragged follows the pointer, placed where it is
    // let go.
    if (held_.cardHeld.has_value()) {
        followCard(kReleased);
    }
    // And a bottom pane's tab onto the other dock docks it there.
    if (kReleased && docking_.held.has_value()) {
        dropTab();
    }
    const std::optional<std::array<float, 2>> kPointer =
        kReleased && releasedAt_.has_value() ? releasedAt_ : pointerLaidOut();
    if (!resizing_.has_value() || !kPointer.has_value()) {
        if (kReleased) {
            releaseSplitter();
        }
        return;
    }
    const float kMoved = (resizing_->edge == Edge::Dock ? (*kPointer)[1] : (*kPointer)[0]) - resizing_->from;
    // The Hierarchy grows rightward; the Inspector and the dock grow away
    // from the edge they are dragged by.
    switch (resizing_->edge) {
    case Edge::Hierarchy:
        preferences_.hierarchyWidth = resizing_->size + kMoved;
        break;
    case Edge::Inspector:
        preferences_.inspectorWidth = resizing_->size - kMoved;
        break;
    case Edge::Dock:
        preferences_.dockHeight = std::max(1.0F, resizing_->size - kMoved);
        break;
    }
    preferences_ = held(preferences_);
    static_cast<void>(tree_->setLayout(leftDock_, leftLayout(preferences_.hierarchyWidth)));
    static_cast<void>(tree_->setLayout(held_.rightDock,
                                       ui::Layout{.width = ui::pixels(preferences_.inspectorWidth),
                                                  .minHeight = ui::pixels(0),
                                                  .direction = ui::Direction::Column,
                                                  .shrink = 0,
                                                  .border = {1, 0, 0, 0}}));
    static_cast<void>(tree_->setLayout(bottomDock_, dockLayout(preferences_.dockHeight)));
    if (kReleased) {
        releaseSplitter();
    }
}

// What was pressed in Studio's window, or in the pane apart whose key `apart` is,
// is held no longer, though nobody let go of it: a splitter stays where it came to,
// and nothing held is dropped or clicked, wherever the pointer is. A press in
// another of the windows stays: the one it came from tells last that it lost the
// focus.
void ShellParticipant::callOffPress(std::uint64_t apart) {
    if (docking_.pressedApart != apart) {
        return;
    }
    // A release no frame has taken yet is an earlier press's.
    if (released_) {
        followSplitter();
    }
    heldEntity_.reset();
    browser_.held.reset();
    browser_.opening.reset();
    browser_.choosing = false;
    held_.wiring.reset();
    // A graph's card goes back to where the graph has it.
    if (held_.cardHeld.has_value() && tree_->contains(held_.cardHeld->card)) {
        static_cast<void>(tree_->setLayout(held_.cardHeld->card, held_.cardHeld->layout));
    }
    held_.cardHeld.reset();
    held_.planPressed = false;
    docking_.held.reset();
    releaseSplitter();
}

void ShellParticipant::releaseSplitter() {
    if (!resizing_.has_value()) {
        return;
    }
    resizing_.reset();
    ++resized_;
    keepPreferences();
}

void ShellParticipant::keepPreferences() {
    if (preferencesFile_.empty()) {
        return;
    }
    const std::string kWritten = writtenPreferences(preferences_);
    if (!base::replaceFile(preferencesFile_, std::as_bytes(std::span{kWritten.data(), kWritten.size()}))) {
        say("the layout could not be kept in " + preferencesFile_.string());
    }
}

} // namespace rawframe::studio
