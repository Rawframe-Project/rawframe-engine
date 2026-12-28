#pragma once

// An exported game's LICENSES.txt: that it was built with Rawframe, the
// notices the game itself gives, those of the HRTF sets it carries, and the texts of the libraries its programs
// hold, which the build lays beside each program (cmake/licenses.cmake).

#include <expected>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>

namespace rawframe::export_tool {

/// What says of a game that Rawframe made it, as the engine's license asks.
inline constexpr std::string_view kBuiltWith =
    "Built with Rawframe, https://github.com/Rawframe-Project/rawframe-engine\n";

/// Where the license texts of `program` lie: beside the file itself, where
/// `program` is a link to it, and inside an iOS client's bundle.
std::filesystem::path licensesBeside(const std::filesystem::path& program);

/// The sections of the HRTF sets in the cook's output at `cooked`, each under the
/// name the set gives itself and in its own words; empty for a game with none. An
/// error says what cannot be read.
std::expected<std::string, std::string> hrtfLicenses(const std::filesystem::path& cooked);

/// The file for a game called `title`, from the texts at `beside`: each
/// library once, in the order first met. `own` is the game's own notices,
/// empty for none, and `sets` what `hrtfLicenses` gave. `awaited` names the client's program where whoever packs the
/// phone's package puts it in afterwards: the file asks for its texts then. An
/// error says which text cannot be read.
std::expected<std::string, std::string> licensesFor(std::string_view title,
                                                    std::string_view own,
                                                    std::string_view sets,
                                                    std::string_view awaited,
                                                    std::span<const std::filesystem::path> beside);

} // namespace rawframe::export_tool
