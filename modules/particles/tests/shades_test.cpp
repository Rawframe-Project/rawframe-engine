// A view's shade given out by its rules: random effects that ask, and an eye
// that moves, for many frames.

#include "../src/shades.h"
#include "rawframe/test/test.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <random>
#include <vector>

using namespace rawframe::particles;

namespace {

constexpr std::size_t kShadows = 8;
constexpr float kFrame = 1.0F / 16;

bool covered(const ShadeAsk& ask) {
    return ask.shade.shading != Shading::None;
}

/// Whether what was given keeps the rules that hold in any frame.
bool keepsTheRules(const std::vector<ShadeAsk>& before,
                   const std::vector<ShadeAsk>& after,
                   std::uint64_t cells,
                   std::size_t without) {
    std::uint64_t spent = 0;
    std::uint64_t coarse = 0;
    std::size_t casting = 0;
    for (const ShadeAsk& kAsk : after) {
        spent += kAsk.shade.shading == Shading::Fine ? kAsk.fine : covered(kAsk) ? kAsk.coarse : 0;
        coarse += covered(kAsk) ? kAsk.coarse : 0;
        casting += kAsk.shade.casts ? 1 : 0;
        if (kAsk.shade.casts && !covered(kAsk)) {
            return false;
        }
    }
    const auto kCovered = static_cast<std::size_t>(std::ranges::count_if(after, covered));
    bool kept = spent <= cells && casting == std::min(kCovered, kShadows) && without == after.size() - kCovered;
    for (std::size_t at = 0; at < after.size(); ++at) {
        const ShadeAsk& kAsk = after[at];
        // Nobody is without while a coarse one fits, whatever the fine take.
        kept = kept && (covered(kAsk) || coarse + kAsk.coarse > cells);
        // No finer from one frame to the next but for one that is new.
        kept = kept && (before[at].shade.fresh || before[at].shade.shading == Shading::Fine ||
                        kAsk.shade.shading != Shading::Fine || before[at].shade.waited + kFrame >= kFinerAfter);
    }
    return kept;
}

} // namespace

RAWFRAME_TEST(ShadeIsGivenByItsRulesWhateverAsks) {
    std::mt19937 random{791};
    const auto kDrawn = [&random](double from, double to) {
        return from + ((to - from) * static_cast<double>(random()) / 4294967296.0);
    };
    std::size_t changes = 0;
    std::size_t uncovered = 0;
    for (int scene = 0; scene < 300; ++scene) {
        const auto kCells = static_cast<std::uint64_t>(kDrawn(0, 5'000'000));
        std::vector<ShadeAsk> asks;
        std::vector<double> away;
        for (int frame = 0; frame < 400; ++frame) {
            // Effects start and end and the eye goes elsewhere for a while;
            // then it only sways, each effect's distance by a twentieth to
            // either side.
            const bool kStirred = frame < 200;
            if (kStirred && random() % 8 == 0) {
                const double kCoarse = kDrawn(20'000, 2'000'000);
                asks.push_back({.coarse = static_cast<std::uint64_t>(kCoarse),
                                .fine = static_cast<std::uint64_t>(kCoarse * kDrawn(1, 4)),
                                .shade = {}});
                away.push_back(kDrawn(0, 30));
            }
            if (kStirred && random() % 16 == 0 && !asks.empty()) {
                const auto kAt = static_cast<std::ptrdiff_t>(random() % asks.size());
                asks.erase(asks.begin() + kAt);
                away.erase(away.begin() + kAt);
            }
            for (std::size_t at = 0; at < asks.size(); ++at) {
                away[at] = kStirred && random() % 32 == 0 ? kDrawn(0, 30) : away[at];
                asks[at].away = away[at] * (random() % 2 == 0 ? 0.951 : 1.049);
            }
            const std::vector<ShadeAsk> kBefore = asks;
            const std::size_t kWithout = giveShades(asks, kCells, kShadows, kFrame);
            RAWFRAME_EXPECT(keepsTheRules(kBefore, asks, kCells, kWithout));
            // What stirred has settled, and nothing changes any more.
            if (frame >= 300) {
                uncovered += kWithout;
                changes += static_cast<std::size_t>(
                    !std::ranges::equal(kBefore, asks, {}, &ShadeAsk::shade, &ShadeAsk::shade));
            }
        }
    }
    RAWFRAME_EXPECT(changes == 0 && uncovered > 0);
}
