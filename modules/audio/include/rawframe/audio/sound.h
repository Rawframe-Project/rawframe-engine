#pragma once

// A sound declaration (the `audio.sound` document): what plays when
// a game asks for a sound, its variants and how one is picked, the ranges a
// play draws its volume and pitch from, how it loops, where it routes, the
// voices it shares, and how it fades with distance. Parsed and checked,
// never executed.

#include "rawframe/audio/layout.h"
#include "rawframe/base/bits128.h"
#include "rawframe/result/result.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace rawframe::audio {

enum class Selection : std::uint8_t {
    Sequential,
    Random,
    RandomNoImmediateRepeat
};

/// Where in its wave each play of a loop begins: at the wave's start, or at a
/// place of its own, so that many of one sound are not heard as one.
enum class LoopBegin : std::uint8_t {
    Start,
    Anywhere
};

/// The distance falloff presets, gain over distance between the
/// minimum distance (full) and the maximum (culled); or a curve the sound
/// gives point by point.
enum class Falloff : std::uint8_t {
    Inverse,
    InverseSquare,
    Linear,
    Logarithmic,
    Curve
};

/// A point of a falloff curve: the gain, nought to one, at a distance in
/// meters.
struct CurvePoint {
    float distance = 0;
    float gain = 1;
};

/// What a parameter moves of a playing sound.
enum class Driven : std::uint8_t {
    Gain,
    Pitch
};

/// A point of a drive's curve: the gain or pitch ratio at a value.
struct DrivePoint {
    float value = 0;
    float result = 1;
};

/// The most parameters a sound has: as many as an entity gives values.
inline constexpr std::size_t kMaximumSoundParameters = 4;

/// A number of the game's a sound follows, by its name, and its value where
/// the game gives none.
struct SoundParameter {
    std::string name;
    float value = 0;
};

/// The values an entity gives the first parameters of the sounds it plays,
/// and how many of them it gives.
struct GivenParameters {
    std::uint32_t given = 0;
    std::array<float, kMaximumSoundParameters> values{};
};

/// How a parameter moves a playing sound, on top of the volume and pitch it
/// drew: by a curve that runs straight from point to point and holds its
/// first and last results beyond them.
struct Drive {
    /// The parameter it follows, by its place among the sound's.
    std::size_t parameter = 0;
    Driven of = Driven::Gain;
    std::vector<DrivePoint> curve;
};

/// How an acoustic scene hides a spatial sound: not at all; by the one line
/// from the listener to it; or by points in a sphere round it, the share of
/// those it sees that the listener does not.
enum class OcclusionMethod : std::uint8_t {
    None,
    Ray,
    Volume
};

/// What a spatial sound does with no listener to hear it.
enum class NoListener : std::uint8_t {
    Silent,
    FlatFallback
};

enum class Virtualization : std::uint8_t {
    Disabled,
    TrackPosition,
    Restart
};

/// How a sound's variants are held: decoded
/// whole when the sound loads, kept cooked and decoded as they play, or
/// decoded whole when the sound is first played, which it misses.
enum class Loading : std::uint8_t {
    Preload,
    Stream,
    OnDemand
};

/// What becomes of a playing sound whose owner goes away.
enum class Despawn : std::uint8_t {
    Stop,
    FadeOut,
    DetachToCompletion
};

struct Variant {
    /// The cooked sound clip it plays, by its resource identity:
    /// never a path.
    base::Bits128 resource;
    std::uint32_t weight = 1;
};

/// An emission cone: full gain within `innerDegrees` of where the source
/// faces (the whole cone's angle), `outerGain` beyond `outerDegrees`, and
/// the gain running straight between by angle.
struct Cone {
    float innerDegrees = 360;
    float outerDegrees = 360;
    float outerGain = 1;
};

