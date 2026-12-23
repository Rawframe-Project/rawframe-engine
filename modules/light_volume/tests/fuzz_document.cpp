// Coverage-guided fuzzing of a light volume's document, which a mod's Build
// can hold and a cook reads. What the reader takes keeps to its limits.

#include "rawframe/light_volume/document.h"
#include "rawframe/light_volume/volume.h"

#include <cstdint>
#include <cstdlib>
#include <string_view>

using namespace rawframe;

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    const light_volume::Limits kLimits;
    const auto kRead = light_volume::parseDocument({reinterpret_cast<const char*>(data), size}, kLimits);
    if (!kRead.has_value()) {
        return 0;
    }
    light_volume::Vector3 half{};
    for (std::size_t axis = 0; axis < 3; ++axis) {
        half[axis] = static_cast<float>(kRead->half[axis]);
    }
    const auto kCounts = light_volume::countsOf(half, static_cast<float>(kRead->apart));
    const std::uint64_t kPlaces = std::uint64_t{kCounts[0]} * kCounts[1] * kCounts[2];
    if (kPlaces > kLimits.mostPlaces || kRead->meshes.size() > kLimits.mostMeshes ||
        kRead->clear.size() > kLimits.mostClear) {
        std::abort();
    }
    return 0;
}
