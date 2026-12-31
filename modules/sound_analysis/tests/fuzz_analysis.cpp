// Coverage-guided fuzzing of a sound's analysis, which a game's cooked
// content and a mod's Build hold and every process reads, the server's
// among them. What the reader takes, the writer writes back byte for byte,
// and every loudness read stays in range.

#include "rawframe/sound_analysis/analysis.h"

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <span>

using namespace rawframe;

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    const std::span<const std::byte> kBytes{reinterpret_cast<const std::byte*>(data), size};
    const auto kAnalysis = sound_analysis::read(kBytes);
    if (!kAnalysis.has_value()) {
        return 0;
    }
    const std::vector<std::byte> kWritten = sound_analysis::write(*kAnalysis);
    if (!std::equal(kWritten.begin(), kWritten.end(), kBytes.begin(), kBytes.end())) {
        std::abort();
    }
    for (const double kSeconds : {0.0, 0.05, 1.0, 1e9}) {
        const float kLoudness = sound_analysis::loudnessAt(*kAnalysis, kSeconds);
        if (!(kLoudness >= sound_analysis::kSilentLoudness && kLoudness <= 30)) {
            std::abort();
        }
    }
    return 0;
}
