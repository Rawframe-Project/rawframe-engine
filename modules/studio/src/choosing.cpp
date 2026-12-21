#include "choosing.h"

#include <algorithm>

namespace rawframe::studio {

std::vector<std::string>
chosenAfter(std::span<const std::string> chosen, std::span<const std::string> these, Choosing how) {
    std::vector<std::string> made;
    if (how != Choosing::Replace) {
        for (const std::string& each : chosen) {
            const bool kReached = std::ranges::contains(these, each);
            if (!std::ranges::contains(made, each) &&
                !(kReached && (how == Choosing::Subtract || how == Choosing::Toggle))) {
                made.push_back(each);
            }
        }
    }
    if (how == Choosing::Subtract) {
        return made;
    }
    for (const std::string& each : these) {
        const bool kWas = std::ranges::contains(chosen, each);
        if (!std::ranges::contains(made, each) && !(how == Choosing::Toggle && kWas)) {
            made.push_back(each);
        }
    }
    return made;
}

Choosing boxChoosing(std::int64_t modifiers) noexcept {
    constexpr std::int64_t kShift = 1;
    constexpr std::int64_t kControl = 2;
    if ((modifiers & kShift) != 0) {
        return Choosing::Add;
    }
    return (modifiers & kControl) != 0 ? Choosing::Subtract : Choosing::Replace;
}

bool plainPress(std::int64_t modifiers) noexcept {
    // Shift, Control, Alt and Meta.
    constexpr std::int64_t kHeld = 1 | 2 | 4 | 8;
    return (modifiers & kHeld) == 0;
}

} // namespace rawframe::studio
