#pragma once

// What the reading of a game's files shares: its refusal, an identity as text, and a
// wait for one resource.

#include "rawframe/base/bits128.h"
#include "rawframe/content/store.h"
#include "rawframe/execution/operation.h"
#include "rawframe/result/result.h"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace rawframe::world_kest {

/// 32 lowercase hex digits.
[[nodiscard]] std::string hexOf(base::Bits128 id);

[[nodiscard]] std::unexpected<result::Error> unreadable(std::string_view why, std::string_view where);

/// `error` told of the animation document it is of: its identity under `key`, and its
/// path where one is known, as none is of a cooked game's.
[[nodiscard]] result::Error
ofDocument(result::Error error, std::string_view key, base::Bits128 id, std::string_view path);

/// `error` told of the graph it was for and, where one is at fault, its node.
[[nodiscard]] std::unexpected<result::Error>
within(result::Error error, std::string_view graph, std::optional<std::uint64_t> node = std::nullopt);

/// One resource's verified bytes, waited for where its read began.
[[nodiscard]] result::Result<content::VerifiedContent>
waitedFor(result::Result<execution::AsyncHandle<content::VerifiedContent>> started);

} // namespace rawframe::world_kest
