#include "levels.h"

namespace rawframe::stand {

std::optional<std::string> refusedLevel(float to,
                                        float margin,
                                        std::optional<float> before,
                                        std::size_t inKind,
                                        std::size_t inAll,
                                        const StandLimits& limits) {
    if (!(to > 0) || !(margin >= 0) || !(margin <= to)) {
        return "a level ends past nought, and changes over no more than its length";
    }
    // Where the next one begins to come in, this one is there whole.
    if (before.has_value() && !(to - margin >= *before)) {
        return "a level begins to change past where the one before it ends";
    }
    if (inKind > limits.mostLevels) {
        return "a kind has at most " + std::to_string(limits.mostLevels) + " levels";
    }
    if (inAll > limits.mostLevelsInAll) {
        return "a stand's kinds have at most " + std::to_string(limits.mostLevelsInAll) + " levels in all";
    }
    return std::nullopt;
}

} // namespace rawframe::stand
