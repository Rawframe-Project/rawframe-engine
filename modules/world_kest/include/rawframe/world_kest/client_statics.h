#pragma once

// The static bodies a predicting client's 3D physics steps among, for what
// only a client presents of them: the walls its sounds are heard through.
// Read only, and only on the frame's thread outside a step. The game
// provides it; there is a source only while a client predicts a game with
// 3D physics, so a reader asks again each frame and never keeps it. A
// dedicated server has none.

#include "rawframe/composition/participant.h"
#include "rawframe/physics3d/physics.h"
#include "rawframe/world/world.h"

namespace rawframe::world_kest {

/// A predictor's static geometry, and the World its shapes' entities are
/// in: each static body of the level as the game spawns it, its components
/// (a `rawframe.sound.Surface` among them) as the level gives them.
struct StaticsView {
    const physics3d::StaticGeometrySource* geometry = nullptr;
    const world::World* world = nullptr;
};

class ClientStatics {
public:
    ClientStatics() = default;
    ClientStatics(const ClientStatics&) = delete;
    ClientStatics& operator=(const ClientStatics&) = delete;
    virtual ~ClientStatics() = default;

    /// The newest living predictor's static geometry and World, or nulls
    /// when no client predicts 3D physics.
    [[nodiscard]] virtual StaticsView source() const noexcept = 0;
};

inline constexpr composition::Capability<ClientStatics> kClientStatics{"rawframe.world_kest.client_statics"};

} // namespace rawframe::world_kest
