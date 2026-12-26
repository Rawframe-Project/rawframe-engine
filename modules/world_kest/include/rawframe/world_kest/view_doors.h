#pragma once

// The doors rawframe.view's Kest module asks for: where a player's view is in
// the window, and the ways between its points and the World. A client lends
// what answers them (`ViewQueries`, from the views its window shows); the
// sample function's table and the presentation's read it. A dedicated server
// links no view, and its table answers that there is none.

#include "rawframe/composition/participant.h"
#include "rawframe/kest/doors.h"
#include "rawframe/result/result.h"

#include <array>
#include <cstddef>
#include <cstdint>

namespace rawframe::world_kest {

/// rawframe.view's numbers for why there is no answer: nought for none, then
/// `kNoView`, then the view's own closed set in its order.
inline constexpr std::uint32_t kNoView = 1;

/// rawframe.view's own types, laid out as Kest lays them out.
struct ViewPlace {
    std::uint32_t failure = 0;
    float left = 0;
    float top = 0;
    float width = 0;
    float height = 0;
};

struct ViewRay {
    std::uint32_t failure = 0;
    double originX = 0;
    double originY = 0;
    double originZ = 0;
    float directionX = 0;
    float directionY = 0;
    float directionZ = 0;
};

struct ViewPoint {
    std::uint32_t failure = 0;
    float x = 0;
    float y = 0;
    float depth = 0;
};

struct ViewPoint2D {
    std::uint32_t failure = 0;
    double x = 0;
    double y = 0;
};

/// The local players' views as last shown, each verb for player `player`.
class ViewQueries {
public:
    ViewQueries() = default;
    ViewQueries(const ViewQueries&) = delete;
    ViewQueries& operator=(const ViewQueries&) = delete;
    virtual ~ViewQueries() = default;

    [[nodiscard]] virtual ViewPlace scenePlace(std::size_t player) const noexcept = 0;
    [[nodiscard]] virtual ViewPlace canvasPlace(std::size_t player) const noexcept = 0;
    [[nodiscard]] virtual ViewRay pointToRay(std::size_t player, const std::array<float, 2>& point) const noexcept = 0;
    [[nodiscard]] virtual ViewPoint worldToPoint(std::size_t player,
                                                 const std::array<double, 3>& world) const noexcept = 0;
    [[nodiscard]] virtual ViewPoint2D pointToWorld2D(std::size_t player,
                                                     const std::array<float, 2>& point) const noexcept = 0;
    [[nodiscard]] virtual ViewPoint world2DToPoint(std::size_t player,
                                                   const std::array<double, 2>& world) const noexcept = 0;
    /// Whether the game's loading still covers every view, so that nobody sees
    /// the game yet.
    [[nodiscard]] virtual bool loading() const noexcept = 0;
};

inline constexpr composition::Capability<ViewQueries> kViewQueries{"rawframe.world_kest.view_queries"};

/// What the doors read: the players' views, none for no view, and whose.
struct ViewDoorContext {
    const ViewQueries* queries = nullptr;
    std::size_t player = 0;
};

/// Adds `View.scenePlace` and `View.canvasPlace`, `View.pointToRay` and
/// `View.worldToPoint` through the player's scene camera, `View.pointToWorld2D`
/// and `View.world2DToPoint` through its canvas camera. Each answers a failure
/// number, never a NaN; for a null `context`, as in every simulation, `kNoView`.
/// And `View.loading`, false for a null `context` and for a bot, which nobody waits for.
/// They read and change nothing else, so each is safe for untrusted code.
/// `context` outlives every machine started with the table.
[[nodiscard]] result::Status addViewDoors(kest::DoorTable& doors, const ViewDoorContext* context);

} // namespace rawframe::world_kest
