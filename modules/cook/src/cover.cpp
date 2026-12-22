#include "rawframe/cook/cover.h"

#include "rawframe/cook/errors.h"
#include "rawframe/cover/cover.h"
#include "rawframe/world_kest/game_files.h"

namespace rawframe::cook {

namespace {

/// Takes no settings.
result::Result<std::string> normalize(const document::Value* settings) {
    if (settings != nullptr) {
        return result::fail(
            result::ErrorClass::InvalidArgument, kCookDomain, code(CookError::BadSidecar), "a cover takes no settings");
    }
    return std::string{};
}

result::Result<Artifact> cookCover(std::span<const std::byte> source, std::string_view, Reads&) {
    RAWFRAME_TRY(cover::parseCover({reinterpret_cast<const char*>(source.data()), source.size()}));
    return Artifact{.type = content::ResourceTypeId{world_kest::kCoverType},
                    .representation = *content::RepresentationId::parse(world_kest::kCoverRepresentation),
                    .bytes = {source.begin(), source.end()}};
}

} // namespace

Importer coverImporter() noexcept {
    return Importer{.identity = "rawframe.cover", .normalize = &normalize, .cook = &cookCover};
}

} // namespace rawframe::cook
