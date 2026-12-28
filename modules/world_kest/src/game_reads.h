#pragma once

// What the reading of a game's files shares: its refusal, and a wait for one
// resource.

#include "rawframe/content/store.h"
#include "rawframe/execution/operation.h"
#include "rawframe/result/result.h"

#include <string_view>

namespace rawframe::world_kest {

[[nodiscard]] std::unexpected<result::Error> unreadable(std::string_view why, std::string_view where);

/// One resource's verified bytes, waited for where its read began.
[[nodiscard]] result::Result<content::VerifiedContent>
waitedFor(result::Result<execution::AsyncHandle<content::VerifiedContent>> started);

} // namespace rawframe::world_kest
