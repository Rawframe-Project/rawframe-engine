#pragma once

// Who began and who ended an overlap with whom in the last step, the same in
// both dimensions.

#include "rawframe/world/entity.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace rawframe::physics {

class StepOverlaps {
public:
    struct Met {
        world::EntityHandle told;
        world::EntityHandle other;
    };

    /// Each is told of the other, in the step's order for each of them; of one
    /// that is gone, as the null entity.
    static void add(std::vector<Met>& into, world::EntityHandle one, world::EntityHandle other) {
        for (const Met& kMet : {Met{.told = one, .other = other}, Met{.told = other, .other = one}}) {
            if (!kMet.told.isNull()) {
                into.push_back(kMet);
            }
        }
    }

    /// Between a step's last `add` and the first question.
    void sort() {
        std::ranges::stable_sort(entered, {}, &Met::told);
        std::ranges::stable_sort(exited, {}, &Met::told);
    }

    void clear() noexcept {
        entered.clear();
        exited.clear();
    }

    /// The `index`th that `told` was told of, the null entity past the last.
    [[nodiscard]] static world::EntityHandle
    at(const std::vector<Met>& among, world::EntityHandle told, std::uint32_t index) noexcept {
        const auto kOwn = std::ranges::equal_range(among, told, {}, &Met::told);
        return index < kOwn.size() ? kOwn[static_cast<std::ptrdiff_t>(index)].other : world::EntityHandle{};
    }

    /// By who is told.
    std::vector<Met> entered;
    std::vector<Met> exited;
};

} // namespace rawframe::physics
