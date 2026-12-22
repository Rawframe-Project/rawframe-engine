// Coverage-guided fuzzing of a stand document, which a mod's Build can hold
// and a cook reads. What the reader takes, the writer writes in a form it
// reads back to the same value and that writes as itself; and what is packed
// of it reads back from its bytes.

#include "rawframe/stand/packed.h"
#include "rawframe/stand/stand.h"

#include <cstdint>
#include <cstdlib>
#include <string>
#include <string_view>

using namespace rawframe;

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    const auto kRead = stand::parseStand({reinterpret_cast<const char*>(data), size});
    if (!kRead.has_value()) {
        return 0;
    }
    const std::string kWritten = stand::writeStand(*kRead);
    const auto kAgain = stand::parseStand(kWritten);
    if (!kAgain.has_value() || *kAgain != *kRead || stand::writeStand(*kAgain) != kWritten) {
        std::abort();
    }
    const stand::Packed kPacked = stand::packed(*kRead);
    const auto kUnpacked = stand::packedFrom(stand::bytesOf(kPacked));
    if (!kUnpacked.has_value() || *kUnpacked != kPacked) {
        std::abort();
    }
    return 0;
}
