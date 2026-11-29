// Coverage-guided fuzzing of a run's pipeline states, read from a file
// the client wrote: the reader takes the canonical spelling only, so what
// it accepts writes back to the very same text.

#include "rawframe/render_scene_gpu/states.h"

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <string_view>

using namespace rawframe;

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    const std::string_view kText{reinterpret_cast<const char*>(data), size};
    const auto kRead = render_scene_gpu::readPipelineStates(kText);
    if (kRead.has_value() && render_scene_gpu::writePipelineStates(*kRead) != kText) {
        std::abort();
    }
    return 0;
}
