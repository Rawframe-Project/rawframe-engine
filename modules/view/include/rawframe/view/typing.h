#pragma once

// What a client's UI takes of its local player's keyboard and input method
// (the text edit and IME contract, the text-edit gate). A client host lends one as `rawframe.view.ui_typing`: the UI
// says while a text field holds focus and where its caret is, the host then hands it what is typed, the editing keys,
// and the input method's composition, and asks the platform for text input with the caret as the candidate window's
// anchor; each player's input gates its keyboard actions meanwhile.

#include "rawframe/composition/participant.h"
#include "rawframe/ui/text_edit.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace rawframe::view {

/// The keys a field takes while it holds focus: those that edit, Enter
/// (`Submit`: a line break in a field of lines, else the field's text
/// given), Escape (`Dismiss`: focus let go), and Tab (`Next`: focus to the
/// next field, the one before with `extend`).
enum class TypingKey : std::uint8_t {
    Backspace,
    Delete,
    Left,
    Right,
    Up,
    Down,
    Home,
    End,
    SelectAll,
    Submit,
    Dismiss,
    Next
};

/// A styled part of a composition, in bytes of its text: plain, still to
/// convert, the part a conversion works on, or converted.
struct TypingSpan {
    enum class Style : std::uint8_t {
        Plain,
        Underline,
        Target,
        Converted
    };
    std::uint32_t start = 0;
    std::uint32_t length = 0;
    Style style = Style::Underline;
};

/// One thing typed: text typed or committed, a key with Shift (`extend`)
/// and Control or Option (`word`), the input method's composition, its
/// caret bytes into it (-1 hidden), empty text ending it, or a chord, a
/// shortcut no field takes, named in `text` as "Ctrl+Shift+Z" or "F5".
struct Typing {
    enum class Kind : std::uint8_t {
        Text,
        Key,
        Composition,
        Chord
    };
    Kind kind = Kind::Text;
    std::string text;
    TypingKey key = TypingKey::Backspace;
    bool extend = false;
    bool word = false;
    std::int32_t caret = -1;
    std::vector<TypingSpan> spans;
};

/// A field's text given by Enter: the field's press code and its text.
struct Submitted {
    std::int64_t press = 0;
    std::string text;
};

/// The on-screen keyboard a field asks a phone for, as what it takes says.
enum class KeyboardKind : std::uint8_t {
    Text,
    Number,
    Email,
    Password,
    Url
};

class UiTyping {
public:
    /// Submissions held for the input to take at most; past them the
    /// oldest goes.
    static constexpr std::size_t kMostSubmitted = 16;

    /// The caret's rectangle, logical pixels of the window: x, y, width,
    /// height.
    using Caret = std::array<float, 4>;
    using Take = std::function<void(const Typing& typing)>;

    UiTyping() = default;
    UiTyping(const UiTyping&) = delete;
    UiTyping& operator=(const UiTyping&) = delete;

    /// The UI's side: what takes typing from now on; empty, as the UI goes,
    /// for nothing.
    void answer(Take take) noexcept {
        take_ = std::move(take);
        if (!take_) {
            caret_.reset();
        }
    }
    /// A field holds focus with its caret there, asking for `keyboard`, or
    /// none does. `asked` is another number each time the player asks for the
    /// keyboard, as by a finger on the field that has the focus already.
    void
    focus(std::optional<Caret> caret, KeyboardKind keyboard = KeyboardKind::Text, std::uint64_t asked = 0) noexcept {
        caret_ = caret;
        keyboard_ = keyboard;
        asked_ = asked;
    }

    /// The host's and the input's side: whether a field holds focus, and
    /// where its caret is.
    [[nodiscard]] bool editing() const noexcept {
        return caret_.has_value() && take_;
    }
    [[nodiscard]] const std::optional<Caret>& caret() const noexcept {
        return caret_;
    }
    /// The keyboard the field holding focus asks for.
    [[nodiscard]] KeyboardKind keyboard() const noexcept {
        return keyboard_;
    }
    /// What `focus` was told last: a keyboard that the player closed comes
    /// back as this changes.
    [[nodiscard]] std::uint64_t asked() const noexcept {
        return asked_;
    }
    /// The host's side: what of the window the on-screen keyboard covers,
    /// logical pixels x, y, width, height, or none while none shows. The
    /// UI keeps the field holding focus clear of it.
    void cover(std::optional<Caret> covered) noexcept {
        covered_ = covered;
    }
    [[nodiscard]] const std::optional<Caret>& covered() const noexcept {
        return covered_;
    }
    /// The host's side: `typing` to the field that holds focus; nothing
    /// while none does, but a chord, which the UI takes whether or not a
    /// field holds focus.
    void type(const Typing& typing) const {
        if (editing() || (typing.kind == Typing::Kind::Chord && take_)) {
            take_(typing);
        }
    }

    /// The UI's side: a field's text given.
    void submit(Submitted submitted) {
        if (submitted_.size() >= kMostSubmitted) {
            submitted_.erase(submitted_.begin());
        }
        submitted_.push_back(std::move(submitted));
    }
    /// The input's side: the oldest text given and not yet taken.
    [[nodiscard]] std::optional<Submitted> takeSubmitted() {
        if (submitted_.empty()) {
            return std::nullopt;
        }
        Submitted oldest = std::move(submitted_.front());
        submitted_.erase(submitted_.begin());
        return oldest;
    }

private:
    Take take_;
    std::vector<Submitted> submitted_;
    std::optional<Caret> caret_;
    KeyboardKind keyboard_ = KeyboardKind::Text;
    std::uint64_t asked_ = 0;
    std::optional<Caret> covered_;
};

inline constexpr composition::Capability<UiTyping> kUiTyping{"rawframe.view.ui_typing"};

/// `typing` done to `edit`, the one way a UI turns what the host hands it
/// into editing: text typed, the input method's composition,
/// and the editing keys with their modifiers. The keys a field's owner
/// decides on, Enter, Escape, and Tab, are returned for it, not done.
[[nodiscard]] std::optional<TypingKey> edit(ui::TextEdit& edit, const Typing& typing);

} // namespace rawframe::view
