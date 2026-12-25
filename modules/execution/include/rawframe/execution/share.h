#pragma once

// Work that is a row of like things, shared out among an executor's workers.

#include "rawframe/execution/cancellation.h"
#include "rawframe/execution/executor.h"
#include "rawframe/result/result.h"

#include <cstddef>
#include <functional>

namespace rawframe::execution {

/// Whose workers may help, in the name of which owner it admitted; none, and
/// the calling thread does it all.
struct Helpers {
    Executor* executor = nullptr;
    OwnerId owner;
    /// No worker begins to help once it is cancelled; the work is done all the
    /// same. There where an executor is.
    CancellationScope* scope = nullptr;
};

/// Runs `work` for each place from nought to `count`, each once, on `helpers`
/// and the calling thread, and returns when all are done. What it gives is the
/// same however many help, where `work` writes only what is its place's: of
/// those that fail, the first in the row is told, and places after it may be
/// left out.
[[nodiscard]] result::Status
share(const Helpers& helpers, std::size_t count, const std::function<result::Status(std::size_t)>& work);

} // namespace rawframe::execution
