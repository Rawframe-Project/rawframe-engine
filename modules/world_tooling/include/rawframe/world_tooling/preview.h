#pragma once

// Where a tooling client's look goes: a Runtime that shows a preview
// (a client with a window) lends one as `rawframe.tooling.previewer`, and
// the endpoint's `tooling.look` hands it the author's eye, target, and
// field of view. A dedicated server lends none; the tooling module itself
// knows no camera.

#include "rawframe/composition/participant.h"
#include "rawframe/world_tooling/window_input.h"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace rawframe::world_tooling {

/// An author's view: an eye and the point it looks at, in metres, and its
/// vertical field of view in degrees.
struct Look {
    std::array<double, 3> eye{};
    std::array<double, 3> target{};
    double fieldOfView = 60;
};

/// The presses an author made in a preview while it looked: how many
/// so far, and the last one as a ray from where it starts toward a point
/// far past it, in metres.
struct Clicked {
    std::uint64_t count = 0;
    std::array<double, 3> origin{};
    std::array<double, 3> toward{};
    /// The window's modifier bits held with the press: Shift 1, Control 2.
    std::uint16_t modifiers = 0;
    /// Which press was last let go (its count), and the ray where it was
    /// let go; nought before any.
    std::uint64_t released = 0;
    std::array<double, 3> releaseOrigin{};
    std::array<double, 3> releaseToward{};
    /// Which press last ended with no place it was let go (its count), as
    /// one the window lost; nought before any.
    std::uint64_t calledOff = 0;
    /// Where the pointer is, as a ray the same way, while it is in the
    /// window.
    bool pointing = false;
    std::array<double, 3> pointOrigin{};
    std::array<double, 3> pointToward{};
    /// The wheel's detents (toward the author positive) and the pixels the
    /// pointer was carried with the right button held, totals from the
    /// start.
    double wheel = 0;
    std::array<double, 2> orbit{};
    /// The same with Shift held, for freelook: the drag's pixels and the
    /// wheel's detents.
    std::array<double, 2> look{};
    double fly = 0;
    /// Where the preview's own camera was flown to: how many times,
    /// and its eye and the point ahead it orbits about; nought before.
    std::uint64_t flights = 0;
    std::array<double, 3> flownEye{};
    std::array<double, 3> flownTarget{};
    /// The view the rays are made in, while the preview looks: its eye,
    /// and its field of view in degrees, as a gizmo drawn in it is sized.
    bool viewed = false;
    std::array<double, 3> eye{};
    double fieldOfView = 0;
};

/// An entity an author holds in a drag, by its handle's slot and
/// generation, drawn where the drag has it: its place in metres and its
/// turn, a unit quaternion x, y, z, w.
struct Held {
    std::uint32_t slot = 0;
    std::uint32_t generation = 0;
    std::array<double, 3> at{};
    std::array<double, 4> turn{0, 0, 0, 1};
};

/// One step of the frame a preview last drew: a pass by its
/// renderer's name, a mesh by its identity, a material by its place, and
/// how many instances.
struct DrawnStep {
    std::string pass;
    std::uint64_t mesh = 0;
    std::uint32_t material = 0;
    std::uint32_t instances = 0;
};

/// What the frame a preview last drew holds: how many frames its
/// renderer has described, its figures by the renderer's names, its steps
/// in the order they were drawn, and the GPU's time for each of its passes
/// timed, in nanoseconds, where the device times them.
struct DrawnFrame {
    std::uint64_t frames = 0;
    std::vector<std::pair<std::string, std::int64_t>> figures;
    std::vector<DrawnStep> steps;
    std::vector<std::pair<std::string, std::uint64_t>> passes;
};

class Previewer {
public:
    Previewer() = default;
    Previewer(const Previewer&) = delete;
    Previewer& operator=(const Previewer&) = delete;
    virtual ~Previewer() = default;

    /// The preview looks as `look` says from now on, none giving the
    /// player's camera back; false, changing nothing, for a look it cannot
    /// take (an eye at its target).
    virtual bool look(const std::optional<Look>& look) = 0;
    /// How many presses there have been in the preview while it looked,
    /// and the last one's ray from its eye: its origin, and how far and
    /// which way it goes; none before the first, or for a Runtime
    /// that keeps none.
    [[nodiscard]] virtual std::optional<Clicked> clicked() const {
        return std::nullopt;
    }
    /// Marks a point of the World in the preview, as an author chose
    /// something there, or none: the gizmo of the tool named `tool`
    /// (none, move, rotate, scale), its part named `lit` drawn lit (x,
    /// ring_y, scale_z and so on; empty for none); whether the Runtime
    /// shows a mark. A name the Runtime does not know marks nothing.
    virtual bool
    mark(const std::optional<std::array<double, 3>>& /*at*/, std::string_view /*tool*/, std::string_view /*lit*/) {
        return false;
    }
    /// Draws the paths a previewed scene's splines make, each its points in
    /// order, in place of those it drew; whether the Runtime draws
    /// them.
    virtual bool paths(const std::vector<std::vector<std::array<double, 3>>>& /*paths*/) {
        return false;
    }
    /// Outlines what each author has chosen, each its color (red, green,
    /// blue from nought to one) and its boxes (a center and half the sides
    /// along x, y, and z), in place of those it outlined; whether the
    /// Runtime outlines them.
    virtual bool
    outlines(const std::vector<std::pair<std::array<float, 3>, std::vector<std::array<double, 6>>>>& /*outlines*/) {
        return false;
    }
    /// Takes what an author did in an editor's viewport showing the
    /// preview as its own window's, in order; what became of it.
    enum class Input : std::uint8_t {
        Taken,
        /// The Runtime takes no such input.
        Untaken,
        /// It takes some once the game has loaded: none of these.
        Loading,
    };
    virtual Input input(const std::vector<WindowInput>& /*events*/) {
        return Input::Untaken;
    }
    /// Leaves out the entities of `layers` (`rawframe.world.layer`) from
    /// what the preview draws, none for none; whether the Runtime
    /// hides layers.
    virtual bool hide(const std::vector<std::uint32_t>& /*layers*/) {
        return false;
    }
    /// Draws `held` where a drag has it until the World puts it there, in
    /// place of any it drew so, or none, the entity drawn where the World
    /// has it at once; whether the Runtime draws held entities. The World
    /// is not changed: an editor's drag is shown as it goes and written to
    /// its scene when let go.
    virtual bool hold(const std::optional<Held>& /*held*/) {
        return false;
    }
    /// Splits the preview's window to show `others` beside its own look,
    /// at most three, none for the one look; whether the Runtime
    /// splits its preview.
    virtual bool split(const std::vector<Look>& /*others*/) {
        return false;
    }
    /// Draws the overlays named `overlays` over the preview, the
    /// names the Runtime's renderer owns, none for none; whether it knows
    /// them all and draws them.
    virtual bool overlay(const std::vector<std::string>& /*overlays*/) {
        return false;
    }
    /// Draws the preview in the view mode named `mode`, the names
    /// the Runtime's renderer owns; whether it knows the name and draws so.
    virtual bool viewMode(std::string_view /*mode*/) {
        return false;
    }
    /// What the frame the preview last drew holds, its steps only
    /// with `steps`; none before the first frame, or for a Runtime whose
    /// renderer says nothing.
    [[nodiscard]] virtual std::optional<DrawnFrame> drawn(bool /*steps*/) const {
        return std::nullopt;
    }
};

inline constexpr composition::Capability<Previewer> kPreviewer{"rawframe.tooling.previewer"};

} // namespace rawframe::world_tooling
