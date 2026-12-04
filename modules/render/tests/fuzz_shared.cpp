// Coverage-guided fuzzing of a shared texture's description as another
// process sends it, which a played game's client writes and Studio reads.
// The reader is exact both ways: a description it accepts writes back as
// the very same bytes.

#include "rawframe/render/device.h"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <optional>
#include <span>
#include <vector>

using namespace rawframe;

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    const std::span<const std::byte> kBytes{reinterpret_cast<const std::byte*>(data), size};
    const std::optional<render::SharedTexture> kRead = render::sharedOf(kBytes);
    if (kRead.has_value() && !std::ranges::equal(render::bytesOf(*kRead), kBytes)) {
        std::abort();
    }
    return 0;
}
