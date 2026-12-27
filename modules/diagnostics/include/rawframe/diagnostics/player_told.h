#pragma once

#include <string_view>

namespace rawframe::diagnostics {

/// The code of the record a client writes once it has told its player in a
/// message why it ends, whatever part of it did. The launcher looks for it in the
/// client's log, and then shows no message of its own.
inline constexpr std::string_view kPlayerToldCode = "player_told";

} // namespace rawframe::diagnostics
