#include "shades.h"

#include <algorithm>
#include <utility>
#include <vector>

namespace rawframe::particles {
namespace {

/// How far away one counts as that has what is given out, of how far it is.
constexpr double kHavingCounts = 0.9;

/// Those of `asks` that `may` be given something, the largest as seen first,
/// one that `has` it already a tenth nearer.
template <typename May, typename Has> std::vector<ShadeAsk*> inTurn(std::span<ShadeAsk> asks, May may, Has has) {
    std::vector<std::pair<double, ShadeAsk*>> turns;
    for (ShadeAsk& ask : asks) {
        if (may(ask.shade)) {
            turns.emplace_back(ask.away * (has(ask.shade) ? kHavingCounts : 1), &ask);
        }
    }
    std::ranges::stable_sort(turns, {}, &std::pair<double, ShadeAsk*>::first);
    std::vector<ShadeAsk*> made;
    made.reserve(turns.size());
    for (const auto& [kAway, kAsk] : turns) {
        made.push_back(kAsk);
    }
    return made;
}

bool covered(const Shade& shade) noexcept {
    return shade.shading != Shading::None;
}

} // namespace

std::size_t giveShades(std::span<ShadeAsk> asks, std::uint64_t cells, std::size_t shadows, float elapsed) {
    std::size_t without = 0;
    const auto kAll = [](const Shade&) {
        return true;
    };
    for (ShadeAsk* const kAsk : inTurn(asks, kAll, covered)) {
        Shade& shade = kAsk->shade;
        if (kAsk->coarse > cells) {
            shade = Shade{.fresh = false};
            ++without;
            continue;
        }
        cells -= kAsk->coarse;
        shade.shading = std::max(shade.shading, Shading::Coarse);
    }
    const auto kFine = [](const Shade& shade) {
        return shade.shading == Shading::Fine || shade.waited > 0;
    };
    for (ShadeAsk* const kAsk : inTurn(asks, covered, kFine)) {
        Shade& shade = kAsk->shade;
        const bool kFits = kAsk->fine - kAsk->coarse <= cells;
        cells -= kFits ? kAsk->fine - kAsk->coarse : 0;
        shade.waited = kFits && shade.shading != Shading::Fine ? shade.waited + elapsed : 0;
        const bool kGiven = shade.shading == Shading::Fine || shade.fresh || shade.waited >= kFinerAfter;
        shade.shading = kFits && kGiven ? Shading::Fine : Shading::Coarse;
        shade.waited = shade.shading == Shading::Fine ? 0 : shade.waited;
        shade.fresh = false;
    }
    const auto kCasts = [](const Shade& shade) {
        return shade.casts;
    };
    for (ShadeAsk* const kAsk : inTurn(asks, covered, kCasts)) {
        kAsk->shade.casts = shadows > 0;
        shadows -= shadows > 0 ? 1 : 0;
    }
    return without;
}

} // namespace rawframe::particles
