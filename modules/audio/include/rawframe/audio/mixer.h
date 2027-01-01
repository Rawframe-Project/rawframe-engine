#pragma once

// The mixer: playing sounds summed through the layout's buses,
// their effects, faders, and sends, into interleaved stereo. The owner
// thread plays, stops, and changes things through a bounded command queue;
// the mix thread renders without locks, allocation, or blocking, and hands
// back what finished through a second queue, so every release happens on
// the owner's thread.

#include "rawframe/audio/layout.h"
#include "rawframe/result/result.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <vector>

namespace rawframe::audio {

class Hrtf;
class Stream;

/// Where a voice is heard from: meters from the listener's head in its own
/// frame, +x to the right, +y up, -z straight ahead.
struct Place {
    float x = 0;
    float y = 0;
    float z = 0;
};

/// Decoded sound in memory: interleaved float samples of one or two
/// channels at a rate. Immutable once made; shared by every playback of it.
struct Clip {
    std::vector<float> samples;
    std::uint32_t channels = 1;
    std::uint32_t rate = 48'000;

    [[nodiscard]] std::size_t frames() const noexcept {
        return channels == 0 ? 0 : samples.size() / channels;
    }
};

/// A playback, by its voice and that voice's use.
struct Playback {
    std::uint32_t voice = 0;
    std::uint32_t generation = 0;
    friend constexpr bool operator==(const Playback&, const Playback&) noexcept = default;
};

/// What hides a voice from its listener, in the three bands of Maul Audio's
/// direct effect: up to 800 Hz, 800 Hz to 8 kHz, and above 8 kHz.
struct Occlusion {
    /// The share of it the obstacles hide: nought for a clear path, one for
    /// a hidden one.
    float hidden = 0;
    /// The share of its amplitude that passes through them, per band,
    /// nought to one.
    std::array<float, 3> transmission{1, 1, 1};
};

struct PlayParameters {
    /// The bus it plays into, by index in the layout.
    std::size_t bus = 0;
    float volume = 0;
    /// A ratio: two plays an octave up and twice as fast.
    float pitch = 1;
    /// From hard left (minus one) to hard right (one).
    float pan = 0;
    bool loop = false;
    /// A loop's region in the clip's frames: from `loopStart` up to
    /// `loopEnd`, nought for the clip's end. Playing starts at the clip's
    /// beginning and runs into the region.
    std::uint32_t loopStart = 0;
    std::uint32_t loopEnd = 0;
    /// Where in the clip to begin, in frames: a sound brought back from
    /// virtual goes on where it would be.
    std::uint32_t startFrame = 0;
    /// Whether its gain rises from nought over the shortest fade: begun within
    /// its wave, it would click.
    bool rises = false;
    /// Meters of air between it and the listener: its highs fade over them
    /// as in air at 20 degrees and half humidity. Nought, negative or not
    /// finite for none.
    float airDistance = 0;
    /// What hides it: the hidden share comes through only at its
    /// transmission. Values outside nought to one or not finite are taken
    /// as a clear path.
    Occlusion occlusion;
    /// Where it is heard from. While the mixer is binaural, a mono voice
    /// with a place is heard through the mixer's HRTF set from there in
    /// place of its pan; none, or a place not finite, keeps its pan.
    std::optional<Place> place;
    /// The mixer frame it begins on, by `Mixer::clock`, to the frame: music
    /// on the beat. Nought, or a frame already rendered when the mix thread
    /// takes the play, begins at once. A volume set before then is the one
    /// it begins at.
    std::uint64_t at = 0;
    /// Whether it is where it would be by now though it comes after its frame, what
    /// it missed left out, as music in step with other voices is; for a stream also
    /// after its ring ran dry. Else it begins, or goes on where it stopped, late.
    bool keepsTime = false;
};

enum class PlaybackState : std::uint8_t {
    Playing,
    Stopping,
    Finished
};

/// The octave bands `Mixer::bands` reads, centred on 31.25 Hz, 62.5 Hz
/// and so on to 16 kHz, each from its centre over the square root of two
/// to its centre times it.
inline constexpr std::size_t kSpectrumBands = 10;

/// What a band reads with nothing in it, in decibels.
inline constexpr float kSilentBand = -200;

/// A bus's level over the last rendered block, per channel, in linear
/// amplitude.
struct BusMeter {
    float peakLeft = 0;
    float peakRight = 0;
    float rmsLeft = 0;
    float rmsRight = 0;
};

/// How loud a bus is to one who looks now and then, its louder channel in linear
/// amplitude: the peak rises at once and falls over 0.3 s, so that a short sound between
/// two looks shows, and the root mean square is evened out over a tenth of a second.
struct BusLevel {
    float peak = 0;
    float rms = 0;
};

/// How much of the mix passed full scale since the mixer began, which a device
/// that takes whole numbers cuts hard: the frames, and the highest level, in
/// linear amplitude. A limiter on the master holds a mix below it.
struct PastFullScale {
    std::uint64_t frames = 0;
    float peak = 0;
    /// The frames of a bus or a filtered voice that held what is no number, or
    /// without end: a fault in what was mixed, and never a matter of loudness.
    /// The block that holds one is silent.
    std::uint64_t broken = 0;
};

/// A stop's fade for silence from its frame on: for a wave that another takes up
/// there, which would be heard twice through a fade.
inline constexpr float kCut = -1;

/// The mixer's profile values (never constants in code).
struct MixerSettings {
    std::uint32_t rate = 48'000;
    /// The most frames one render step takes; a longer request is rendered
    /// in steps.
    std::uint32_t blockFrames = 256;
    std::uint32_t voices = 72;
    /// How many voices are heard through the HRTF set at once, the loudest that have a
    /// place, by their own volume and not their bus's: some five times the work of a
    /// panned one. The others are panned. One more is for a block, as a voice at least
    /// three decibels louder than the quietest of them takes over from it.
    std::uint32_t headphoneVoices = 32;
    std::uint32_t commandQueue = 1024;
    /// A stop without a fade still fades over this long, so it never clicks.
    float shortestFade = 0.005F;
    /// The set its placed mono voices are heard through while it is
    /// binaural, loaded at its rate; none for a mixer that only pans, until it is
    /// given one (`Mixer::giveHrtf`).
    std::shared_ptr<const Hrtf> hrtf;
};

struct MixerStatistics {
    /// Plays refused because every voice was in use.
    std::uint64_t voicesExhausted = 0;
    /// Commands that found the queue to the mix thread full: a play is refused, and
    /// any other waits until it has room.
    std::uint64_t queueFull = 0;
    /// Plays and stops asked for a frame the mixer had already rendered,
    /// which began at once.
    std::uint64_t late = 0;
};

class Mixer {
public:
    [[nodiscard]] static result::Result<std::unique_ptr<Mixer>> create(const Layout& layout,
                                                                       const MixerSettings& settings);

