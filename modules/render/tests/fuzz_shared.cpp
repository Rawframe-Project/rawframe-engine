// Coverage-guided fuzzing of a shared texture's description as another
// process sends it, the file of a client's shared pictures, and the note
// that they were taken: a played game's client writes the first two and
// Studio reads them, and the other way for the third. Each reader is exact
// both ways: what it accepts writes back as the very same bytes.

#include "rawframe/render/capture.h"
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
    const std::optional<render::SharedPictures> kPictures = render::sharedPicturesOf(kBytes);
    if (kPictures.has_value() && !std::ranges::equal(render::bytesOf(*kPictures), kBytes)) {
        std::abort();
    }
    const std::optional<std::uint64_t> kTaken = render::takenOf(kBytes);
    if (kTaken.has_value() && !std::ranges::equal(render::takenBytesOf(*kTaken), kBytes)) {
        std::abort();
    }
    return 0;
}
