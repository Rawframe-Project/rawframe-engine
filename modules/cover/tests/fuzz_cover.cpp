// Coverage-guided fuzzing of a cover document, which a mod's Build can hold
// and a client reads. What the reader takes, the writer writes in a form it
// reads back to the same value and that writes as itself; and every cell of
// it can be asked for its clump, with a line for each it clears.

#include "rawframe/cover/cover.h"
#include "rawframe/cover/placement.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

using namespace rawframe;

namespace {

class Whole final : public cover::Ground {
public:
    std::optional<Point> at(double /*x*/, double /*z*/, std::span<float> shares) const override {
        std::ranges::fill(shares, 0.25F);
        return Point{.height = 1, .steepness = 0.5F};
    }
};

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    const auto kRead = cover::parseCover({reinterpret_cast<const char*>(data), size});
    if (!kRead.has_value()) {
        return 0;
    }
    const std::string kWritten = cover::writeCover(*kRead);
    const auto kAgain = cover::parseCover(kWritten);
    if (!kAgain.has_value() || *kAgain != *kRead || cover::writeCover(*kAgain) != kWritten) {
        std::abort();
    }
    // A piece of no length, a long one, and one past the origin.
    std::vector<cover::Cleared> lines;
    for (const cover::Clear& kClear : kRead->clears) {
        lines.push_back({.points = {{-5, 3}, {-5, 3}, {0, 0}, {40, 1e6}}, .meters = kClear.meters});
    }
    constexpr std::int32_t kMost = std::numeric_limits<std::int32_t>::max();
    for (std::uint32_t ring = 0; ring < kRead->rings.size(); ++ring) {
        for (const std::int32_t kCell : {-kMost, -7, 0, 12, kMost}) {
            const auto kClump = cover::clumpAt(*kRead, ring, kCell, -kCell, Whole{}, lines);
            if (kClump.has_value() &&
                !(std::isfinite(kClump->x) && std::isfinite(kClump->height) && kClump->kind < kRead->kinds.size() &&
                  kClump->growth < kRead->kinds[kClump->kind].on.size())) {
                std::abort();
            }
        }
    }
    return 0;
}