    Mixer(const Mixer&) = delete;
    Mixer& operator=(const Mixer&) = delete;
    ~Mixer();

    // The owner's thread. What is set while the queue to the mix thread is full waits,
    // the last asked for of each kind, and nothing of it is lost.

    /// Starts a clip. Refuses (`ResourceExhausted`) when every voice is in
    /// use or the command queue is full, and a bus the layout lacks.
    [[nodiscard]] result::Result<Playback> play(std::shared_ptr<const Clip> clip, const PlayParameters& parameters);
    /// Starts a stream, which one voice plays at a time; its loop is the
    /// stream's own, so a play of one asks for no loop or start frame.
    /// Refuses as a clip's play does.
    [[nodiscard]] result::Result<Playback> play(std::shared_ptr<Stream> stream, const PlayParameters& parameters);
    /// Fades out over `fade` seconds (at least the shortest fade; `kCut` for
    /// none), then finishes; from mixer frame `at`, by `clock`, to the frame, or at
    /// once for nought or a frame already rendered. A playback stopped
    /// before the frame it was to begin on never sounds. Of two stops, the
    /// one that comes sooner stands: a stop at once, or on an earlier frame,
    /// replaces one still to come, as the last asked for does on the same
    /// frame, and a later one changes nothing. One that fades already fades
    /// faster by a stop at once with a shorter fade.
    void stop(Playback playback, float fade = 0, std::uint64_t at = 0);
    void setVolume(Playback playback, float decibels);
    /// At once the first time and after 0.15 seconds without another; told more often, as
    /// by a game's number in every tick, it is followed smoothly, a twentieth of a second
    /// late. Not finite or not above nought, it changes nothing.
    void setPitch(Playback playback, float pitch);
    /// From hard left (minus one) to hard right (one).
    void setPan(Playback playback, float pan);
    /// The meters of air its highs fade over, as `PlayParameters`'s
    /// `airDistance`, moving there across the next block; negative or not
    /// finite changes nothing. A voice once given air keeps its filter,
    /// flat at nought, so its highs never jump. A mixer below 25,142 Hz,
    /// which holds too little of the highest band, has no air.
    void setAirDistance(Playback playback, float meters);
    /// What hides it, as `PlayParameters`'s `occlusion`, moving there across
    /// the next block; values outside nought to one or not finite change
    /// nothing. Its filter is the air's, and is kept as the air's is.
    void setOcclusion(Playback playback, Occlusion occlusion);
    /// Where it is heard from, as `PlayParameters`'s `place`; a place not
    /// finite changes nothing. The two ears' responses move there over
    /// 2.67 ms.
    void setPlace(Playback playback, Place place);
    /// Gives a mixer without an HRTF set one, loaded at its rate, and makes it
    /// binaural; those that play already are heard through it too. Refuses a set of
    /// another rate, and a second one.
    [[nodiscard]] result::Status giveHrtf(std::shared_ptr<const Hrtf> hrtf);
    /// Whether placed mono voices are heard through the HRTF set, from the
    /// next block on, over which each voice fades from the one to the other; a mixer
    /// without a set is never binaural. One with a set starts binaural.
    void setBinaural(bool binaural);
    /// Whether it is binaural, as last set.
    [[nodiscard]] bool binaural() const noexcept;
    /// Minus infinity is silence; what is no number, or without end, changes
    /// nothing, here and in `setVolume`.
    void setBusVolume(std::size_t bus, float decibels);
    /// The player's volume for the bus of `role`, in decibels on top of the bus's own, from -80 to
    /// +12; nought, as at first, leaves the bus as it is. A role no bus
    /// has, `None`, and a volume not finite change nothing.
    void setRoleVolume(Role role, float decibels);
    /// Turns everything down by `decibels`, at most 0, and to silence at -80, but for the
    /// buses that play in the background and what is under them: at once the first time it
    /// is told, then over 0.3 seconds from where it is, so one that turns back on its way
    /// goes on from there. The sounds play on unheard. What is not finite changes nothing.
    void setBackground(float decibels);
    /// What the layout's controls drive on bus `bus` (`Controls`):
    /// `decibels` on top of its fader and its role's volume, and `pitch`
    /// times that of every sound played into it or into a bus under it, followed as
    /// `setPitch`'s is, but of none that keeps its own time (music).
    /// Nought and one, as at first, leave it as it is. False where the full queue
    /// took not all of it, to be asked again, and, changing nothing, for decibels
    /// that are not finite, a pitch not finite or not above nought, and a bus the
    /// layout lacks.
    bool setBusDrive(std::size_t bus, float decibels, float pitch);
    /// What the drives of bus `bus` and of those above it take its sounds' pitch by, as
    /// last sent; one for a bus the layout lacks.
    [[nodiscard]] float busPitch(std::size_t bus) const noexcept;
    void setBusMuted(std::size_t bus, bool muted);
    /// Writes a parameter of effect `effect` of bus `bus` (of its band
    /// `band`, for an equalizer), from the next block on: what would click in
    /// one step is reached across that block, a bypass too. Bypassed, a delay
    /// or a reverb lets go the sound it holds, and a dynamics effect goes on
    /// measuring. Refuses (`BadParameter`) what the effect lacks or `rangeOf`
    /// does not admit, a notch's gain, and a limiter's or gate's ratio.
    [[nodiscard]] result::Status setEffectParameter(
        std::size_t bus, std::size_t effect, EffectParameter parameter, float value, std::size_t band = 0);
    /// Takes what the mix thread handed back: finished playbacks are
    /// released and their voices reusable. And hands it what waits for the queue to
    /// have room, as every other call that sends something does.
    void collect();
    [[nodiscard]] PlaybackState state(Playback playback) const noexcept;
    [[nodiscard]] BusMeter meter(std::size_t bus) const noexcept;
    /// Bus `bus`'s level; nought for a bus the layout lacks.
    [[nodiscard]] BusLevel level(std::size_t bus) const noexcept;
    /// How many voices it has.
    [[nodiscard]] std::size_t voices() const noexcept;
    /// Starts reading bus `bus`'s power in the kSpectrumBands octave bands,
    /// after its fader, from the next block on. Asked again, nothing
    /// changes. Refuses (`BadParameter`) a bus the layout lacks; a full
    /// queue as `play` does.
    [[nodiscard]] result::Status analyze(std::size_t bus);
    /// Bus `bus`'s power in each octave band, in decibels of the bands'
    /// mean square summed over both channels (a full-scale sine in one
    /// channel reads -3 dB in its band), rising at once and falling over
    /// 0.3 s, as of the last 2,048 frames analyzed every 1,024.
    /// kSilentBand for a bus not analyzed, and for a band above half the
    /// mixer's rate.
    [[nodiscard]] std::array<float, kSpectrumBands> bands(std::size_t bus) const noexcept;
    [[nodiscard]] const MixerStatistics& statistics() const noexcept;
    [[nodiscard]] PastFullScale pastFullScale() const noexcept;
    /// The frames a second it renders.
    [[nodiscard]] std::uint32_t rate() const noexcept;
    /// The frames it has rendered: the frame the next block begins on,
    /// which a play's or a stop's `at` counts in. Moves on as the mix
    /// thread renders.
    [[nodiscard]] std::uint64_t clock() const noexcept;

    // The mix thread.

    /// Renders `output.size() / 2` frames of interleaved stereo. Takes no
    /// lock, allocates nothing, and never blocks.
    void render(std::span<float> output) noexcept;

private:
    struct State;
    explicit Mixer(std::unique_ptr<State> state) noexcept;
    std::unique_ptr<State> state_;
};

} // namespace rawframe::audio