struct Attenuation {
    float minimumDistance = 1;
    float maximumDistance = 50;
    Falloff falloff = Falloff::Inverse;
    NoListener noListener = NoListener::Silent;
    /// A curve's points, for `Falloff::Curve`: their distances rising,
    /// within the minimum and maximum distances.
    std::vector<CurvePoint> curve;
    /// The cone it is heard in, by where it faces; none for every way.
    std::optional<Cone> cone;
    /// How much its pitch follows its and the listener's motion toward
    /// each other, nought (none) to four; one is as sound in air does.
    float doppler = 0;
    /// How much its highs fade with distance, nought (none) to four; one is
    /// as in air at 20 degrees and half humidity.
    float air = 0;
    /// How walls hide it, and through what they let pass, in the acoustic
    /// scene its Sounds hears through; `occlusionRadius` is the sphere's,
    /// in meters, for `OcclusionMethod::Volume`.
    OcclusionMethod occlusion = OcclusionMethod::None;
    float occlusionRadius = 1;
};

/// Meters a second sound travels in air, for Doppler.
inline constexpr float kSpeedOfSound = 343;
/// A source or a listener moving faster than this between two updates,
/// ten times sound's speed, is taken as put there, a teleport, and not as
/// moving; a supersonic mover below it keeps its Doppler, held at the
/// clamp.
inline constexpr float kTeleportSpeed = 10 * kSpeedOfSound;

/// A cone's gain for a listener `degrees` off where the source faces.
[[nodiscard]] float coneGain(const Cone& cone, float degrees) noexcept;

/// The pitch a source and a listener closing on each other at `toward`
/// meters a second (each its speed toward the other, along the line between
/// them) hear, scaled by `doppler`: the speed of sound over it less the
/// closing speed, held to a half to twice.
[[nodiscard]] float dopplerPitch(float doppler, float listenerToward, float sourceToward) noexcept;

struct SoundDeclaration {
    std::vector<Variant> variants;
    Selection selection = Selection::Sequential;
    /// Decibels and pitch ratios a play draws from, inclusive.
    float volumeMinimum = 0;
    float volumeMaximum = 0;
    float pitchMinimum = 1;
    float pitchMaximum = 1;
    std::vector<SoundParameter> parameters;
    /// What its parameters move of it; those of one thing multiply.
    std::vector<Drive> drives;
    bool loop = false;
    /// Loop points in seconds; both absent loops the whole variant.
    std::optional<float> loopStart;
    std::optional<float> loopEnd;
    LoopBegin loopBegin = LoopBegin::Start;
    /// The bus it plays into by default, by index in the layout.
    std::size_t bus = 0;
    /// The concurrency set it counts in, by index, if any.
    std::optional<std::size_t> concurrency;
    std::int32_t priority = 0;
    Loading loading = Loading::Preload;
    /// Absent for a flat sound: spatial ones attenuate.
    std::optional<Attenuation> attenuation;
    Virtualization virtualization = Virtualization::Disabled;
    Despawn despawn = Despawn::Stop;
};

struct SoundLimits {
    std::size_t maximumVariants = 32;
    std::size_t maximumCurvePoints = 16;
    std::size_t maximumDrives = 8;
    std::int32_t maximumPriority = 1000;
};

/// Reads an `audio.sound` document of format version 1 against `layout`,
/// which its bus and concurrency set must be in. Refusals are
/// `rawframe.document` errors naming the field by its path.
[[nodiscard]] result::Result<SoundDeclaration>
readSound(std::string_view text, const Layout& layout, const SoundLimits& limits = {});

/// A spatial sound's gain at `distance` meters: one within the minimum
/// distance, nought beyond the maximum, and the falloff between; a curve
/// runs straight from point to point, holding its first point's gain before
/// it and its last point's after.
[[nodiscard]] float attenuate(const Attenuation& attenuation, float distance) noexcept;

/// What a sound's drives make of `of`, its first parameters as `given`: the
/// product of their results. One given what is no number, or not given, has
/// the value the sound gives it.
[[nodiscard]] float driven(const SoundDeclaration& sound, Driven of, const GivenParameters& given) noexcept;

} // namespace rawframe::audio
