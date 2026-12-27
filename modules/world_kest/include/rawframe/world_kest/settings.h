#pragma once

// The engine's settings that a game may set for itself, by `setting <key>
// <value>` lines of its description: what it needs to run and to look as its
// makers saw it. The engine's default stands under them, and what a process is
// configured with over them, so whoever runs a server and whoever plays have
// the last word.

#include "rawframe/composition/configuration.h"
#include "rawframe/result/result.h"
#include "rawframe/world_kest/game.h"

#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

namespace rawframe::world_kest {

/// Why a game may not say `key` is `value`: it is no key of a game's, or the
/// value is none of its. None where it may.
[[nodiscard]] std::optional<std::string_view> settingRefused(std::string_view key, std::string_view value) noexcept;

/// A process's settings over a game's.
class Settings {
public:
    /// Both live as long as this does.
    Settings(const composition::Configuration& configuration, std::span<const GameSetting> game) noexcept
        : configuration_{&configuration}, game_{game} {
    }

    [[nodiscard]] std::optional<std::string_view> text(std::string_view key) const;
    /// As `composition::Configuration` reads one.
    [[nodiscard]] result::Result<std::uint64_t> unsignedInteger(std::string_view key, std::uint64_t fallback) const;

private:
    const composition::Configuration* configuration_;
    std::span<const GameSetting> game_;
};

} // namespace rawframe::world_kest
