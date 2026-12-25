#pragma once

// The air at a place: the World's own wind, and what the sources near it
// move, a fan's, a blast's, or a passing train's.
//
// One formula serves the picture, a game's rules and its bodies. The renderer
// lays gusts, wakes and eddies over it, which are each screen's own; a rule
// and a body get what the World says, `Field`, the same bits on every machine.

#include <array>
#include <span>
#include <vector>

namespace rawframe::wind {

using Vec = std::array<float, 3>;
using Place = std::array<double, 3>;

/// `rawframe.model.Wind` as C++ reads it.
struct Wind {
    float velocityX = 0;
    float velocityZ = 0;
    float gust = 0;
    float gustSize = 0;
};

/// `rawframe.model.WindSource` as C++ reads it.
struct WindSource {
    float radius = 0;
    float length = 0;
    float reach = 0;
    float along = 0;
    float outward = 0;
    float around = 0;
    float carry = 0;
    float settle = 0;
    float spread = 0;
    float rough = 0;

    friend bool operator==(const WindSource&, const WindSource&) = default;
};

/// The velocity `named` gives the air along X and Z, held to what a wind may
/// be; what is no number is nought.
[[nodiscard]] std::array<float, 2> velocityOf(const Wind& named) noexcept;

/// `named` held to what a source may be.
[[nodiscard]] WindSource heldTo(const WindSource& named) noexcept;

/// A stretch of moving air: a capsule in the World's axes.
struct Stretch {
    Place from{};
    Place to{};
    /// How wide it is, and how far past that it is felt, at each end.
    float radius = 0;
    std::array<float, 2> reach{};
    /// What it does to the air, in meters a second: a velocity, and how fast
    /// away from its axis and round it.
    Vec flow{};
    float outward = 0;
    float around = 0;
    /// How fast air is pushed away before `to` and drawn in behind `from`;
    /// the other way round where it is less than nought.
    float ends = 0;
};

/// What a source of `held` values gives the air of its own speed, going at
/// `velocity`.
[[nodiscard]] Vec draggedBy(const WindSource& held, const Vec& velocity) noexcept;

/// The air round a source of `held` values at `place`, turned by the
/// quaternion `rotation` (x, y, z, w; its forward is -Z), dragging `dragged`.
/// A rotation of any length turns as a unit one does, and one of none, or
/// that is no number, not at all.
[[nodiscard]] Stretch stretchOf(const WindSource& held,
                                const Place& place,
                                const std::array<float, 4>& rotation,
                                const Vec& dragged) noexcept;

/// What a stretch gives a place, and how far along it the place lies, nought
/// at `from` and one at `to`.
struct Given {
    Vec air{};
    float along = 0;
};
[[nodiscard]] Given givenAt(const Stretch& stretch, const Place& place) noexcept;

/// The air of several stretches at one place: they blow as the strongest of
/// them and not as all.
class Joined {
public:
    void add(const Vec& air) noexcept;
    [[nodiscard]] Vec air() const noexcept;

private:
    Vec total_{};
    float strongest_ = 0;
};

/// A source as the World has it.
struct Placed {
    WindSource source;
    Place place{};
    std::array<float, 4> rotation{0, 0, 0, 1};
    /// How fast it goes, in meters a second.
    Vec velocity{};
};

/// The air a World says there is. It holds neither gusts nor what a source
/// left behind it.
class Field {
public:
    Field() = default;
    /// Whatever the sources' order, the field is the same. One whose place is
    /// no number is none.
    Field(const Wind& wind, std::span<const Placed> sources);

    /// The air's velocity at `place`, in meters a second along the World's
    /// axes.
    [[nodiscard]] Vec at(const Place& place) const noexcept;

private:
    struct Felt {
        Stretch stretch;
        /// The box past which it is not felt.
        Place least{};
        Place most{};
    };

    std::array<float, 2> velocity_{};
    std::vector<Felt> felt_;
};

/// How the air speeds a body up, in meters a second squared: one of `mass`
/// kilograms that holds `area` square meters against it (the face it shows
/// times its shape's drag coefficient), while the air goes past it at `past`.
/// The drag grows with the square of that speed, and this is what brings the
/// body to the exact answer `seconds` later, so it never goes past the air's
/// own speed however light it is.
[[nodiscard]] Vec speedUp(float area, float mass, const Vec& past, float seconds) noexcept;

/// Whether a body that fell asleep while the air sped it up by `asleep` is to
/// wake where it would now by `now`.
[[nodiscard]] bool wakes(const Vec& asleep, const Vec& now) noexcept;

} // namespace rawframe::wind
