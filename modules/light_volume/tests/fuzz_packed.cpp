// Coverage-guided fuzzing of a cooked light volume's bytes, which a client
// reads from a game's content. What the reader takes is written back to the
// same bytes, and its light can be asked for anywhere.

#include "rawframe/light_volume/packed.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <span>
#include <vector>

using namespace rawframe;

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    const std::span<const std::byte> kBytes = std::as_bytes(std::span{data, size});
    const auto kRead = light_volume::volumeFrom(kBytes);
    if (!kRead.has_value()) {
        return 0;
    }
    if (!std::ranges::equal(light_volume::bytesOf(*kRead), kBytes)) {
        std::abort();
    }
    std::vector<light_volume::Terms> terms;
    for (const light_volume::Seen& kSeen : kRead->seen) {
        terms.push_back(light_volume::litBy(kSeen, [](const light_volume::Vector3&) {
            return light_volume::Vector3{1, 1, 1};
        }));
    }
    for (const float kAlong : {-2.0F, 0.0F, 0.3F, 1.0F}) {
        const light_volume::Vector3 kPoint = {
            kRead->half[0] * kAlong, kRead->half[1] * kAlong, kRead->half[2] * kAlong};
        for (const float kLight : light_volume::lightAt(*kRead, terms, kPoint, {0, 1, 0})) {
            if (!std::isfinite(kLight) || kLight < 0) {
                std::abort();
            }
        }
    }
    return 0;
}
