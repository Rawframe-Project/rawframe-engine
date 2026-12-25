#pragma once

#include <cstddef>
#include <filesystem>
#include <initializer_list>
#include <span>

namespace rawframe::cook {

/// Writes `pieces` one after another as the whole of the file at `path`,
/// making its directory: beside its place and then renamed into it, so a
/// reader sees all of it or none. Whether it is there; where it is not,
/// nothing is left beside it. The part has a name no one can know before, so
/// no other cook, on another thread or in another process, writes the same
/// one, and none is written through a link the directory came with; not
/// flushed, since a cook's files are made again from its sources.
[[nodiscard]] bool put(const std::filesystem::path& path, std::initializer_list<std::span<const std::byte>> pieces);

/// Removes what `put` leaves in `directory` where a cook is ended in the
/// middle of one: parts nothing has written to for an hour, so not those of
/// a cook that is at work.
void clearParts(const std::filesystem::path& directory);

/// Marks a file of the cache or of an output as used now: the cache drops
/// first what was used longest ago, an output only what is `abandoned`.
void markUsed(const std::filesystem::path& path) noexcept;

/// Whether nothing has written or marked the file for an hour, so that no cook
/// at work counts on it.
[[nodiscard]] bool abandoned(const std::filesystem::path& path) noexcept;

} // namespace rawframe::cook
