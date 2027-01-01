#pragma once

// A mixer layout (the `audio.mixer` document): the one tree of buses
// with sends that routes all sound, and the concurrency sets sounds share
// voices in. Parsed and checked, never executed.

#include "rawframe/base/bits128.h"
#include "rawframe/result/result.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace rawframe::audio {

/// The closed set of roles a bus carries, so that volume settings bind to a
/// role and never to a name.
enum class Role : std::uint8_t {
    None,
    Master,
    Music,
    Sfx,
    Voice,
    Ui,
    Ambience
};

enum class FilterShape : std::uint8_t {
    LowPass,
    HighPass,
    BandPass
};

enum class EffectType : std::uint8_t {
    Gain,
    Filter,
    Delay,
    ParametricEq,
    Dynamics,
    Reverb,
    Chorus,
    Flanger,
    Phaser,
    Tremolo,
    Distortion,
    Waveshaper,
    Bitcrusher,
    PitchShift
};

/// The closed set of curves a distortion bends its signal by: tanh's, a
/// clip at full scale, and a sine's, which folds what passes full scale
/// back.
enum class Saturation : std::uint8_t {
    Soft,
    Hard,
    Fold
};

enum class BandShape : std::uint8_t {
    LowShelf,
    HighShelf,
    Peak,
    Notch
};

/// One band of a parametric equalizer: its shape, centre or corner in hertz,
/// gain in decibels (none for a notch), and Q.
struct EqBand {
    BandShape shape = BandShape::Peak;
    float frequency = 1000;
    float gain = 0;
    float q = 0.70710678F;
};

/// The closed set of dynamics processors.
enum class Processor : std::uint8_t {
    Compressor,
    Limiter,
    Expander,
    Gate,
    UpwardsCompressor
};

/// A dynamics processor's parameters. Levels in decibels, times in seconds.
struct Dynamics {
    Processor processor = Processor::Compressor;
    float threshold = 0;
    /// Compressors and the expander; the limiter and the gate have none.
    float ratio = 4;
    float attack = 0.01F;
    float release = 0.1F;
    float makeup = 0;
    /// The knee's width, centred on the threshold.
    float knee = 0;
    /// The bus whose output the level is read from, by index; none for the
    /// bus's own signal.
    std::optional<std::size_t> key;
};

/// A reverb's parameters.
struct Reverb {
    /// Seconds for the tail to fall by 60 decibels.
    float decay = 1.5F;
    float preDelay = 0.02F;
    /// Early reflections' and the tail's levels, in decibels.
    float early = -6;
    float late = 0;
    /// How much faster high frequencies die, nought to one.
    float damping = 0.5F;
    /// The wet share, nought dry to one wet.
    float mix = 0.3F;
};

/// One effect of a bus's chain, with the parameters of its type.
struct Effect {
    EffectType type = EffectType::Gain;
    bool bypass = false;
    /// gain: its level in decibels.
    float level = 0;
    /// filter: shape, cutoff in hertz, resonance as Q, slope 12 or 24 dB an
    /// octave.
    FilterShape shape = FilterShape::LowPass;
    float cutoff = 0;
    float resonance = 0.70710678F;
    std::uint8_t slope = 12;
    /// delay: time in seconds, feedback, wet share (0 dry, 1 wet), and the
    /// right channel's extra time.
    float time = 0;
    float feedback = 0;
    float mix = 0.5F;
    float offset = 0;
    /// parametric_eq: its bands, in order.
    std::vector<EqBand> bands;
    Dynamics dynamics;
    Reverb reverb;
    /// chorus, flanger, phaser, and tremolo: the oscillator's rate in hertz
    /// and how far it moves, nought to one. A chorus and a flanger move
    /// their delay round `time`, by `depth` of it either way; a phaser moves
    /// its notches round `center` hertz, by `depth` of two octaves either
    /// way, through `stages` all-pass stages; a tremolo's level dips by
    /// `depth` at the bottom of each cycle. All but the tremolo also take
    /// `feedback` and `mix`.
    float rate = 1;
    float depth = 0.5F;
    float center = 800;
    std::uint8_t stages = 4;
    /// distortion and waveshaper: how far the signal is driven into the
    /// curve, in decibels; the curve, `saturation`'s or the waveshaper's
    /// own points evenly from -1 to 1; then `level` and `mix`.
    float drive = 0;
    Saturation saturation = Saturation::Soft;
    std::vector<float> curve;
    /// bitcrusher: the bits each sample keeps, and how many are taken a second,
    /// each held until the next, whatever the device's own rate; then `mix`.
    float bits = 8;
    float sampleRate = 48000;
    /// pitch_shift: the shift in semitones, and its transform's size in
    /// frames at 48 kHz, which is its latency and lasts as long at every
    /// other rate; then `mix`.
    float semitones = 0;
    std::uint32_t window = 2048;
};

