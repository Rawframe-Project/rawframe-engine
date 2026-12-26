#include "rawframe/input_kest/sources.h"

#include <expected>
#include <optional>

namespace rawframe::input_kest {

namespace {

std::uint32_t numberOf(view::Failure failure) noexcept {
    return static_cast<std::uint32_t>(failure) + world_kest::kNoView + 1;
}

template <typename Camera> world_kest::ViewPlace placeOf(const std::optional<view::Placed<Camera>>& placed) noexcept {
    if (!placed.has_value()) {
        return {.failure = world_kest::kNoView};
    }
    return {.left = placed->left, .top = placed->top, .width = placed->size.width, .height = placed->size.height};
}

world_kest::ViewPoint pointOf(const std::expected<view::ViewPoint, view::Failure>& point) noexcept {
    if (!point.has_value()) {
        return {.failure = numberOf(point.error())};
    }
    return {.x = point->x, .y = point->y, .depth = point->depth};
}

} // namespace

std::optional<view::Placed<view::Perspective>> PlayerViewQueries::sceneOf(std::size_t player) const noexcept {
    return views_ != nullptr ? views_->perspective(player) : std::nullopt;
}

std::optional<view::Placed<view::Orthographic>> PlayerViewQueries::canvasOf(std::size_t player) const noexcept {
    return views_ != nullptr ? views_->orthographic(player) : std::nullopt;
}

world_kest::ViewPlace PlayerViewQueries::scenePlace(std::size_t player) const noexcept {
    return placeOf(sceneOf(player));
}

world_kest::ViewPlace PlayerViewQueries::canvasPlace(std::size_t player) const noexcept {
    return placeOf(canvasOf(player));
}

world_kest::ViewRay PlayerViewQueries::pointToRay(std::size_t player,
                                                  const std::array<float, 2>& point) const noexcept {
    const auto kPlaced = sceneOf(player);
    if (!kPlaced.has_value()) {
        return {.failure = world_kest::kNoView};
    }
    const auto kRay = view::pointToRay(kPlaced->camera, kPlaced->size, point[0], point[1]);
    if (!kRay.has_value()) {
        return {.failure = numberOf(kRay.error())};
    }
    return {.originX = kRay->origin[0],
            .originY = kRay->origin[1],
            .originZ = kRay->origin[2],
            .directionX = kRay->direction[0],
            .directionY = kRay->direction[1],
            .directionZ = kRay->direction[2]};
}

world_kest::ViewPoint PlayerViewQueries::worldToPoint(std::size_t player,
                                                      const std::array<double, 3>& world) const noexcept {
    const auto kPlaced = sceneOf(player);
    return kPlaced.has_value() ? pointOf(view::worldToPoint(kPlaced->camera, kPlaced->size, world))
                               : world_kest::ViewPoint{.failure = world_kest::kNoView};
}

world_kest::ViewPoint2D PlayerViewQueries::pointToWorld2D(std::size_t player,
                                                          const std::array<float, 2>& point) const noexcept {
    const auto kPlaced = canvasOf(player);
    if (!kPlaced.has_value()) {
        return {.failure = world_kest::kNoView};
    }
    const auto kWorld = view::pointToWorld(kPlaced->camera, kPlaced->size, point[0], point[1]);
    if (!kWorld.has_value()) {
        return {.failure = numberOf(kWorld.error())};
    }
    return {.x = (*kWorld)[0], .y = (*kWorld)[1]};
}

world_kest::ViewPoint PlayerViewQueries::world2DToPoint(std::size_t player,
                                                        const std::array<double, 2>& world) const noexcept {
    const auto kPlaced = canvasOf(player);
    return kPlaced.has_value() ? pointOf(view::worldToPoint(kPlaced->camera, kPlaced->size, world))
                               : world_kest::ViewPoint{.failure = world_kest::kNoView};
}

bool PlayerViewQueries::loading() const noexcept {
    return covering_ != nullptr && covering_->covers();
}

} // namespace rawframe::input_kest
