#include "rawframe/world_kest/view_doors.h"

#include <span>

namespace rawframe::world_kest {

namespace {

constexpr kest::Parameter kFloat{kest::Slot::F32};
constexpr kest::Parameter kReal{kest::Slot::F64};
constexpr std::array<kest::Parameter, 2> kPointTakes = {kFloat, kFloat};
constexpr std::array<kest::Parameter, 3> kWorldTakes = {kReal, kReal, kReal};
constexpr std::array<kest::Parameter, 2> kWorld2DTakes = {kReal, kReal};
constexpr std::array<kest::Parameter, 1> kLoadingGives = {kest::Parameter{kest::Slot::Bool}};
constexpr std::array<kest::Parameter, 1> kPlaceGives = {kest::Parameter{kest::Slot::Value, "rawframe.view.Place"}};
constexpr std::array<kest::Parameter, 1> kRayGives = {kest::Parameter{kest::Slot::Value, "rawframe.view.Ray"}};
constexpr std::array<kest::Parameter, 1> kPointGives = {kest::Parameter{kest::Slot::Value, "rawframe.view.Point"}};
constexpr std::array<kest::Parameter, 1> kPoint2DGives = {kest::Parameter{kest::Slot::Value, "rawframe.view.Point2D"}};

std::array<float, 2> pointOf(const kest::DoorCall& call) noexcept {
    return {static_cast<float>(call.real(0)), static_cast<float>(call.real(1))};
}

ViewPlace scenePlace(const ViewDoorContext& of, const kest::DoorCall& /*call*/) noexcept {
    return of.queries->scenePlace(of.player);
}

ViewPlace canvasPlace(const ViewDoorContext& of, const kest::DoorCall& /*call*/) noexcept {
    return of.queries->canvasPlace(of.player);
}

ViewRay pointToRay(const ViewDoorContext& of, const kest::DoorCall& call) noexcept {
    return of.queries->pointToRay(of.player, pointOf(call));
}

ViewPoint worldToPoint(const ViewDoorContext& of, const kest::DoorCall& call) noexcept {
    return of.queries->worldToPoint(of.player, {call.real(0), call.real(1), call.real(2)});
}

ViewPoint2D pointToWorld2D(const ViewDoorContext& of, const kest::DoorCall& call) noexcept {
    return of.queries->pointToWorld2D(of.player, pointOf(call));
}

ViewPoint world2DToPoint(const ViewDoorContext& of, const kest::DoorCall& call) noexcept {
    return of.queries->world2DToPoint(of.player, {call.real(0), call.real(1)});
}

/// `kAsk`'s answer where a view is lent, else that there is none.
template <auto kAsk> void askedDoor(kest::DoorCall& call, void* context) noexcept {
    const auto* kOf = static_cast<const ViewDoorContext*>(context);
    using Answer = decltype(kAsk(*kOf, call));
    const Answer kAnswer = kOf != nullptr && kOf->queries != nullptr ? kAsk(*kOf, call) : Answer{.failure = kNoView};
    if (!call.answerValue(std::as_bytes(std::span{&kAnswer, 1}))) {
        call.fail("the program's view type is not the engine's");
    }
}

void loading(kest::DoorCall& call, void* context) noexcept {
    const auto* kOf = static_cast<const ViewDoorContext*>(context);
    call.answerBoolean(kOf != nullptr && kOf->queries != nullptr && kOf->queries->loading());
}

} // namespace

result::Status addViewDoors(kest::DoorTable& doors, const ViewDoorContext* context) {
    void* const kContext = const_cast<ViewDoorContext*>(context);
    RAWFRAME_TRY(doors.add(kest::Door{.name = "View.scenePlace",
                                      .function = &askedDoor<&scenePlace>,
                                      .context = kContext,
                                      .gives = kPlaceGives,
                                      .safeForUntrusted = true}));
    RAWFRAME_TRY(doors.add(kest::Door{.name = "View.loading",
                                      .function = &loading,
                                      .context = kContext,
                                      .gives = kLoadingGives,
                                      .safeForUntrusted = true}));
    RAWFRAME_TRY(doors.add(kest::Door{.name = "View.canvasPlace",
                                      .function = &askedDoor<&canvasPlace>,
                                      .context = kContext,
                                      .gives = kPlaceGives,
                                      .safeForUntrusted = true}));
    RAWFRAME_TRY(doors.add(kest::Door{.name = "View.pointToRay",
                                      .function = &askedDoor<&pointToRay>,
                                      .context = kContext,
                                      .takes = kPointTakes,
                                      .gives = kRayGives,
                                      .safeForUntrusted = true}));
    RAWFRAME_TRY(doors.add(kest::Door{.name = "View.worldToPoint",
                                      .function = &askedDoor<&worldToPoint>,
                                      .context = kContext,
                                      .takes = kWorldTakes,
                                      .gives = kPointGives,
                                      .safeForUntrusted = true}));
    RAWFRAME_TRY(doors.add(kest::Door{.name = "View.pointToWorld2D",
                                      .function = &askedDoor<&pointToWorld2D>,
                                      .context = kContext,
                                      .takes = kPointTakes,
                                      .gives = kPoint2DGives,
                                      .safeForUntrusted = true}));
    return doors.add(kest::Door{.name = "View.world2DToPoint",
                                .function = &askedDoor<&world2DToPoint>,
                                .context = kContext,
                                .takes = kWorld2DTakes,
                                .gives = kPointGives,
                                .safeForUntrusted = true});
}

} // namespace rawframe::world_kest