/// The parameters of an effect that may be written while it plays.
/// What sizes an effect's
/// buffers or chooses its kind (a delay's times, a reverb's pre-delay, a
/// filter's shape and slope, a band's shape, a processor, a key)
/// is fixed when the mixer is made.
enum class EffectParameter : std::uint8_t {
    /// Nought or one.
    Bypass,
    /// gain.
    Level,
    /// filter.
    Cutoff,
    Resonance,
    /// delay; Mix is also a reverb's.
    Feedback,
    Mix,
    /// parametric_eq, of one band.
    BandFrequency,
    BandGain,
    BandQ,
    /// dynamics.
    Threshold,
    Ratio,
    Attack,
    Release,
    Makeup,
    Knee,
    /// reverb.
    Decay,
    Early,
    Late,
    Damping,
    /// chorus, flanger, phaser, and tremolo.
    Rate,
    Depth,
    /// phaser.
    Center,
    /// distortion and waveshaper; Level and Mix are also theirs.
    Drive,
    /// bitcrusher.
    Bits,
    SampleRate,
    /// pitch_shift.
    Semitones,
};

struct ParameterRange {
    float lowest = 0;
    float highest = 0;
};

/// The values `parameter` takes on an effect of `type`, whether a document
/// writes it or a mixer is told it; none where that type has no such
/// parameter that may change while it plays.
[[nodiscard]] std::optional<ParameterRange> rangeOf(EffectType type, EffectParameter parameter) noexcept;

enum class SendPosition : std::uint8_t {
    PostFader,
    PreFader
};

struct Send {
    /// The index of the target bus.
    std::size_t target = 0;
    float level = 0;
    SendPosition position = SendPosition::PostFader;
};

struct Bus {
    std::uint64_t id = 0;
    std::string name;
    Role role = Role::None;
    /// Its fader, in decibels.
    float volume = 0;
    bool muted = false;
    /// It and the buses under it are heard in the background as ever.
    bool playsInBackground = false;
    std::vector<Effect> effects;
    std::vector<Send> sends;
    /// The index of its parent; the master's is its own.
    std::size_t parent = 0;
};

/// A level at which nothing is heard: the lowest a background's may be.
inline constexpr float kSilentBackground = -80;

/// How loud a game is that its player has left for another window, in decibels on top of
/// everything else.
struct Background {
    /// While its window may still be seen, whatever lies over it.
    float unfocused = 0;
    /// While it is minimized.
    float minimized = kSilentBackground;
};

/// Who yields when a concurrency set is full.
enum class Resolution : std::uint8_t {
    StopFarthestThenOldest,
    PreventNew,
    StopOldest,
    StopQuietest,
    StopLowestPriorityThenOldest,
};

struct ConcurrencySet {
    std::string name;
    std::size_t maximumInstances = 1;
    Resolution resolution = Resolution::StopFarthestThenOldest;
};

/// A bus's fader a snapshot moves, in decibels: the bus by index.
struct SnapshotBus {
    std::size_t bus = 0;
    float volume = 0;
};

/// An effect's value a snapshot moves: effect `effect` of bus `bus` (of
/// its band `band`, for an equalizer), its `parameter` to `value`.
struct SnapshotEffect {
    std::size_t bus = 0;
    std::size_t effect = 0;
    std::size_t band = 0;
    EffectParameter parameter = EffectParameter::Level;
    float value = 0;
};

