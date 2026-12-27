#pragma once

#include "rawframe/window/windows.h"

#include <string>
#include <string_view>

namespace rawframe::render {

/// Why nothing can be drawn, for the person at the window.
struct Unavailable {
    /// The graphics card that made no device; empty where none was found.
    std::string card;
    /// Its driver's version, or empty.
    std::string driver;
    /// It is there and lacks what the game needs.
    bool lacks = false;
    /// It drew, and can no more.
    bool stopped = false;
    /// The program draws through Vulkan whatever its platform's own is, as one
    /// for a headset does.
    bool vulkan = false;
    /// What refused it, as the log has it.
    std::string why;
    /// The log's file, or empty.
    std::string log;
};

/// The message that says so in the first of `locales` it is written in, BCP 47
/// tags by preference and separated by commas, else in English. The game's own
/// tables are not loaded where nothing can be drawn, so its words are here.
[[nodiscard]] window::Message messageOf(const Unavailable& unavailable, std::string_view locales);

} // namespace rawframe::render
