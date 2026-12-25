#include "rawframe/input_kest/sources.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <span>

namespace rawframe::input_kest {

namespace {

constexpr std::array<kest::Parameter, 1> kCodeGives = {kest::Parameter{kest::Slot::I64}};
constexpr std::array<kest::Parameter, 1> kCodeTakes = {kest::Parameter{kest::Slot::I64}};
constexpr std::array<kest::Parameter, 1> kValueGives = {kest::Parameter{kest::Slot::F32}};
constexpr std::array<kest::Parameter, 1> kTruthGives = {kest::Parameter{kest::Slot::Bool}};
constexpr std::array<kest::Parameter, 1> kTypedGives = {kest::Parameter{kest::Slot::Value, "rawframe.ui.Typed"}};
constexpr std::array<kest::Parameter, 1> kSidesGives = {kest::Parameter{kest::Slot::Value, "rawframe.ui.SafeArea"}};
constexpr std::array<kest::Parameter, 2> kPointTakes = {kest::Parameter{kest::Slot::F32},
                                                        kest::Parameter{kest::Slot::F32}};
constexpr std::array<kest::Parameter, 1> kSpotGives = {kest::Parameter{kest::Slot::Value, "rawframe.ui.Spot"}};

void pressedDoor(kest::DoorCall& call, void* context) noexcept {
    call.answerInteger(static_cast<const UiDoorContext*>(context)->pressed);
}

void submittedDoor(kest::DoorCall& call, void* context) noexcept {
    call.answerInteger(static_cast<const UiDoorContext*>(context)->submitted);
}

void typedDoor(kest::DoorCall& call, void* context) noexcept {
    if (!call.answerValue(static_cast<const UiDoorContext*>(context)->typed)) {
        call.fail("the program's rawframe.ui.Typed is not the engine's");
    }
}

void navigateDoor(kest::DoorCall& call, void* context) noexcept {
    const view::UiNavigation* navigation = static_cast<const UiDoorContext*>(context)->navigation;
    call.answerBoolean(navigation != nullptr && navigation->enter());
}

void navigatingDoor(kest::DoorCall& call, void* context) noexcept {
    const view::UiNavigation* navigation = static_cast<const UiDoorContext*>(context)->navigation;
    call.answerBoolean(navigation != nullptr && navigation->focused());
}

void hoveredDoor(kest::DoorCall& call, void* context) noexcept {
    const view::UiPointing* pointing = static_cast<const UiDoorContext*>(context)->pointing;
    call.answerInteger(pointing != nullptr ? pointing->hovered().value_or(0) : 0);
}

void valueDoor(kest::DoorCall& call, void* context) noexcept {
    const view::UiPointing* pointing = static_cast<const UiDoorContext*>(context)->pointing;
    const std::int64_t kPress = call.integer(0);
    call.answerReal(pointing != nullptr ? pointing->value(kPress).value_or(0) : 0);
}

// Present systems read it; the sample function, which turns input into
// actions, is answered nought on every side.
void safeAreaDoor(kest::DoorCall& call, void* /*context*/) noexcept {
    constexpr std::array<float, 4> kNone{};
    if (!call.answerValue(std::as_bytes(std::span{kNone}))) {
        call.fail("the program's rawframe.ui.SafeArea is not the engine's");
    }
}

// The same: a node is a present system's to place.
void fromViewDoor(kest::DoorCall& call, void* /*context*/) noexcept {
    const std::array<float, 2> kPoint = {static_cast<float>(call.real(0)), static_cast<float>(call.real(1))};
    if (!call.answerValue(std::as_bytes(std::span{kPoint}))) {
        call.fail("the program's rawframe.ui.Spot is not the engine's");
    }
}

} // namespace

result::Status addUiDoors(kest::DoorTable& doors, const UiDoorContext* context) {
    auto* lent = const_cast<UiDoorContext*>(context);
    RAWFRAME_TRY(doors.add(kest::Door{.name = "UI.pressed",
                                      .function = &pressedDoor,
                                      .context = lent,
                                      .gives = kCodeGives,
                                      .safeForUntrusted = true}));
    RAWFRAME_TRY(doors.add(kest::Door{.name = "UI.submitted",
                                      .function = &submittedDoor,
                                      .context = lent,
                                      .gives = kCodeGives,
                                      .safeForUntrusted = true}));
    RAWFRAME_TRY(doors.add(kest::Door{
        .name = "UI.typed", .function = &typedDoor, .context = lent, .gives = kTypedGives, .safeForUntrusted = true}));
    RAWFRAME_TRY(doors.add(kest::Door{.name = "UI.navigate",
                                      .function = &navigateDoor,
                                      .context = lent,
                                      .gives = kTruthGives,
                                      .safeForUntrusted = true}));
    RAWFRAME_TRY(doors.add(kest::Door{.name = "UI.navigating",
                                      .function = &navigatingDoor,
                                      .context = lent,
                                      .gives = kTruthGives,
                                      .safeForUntrusted = true}));
    // rawframe.ui's own wrappers ask for them wherever the module is
    // imported.
    RAWFRAME_TRY(doors.add(kest::Door{.name = "UI.hovered",
                                      .function = &hoveredDoor,
                                      .context = lent,
                                      .gives = kCodeGives,
                                      .safeForUntrusted = true}));
    RAWFRAME_TRY(doors.add(kest::Door{.name = "UI.value",
                                      .function = &valueDoor,
                                      .context = lent,
                                      .takes = kCodeTakes,
                                      .gives = kValueGives,
                                      .safeForUntrusted = true}));
    RAWFRAME_TRY(doors.add(kest::Door{.name = "UI.safeArea",
                                      .function = &safeAreaDoor,
                                      .context = lent,
                                      .gives = kSidesGives,
                                      .safeForUntrusted = true}));
    return doors.add(kest::Door{.name = "UI.fromView",
                                .function = &fromViewDoor,
                                .context = lent,
                                .takes = kPointTakes,
                                .gives = kSpotGives,
                                .safeForUntrusted = true});
}

void typedOf(std::string_view text, std::array<std::byte, 256>& into) noexcept {
    std::size_t length = std::min<std::size_t>(text.size(), into.size() - 4);
    // Whole code points: a continuation byte past the end shortens it.
    while (length < text.size() && length > 0 && (static_cast<unsigned char>(text[length]) & 0xC0U) == 0x80U) {
        --length;
    }
    into.fill(std::byte{0});
    const auto kLength = static_cast<std::uint32_t>(length);
    std::memcpy(into.data(), &kLength, sizeof kLength);
    if (length != 0) {
        std::memcpy(into.data() + 4, text.data(), length);
    }
}

} // namespace rawframe::input_kest
