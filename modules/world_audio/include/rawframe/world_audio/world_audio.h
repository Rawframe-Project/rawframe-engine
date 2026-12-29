#pragma once

// A World heard: entities with `rawframe.sound` emitters play
// their declared sounds from where their poses put them, heard by the one
// active listener. Client only; a server carries the same components as
// plain values and links none of this.

#include "rawframe/audio/acoustics.h"
#include "rawframe/audio/controls.h"
#include "rawframe/audio/layout.h"
#include "rawframe/audio/music.h"
#include "rawframe/audio/snapshots.h"
#include "rawframe/audio/sounds.h"
#include "rawframe/kest/program.h"
#include "rawframe/result/result.h"
#include "rawframe/schema/registry.h"
#include "rawframe/world/world.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace rawframe::world_kest {
class GameFiles;
struct ShownRiders;
struct StaticsView;
} // namespace rawframe::world_kest

namespace rawframe::world_audio {

/// `rawframe.sound.Emitter` as C++ reads it; checked against the program's
/// layout when a game's audio loads.
struct Emitter {
    std::uint64_t sound = 0;
    std::uint32_t cue = 0;
    bool playing = false;
    std::uint8_t despawn = 0;
};

/// `rawframe.sound.Listener`.
struct Listener {
    bool active = false;
};

/// `rawframe.sound.Surface`: a static body's acoustic material.
struct Surface {
    std::uint64_t material = 0;
};

/// `rawframe.sound.Zone`: an area that brings in the mixer snapshot of
/// identity `snapshot` while the listener is in it, over `fade` seconds,
/// and takes it out over them when the listener leaves. A box of half
/// sides `halfX`, `halfY` and `halfZ` about its 3D pose, turned with it,
/// or a rectangle of the first two about its 2D one; without a pose, the
/// whole World. Where zones lie in one another, the one of the highest
/// `priority` is heard, and snapshot nought is the mix of no zone.
struct Zone {
    std::uint64_t snapshot = 0;
    float halfX = 0;
    float halfY = 0;
    float halfZ = 0;
    float fade = 0;
    std::int32_t priority = 0;
};

/// `rawframe.sound.Parameters`: the values of the first parameters of the
/// sounds an entity's emitters play.
using Parameters = audio::GivenParameters;

/// The despawn policies' values in `Emitter::despawn`.
inline constexpr std::uint8_t kStop = 0;
inline constexpr std::uint8_t kFadeOut = 1;
inline constexpr std::uint8_t kDetachToCompletion = 2;

/// The most one-shots one emitter starts in one update, however far its cue
/// moved.
inline constexpr std::uint32_t kMaximumCuesPerUpdate = 4;

/// A control's source as the World has it: the control by its place in the layout,
/// and the number at `offset` in a component.
struct ControlField {
    std::size_t control = 0;
    schema::ComponentTypeId component;
    std::size_t offset = 0;
    kest::FieldKind kind = kest::FieldKind::F32;
};

struct WorldAudioSettings {
    /// The game's emitter components, at least one: a replicated one the
    /// server sets, and a client's own that its present systems set,
    /// each heard apart, so one entity may hold several.
    std::vector<schema::ComponentTypeId> emitters;
    /// Its listener component; a game whose clients bind their listener to
    /// their player may have none.
    std::optional<schema::ComponentTypeId> listener;
    /// Each declared sound's identity and its index in the Sounds.
    std::vector<std::pair<std::uint64_t, std::size_t>> sounds;
    /// Its surface component, if it has one, and the acoustic materials its
    /// static bodies are made of.
    std::optional<schema::ComponentTypeId> surface;
    std::vector<audio::DeclaredMaterial> materials;
    /// Its zone component, if it has one, the snapshots its zones bring in
    /// (the mixer's, which outlive this), and each snapshot's identity and
    /// name. Without the snapshots, zones are not heard.
    std::optional<schema::ComponentTypeId> zone;
    audio::Snapshots* snapshots = nullptr;
    std::vector<std::pair<std::uint64_t, std::string>> snapshotNames;
    /// Its parameters components. An entity with several of them has the values
    /// of the first here.
    std::vector<schema::ComponentTypeId> parameters;
    /// Where the mixer's controls that have a source read it, and those controls,
    /// which outlive this; without them none is read.
    std::vector<ControlField> controlFields;
    audio::Controls* controls = nullptr;
};

struct WorldAudioStatistics {
    /// Updates with more than one active listener, which hear nothing.
    std::uint64_t listenerConflicts = 0;
    /// Emitters naming a sound the game does not declare, each update.
    std::uint64_t unknownSounds = 0;
    std::uint64_t cues = 0;
    /// The cues each emitter component played, in the settings' order.
    std::vector<std::uint64_t> emitterCues;
    /// Cues of looping sounds, which only `playing` plays.
    std::uint64_t loopingCues = 0;
    /// Plays the Sounds refused (a full concurrency set, no voice).
    std::uint64_t refused = 0;
    /// What the Sounds count, as of the last update: sounds that ended without a
    /// voice though within hearing, those of them with a priority above nought,
    /// times a sound began to wait for a voice, and sounds that yielded theirs.
    std::uint64_t lostForVoice = 0;
    std::uint64_t lostWithPriority = 0;
    std::uint64_t waitedForVoice = 0;
    std::uint64_t yieldedVoice = 0;
    /// Plays refused since the Sounds held as many as they may.
    std::uint64_t crowded = 0;
    /// Sounds played once by `playOnce`, a predicted effect's.
    std::uint64_t once = 0;
    /// Sounds started playing on while an emitter is `playing`.
    std::uint64_t continuous = 0;
    /// Acoustic scenes made from the static bodies, and ones the audio
    /// module refused (too many triangles), which leave every path clear.
    std::uint64_t scenes = 0;
    std::uint64_t scenesRefused = 0;
    /// Times the zone the listener is heard in brought another snapshot in
    /// or took one out, and zones the listener was in, each update, naming
    /// a snapshot the mixer does not give, which count as no zone.
    std::uint64_t zoneChanges = 0;
    std::uint64_t unknownZoneSnapshots = 0;
    /// Controls, each update, whose component this World has none of by its type, or
    /// has on several entities and the listener on none of them: they have their own
    /// value.
    std::uint64_t undecidedControls = 0;
};

/// A headset's head in its local space, for the frame's display time:
/// where it is and how it is turned (a unit
/// quaternion, x, y, z, w). Presentation data only.
struct HeadPose {
    std::array<float, 3> position{};
    std::array<float, 4> orientation{0, 0, 0, 1};
};

class WorldAudio {
public:
    [[nodiscard]] static result::Result<std::unique_ptr<WorldAudio>>
    create(const schema::SchemaRegistry& registry, audio::Sounds& sounds, WorldAudioSettings settings);

