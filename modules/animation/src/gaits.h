#pragma once

// Clips blended in phase: where the feet of each fall, by the sync markers they share,
// and how fast the blend of them goes round.

#include "rawframe/animation/instance.h"
#include "rawframe/result/result.h"

#include <cstddef>
#include <vector>

namespace rawframe::animation {

/// Where `time` lies among the markers of `gait`, a clip `duration` long: the whole part
/// counts those passed, and what is over is the share of the way to the next. A time
/// before the clip or past it goes on counting, but for a clip that plays once.
[[nodiscard]] double placeOf(const CompiledGraph::Gait& gait, double duration, double time) noexcept;
/// The time at a place: `placeOf` the other way round.
[[nodiscard]] double timeAt(const CompiledGraph::Gait& gait, double duration, double place) noexcept;

/// Lets the clips that follow the step at `group` fall in with one another: finds the
/// markers that they share and how far each goes in a cycle. A clip without a marker,
/// where others have them, is no gait and is let go: it follows nobody. Refuses
/// (`BindingInvalid`) clips whose shared markers do not come in one order, and one that
/// plays once beside one that goes round.
[[nodiscard]] result::Status fallIn(std::vector<CompiledGraph::Step>& steps,
                                    std::size_t group,
                                    const std::optional<RootMotionSource>& rootMotion,
                                    const Pose& bind);

} // namespace rawframe::animation
