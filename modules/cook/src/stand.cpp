#include "rawframe/cook/stand.h"

#include "rawframe/cook/errors.h"
#include "rawframe/stand/packed.h"
#include "rawframe/stand/stand.h"
#include "rawframe/world_kest/game_files.h"

namespace rawframe::cook {

namespace {

/// Takes no settings.
result::Result<std::string> normalize(const document::Value* settings) {
    if (settings != nullptr) {
        return result::fail(
            result::ErrorClass::InvalidArgument, kCookDomain, code(CookError::BadSidecar), "a stand takes no settings");
    }
    return std::string{};
}

result::Result<Artifact> cookStand(std::span<const std::byte> source, std::string_view, Reads&) {
    static_assert(world_kest::kStandType == stand::kPackedType &&
                  world_kest::kStandRepresentation == stand::kPackedRepresentation);
    RAWFRAME_TRY_ASSIGN(const stand::Stand kStand,
                        stand::parseStand({reinterpret_cast<const char*>(source.data()), source.size()}));
    return Artifact{.type = content::ResourceTypeId{world_kest::kStandType},
                    .representation = *content::RepresentationId::parse(world_kest::kStandRepresentation),
                    .bytes = stand::bytesOf(stand::packed(kStand))};
}

} // namespace

Importer standImporter() noexcept {
    return Importer{.identity = "rawframe.stand", .normalize = &normalize, .cook = &cookStand};
}

} // namespace rawframe::cook
