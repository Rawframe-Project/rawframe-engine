// Coverage-guided fuzzing of a cooked ground, which a Build holds and every
// runtime reads. What the reader takes, the writer writes byte for byte;
// it is a terrain a document could be, and its mesh is made.

#include "rawframe/terrain/ground.h"

#include <algorithm>
#include <cstdlib>
#include <span>

using namespace rawframe;

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    const std::span<const std::byte> kBytes = std::as_bytes(std::span{data, size});
    const auto kGround = terrain::decode(kBytes);
    if (!kGround.has_value()) {
        return 0;
    }
    if (!std::ranges::equal(terrain::encode(*kGround), kBytes) || !terrain::meshOf(*kGround).has_value()) {
        std::abort();
    }
    return 0;
}
