#pragma once

// A game's predicted Kest systems over one entity, for a predicting client:
// its own World holding only the player, its own machine, and
// the same program the server runs. A game with physics, of either
// dimension, also steps the player's body there, among the level's static
// bodies.

#include "analyses.h"
#include "rawframe/diagnostics/emitter.h"
#include "rawframe/execution/timeline.h"
#include "rawframe/kest/machine.h"
#include "rawframe/kest/program.h"
#include "rawframe/physics2d/physics.h"
#include "rawframe/physics3d/physics.h"
#include "rawframe/schema/component.h"
#include "rawframe/world_kest/client_statics.h"
#include "rawframe/world_kest/game.h"
#include "rawframe/world_replication/prediction.h"
#include "timers.h"

#include <memory>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace rawframe::world_kest {

/// The static geometry of each living predictor with 3D physics, in the
/// order they were made: each adds its own when built and takes it away
/// when it ends, so a reader never sees one that is gone.
class PredictedStatics final : public ClientStatics {
public:
    void add(StaticsView view) {
        views_.push_back(view);
    }
    void remove(const physics3d::StaticGeometrySource* geometry) noexcept {
        std::erase_if(views_, [geometry](const StaticsView& view) {
            return view.geometry == geometry;
        });
    }
    [[nodiscard]] StaticsView source() const noexcept override {
        return views_.empty() ? StaticsView{} : views_.back();
    }

private:
    std::vector<StaticsView> views_;
};

struct PredictorSettings {
    std::shared_ptr<const kest::Program> program;
    const GameDescription* game = nullptr;
    /// Every component the game declares, in declaration order.
    std::span<const schema::ComponentDescriptor> descriptors;
    kest::MachineLimits limits;
    /// The game's physics, for a game with it, in two dimensions or three:
    /// the player's body is stepped among `level`, each entity's components
    /// and their values.
    std::optional<physics2d::Physics2DSettings> physics;
    std::optional<physics3d::Physics3DSettings> physics3d;
    std::span<const std::vector<std::pair<schema::ComponentTypeId, std::vector<std::byte>>>> level;
    /// The game's lifespans and timers, for a game with any: counted each
    /// predicted tick as the server counts them, so a predicted system sees
    /// a timer fire on the tick the server's does. A spent lifespan
    /// destroys nothing here; the server's destruction arrives.
    std::optional<GameTimerSettings> timers;
    /// Where a predictor with 3D physics lends its static geometry while it
    /// lives, for a client's presentation; none for no one.
    std::shared_ptr<PredictedStatics> statics;
    /// The game's sound analyses, which a predicted system reads as the
    /// server's does; none for a game with none.
    std::shared_ptr<const GameAnalyses> analyses;
    /// Where a predicted system that fails is said (`predicted_failed`).
    diagnostics::Emitter emitter;
    /// Where each predicted system's run is recorded; null for nowhere.
    execution::Timeline* timeline = nullptr;
};

[[nodiscard]] result::Result<std::unique_ptr<world_replication::Predictor>>
makePredictor(const PredictorSettings& settings);

} // namespace rawframe::world_kest