/// A named mix (paused, under water): the faders and effect values it moves
/// the mixer to while it is active.
struct Snapshot {
    /// Its identity, by which an area of the World brings it in; nought for
    /// a snapshot brought in by name alone.
    std::uint64_t id = 0;
    std::string name;
    std::vector<SnapshotBus> buses;
    std::vector<SnapshotEffect> effects;
};

/// A point of a drive's curve: what is driven at a value of what drives it. A curve
/// runs straight from point to point, and holds its first and last results beyond them.
struct DrivePoint {
    float value = 0;
    float result = 1;
};

/// The lowest and highest pitch a control drives a bus to, three octaves either way,
/// which all of them together, and with the buses above, are held to.
inline constexpr float kLowestDrivenPitch = 0.125F;
inline constexpr float kHighestDrivenPitch = 8.0F;

/// What a control drives on a bus.
enum class DriveTarget : std::uint8_t {
    /// Decibels on top of its fader and its role's volume.
    Volume,
    /// A ratio times the pitch of every sound played into it or into a bus
    /// under it, music apart, which keeps the time of its bars.
    Pitch,
    /// One of its effects' values, which no snapshot moves.
    Effect,
};

/// One value a control drives, by a curve from the control's.
struct ControlDrive {
    DriveTarget target = DriveTarget::Volume;
    /// The bus, and for an effect's value which effect, band and parameter;
    /// its value unused.
    SnapshotEffect place;
    std::vector<DrivePoint> curve;
};

/// Where a control reads its number: a field of a component of the game's.
struct ControlSource {
    base::Bits128 component;
    std::string field;
};

/// A named number that drives the level, pitch and effect values of buses
/// together: one a game sets, or one read from its World.
struct Control {
    std::string name;
    /// Where it is until it is given another, and where its source gives none.
    float value = 0;
    /// The seconds a change takes to arrive; nought for at once.
    float glide = 0;
    std::optional<ControlSource> source;
    std::vector<ControlDrive> drives;
};

struct Layout {
    /// Every bus, the master first and each parent before its children.
    std::vector<Bus> buses;
    std::vector<ConcurrencySet> concurrency;
    std::vector<Snapshot> snapshots;
    std::vector<Control> controls;
    /// The HRTF set its placed sounds may be heard through on headphones, a cooked
    /// resource; none for a game that does not offer it.
    std::optional<base::Bits128> headphones;
    Background background;

    [[nodiscard]] std::optional<std::size_t> busWithId(std::uint64_t id) const noexcept;
    [[nodiscard]] std::optional<std::size_t> busWithRole(Role role) const noexcept;
    /// An order to mix the buses in: every bus after each bus that feeds
    /// it, through its children or their sends, and after each bus a
    /// dynamics effect of it reads its level from.
    [[nodiscard]] std::vector<std::size_t> mixOrder() const;
};

/// The named limit points for a layout. The product's to set; these
/// are generation 1's.
struct LayoutLimits {
    std::size_t maximumBuses = 64;
    std::size_t maximumDepth = 16;
    std::size_t maximumEffectsPerBus = 8;
    std::size_t maximumEqBands = 8;
    std::size_t maximumSendsPerBus = 8;
    std::size_t maximumConcurrencySets = 64;
    std::size_t maximumNameLength = 64;
    std::size_t maximumSnapshots = 32;
    /// Effect values one snapshot moves; its faders are at most the buses.
    std::size_t maximumSnapshotEffects = 64;
    std::size_t maximumControls = 32;
    /// Values one control drives, and the points of one drive's curve.
    std::size_t maximumControlDrives = 16;
    std::size_t maximumControlPoints = 16;
};

/// Reads an `audio.mixer` document of format version 1 in its declared
/// order. Refusals are `rawframe.document` errors naming the field by its
/// path.
[[nodiscard]] result::Result<Layout> readLayout(std::string_view text, const LayoutLimits& limits = {});

/// Decibels as a linear gain.
[[nodiscard]] float gainOf(float decibels) noexcept;

} // namespace rawframe::audio
