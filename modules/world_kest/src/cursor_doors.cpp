#include "rawframe/world_kest/cursor_doors.h"

#include <array>

namespace rawframe::world_kest {

namespace {

PresentedCursor* cursorOf(void* context) noexcept {
    const auto* const kContext = static_cast<const CursorDoorContext*>(context);
    return kContext != nullptr ? kContext->cursor : nullptr;
}

constexpr kest::Parameter kNumber{kest::Slot::U32};
constexpr std::array<kest::Parameter, 1> kOneNumber = {kNumber};
constexpr std::array<kest::Parameter, 3> kImageTakes = {kest::Parameter{kest::Slot::U64}, kNumber, kNumber};

void modeDoor(kest::DoorCall& call, void* context) noexcept {
    PresentedCursor* const kCursor = cursorOf(context);
    const auto kMode = static_cast<std::uint64_t>(call.integer(0));
    if (kCursor == nullptr || kMode > kLastCursorMode || kCursor->mode == kMode) {
        return;
    }
    kCursor->mode = static_cast<std::uint8_t>(kMode);
    ++kCursor->revision;
}

void shapeDoor(kest::DoorCall& call, void* context) noexcept {
    PresentedCursor* const kCursor = cursorOf(context);
    const auto kShape = static_cast<std::uint64_t>(call.integer(0));
    if (kCursor == nullptr || kShape > kLastCursorShape || (kCursor->texture == 0 && kCursor->shape == kShape)) {
        return;
    }
    kCursor->shape = static_cast<std::uint8_t>(kShape);
    kCursor->texture = 0;
    ++kCursor->revision;
}

void imageDoor(kest::DoorCall& call, void* context) noexcept {
    PresentedCursor* const kCursor = cursorOf(context);
    const auto kTexture = static_cast<std::uint64_t>(call.integer(0));
    const auto kX = static_cast<std::uint32_t>(call.integer(1));
    const auto kY = static_cast<std::uint32_t>(call.integer(2));
    if (kCursor == nullptr || kTexture == 0 ||
        (kCursor->texture == kTexture && kCursor->hotspotX == kX && kCursor->hotspotY == kY)) {
        return;
    }
    kCursor->texture = kTexture;
    kCursor->hotspotX = kX;
    kCursor->hotspotY = kY;
    ++kCursor->revision;
}

} // namespace

result::Status addCursorDoors(kest::DoorTable& doors, const CursorDoorContext* context) {
    void* const kContext = const_cast<CursorDoorContext*>(context);
    RAWFRAME_TRY(doors.add(kest::Door{.name = "Cursor.mode",
                                      .function = &modeDoor,
                                      .context = kContext,
                                      .takes = kOneNumber,
                                      .safeForUntrusted = false}));
    RAWFRAME_TRY(doors.add(kest::Door{.name = "Cursor.shape",
                                      .function = &shapeDoor,
                                      .context = kContext,
                                      .takes = kOneNumber,
                                      .safeForUntrusted = false}));
    return doors.add(kest::Door{.name = "Cursor.image",
                                .function = &imageDoor,
                                .context = kContext,
                                .takes = kImageTakes,
                                .safeForUntrusted = false});
}

} // namespace rawframe::world_kest
