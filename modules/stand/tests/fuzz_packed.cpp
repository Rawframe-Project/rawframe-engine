// Coverage-guided fuzzing of a cooked stand's bytes, which a client reads
// from a game's content. What the reader takes is written back to the same
// bytes, and every plant of it can be asked for its place and its level.

#include "rawframe/stand/packed.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <span>

using namespace rawframe;

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    const std::span<const std::byte> kBytes = std::as_bytes(std::span{data, size});
    const auto kRead = stand::packedFrom(kBytes);
    if (!kRead.has_value()) {
        return 0;
    }
    if (!std::ranges::equal(stand::bytesOf(*kRead), kBytes)) {
        std::abort();
    }
    for (std::size_t each = 0; each < kRead->plants.size(); ++each) {
        const stand::Standing kStanding =
            stand::standingOf(kRead->chunks[each / stand::kChunkPlants], kRead->plants[each]);
        const auto kShown = stand::shownAt(kRead->kinds[kStanding.kind], 60);
        if (!std::isfinite(kStanding.at[0]) || !(kStanding.high > 0) ||
            (kShown.has_value() && (kShown->level >= kRead->kinds[kStanding.kind].levels.size() ||
                                    !(kShown->share > 0 && kShown->share <= 1)))) {
            std::abort();
        }
    }
    return 0;
}
