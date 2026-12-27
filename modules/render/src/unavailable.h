#pragma once

#include "rawframe/render/device.h"
#include "rawframe/window/windows.h"

#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace rawframe::render {

/// Why nothing can be drawn, for the person at the window.
struct Unavailable {
    /// The graphics card that made no device; empty where none was found.
    std::string card;
    /// Its driver's version, or empty.
    std::string driver;
    /// What of it is to be mended, and the PCI id of its maker, or nought.
    Fault fault = Fault::Unknown;
    std::uint32_t maker = 0;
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

/// Of the adapters that made no device and those that cannot be asked for one, the
/// card a person mends the most easily (`Fault`), the first of several; where there
/// is no card the first that was asked, and none where none was.
[[nodiscard]] const RefusedAdapter* toMend(std::span<const RefusedAdapter> refused,
                                           std::span<const RefusedAdapter> leftOut) noexcept;

/// The message that says so in the first of `locales` it is written in, BCP 47
/// tags by preference and separated by commas, else in English. The game's own
/// tables are not loaded where nothing can be drawn, so its words are here.
[[nodiscard]] window::Message messageOf(const Unavailable& unavailable, std::string_view locales);

} // namespace rawframe::render
