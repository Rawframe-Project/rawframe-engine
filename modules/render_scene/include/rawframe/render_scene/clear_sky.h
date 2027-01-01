#pragma once

// The light of a clear sky by the sun's height, as it is seen from the ground at the
// sea: what the air, its ozone and a haze scatter of the sun's light, once and again. A
// renderer draws the sky from it where a game names no picture. Client only: the World
// holds where the sun is, and each client works out its own sky from that.

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

namespace rawframe::render_scene {

/// A sky over level ground for one height of the sun, for a light of one lux above the
/// air, in candela per square meter of linear Rec. 709. It is the same to both sides of
/// the sun, so a dome holds half the way round: `kAround` ways from the sun's to the one
/// away from it, and for each `kUp` heights from the horizon to the zenith. The place of a
/// height is the square root of its share of the quarter turn, since most changes near
/// the horizon.
struct SkyDome {
    static constexpr std::size_t kAround = 32;
    static constexpr std::size_t kUp = 32;

    /// How high the sun is, in radians over the horizon.
    double sunHeight = 0;
    /// The light but for what the haze scatters once, by height and then by way round.
    std::vector<std::array<float, 3>> even;
    /// What the haze scatters once, without its phase, which changes too fast next to the
    /// sun for so few ways: to be multiplied by `hazePhase`.
    std::vector<std::array<float, 3>> haze;
    /// What level ground has of it all over pi, which is the light of an even sky that
    /// would give as much.
    std::array<float, 3> mean{};
};

/// How much of the light that a haze scatters goes on at an angle of this cosine to its
/// way, for each steradian.
[[nodiscard]] float hazePhase(float cosine) noexcept;

/// The light of a dome along a way: `up` radians over the horizon, none under it, and
/// `around` radians round from the sun's way.
[[nodiscard]] std::array<float, 3> seenIn(const SkyDome& dome, float up, float around) noexcept;

/// The air over the ground with a haze so deep straight up at 550 nanometers: 0.1 on a
/// clear day, 0.3 on a hazy one. It works out one dome after the other, in parts short
/// enough for a frame of a program without threads. What it worked out of the air it
/// keeps, so the next dome takes less.
class ClearAir {
public:
    explicit ClearAir(float haze);
    ~ClearAir();
    ClearAir(ClearAir&&) noexcept;
    ClearAir& operator=(ClearAir&&) noexcept;
    ClearAir(const ClearAir&) = delete;
    ClearAir& operator=(const ClearAir&) = delete;

    [[nodiscard]] float haze() const noexcept;

    /// Begins the dome for a sun so high, in radians, in place of one begun before.
    void begin(double sunHeight);
    /// Works out so many parts of it, each about a tenth of a millisecond of a desktop's
    /// core; whether it is done.
    bool work(std::uint32_t parts);
    /// The dome begun last, once it is done, and nothing after; and before that.
    [[nodiscard]] std::shared_ptr<const SkyDome> take() noexcept;

private:
    struct State;
    std::unique_ptr<State> state_;
};

/// A frame's clear sky: the domes of the two heights that the sun's lies between, how
/// far it has gone from the first to the second, and by what their light is multiplied
/// for the sun's color and strength and for the sky's mean to be one. What the sky has of
/// its own, as by night, is added all over it, and under the horizon is the ground's light,
/// beside what the sky's light comes to under the clouds.
struct SceneSky {
    std::array<std::shared_ptr<const SkyDome>, 2> domes;
    float share = 0;
    /// The haze the domes were worked out for, which may lag behind the one asked for.
    float haze = 0;
    std::array<float, 3> by{};
    std::array<float, 3> night{};
    std::array<float, 3> ground{};
    /// The way to the sun, where it is and not where the domes have it.
    std::array<float, 3> toSun{0, 1, 0};

    friend bool operator==(const SceneSky&, const SceneSky&) = default;
};

/// The light of a clear sky along a way of unit length, beside its mean.
[[nodiscard]] std::array<float, 3> seenIn(const SceneSky& sky, const std::array<float, 3>& way) noexcept;

/// What level ground has of both domes over pi, for one lux above the air.
[[nodiscard]] std::array<float, 3> meanOf(const SceneSky& sky) noexcept;

/// Keeps the domes a clear sky goes by: one for each half degree of the sun's height,
/// so a day asks for one now and then. The next one on the sun's way is worked out a few
/// parts a frame, and one that is wanted before it is done at once.
class SkyKeeper {
public:
    /// The domes for a sun along `toSun`, of unit length, with a haze so deep. Another
    /// haze is worked out a few parts a frame as well, and comes when it is done.
    [[nodiscard]] SceneSky about(float asked, const std::array<float, 3>& toSun);

private:
    struct Held {
        int step = 0;
        std::shared_ptr<const SkyDome> dome;
    };

    /// The dome of a step, worked out now unless it is held.
    std::shared_ptr<const SkyDome> domeOf(int step);

    std::optional<ClearAir> air_;
    std::array<Held, 3> held_;
    /// Which step is being worked out, if any is.
    std::optional<int> making_;
    double last_ = 0;
    /// The air of another haze on its way, and its domes as far as they are done: let go
    /// of when the haze goes back before they are.
    std::optional<ClearAir> coming_;
    std::array<Held, 2> comingHeld_;
};

} // namespace rawframe::render_scene
