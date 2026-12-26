#pragma once

// What the attachments of 2D and 3D physics share: the order in which what is
// attached is placed, parents before children.

#include "rawframe/world/entity.h"

#include <algorithm>
#include <cstddef>
#include <functional>
#include <limits>
#include <vector>

namespace rawframe::physics {

/// The depth of one that is its own ancestor, or hangs on such a one.
inline constexpr std::size_t kAttachedInARing = std::numeric_limits<std::size_t>::max();

/// Sorts `rows`, each with an `entity` and a `depth` of nought, so that each
/// comes after the one `parentOf` names, where that is among them, and by
/// their entities otherwise; those in a ring come last. One that names itself
/// is attached to nothing, and no ring. Each row is walked past
/// once, however long a chain is: a client asks this in every frame of what a
/// server sent it.
template <typename Row, typename Parent> void parentsFirst(std::vector<Row>& rows, Parent parentOf) {
    constexpr std::size_t kOnTheWay = kAttachedInARing - 1;
    std::ranges::sort(rows, {}, &Row::entity);
    std::vector<Row*> way;
    for (Row& row : rows) {
        Row* at = &row;
        while (at != nullptr && at->depth == 0) {
            at->depth = kOnTheWay;
            way.push_back(at);
            const world::EntityHandle kParent = std::invoke(parentOf, *at);
            const auto kFound = std::ranges::lower_bound(rows, kParent, {}, &Row::entity);
            at = kFound != rows.end() && kFound->entity == kParent && &*kFound != at ? &*kFound : nullptr;
        }
        std::size_t depth = at == nullptr ? 0 : at->depth;
        for (; !way.empty(); way.pop_back()) {
            depth = depth >= kOnTheWay ? kAttachedInARing : depth + 1;
            way.back()->depth = depth;
        }
    }
    std::ranges::stable_sort(rows, {}, &Row::depth);
}

} // namespace rawframe::physics
