#pragma once

// A client's text: the string tables and
// translations its game's `text` lines name, read by identity from the
// Runtime's content and built into one catalog, and the locales it is asked
// in. Presentation only: a dedicated server never links this.

#include "rawframe/base/bits128.h"
#include "rawframe/composition/participant.h"
#include "rawframe/localization/catalog.h"
#include "rawframe/localization/locale.h"
#include "rawframe/localization/message.h"
#include "rawframe/result/result.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace rawframe::world_localization {

/// Who says which locale a client's words are given in at its start.
enum class Asked : std::uint8_t {
    /// Nobody: it is the project's default.
    Default,
    /// The person's system, by the languages they prefer in it.
    System,
    /// The client's configuration, which goes before all else.
    Configured
};

/// The locale a client starts in, and who asked for it: `configured`, a tag as
/// a player gives it; else the one of `offered` that serves the system's
/// `preferred` languages (localization::preferredOf), or `fallback`. A tag that
/// is refused leaves `fallback`, since the configuration still meant one.
struct Start {
    localization::Locale locale;
    Asked by = Asked::Default;
    bool refused = false;
};
[[nodiscard]] Start startOf(std::optional<std::string_view> configured,
                            std::string_view preferred,
                            std::span<const localization::Locale> offered,
                            const localization::Locale& fallback);

class GameText {
public:
    /// `offered` is what a player may choose among while playing:
    /// the project's default first, then each locale a translation is in,
    /// by its tag.
    GameText(localization::Catalog catalog,
             std::vector<std::pair<std::string, base::Bits128>> tables,
             localization::Locale requested,
             localization::Locale projectDefault,
             std::vector<localization::Locale> offered = {},
             Asked by = Asked::Default) noexcept;

    [[nodiscard]] const localization::Catalog& catalog() const noexcept {
        return catalog_;
    }
    /// The locale local player `player` asks for (per-player
    /// presentation state): the one the client was configured with until
    /// that player chooses another. `player` is a local player's place,
    /// which the client bounds.
    [[nodiscard]] const localization::Locale& requested(std::size_t player) const noexcept {
        return player < asked_.size() && asked_[player].has_value() ? *asked_[player] : requested_;
    }
    /// What `player` chose, in this run or an earlier one (`recall`); none
    /// before.
    [[nodiscard]] std::optional<localization::Locale> choice(std::size_t player) const {
        return player < asked_.size() ? asked_[player] : std::nullopt;
    }
    /// The first local player chose the locale `tag` names in an earlier run:
    /// it is what they ask for, before any word is formatted, unless the client
    /// was configured with one (`Asked::Configured`). False where it was, or
    /// where the game offers no such locale any more.
    bool recall(std::string_view tag);
    /// The project's default, which every key falls back through
    /// (locale.h).
    [[nodiscard]] const localization::Locale& projectDefault() const noexcept {
        return projectDefault_;
    }
    /// The locales a player may choose among, and which of them `player`
    /// asks for: past the last for one configured that none of them is.
    [[nodiscard]] std::span<const localization::Locale> offered() const noexcept {
        return offered_;
    }
    [[nodiscard]] std::size_t chosen(std::size_t player) const noexcept;
    /// Who asked for the locale the client started in.
    [[nodiscard]] Asked by() const noexcept {
        return by_;
    }
    /// `player` asks for the offered locale at `index` from now on, the
    /// other local players keeping theirs (a change is a revision
    /// every formatted word follows); false for none such. Choosing
    /// the one chosen before changes nothing; choosing one that is shown and was
    /// not chosen, as the system's, is a change.
    bool choose(std::size_t player, std::size_t index);
    /// Counts the changes of any local player's locale, so what formatted
    /// words formats them again when one moves.
    [[nodiscard]] std::uint64_t revision() const noexcept {
        return revision_;
    }
    /// Every key formatted as its key token, the key itself, so a screen
    /// says which key each of its words is: the display-keys mode,
    /// which only a development build turns on.
    void showKeys() noexcept {
        showingKeys_ = true;
    }
    /// The identity of the table a `text` line names `path`, if it names a
    /// table.
    [[nodiscard]] std::optional<base::Bits128> table(std::string_view path) const noexcept;
    /// A key of the table at `path`, formatted in the locale `player` asks
    /// for or the first it falls back to. Refuses as `Catalog::format`
    /// does, and (`KeyUnknown`) a path that names no table.
    [[nodiscard]] result::Result<std::string> format(std::size_t player,
                                                     std::string_view path,
                                                     std::string_view key,
                                                     std::span<const localization::Argument> arguments) const;

private:
    localization::Catalog catalog_;
    std::vector<std::pair<std::string, base::Bits128>> tables_;
    localization::Locale requested_;
    /// Each local player's locale who chose one, up to the last who did.
    std::vector<std::optional<localization::Locale>> asked_;
    localization::Locale projectDefault_;
    std::vector<localization::Locale> offered_;
    Asked by_ = Asked::Default;
    std::uint64_t revision_ = 0;
    bool showingKeys_ = false;
};

/// The Runtime's text: its game's, when it names any and cooked content holds
/// it; else none, every key unknown.
inline constexpr composition::Capability<GameText> kGameText{"rawframe.world_localization.text"};

} // namespace rawframe::world_localization
