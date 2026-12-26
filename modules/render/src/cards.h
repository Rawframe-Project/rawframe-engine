#pragma once

#include <string>
#include <vector>

namespace rawframe::render {

/// The names of the graphics cards Windows has, without the rasterizers on the
/// processor, also of those that Direct3D 12 opens no device on; none elsewhere.
[[nodiscard]] std::vector<std::string> cardsOfWindows();

} // namespace rawframe::render
