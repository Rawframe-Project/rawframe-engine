#pragma once

// Springs hung on a drawn pose: hair, a tail or a skirt that lags behind the figure,
// swings out in a turn and streams in the wind.
//
// What they have done is the picture's alone. A World does not hold it and nothing in
// one can ask for it, so a rollback, a restored World and a server know nothing of it: a
// figure drawn again after either goes on from how it hung, or from rest if it leapt.

#include "rawframe/animation/instance.h"
#include "rawframe/animation/sample.h"
#include "rawframe/animation/springs.h"
#include "rawframe/result/result.h"

#include <array>
#include <cstdint>
#include <memory>

namespace rawframe::springs {

/// A graph's springs made ready once, for every figure that has them.
class SpringSet {
public:
    /// The springs `graph` hangs, which it was compiled with. Refuses
    /// (`BindingInvalid`) what Maul Anim cannot move, such as a chain whose bones are
    /// scaled to nothing.
    [[nodiscard]] static result::Result<std::shared_ptr<const SpringSet>> make(const animation::CompiledGraph& graph);
    ~SpringSet();
    SpringSet(const SpringSet&) = delete;
    SpringSet& operator=(const SpringSet&) = delete;

private:
    friend class Swing;
    struct Made;
    explicit SpringSet(std::unique_ptr<const Made> made) noexcept;
    std::unique_ptr<const Made> made_;
};

/// Where a figure is and what moves past it, as a picture shows it.
struct Around {
    std::array<double, 3> position{};
    std::array<double, 4> rotation{0.0, 0.0, 0.0, 1.0};
    /// How large it is drawn, over nought: the springs' numbers are in its own measure.
    double scale = 1.0;
    /// The air's way there, in meters a second.
    std::array<double, 3> wind{};
    /// How often it was put somewhere instead of going there (world::Jumps).
    std::uint32_t jumps = 0;
};

/// How one figure's springs hang.
class Swing {
public:
    explicit Swing(std::shared_ptr<const SpringSet> set);
    ~Swing();
    Swing(Swing&&) noexcept;
    Swing& operator=(Swing&&) noexcept;

    /// Moves them on by `seconds` and hangs them on `shown`, a pose of the graph's
    /// skeleton that stands, and does again, by `weight` from nought, which leaves it as it is, to
    /// one. Every bone below a swung one goes with it. They move alike at any frame
    /// rate. The first time, after a third of a second unseen, where the figure jumped,
    /// and where it went farther than anything goes, they hang at rest.
    void hang(const Around& around, double seconds, double weight, animation::Pose& shown);

private:
    struct State;
    std::unique_ptr<State> state_;
};

} // namespace rawframe::springs
