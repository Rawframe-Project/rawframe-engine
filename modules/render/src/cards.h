#pragma once

#include <string>
#include <vector>

namespace rawframe::render {

/// The names of the graphics cards Windows has, without the rasterizers on the
/// processor and what a virtual machine shows its guest as one, also of those that Direct3D 12 opens no device on; none
/// elsewhere.
[[nodiscard]] std::vector<std::string> cardsOfWindows();

} // namespace rawframe::render
