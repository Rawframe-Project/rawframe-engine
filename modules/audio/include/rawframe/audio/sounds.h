#pragma once

// Declared sounds playing: each play
// of a declaration is an instance that picks its variant, draws its volume
// and pitch, counts in its concurrency set, fades with its distance from
// the listener, and goes virtual rather than silent when it has no voice.
// The owner's thread only; the mixer does the rest.

#include "rawframe/audio/decode.h"
#include "rawframe/audio/mixer.h"
#include "rawframe/audio/sound.h"
#include "rawframe/audio/stream.h"
#include "rawframe/result/result.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace rawframe::audio {

class AcousticScene;

/// A point in the World, in meters.
struct Position {
    float x = 0;
    float y = 0;
    float z = 0;
};

/// Who hears: where, which way is their right, and which way they face (a
/// source's facing, too, for its cone).
struct Listener {
    Position position;
    Position right{.x = 1, .y = 0, .z = 0};
    Position forward{.x = 0, .y = 0, .z = -1};
    /// How far it was moved since the last update without going there, which
    /// is no part of its velocity.
    Position shifted;
};

/// How a playing instance was heard at the last update: its gain from
/// distance, cone and parameters, its pan, and its pitch from Doppler and
/// parameters.
struct Heard {
    float gain = 1;
    float pan = 0;
    float pitch = 1;
    /// The meters of air its highs fade over: its distance by its `air`.
    float airDistance = 0;
    /// What the acoustic scene hides of it, for a sound with occlusion.
    Occlusion occlusion;
};

/// One play of a declared sound, by its slot and that slot's use.
struct Instance {
    std::uint32_t slot = 0;
    std::uint32_t generation = 0;
    friend constexpr bool operator==(const Instance&, const Instance&) noexcept = default;
};

enum class InstanceState : std::uint8_t {
    Playing,
    /// Logically playing without a voice: out of range, or louder sounds have them.
    Virtual,
    Stopping,
    Finished,
};

/// How many bytes all of a game's preloaded and on-demand clips share, decoded.
inline constexpr std::uint64_t kHeldSoundBytes = std::uint64_t{64} * 1024 * 1024;

/// A declaration with its variants, in their order: decoded clips for a
/// preloaded sound, cooked Opus for a streamed one, as whoever read its
/// resources made them. An on-demand sound's clips may be null until
/// supplied.
struct LoadedSound {
    SoundDeclaration declaration;
    std::vector<std::shared_ptr<const Clip>> clips;
    std::vector<std::shared_ptr<const std::vector<std::byte>>> cooked;
};

struct SoundsSettings {
    /// Where variant choices and drawn volumes and pitches come from.
    std::uint64_t seed = 0;
    /// How many sounds play, wait for a voice or are out of hearing at once.
    std::size_t maximumInstances = 1024;
    /// What keeps streamed sounds decoded ahead; a Sounds without one
    /// refuses them.
    Streamer* streamer = nullptr;
    /// Each playing stream's ring, in frames.
    std::size_t streamBufferFrames = 48'000;
    /// How long an on-demand sound plays nothing before its variants are
    /// let go, to be asked for again at its next play.
    float onDemandIdleSeconds = 30;
};

struct SoundsStatistics {
    /// Plays a full concurrency set turned away.
    std::uint64_t refusedByConcurrency = 0;
    /// Instances a full concurrency set stopped for a newer one.
    std::uint64_t evicted = 0;
    std::uint64_t virtualized = 0;
    std::uint64_t revived = 0;
    /// Instances stopped for being out of range, without virtualization.
    std::uint64_t culled = 0;
    /// Plays of an on-demand sound before its variants were all in.
    std::uint64_t notLoaded = 0;
    /// On-demand sounds let go for playing nothing.
    std::uint64_t idled = 0;
    /// Sounds that ended without a voice though they were within hearing, since
    /// louder ones or ones of a higher priority had them all, and those of them
    /// with a priority above nought; an endless sound is not among them. Times a
    /// sound within hearing began to want a voice, each once until it had one.
    /// Sounds that yielded their voice to one that goes before them.
    std::uint64_t unvoiced = 0;
    std::uint64_t unvoicedPriority = 0;
    std::uint64_t waited = 0;
    std::uint64_t yielded = 0;
    /// Plays within hearing refused since as many instances were as there may be,
    /// none of which it went before that had no voice.
    std::uint64_t crowded = 0;
};

/// When a play begins, as a mixer frame (`Mixer::clock`; nought for at once), and
/// how many seconds into its sound; a loop goes round.
/// And whether a streamed sound keeps its time (`PlayParameters::keepsTime`).
struct Begin {
    std::uint64_t on = 0;
    double into = 0;
    bool keepsTime = false;
    /// Whether it waits for a voice though its document does not say so.
    bool waits = false;
};

