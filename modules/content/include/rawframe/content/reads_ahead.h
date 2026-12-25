#pragma once

// Many resources taken one after another, while those to come are read already.

#include "rawframe/content/store.h"

#include <cstddef>
#include <cstdint>
#include <deque>
#include <vector>

namespace rawframe::content {

class ReadsAhead {
public:
    /// Of `store`, which outlives this, the resources in the order they are
    /// taken in.
    ReadsAhead(ContentStore& store, std::vector<ResourceRef> references);

    /// The next one's read, as `ContentStore::read` gives it, refusals too. Call
    /// once for each resource, and wait for each before the next: what is read
    /// ahead and not yet taken stays within some hundreds of megabytes.
    [[nodiscard]] result::Result<execution::AsyncHandle<VerifiedContent>> next();

private:
    struct Ahead {
        result::Result<execution::AsyncHandle<VerifiedContent>> read;
        std::uint64_t bytes = 0;
    };

    void ask();

    ContentStore* store_;
    std::vector<ResourceRef> references_;
    /// The first not asked for.
    std::size_t at_ = 0;
    std::deque<Ahead> ahead_;
    std::uint64_t bytes_ = 0;
};

} // namespace rawframe::content
