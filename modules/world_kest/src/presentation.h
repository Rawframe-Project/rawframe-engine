#pragma once

// A client's presentation of the World it mirrors: what only a client
// that draws decides. Once a game tick, before the canvas extracts: each
// `presentation` component attached, zeroed, to every mirrored entity that
// has its `on` component; the game's `present` systems run over the mirror
// in line order, a schedule of their own on the game's program; then every
// animator played. A dedicated server never holds any of it.

#include "analyses.h"
#include "rawframe/composition/participant.h"
#include "rawframe/composition/registrar.h"
#include "rawframe/diagnostics/emitter.h"
#include "rawframe/execution/time.h"
#include "rawframe/kest/machine.h"
#include "rawframe/kest/program.h"
#include "rawframe/schema/component.h"
#include "rawframe/world/time.h"
#include "rawframe/world/world.h"
#include "rawframe/world_animation/animation.h"
#include "rawframe/world_kest/cursor_doors.h"
#include "rawframe/world_kest/drawings.h"
#include "rawframe/world_kest/game.h"
#include "rawframe/world_kest/log_doors.h"
#include "rawframe/world_kest/shown_riders.h"
#include "rawframe/world_kest/starts.h"
#include "rawframe/world_kest/ui_queries.h"
#include "rawframe/world_kest/view_doors.h"
#include "rawframe/world_kest/volumes.h"
#include "rawframe/world_replication/messages.h"
#include "rawframe/world_replication/shown_instead.h"

#include <cstdint>
#include <memory>
#include <optional>
#include <span>

namespace rawframe::world_kest {

struct PresentationSettings {
    std::shared_ptr<const kest::Program> program;
    const GameDescription* game = nullptr;
    /// Every component the game declares, in declaration order.
    std::span<const schema::ComponentDescriptor> descriptors;
    kest::MachineLimits limits;
    /// The game's animators, if it has any.
    std::optional<world_animation::AnimationSettings> animation;
    /// What its present systems' log records keep.
    LogSettings log;
    /// The game's sound analyses; none for a game with none.
    std::shared_ptr<const GameAnalyses> analyses;
};

struct PresentationStatistics {
    std::uint64_t ticks = 0;
    /// Presentation components attached to mirrored entities.
    std::uint64_t attached = 0;
    /// Attached components given the fields their start changed in, as
    /// their document was edited while the game plays.
    std::uint64_t restarted = 0;
    /// Present systems refused or run out, each changing nothing that tick.
    std::uint64_t systemsFailed = 0;
    /// Frames its frame systems ran for, and how long they took in all, where
    /// they were timed.
    std::uint64_t frames = 0;
    std::int64_t frameNanoseconds = 0;
    /// Mirrors bound, one per World the client made.
    std::uint64_t bound = 0;
};

/// When a frame shows its World.
struct ShownFrame {
    /// The server's tick, whole, and the moment on the way to the next.
    std::uint64_t tick = 0;
    double at = 0;
    /// Since the frame before.
    float seconds = 0;
    /// How far it is from the last presented tick to the next, 0 to 1.
    double share = 0;
};

class ClientPresentation {
public:
    /// Nothing for a game with no presentation components, present systems,
    /// or animators.
    [[nodiscard]] static result::Result<std::unique_ptr<ClientPresentation>> create(PresentationSettings settings);

    ClientPresentation(const ClientPresentation&) = delete;
    ClientPresentation& operator=(const ClientPresentation&) = delete;
    ~ClientPresentation();

    /// Its present systems run `program` from the next tick: a game whose
    /// sources changed and compiled again as it plays. Refused, the
    /// running program kept, when a type the mirror holds changed shape
    /// or a present system takes other columns.
    [[nodiscard]] result::Status reload(std::shared_ptr<const kest::Program> program);

    /// Says which systems look up what no line gives a client. That is no
    /// fault where a function is shared with the server's systems, so they
    /// run all the same.
    void tellEmptyLookups(diagnostics::Emitter emitter) const;

    /// Puts what rides in another entity of `mirror` at its place in that
    /// one as it is shown now (riders.h). Once a frame, `seconds` after the
    /// last, after the World is brought to the moment shown and before
    /// anything reads it.
    [[nodiscard]] result::Status
    carry(world::World& mirror, world_replication::ShownInstead& instead, float seconds, ShownRiders& shown);

