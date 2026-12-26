#pragma once

// A game's input as a client makes it: controls into
// the game's action set, committed per tick, and the game's Kest sample
// function turning committed actions into its input component. Client only.

#include "rawframe/diagnostics/emitter.h"
#include "rawframe/input/feed.h"
#include "rawframe/input/mapper.h"
#include "rawframe/input/tracked.h"
#include "rawframe/kest/doors.h"
#include "rawframe/kest/machine.h"
#include "rawframe/kest/program.h"
#include "rawframe/result/result.h"
#include "rawframe/view/covering.h"
#include "rawframe/view/headset.h"
#include "rawframe/view/navigation.h"
#include "rawframe/view/players.h"
#include "rawframe/view/pointing.h"
#include "rawframe/view/typing.h"
#include "rawframe/world_kest/commands.h"
#include "rawframe/world_kest/game_files.h"
#include "rawframe/world_kest/view_doors.h"
#include "rawframe/world_localization/text.h"
#include "rawframe/world_replication/input_source.h"
#include "rawframe/world_replication/messages.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace rawframe::input_kest {

/// What the `Input.*` doors read: one player's committed actions, and the
/// headset the player wears, if any (the first local player's), and
/// the hands it tracks.
struct InputDoorContext {
    const input::Mapper* mapper = nullptr;
    input::PlayerSlot player;
    const view::HeadsetEyes* headset = nullptr;
    const input::TrackedHands* hands = nullptr;
};

/// Adds `Input.on`, `Input.pressed`, `Input.released`, `Input.x`, and
/// `Input.y`, and a pose's reads. Each takes an action's identity
/// and refuses one the set does not have. And `Input.headset`, whether the
/// player sees the game on a headset now (the typed XR presence): a sample writes it into the game's input, so a server
/// knows each tick who plays in XR and takes its own stance. And `Input.handTracked` and `Input.joint`, a tracked
/// hand's joints (the tracked source), read while the sample runs, apart from every action: untracked, and every joint
/// unlocated, for a player who wears no headset or whose runtime tracks no hand. They read and change nothing else, so
/// each is safe for untrusted code. `context` outlives every machine started with the table.
[[nodiscard]] result::Status addInputDoors(kest::DoorTable& doors, const InputDoorContext* context);

/// What the `View.*` doors ask, answered from the local players' views as the
/// presentation last told them: `views`, which outlives it, or none; and from
/// what covers them, `covering`, the same.
class PlayerViewQueries final : public world_kest::ViewQueries {
public:
    explicit PlayerViewQueries(const view::PlayerViews* views = nullptr) noexcept : views_(views) {
    }
    void answerFrom(const view::PlayerViews* views, const view::Covering* covering) noexcept {
        views_ = views;
        covering_ = covering;
    }

    [[nodiscard]] world_kest::ViewPlace scenePlace(std::size_t player) const noexcept override;
    [[nodiscard]] world_kest::ViewPlace canvasPlace(std::size_t player) const noexcept override;
    [[nodiscard]] world_kest::ViewRay pointToRay(std::size_t player,
                                                 const std::array<float, 2>& point) const noexcept override;
    [[nodiscard]] world_kest::ViewPoint worldToPoint(std::size_t player,
                                                     const std::array<double, 3>& world) const noexcept override;
    [[nodiscard]] world_kest::ViewPoint2D pointToWorld2D(std::size_t player,
                                                         const std::array<float, 2>& point) const noexcept override;
    [[nodiscard]] world_kest::ViewPoint world2DToPoint(std::size_t player,
                                                       const std::array<double, 2>& world) const noexcept override;
    [[nodiscard]] bool loading() const noexcept override;

private:
    [[nodiscard]] std::optional<view::Placed<view::Perspective>> sceneOf(std::size_t player) const noexcept;
    [[nodiscard]] std::optional<view::Placed<view::Orthographic>> canvasOf(std::size_t player) const noexcept;

    const view::PlayerViews* views_;
    const view::Covering* covering_ = nullptr;
};

/// What the `Commands.*` doors keep: for each of the game's commands the
/// sample program lays out, its door, and what one sample call sent, at
/// most world_kest::kMaximumCommandsPerTick.
struct CommandDoorContext {
    struct Kind {
        CommandDoorContext* owner = nullptr;
        world_kest::CommandKind command;
        std::string send;
        std::array<kest::Parameter, 1> takes{kest::Parameter{kest::Slot::Value, ""}};
    };
    std::vector<std::unique_ptr<Kind>> kinds;
    std::vector<world_replication::PostedCommand> sent;
};

/// Adds `Commands.<name>(value)` for each kind `context` holds: the value
/// sent to the server after the tick's input. Trusted code only, as the
/// sample is. `context` outlives every machine started with the table.
[[nodiscard]] result::Status addCommandDoors(kest::DoorTable& doors, CommandDoorContext& context);

/// What the `UI.*` doors read: the press code the player's press since the
/// last tick landed on, the first of them, nought for none; the
/// field whose text the player gave since, and that text as `ui.Typed`
/// lays it out; what lies under the mouse, none for a
/// player whose mouse it is not; and the UI's navigation, none for
/// a player whose UI it is not.
struct UiDoorContext {
    std::int64_t pressed = 0;
    std::int64_t submitted = 0;
    std::array<std::byte, 256> typed{};
    const view::UiPointing* pointing = nullptr;
    const view::UiNavigation* navigation = nullptr;
};

