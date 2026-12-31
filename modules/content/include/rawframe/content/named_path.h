#pragma once

// The paths a game's documents name its files by, and the one rule for
// them. Whoever turns such a name into a file asks here first, so a game's
// sources read the same on every system, cooked, played, or edited, and name
// nothing outside their directory.

#include "rawframe/base/platform.h"

#include <optional>
#include <string>
#include <string_view>

#if RAWFRAME_FILE_SYSTEM
#include <filesystem>
#endif

namespace rawframe::content {

/// Whether `named` can name a file of a game: UTF-8, `/`-separated, not from a
/// root, and in it nothing that one system reads as another does: no
/// backslash, colon, control character, or one of `<>"|?*`, no part that
/// ends in a space or a dot, and none that Windows keeps for a device,
/// whatever its ending (`con`, `nul.png`). `.` and `..` are parts as any.
/// Looks at the text alone.
[[nodiscard]] bool portablePath(std::string_view named) noexcept;

/// The path from the root of the file that `named` names from `folder`, a
/// path from the root itself: `.` and `..` taken away, and `.` for the root.
/// None where `named` is no `portablePath` or leaves the root on its way.
[[nodiscard]] std::optional<std::string> pathWithin(std::string_view named, std::string_view folder = {});

#if RAWFRAME_FILE_SYSTEM
/// That file under the directory `root`, there or not, every link on the way
/// followed; none where `pathWithin` has none, or where a link leads out of
/// `root`. The disk is not asked about a name refused by its text.
[[nodiscard]] std::optional<std::filesystem::path>
fileWithin(const std::filesystem::path& root, std::string_view named, std::string_view folder = {});
#endif

} // namespace rawframe::content
