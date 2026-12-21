#pragma once

// What a press does to the entities chosen, as the large editors do it: a
// plain press replaces them, Shift adds to them, Control takes away or
// toggles. One rule for the Hierarchy's rows and the viewport's box, so
// both choose alike.

#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace rawframe::studio {

/// How the entities a press reached change what is chosen: they alone;
/// added; taken away; or each one added where it was not chosen and taken
/// away where it was.
enum class Choosing : std::uint8_t {
    Replace,
    Add,
    Subtract,
    Toggle
};

/// What is chosen after `these` reached it `how`: kept in the order it was
/// chosen, each added one after it in the order given, none twice. It may
/// be empty: nothing chosen.
[[nodiscard]] std::vector<std::string>
chosenAfter(std::span<const std::string> chosen, std::span<const std::string> these, Choosing how);

/// How a box drawn across the viewport chooses, by the keys its press
/// held (the preview's bits: Shift 1, Control 2): Shift adds, Control
/// takes away, neither replaces.
[[nodiscard]] Choosing boxChoosing(std::int64_t modifiers) noexcept;

/// Whether a press is a plain one, which lets go of what is chosen on empty
/// space: no key held with it. The bits tell the locks too (Caps Lock 16,
/// Num Lock 32), which are on as often as not and mean nothing here.
[[nodiscard]] bool plainPress(std::int64_t modifiers) noexcept;

} // namespace rawframe::studio
