#pragma once

#include "rawframe/result/error.h"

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

} // namespace rawframe::cook
