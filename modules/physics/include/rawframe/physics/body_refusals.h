#pragma once

#include "rawframe/diagnostics/emitter.h"
#include "rawframe/diagnostics/identity.h"
#include "rawframe/world/entity.h"

#include <cstddef>
#include <string_view>
#include <utility>
#include <vector>

namespace rawframe::physics {

/// What a body is refused for that no setting mends: it has to change itself.
inline constexpr std::string_view kNoBodyCanBe =
    "its shape, mesh or tilemap, class, mass, pose or velocity is none a body can have";
/// A World that holds as many bodies as it may.
inline constexpr std::string_view kNoRoomForBody =
    "the World holds as many bodies as it has room for: `bodies <count>` on the game's physics line says how many";
/// One with room for the body and not for its shapes.
inline constexpr std::string_view kNoRoomForShapes =
    "its shapes are more than the World still has room for, which is one a body: what takes many is a tilemap, a mesh "
    "or a stand, and `bodies <count>` on the game's physics line makes room for more";
/// One that holds as many pieces of meshes as it may, which no game sets.
inline constexpr std::string_view kNoRoomForMesh =
    "its mesh needs more pieces than the World still has room for, whatever the game's physics line says: a piece has "
    "65,535 triangles at most";

/// The bodies that a step refused and the log has yet to name.
class BodyRefusals {
public:
    void add(world::EntityHandle entity, std::string_view why);

    /// Names each once as the warning `event`; past the first eight of a World
    /// they are only counted.
    void tell(const diagnostics::Emitter& emitter, diagnostics::EventIdentity event);

private:
    std::vector<std::pair<world::EntityHandle, std::string_view>> untold_;
    std::size_t named_ = 0;
};

} // namespace rawframe::physics
