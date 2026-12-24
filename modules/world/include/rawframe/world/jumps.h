#pragma once

// How often an entity was put somewhere instead of going there: a respawn, a
// portal, a camera's cut. No speed tells the two apart, so the one who moves
// the entity says it (`world.jumped` in Kest), and all who show the entity
// start anew where they read another count than before: blending between
// states, particles, sounds, the picture's history. A count outlasts a lost
// state, which a flag would not. It wraps, so compare it for unequal, never
// for more. An entity without it has not jumped.

#include "rawframe/schema/component.h"

#include <cstdint>
#include <string_view>

namespace rawframe::world {

struct Jumps {
    static constexpr schema::ComponentTypeId kComponentTypeId =
        schema::ComponentTypeId::fromText("6d1f0c52-8e3b-4b7a-9c64-2f5a7be01d93");
    static constexpr std::string_view kComponentName = "rawframe.world.jumps";

    std::uint32_t count = 0;
};

} // namespace rawframe::world
