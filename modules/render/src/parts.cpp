#include "rawframe/render/parts.h"

#include <algorithm>
#include <utility>

namespace rawframe::render {

namespace {

constexpr std::string_view kPart = "part";
constexpr execution::MonotonicDuration kUntilTriedAgain = execution::MonotonicDuration::fromSeconds(60);
constexpr std::uint32_t kTries = 3;

} // namespace

result::Error ofPart(std::string_view part, result::Error error) {
    return std::move(error).withContext(kPart, part);
}

result::Status ofPart(std::string_view part, result::Status said) {
    if (said.has_value()) {
        return said;
    }
    return std::unexpected<result::Error>{ofPart(part, std::move(said).error())};
}

bool PartsLeftOut::has(std::string_view part) const noexcept {
    const auto kFound = parts_.find(part);
    return kFound != parts_.end() && kFound->second.out;
}

std::string_view PartsLeftOut::failed(const result::Error& error, execution::MonotonicInstant now) {
    const auto kNamed = std::ranges::find(error.context(), kPart, [](const auto& each) {
        return std::string_view{each.key};
    });
    if (kNamed == error.context().end() || has(kNamed->value)) {
        return {};
    }
    const auto kAt = parts_.try_emplace(std::string{kNamed->value}).first;
    ++kAt->second.failures;
    kAt->second.out = true;
    kAt->second.again = now + kUntilTriedAgain;
    return kAt->first;
}

void PartsLeftOut::tryAgain(execution::MonotonicInstant now) noexcept {
    for (auto& [name, part] : parts_) {
        part.out = part.out && (part.failures >= kTries || now < part.again);
    }
}

} // namespace rawframe::render
