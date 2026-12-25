#include "rawframe/content/reads_ahead.h"

#include "rawframe/content/errors.h"

#include <utility>

namespace rawframe::content {

namespace {

/// Reads at once, as many as the most workers a blocking executor has, and the
/// bytes after which no other begins.
constexpr std::size_t kMostAhead = execution::kMaximumBlockingIoWorkers;
constexpr std::uint64_t kMostBytesAhead = 64ULL << 20U;

} // namespace

ReadsAhead::ReadsAhead(ContentStore& store, std::vector<ResourceRef> references)
    : store_(&store), references_(std::move(references)) {
}

void ReadsAhead::ask() {
    const std::shared_ptr<const ContentCatalog> kCatalog = store_->catalog();
    while (at_ < references_.size() && ahead_.size() < kMostAhead && bytes_ < kMostBytesAhead) {
        const ResourceRef& reference = references_[at_];
        auto read = store_->read(reference);
        // An executor that is full now has room once those before are taken.
        if (!read.has_value() && !ahead_.empty() && read.error().domain() == kContentDomain &&
            read.error().code() == code(ContentError::QuotaExhausted)) {
            return;
        }
        ++at_;
        std::uint64_t bytes = 0;
        if (read.has_value() && kCatalog != nullptr) {
            if (const auto kDescriptor = kCatalog->lookup(reference.id); kDescriptor.has_value()) {
                bytes = (*kDescriptor)->byteLength;
            }
        }
        bytes_ += bytes;
        ahead_.push_back({.read = std::move(read), .bytes = bytes});
    }
}

result::Result<execution::AsyncHandle<VerifiedContent>> ReadsAhead::next() {
    ask();
    RAWFRAME_CHECK(!ahead_.empty(), "a read is taken for each resource, and no more");
    Ahead next = std::move(ahead_.front());
    ahead_.pop_front();
    bytes_ -= next.bytes;
    return std::move(next.read);
}

} // namespace rawframe::content