    WorldAudio(const WorldAudio&) = delete;
    WorldAudio& operator=(const WorldAudio&) = delete;
    ~WorldAudio();

    /// Binds the listener to an entity explicitly (the typed
    /// binding): a networked client hears from its own player, which only it
    /// knows. While bound, `Listener` components are not read; an entity
    /// that is gone, or has no pose, hears from nowhere.
    void bindListener(std::optional<world::EntityHandle> entity);
    /// Where a client's presentation tells who was moved without going there,
    /// so that nothing bends its pitch for it; none for nobody. It outlives this.
    void setRiders(const world_kest::ShownRiders* riders) noexcept;

    /// Once a frame, on the owner's thread: the listener and the zone it is
    /// in, every emitter's continuous sound and new cues, what despawned,
    /// then the Sounds. A zone's snapshot is brought in or taken out here,
    /// and moves as the snapshots are next updated.
    /// `seconds` are the Host's, by which sounds go on and fade; `shown` those
    /// the World as it is shown went on by, for which a cue that a prediction
    /// took back is remembered (`base::Steps`).
    /// Where a headset shows, its `head` moves and turns a listener of a 3D
    /// pose, that pose the play space.
    void update(world::World& world, float seconds, double shown, const std::optional<HeadPose>& head = std::nullopt);

    /// Once a frame, before `update`: the walls the Sounds hear through, the
    /// static bodies of `statics` (none for none), each of the material its
    /// `rawframe.sound.Surface` names. Made again when the static geometry
    /// or a surface changes; a body without a surface, of material nought,
    /// or of one the game does not declare lets nothing through.
    void hearStatics(const world_kest::StaticsView& statics);

    /// Plays the declared sound `sound` once from where `from` is, or where
    /// the listener is when it has no pose: a predicted effect heard.
    /// Before the frame's `update`, which moves the Sounds on. A sound the
    /// game does not declare counts as unknown.
    void playOnce(const world::World& world, std::uint64_t sound, world::EntityHandle from);

    /// The World went away: all that was begun for it fades out over `fade`
    /// seconds, with the snapshot of the zone the listener was in. The Sounds
    /// are to be moved on by whoever calls this, until the next World's
    /// `update`, which begins anew.
    void leave(float fade);

    [[nodiscard]] const WorldAudioStatistics& statistics() const noexcept;

private:
    struct State;
    explicit WorldAudio(std::unique_ptr<State> state) noexcept;
    std::unique_ptr<State> state_;
};

/// A game's sound, declared: its mixer layout, its sounds' declarations
/// with their identities, and its emitter and listener components. The
/// sounds' variants are resources, read through a `SoundLoader`.
struct GameAudio {
    audio::Layout layout;
    std::vector<std::pair<std::uint64_t, audio::SoundDeclaration>> sounds;
    /// In the order the game declares them.
    std::vector<schema::ComponentTypeId> emitters;
    std::optional<schema::ComponentTypeId> listener;
    /// Its `rawframe.sound.Surface` component, if it has one, and the
    /// materials of its `acoustics` document, if it names one.
    std::optional<schema::ComponentTypeId> surface;
    std::vector<audio::DeclaredMaterial> materials;
    /// Its `rawframe.sound.Zone` component, if it has one.
    std::optional<schema::ComponentTypeId> zone;
    /// Its `rawframe.sound.Parameters` components, in the order it declares them.
    std::vector<schema::ComponentTypeId> parameters;
    /// Where the controls of its mixer that have a source read it.
    std::vector<ControlField> controlFields;
    /// Its `music` document, if it names one, every stem a sound it
    /// declares.
    std::optional<audio::MusicDeclaration> music;
};

/// Reads the mixer layout and sound declarations the game's `mixer` and
/// `sound` lines name, from its files, and finds its
/// components of `rawframe.sound`'s types (emitters, and a listener if it
/// has one), whose layouts in `program` must be what this module reads, and
/// the field each control's source names, which must be a number of a component
/// the game declares.
/// Refuses (`NotFound`) a game with no mixer line.
[[nodiscard]] result::Result<GameAudio> loadGameAudio(const world_kest::GameFiles& game, const kest::Program& program);

} // namespace rawframe::world_audio
