#include "resting.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <utility>

namespace rawframe::render_scene {

namespace {

/// How many frames a caster that moved has to keep its place before it counts
/// among the still ones again, each change of which draws the square anew.
constexpr std::uint32_t kRested = 32;

/// How many squares a frame may draw anew for casters that came to rest.
constexpr std::uint32_t kJoinedAtMost = 4;

float lengthOf(const Vector& of) noexcept {
    return std::sqrt((of[0] * of[0]) + (of[1] * of[1]) + (of[2] * of[2]));
}

/// How far the farthest corner of a box may have moved from one place to another.
float movedBy(const std::array<Vector, 4>& from, const std::array<Vector, 4>& to) noexcept {
    float moved = 0;
    for (std::size_t at = 0; at < from.size(); ++at) {
        moved += lengthOf({to[at][0] - from[at][0], to[at][1] - from[at][1], to[at][2] - from[at][2]});
    }
    return moved;
}

/// `made` with `value` mixed into it: the finalizer of SplitMix64.
std::uint64_t mixed(std::uint64_t made, std::uint64_t value) noexcept {
    made = (made ^ value) + 0x9E3779B97F4A7C15U;
    made = (made ^ (made >> 30U)) * 0xBF58476D1CE4E5B9U;
    made = (made ^ (made >> 27U)) * 0x94D049BB133111EBU;
    return made ^ (made >> 31U);
}

} // namespace

std::uint64_t RestingCasters::knownBy(const Square& square) noexcept {
    std::uint64_t made = 1;
    const auto kTake = [&made](std::uint64_t value) {
        made = mixed(made, value);
    };
    kTake(std::bit_cast<std::uint32_t>(square.tangent));
    kTake(std::bit_cast<std::uint32_t>(square.near));
    for (const Caster& kCaster : square.casters) {
        if (kCaster.rested < kRested) {
            continue;
        }
        kTake(kCaster.mesh);
        kTake(kCaster.material);
        kTake(kCaster.ranges);
        kTake(std::bit_cast<std::uint32_t>(kCaster.alpha));
        for (const Vector& kPlaced : kCaster.placed) {
            for (const float kEach : kPlaced) {
                kTake(std::bit_cast<std::uint32_t>(kEach));
            }
        }
    }
    return std::max<std::uint64_t>(made, 1);
}

bool castsWithTime(const material::ProgramMaterial* program) noexcept {
    return program != nullptr && (program->moves || program->transmits || program->blend != material::Blend::Opaque);
}

bool RestingCasters::Caster::same(const Caster& other) const noexcept {
    return entity == other.entity && mesh == other.mesh && material == other.material &&
           firstIndex == other.firstIndex && indexCount == other.indexCount && alpha == other.alpha;
}

void RestingCasters::begin() {
    std::swap(before_, now_);
    now_.clear();
    joined_ = 0;
}

std::size_t RestingCasters::sort(ShadowSlot& slot,
                                 world::EntityHandle entity,
                                 std::uint32_t face,
                                 std::vector<SlotCaster>& casters,
                                 std::span<const Range> ranges,
                                 const SceneFrame& frame) {
    Square square{
        .entity = entity, .face = face, .side = slot.side, .tangent = slot.tangent, .near = slot.near, .casters = {}};
    const auto kHad = std::ranges::find_if(before_, [&square](const Square& had) {
        return had.entity == square.entity && had.face == square.face && had.side == square.side &&
               had.tangent == square.tangent && had.near == square.near;
    });
    const bool kNew = kHad == before_.end();
    // The casters come in one order, so the next is mostly the one after.
    std::size_t next = 0;
    std::vector<bool> stands;
    std::vector<std::array<Vector, 4>> places;
    bool joins = false;
    std::size_t still = 0;
    bool same = !kNew;
    for (const SlotCaster& kTaken : casters) {
        const ShadowCandidate* const kCaster = kTaken.of;
        std::uint64_t by = 0;
        for (const Range& kRange : ranges.subspan(kTaken.firstRange, kTaken.rangeCount)) {
            by = mixed(by, (std::uint64_t{kRange.firstIndex} << 32U) | kRange.indexCount);
        }
        const auto kAlong = [&slot](const Vector& way) {
            const auto kDot = [&way](const std::array<float, 3>& axis) {
                return (axis[0] * way[0]) + (axis[1] * way[1]) + (axis[2] * way[2]);
            };
            return Vector{kDot(slot.right), kDot(slot.up), kDot(slot.forward)};
        };
        const SceneDraw& kDraw = *kCaster->draw;
        const bool kCut = kDraw.material < frame.materials.size() &&
                          (frame.materials[kDraw.material][14] > 0 ||
                           (static_cast<std::uint32_t>(frame.materials[kDraw.material][kFlagsAt]) & kBlendsFlag) != 0);
        Caster now{.entity = kDraw.entity,
                   .mesh = kDraw.mesh,
                   .material = kDraw.material < frame.materialIds.size() ? frame.materialIds[kDraw.material] : 0,
                   .firstIndex = kDraw.firstIndex,
                   .indexCount = kDraw.indexCount,
                   .ranges = by,
                   .alpha = kCut ? kDraw.color[3] : 1.0F,
                   .placed = {kAlong({kCaster->center[0] - slot.position[0],
                                      kCaster->center[1] - slot.position[1],
                                      kCaster->center[2] - slot.position[2]}),
                              kAlong(kCaster->half[0]),
                              kAlong(kCaster->half[1]),
                              kAlong(kCaster->half[2])}};
        places.push_back(now.placed);
        const Caster* had = nullptr;
        for (std::size_t step = 0; !kNew && step < kHad->casters.size() && had == nullptr; ++step) {
            const std::size_t kAt = (next + step) % kHad->casters.size();
            if (kHad->casters[kAt].same(now)) {
                had = &kHad->casters[kAt];
                next = kAt + 1;
            }
        }
        if (kCaster->moves) {
            now.rested = 0;
        } else if (had != nullptr) {
            // A quarter of a texel where it is nearest.
            const float kNearest = std::max(slot.near, lengthOf(now.placed[0]) - kCaster->radius);
            const float kMost = kNearest * slot.tangent / (2 * static_cast<float>(std::max(slot.side, 1U)));
            if (movedBy(had->placed, now.placed) <= kMost) {
                // As it was drawn, or it might creep away by less each frame.
                now.placed = had->placed;
                now.rested = std::min(had->rested + 1, kRested);
                if (now.rested == kRested && had->rested < kRested) {
                    now.rested -= joined_ < kJoinedAtMost ? 0 : 1;
                    joins = joins || now.rested == kRested;
                }
            }
        } else if (kNew) {
            now.rested = kRested;
        }
        const bool kStands = now.rested >= kRested;
        same = same && (had != nullptr ? kStands == (had->rested >= kRested) : !kStands) &&
               (!kStands || had->ranges == by);
        still += kStands ? 1 : 0;
        stands.push_back(kStands);
        square.casters.push_back(now);
    }
    // And none of those that stood is gone.
    same = same && still == static_cast<std::size_t>(std::ranges::count_if(kHad->casters, [](const Caster& had) {
                       return had.rested >= kRested;
                   }));
    joined_ += joins ? 1 : 0;
    // Drawn anew, all of them are drawn where they are now.
    for (std::size_t at = 0; !same && at < places.size(); ++at) {
        square.casters[at].placed = places[at];
    }
    square.still = same ? kHad->still : knownBy(square);
    std::vector<SlotCaster> sorted;
    sorted.reserve(casters.size());
    for (const bool kStanding : {true, false}) {
        for (std::size_t at = 0; at < casters.size(); ++at) {
            if (stands[at] == kStanding) {
                sorted.push_back(casters[at]);
            }
        }
    }
    casters = std::move(sorted);
    slot.still = square.still;
    now_.push_back(std::move(square));
    return still;
}

} // namespace rawframe::render_scene
