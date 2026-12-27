#pragma once

// The player's settings kept between runs: the values of a game's
// kept UI nodes, by their components' names, in a `ui.kept` document on the
// player's machine, the settings-class preferences outside any save.
//
//   {
//     "kind": "ui.kept",
//     "formatVersion": 1,
//     "locale": "tr",
//     "values": {
//       "tycoon.top": 1,
//       "tycoon.zoom": 60
//     }
//   }
//
// `locale` is the language the first local player chose, left out where none did.
//
// Written by the engine alone, under the profile, names in order;
// read leniently as to its whitespace, since a player may edit it.

#include "rawframe/base/platform.h"
#include "rawframe/execution/executor.h"
#include "rawframe/result/result.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>

#if RAWFRAME_FILE_SYSTEM
#include <filesystem>
#endif

namespace rawframe::world_ui {

using KeptValues = std::map<std::string, float, std::less<>>;

/// What the player's machine keeps of a game's settings.
struct Kept {
    KeptValues values;
    /// The locale the first local player chose, by its tag; empty for none.
    std::string locale;

    friend bool operator==(const Kept&, const Kept&) = default;
};

/// A `ui.kept` document's most bytes and values.
inline constexpr std::size_t kMostKeptBytes = 65536;
inline constexpr std::size_t kMostKeptValues = 1024;

/// What a `ui.kept` document says: refused (`rawframe.document` errors) for
/// another kind or version, a name not a component's, a value not finite, more
/// than `kMostKeptValues`, or a locale longer than a tag is.
[[nodiscard]] result::Result<Kept> readKept(std::string_view text);

/// `kept` as a `ui.kept` document.
[[nodiscard]] std::string writeKept(const Kept& kept);

#if RAWFRAME_FILE_SYSTEM

/// A small file's whole text, at most `most` bytes: none where it cannot be
/// read whole.
[[nodiscard]] std::optional<std::string> fileText(const std::filesystem::path& path, std::size_t most);

/// The file the player's settings are kept in, written one at a time on the
/// blocking-I/O executor, each whole or not at all.
class Keeper {
public:
    explicit Keeper(std::filesystem::path path) : path_(std::move(path)) {
    }
    Keeper(const Keeper&) = delete;
    Keeper& operator=(const Keeper&) = delete;
    ~Keeper();

    /// What the file holds, nothing where there is none; refused where it
    /// cannot be read or is no `ui.kept` document.
    [[nodiscard]] result::Result<Kept> read() const;

    /// Whether a write is under way.
    [[nodiscard]] bool writing() const noexcept {
        return writing_.load(std::memory_order_acquire);
    }

    /// `kept` written on `io`, here where none takes it; nothing while a
    /// write is under way, which the caller asks again after.
    void keep(const Kept& kept, execution::Executor* io, execution::OwnerId owner) noexcept;

    /// The write under way finished, helping `io` run it.
    void finish(execution::Executor* io) noexcept;

    /// Writes done, and failed.
    [[nodiscard]] std::uint64_t written() const noexcept {
        return written_.load(std::memory_order_acquire);
    }
    [[nodiscard]] std::uint64_t failed() const noexcept {
        return failed_.load(std::memory_order_acquire);
    }

private:
    void write(const std::string& text) noexcept;

    std::filesystem::path path_;
    std::atomic<bool> writing_{false};
    std::atomic<std::uint64_t> written_{0};
    std::atomic<std::uint64_t> failed_{0};
};

#endif

} // namespace rawframe::world_ui
