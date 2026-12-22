#pragma once

#include "rawframe/result/error.h"

#include <filesystem>
#include <system_error>
#include <utility>

namespace rawframe::cook {

/// `made` with what `reason` holds beside its text: where in the document
/// the refusal is, and what it expected. A reader's refusal told again as
/// the cook's keeps them, so whoever reads the cook's report finds the
/// place.
[[nodiscard]] inline result::Error carrying(result::Error made, const result::Error& reason) {
    for (const result::ContextField& field : reason.context()) {
        made = std::move(made).withContext(field.key, field.value);
    }
    return made;
}

/// Marks a file of the cache as used now: the cache drops first what was
/// used longest ago.
inline void markUsed(const std::filesystem::path& path) noexcept {
    std::error_code ignored;
    std::filesystem::last_write_time(path, std::filesystem::file_time_type::clock::now(), ignored);
}

} // namespace rawframe::cook
