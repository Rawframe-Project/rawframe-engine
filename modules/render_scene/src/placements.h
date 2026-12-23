#pragma once

// Where and how the models of a frame were drawn, for the next to measure
// their motion from.

#include "rawframe/render_scene/scene.h"
#include "rawframe/world/entity.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace rawframe::render_scene {

/// What a frame drew of its models, each found by its entity and component: by
/// the entity's slot at once, since every model drawn is looked for and added
/// every frame, and the room they take is kept from one to the next.
class Placements {
public:
    /// What it drew of one: its turn and scale, its place in the World, and
    /// where among the palettes the one it was posed with is, if posed.
    struct Placement {
        world::EntityHandle entity;
        std::uint32_t component = 0;
        /// One past the entity's next, nought for none.
        std::uint32_t next = 0;
        std::array<float, 9> turned{};
        std::array<double, 3> position{};
        std::uint32_t firstJoint = 0;
        std::uint32_t joints = 0;
    };

    void clear() noexcept {
        for (const Placement& kEach : all_) {
            first_[kEach.entity.slot] = 0;
        }
        all_.clear();
        palettes_.clear();
    }
    [[nodiscard]] const Placement* find(world::EntityHandle entity, std::uint32_t component) const noexcept {
        std::uint32_t at = entity.slot < first_.size() ? first_[entity.slot] : 0;
        while (at != 0 && (all_[at - 1].entity != entity || all_[at - 1].component != component)) {
            at = all_[at - 1].next;
        }
        return at != 0 ? &all_[at - 1] : nullptr;
    }
    [[nodiscard]] std::span<const Matrix> paletteOf(const Placement& placement) const noexcept {
        return std::span{palettes_}.subspan(placement.firstJoint, placement.joints);
    }
    /// One more; no two are of the same entity and component.
    void add(Placement placement, std::span<const Matrix> palette) {
        if (placement.entity.slot >= first_.size()) {
            first_.resize(std::size_t{placement.entity.slot} + 1, 0);
        }
        placement.next = first_[placement.entity.slot];
        placement.firstJoint = static_cast<std::uint32_t>(palettes_.size());
        placement.joints = static_cast<std::uint32_t>(palette.size());
        palettes_.insert(palettes_.end(), palette.begin(), palette.end());
        all_.push_back(placement);
        first_[placement.entity.slot] = static_cast<std::uint32_t>(all_.size());
    }

private:
    std::vector<Placement> all_;
    std::vector<Matrix> palettes_;
    /// By an entity's slot, one past the place of the last added of it.
    std::vector<std::uint32_t> first_;
};

} // namespace rawframe::render_scene
