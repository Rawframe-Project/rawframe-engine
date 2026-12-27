#pragma once

#include <filesystem>

namespace rawframe::play {

/// Brings the window of the running program `client` forward; whether there was
/// one. On Windows alone: elsewhere the desktop decides which window is in front.
bool bringForward(const std::filesystem::path& client) noexcept;

} // namespace rawframe::play