/// Adds `UI.pressed`, `UI.submitted`, `UI.typed`, `UI.hovered`, `UI.value`,
/// `UI.safeArea` and `UI.fromView` (nought and the point as it is here:
/// present systems read them), `UI.navigate`,
/// and `UI.navigating`. They read nothing else and
/// change only where the player's own UI holds focus, so they are safe for
/// untrusted code.
/// `context` outlives every machine started with the table.
[[nodiscard]] result::Status addUiDoors(kest::DoorTable& doors, const UiDoorContext* context);

/// What the `Text.*` doors reach: the game's text, none for a bot or where
/// the host lends none, and whose locale they read and choose.
struct TextDoorContext {
    world_localization::GameText* text = nullptr;
    std::size_t player = 0;
};

/// Adds `Text.offered`, `Text.chosen`, and `Text.choose`: how many locales
/// a player may choose among while playing, which the player asks for, and
/// asking for another by its place (the locale as per-player
/// presentation state). They reach only the client's own words, so they are safe for
/// untrusted code. `context` outlives every machine started with the
/// table.
[[nodiscard]] result::Status addTextDoors(kest::DoorTable& doors, const TextDoorContext* context);

/// `text` as `ui.Typed` lays it out: its length, then at most 252 of its
/// bytes, whole code points.
void typedOf(std::string_view text, std::array<std::byte, 256>& into) noexcept;

/// The devices of the process's own player, lent by a client host: what
/// its window reported between two ticks.
inline constexpr composition::Capability<input::Feed> kFeed{"rawframe.input.feed"};

/// The hands the headset's runtime tracks, lent by the XR module
/// where a headset is worn: the first local player's.
inline constexpr composition::Capability<input::TrackedHands> kTrackedHands{"rawframe.input.tracked_hands"};

/// What the process's own player feels: an effect the game says is
/// felt, through the devices its host lends. Provided with the input
/// sources, which hold the player's pairing.
class PlayerHaptics {
public:
    PlayerHaptics() = default;
    PlayerHaptics(const PlayerHaptics&) = delete;
    PlayerHaptics& operator=(const PlayerHaptics&) = delete;
    virtual ~PlayerHaptics() = default;

    /// Whether any effect of the game is felt.
    [[nodiscard]] virtual bool feelsEffects() const noexcept = 0;
    /// Effect kind `kind` delivered to the player: its haptic output is
    /// asked of the player's devices, and how many were asked is returned
    /// (none without a gamepad). Nothing for an effect not felt, or before
    /// the player has a source.
    virtual std::optional<std::size_t> feelEffect(std::uint32_t kind) = 0;
};

inline constexpr composition::Capability<PlayerHaptics> kPlayerHaptics{"rawframe.input_kest.player_haptics"};

struct SourceSettings {
    /// The game, whose description names its actions and sample program;
    /// outlives the call.
    const world_kest::GameFiles* game = nullptr;
    kest::CompileSettings compile;
    kest::MachineLimits limits{.heapBytes = std::size_t{1} << 20U, .fuelPerCall = 1'000'000};
    /// The size of the game's input component, which the sample fills.
    std::size_t inputSize = 0;
    /// The player's devices, or null where the host lends none; outlives
    /// the sources.
    input::Feed* feed = nullptr;
    /// How they are paired to the local players as they connect:
    /// merged for one, keyboard first for more, unless named.
    std::optional<input::PairingPolicy> pairing;
    /// The local players' views, or null where the host lends
    /// none; outlives the sources.
    const view::PlayerViews* views = nullptr;
    /// What covers them, or null where the host lends none.
    const view::Covering* covering = nullptr;
    /// What the UI takes of the pointer, or null where the host
    /// lends nothing; outlives the sources.
    const view::UiPointing* pointing = nullptr;
    /// The UI's text fields, or null where the host lends none: the
    /// first local player takes what they give, and every player's keyboard
    /// actions are gated while one holds focus; outlives the sources.
    view::UiTyping* typing = nullptr;
    /// The UI's navigation, or null where the host lends none: the
    /// first local player's mapper has the engine's navigation actions,
    /// theirs while the UI holds focus; outlives the sources.
    const view::UiNavigation* navigation = nullptr;
    /// The headset's eyes, or null where no headset is drawn for:
    /// the first local player wears it; outlives the sources.
    const view::HeadsetEyes* headset = nullptr;
    /// The hands the headset tracks, or null where none is worn:
    /// the first local player's; outlives the sources.
    const input::TrackedHands* hands = nullptr;
    /// The game's text, or null where the host lends none: the
    /// local players choose its locale; outlives the sources.
    world_localization::GameText* text = nullptr;
    /// Where a local player's source says, as it ends, what its devices
    /// gave and its mapper did with them.
    diagnostics::Emitter emitter;
};

/// The input sources of a game, and its player's haptics.
class InputSources : public world_replication::InputSourcePlan, public PlayerHaptics {};

/// Reads the game's controls and compiles its sample program once; each
/// bot source then has its own mapper, machine, and hand, and the player's
/// source its mapper and machine over the lent devices. In a game without
/// controls the player's source still gives a UI its presses, its text and its
/// focus while the input stays at nought, and a bot's is refused (`NotFound`,
/// `NoControls`). Refuses (`NotFound`, `NoControls`) where no game is named, and
/// (`UnknownHaptic`) an effect felt by a haptic output its actions lack.
[[nodiscard]] result::Result<std::unique_ptr<InputSources>> makeInputSources(const SourceSettings& settings);

} // namespace rawframe::input_kest
