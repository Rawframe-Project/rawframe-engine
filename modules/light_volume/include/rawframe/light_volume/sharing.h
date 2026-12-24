#pragma once

// Which rooms a thing stands in, stretch by stretch of its longest side, and
// which rooms stand round those: how much of each stretch each has. A place of
// a tunnel is in one of its rooms, or where two overlap in the smaller; a table
// in a coach is in the coach, and the coach there in a room of the tunnel. What
// no room has stands under the open sky.

#include "rawframe/light_volume/trace.h"

#include <array>
#include <cstddef>
#include <span>
#include <vector>

namespace rawframe::light_volume {

/// A box: where its middle is, half its sides, and its axes, of unit length.
struct Box {
    Vector3 middle{};
    Vector3 half{};
    std::array<Vector3, 3> axes{};
};

/// How much of `thing` lies in `room`, by what each takes along the room's
/// axes: nought where they only touch.
[[nodiscard]] float shareIn(const Box& thing, const Box& room) noexcept;

/// How much `inner` stands in `outer`, from nought to one, rather than beside
/// it: a room as wide and as high as its neighbor that laps over its end stands
/// beside it, as a tunnel's do, and gives the light on to nobody there.
[[nodiscard]] float standsIn(const Box& inner, const Box& outer) noexcept;

/// How a thing's even stretches are shared out, each about one of the points
/// that stand from one end of its longest side to the other, the first and the
/// last half as long.
class Sharing {
public:
    /// Among `rooms`, in the order a place takes them: the first that holds it
    /// has it. At least two `points`.
    Sharing(const Box& thing, std::span<const Box> rooms, std::size_t points);

    /// How much a room stands in a later one, or the thing itself, which is
    /// `from` nought, where the first room is one: as `standsIn` says it, or in
    /// the next room of a tunnel as in the one before.
    [[nodiscard]] float stands(std::size_t from, std::size_t room) const noexcept;
    /// How much of the stretch about `point` is in `room` at all, or passes
    /// through it from one within.
    [[nodiscard]] float reaches(std::size_t point, std::size_t room) const noexcept;
    /// How much of that stretch `room` has at once, and how much stands under
    /// the open sky: with every room's they are one.
    [[nodiscard]] float first(std::size_t point, std::size_t room) const noexcept;
    [[nodiscard]] float open(std::size_t point) const noexcept;
    /// Of what reaches `from`, how much goes on into `room`, a later one, and
    /// how much out under the sky: with every later room's they are one.
    [[nodiscard]] float beyond(std::size_t point, std::size_t from, std::size_t room) const noexcept;
    [[nodiscard]] float openBeyond(std::size_t point, std::size_t from) const noexcept;

private:
    /// From the thing itself (nought) or a room (its number and one) to a room
    /// or, last, the sky.
    [[nodiscard]] float& flow(std::size_t point, std::size_t from, std::size_t to) noexcept;
    [[nodiscard]] float flow(std::size_t point, std::size_t from, std::size_t to) const noexcept;

    std::size_t rooms_ = 0;
    std::vector<float> flows_;
    std::vector<float> reached_;
    std::vector<float> stands_;
};

} // namespace rawframe::light_volume