class Sounds {
public:
    [[nodiscard]] static result::Result<std::unique_ptr<Sounds>>
    create(Mixer& mixer, const Layout& layout, const SoundsSettings& settings);

    Sounds(const Sounds&) = delete;
    Sounds& operator=(const Sounds&) = delete;
    ~Sounds();

    /// Adds a sound; its index plays it. Refuses clips or cooked variants
    /// that are not one a variant or not what its loading asks, loop points
    /// past a clip's end, and a streamed sound without a streamer.
    [[nodiscard]] result::Result<std::size_t> add(LoadedSound sound);

    /// Supplies variant `variant` of a preloaded or on-demand sound, or
    /// replaces it with a new revision: plays from now on use it, plays
    /// under way finish on the old one. Refused as `add` refuses a clip, and
    /// for a streamed sound; a refused replacement leaves the old variant.
    [[nodiscard]] result::Status supply(std::size_t sound, std::size_t variant, std::shared_ptr<const Clip> clip);
    /// Replaces variant `variant` of a streamed sound with a new revision of
    /// its cooked bytes, as `supply` replaces a clip.
    [[nodiscard]] result::Status
    supplyCooked(std::size_t sound, std::size_t variant, std::shared_ptr<const std::vector<std::byte>> cooked);
    /// The on-demand sounds played since last asked while their variants
    /// were not all in, each named once ever: whoever reads them supplies
    /// them.
    [[nodiscard]] std::vector<std::size_t> takeWanted();
    /// The on-demand sounds let go since last asked, for playing nothing
    /// for `onDemandIdleSeconds`: their variants are dropped here, and
    /// whoever supplied them may let them go too. Each is wanted again at
    /// its next play.
    [[nodiscard]] std::vector<std::size_t> takeIdle();

    /// Plays sound `sound`, at `at` if it is spatial, from where and when `begin`
    /// says. Refuses a play its full concurrency set turns away, one without a
    /// voice that may not go virtual, one that begins past the sound's end
    /// (`OutOfRange`), and one of an on-demand sound before its variants are all
    /// in (`NotLoaded`). `given` are the values of its first
    /// parameters; the others have the ones it gives them. One gone virtual
    /// before its frame begins at once when it comes back.
    [[nodiscard]] result::Result<Instance> play(std::size_t sound,
                                                std::optional<Position> at = std::nullopt,
                                                std::optional<Position> facing = std::nullopt,
                                                const GivenParameters& given = {},
                                                const Begin& begin = {});
    /// Fades it out over `fade` seconds, from mixer frame `on` (nought for
    /// at once); a virtual one ends at once.
    void stop(Instance instance, float fade = 0, std::uint64_t on = 0);
    /// Whether the sample it comes to once it has played for `seconds` from its
    /// wave's start is the one a play of its sound begins with: a loop of its
    /// whole wave that has gone round so many times, to the sample, with no other
    /// variant or volume to draw.
    [[nodiscard]] bool roundAfter(Instance instance, double seconds) const noexcept;
    /// Its level in decibels on top of the volume it drew, as music's stems
    /// mix: -80 and below is silence, +24 the most.
    void setLevel(Instance instance, float decibels);
    /// Moves a spatial instance, and turns it to face `facing` (a direction,
    /// for its cone); its motion between updates is its velocity, for
    /// Doppler, less how far it was `shifted` without going there.
    void
    move(Instance instance, Position at, std::optional<Position> facing = std::nullopt, const Position& shifted = {});
    /// Gives an instance the values of its sound's first parameters, from the
    /// next update on.
    void give(Instance instance, const GivenParameters& given);
    /// None: no one hears spatial sounds, which follow their declaration.
    void setListener(std::optional<Listener> listener);
    /// The acoustic scene whose walls hide the sounds that ask for occlusion,
    /// from the next update and the next play; none leaves every path clear.
    /// A play is heard through it from its first block: a sound with
    /// occlusion has the scene asked about it as it starts, as well as at
    /// each update.
    void setScene(std::shared_ptr<const AcousticScene> scene);
    /// Once a frame: takes what the mixer finished, keeps virtual positions,
    /// sets each spatial instance's gain, pan and what the scene hides of it,
    /// goes virtual out of range, comes back in, has streams decoded ahead,
    /// and lets idle on-demand sounds go.
    void update(float seconds);

    [[nodiscard]] InstanceState state(Instance instance) const noexcept;
    /// How instance `instance` was heard at the last update; none for one
    /// that has ended.
    [[nodiscard]] std::optional<Heard> heardAs(Instance instance) const noexcept;
    /// Sound `sound`'s declaration, or null for one not added.
    [[nodiscard]] const SoundDeclaration* declaration(std::size_t sound) const noexcept;
    [[nodiscard]] const SoundsStatistics& statistics() const noexcept;

private:
    struct State;
    explicit Sounds(std::unique_ptr<State> state) noexcept;
    std::unique_ptr<State> state_;
};

} // namespace rawframe::audio