    /// One game tick of `mirror`, shown at the server's tick `shown` (which
    /// `world.tick` answers), whose own player is `player` (or none
    /// yet), its present systems reading the messages `arrived` for it,
    /// bound afresh when it is another World than the last (a
    /// client that made a new one). A present system that is refused or
    /// runs out changes nothing that tick, as a system does, and is counted
    /// and logged (`present_failed`) through `emitter`.
    [[nodiscard]] result::Status present(world::World& mirror,
                                         world::EntityHandle player,
                                         std::span<const world_replication::ReceivedMessage> arrived,
                                         std::uint64_t shown,
                                         world::TickRate rate,
                                         diagnostics::Emitter emitter = {});

    /// One frame of `mirror`, after its ticks: the frame systems run, told
    /// `shown`, changing only the columns they write. Nothing before the
    /// first tick of this mirror. With a `clock` they are timed.
    [[nodiscard]] result::Status frame(world::World& mirror,
                                       world::EntityHandle player,
                                       ShownFrame shown,
                                       world::TickRate rate,
                                       diagnostics::Emitter emitter = {},
                                       const execution::MonotonicSource* clock = nullptr);

    /// The press code of the UI node under the mouse from now on, which
    /// `UI.hovered` answers its present systems; nought for none.
    void hover(std::int64_t code) noexcept;
    /// The UI whose ranges `UI.value` reads, local player `player`'s view
    /// of it; none answers nought. `queries` outlives it.
    void askUi(const UiQueries* queries, std::size_t player) noexcept;
    /// What `rawframe.view` answers its systems from, local player `player`'s
    /// view as it was last shown; none answers that there is no view. `views`
    /// outlives it.
    void seeThrough(const ViewQueries* views, std::size_t player) noexcept;
    /// Where its present systems' `Sound.volume` writes the player's
    /// volumes; none, as in a simulation, for nowhere. `volumes`
    /// outlives it.
    void setVolumesIn(PresentedVolumes* volumes) noexcept;
    /// Where `sound.peak`, `sound.rms` and `sound.band` read what the
    /// player hears; none reads silence.
    void hearLevelsIn(HeardLevels* heard) noexcept;
    /// Where its present systems' `rawframe.cursor` asks write the
    /// window's cursor; none for nowhere. `cursor` outlives it.
    void setCursorIn(PresentedCursor* cursor) noexcept;
    /// Where its present systems' `rawframe.debug` shapes are drawn; none,
    /// as in a simulation, for nowhere. `drawings` outlives it, and each
    /// tick presented moves it on.
    void drawIn(PresentedDrawings* drawings) noexcept;
    /// What its components start as when it attaches them; none,
    /// as without it, starts every one at nought. `starts` outlives it.
    void startWith(const PresentationStarts* starts) noexcept;
    /// Has each of its systems' runs recorded on `timeline`, from the next
    /// binding to a World on; null for nowhere.
    void recordOn(execution::Timeline* timeline) noexcept;
    [[nodiscard]] PresentationStatistics statistics() const noexcept;
    [[nodiscard]] world_animation::AnimationStatistics animationStatistics() const noexcept;
    /// The animation that played `world`, if it is the World last
    /// presented and the game has animators; null otherwise.
    [[nodiscard]] const world_animation::AnimationQueries* poses(const world::World& world) const noexcept;

    struct State;

private:
    explicit ClientPresentation(std::unique_ptr<State> state) noexcept;
    std::unique_ptr<State> state_;
};

/// What the loaded game gives a client that draws; provided by the
/// participant that loads the game.
class PresentationPlan {
public:
    PresentationPlan() = default;
    PresentationPlan(const PresentationPlan&) = delete;
    PresentationPlan& operator=(const PresentationPlan&) = delete;
    virtual ~PresentationPlan() = default;

    /// The game's presentation, or nothing when it presents nothing.
    [[nodiscard]] virtual result::Result<std::unique_ptr<ClientPresentation>> presentation() const = 0;
    /// The program the game runs now: another once its sources changed and
    /// compiled again (`kest.reload_every`), which a presentation made
    /// before then takes with `ClientPresentation::reload`.
    [[nodiscard]] virtual std::shared_ptr<const kest::Program> program() const noexcept = 0;
};

inline constexpr composition::Capability<PresentationPlan> kPresentationPlan{"rawframe.world_kest.presentation_plan"};

/// Contributes `rawframe.world_kest.presented`, never on a dedicated server:
/// once a frame, in `run_worlds`, the World of the client that plays (or
/// else the first) presented for each game tick (`world.tick_rate`, 60) the
/// frame's time holds, at most four, the rest dropped and counted, and then
/// its frame systems run once. It logs
/// `presented_summary` when it stops.
void registerPresented(composition::ParticipantRegistrar& registrar) noexcept;

} // namespace rawframe::world_kest
