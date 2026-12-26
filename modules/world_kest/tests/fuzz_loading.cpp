// Coverage-guided fuzzing of the loading documents a Build carries: what the
// reader lets through lies on earlier layers alone, and every length and every
// second in it is a number a screen can be laid out by.

#include "rawframe/world_kest/loading_picture.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <string_view>

using namespace rawframe;

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    const std::string_view kText{reinterpret_cast<const char*>(data), size};
    const auto kRead = world_kest::readLoading(kText);
    if (!kRead.has_value()) {
        return 0;
    }
    for (std::size_t at = 0; at < kRead->layers.size(); ++at) {
        const world_kest::LoadingLayer& layer = kRead->layers[at];
        bool sound =
            layer.on.value_or(0) < std::max<std::size_t>(at, 1) && layer.every > 0 && std::isfinite(layer.sway);
        for (const world_kest::LoadingExtent* extent : {&layer.x, &layer.y, &layer.width, &layer.height}) {
            for (const world_kest::LoadingLength& length : {extent->from, extent->to}) {
                sound = sound && std::isfinite(length.share) && std::isfinite(length.pixels);
            }
        }
        if (!sound) {
            std::abort();
        }
    }
    return 0;
}
