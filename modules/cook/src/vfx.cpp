#include "rawframe/cook/vfx.h"

#include "rawframe/cook/errors.h"
#include "rawframe/vfx/vfx.h"

namespace rawframe::cook {

namespace {

/// Takes no settings.
result::Result<std::string> normalize(const document::Value* settings) {
    if (settings != nullptr) {
        return result::fail(result::ErrorClass::InvalidArgument,
                            kCookDomain,
                            code(CookError::BadSidecar),
                            "a visual effect takes no settings");
    }
    return std::string{};
}

result::Result<Artifact> cookVfx(std::span<const std::byte> source, std::string_view, Reads&) {
    RAWFRAME_TRY(vfx::readVfx({reinterpret_cast<const char*>(source.data()), source.size()}));
    return Artifact{.type = content::ResourceTypeId{vfx::kVfxType},
                    .representation = *content::RepresentationId::parse(vfx::kVfxRepresentation),
                    .bytes = {source.begin(), source.end()}};
}

} // namespace

Importer vfxImporter() noexcept {
    return Importer{.identity = "rawframe.vfx", .normalize = &normalize, .cook = &cookVfx};
}

} // namespace rawframe::cook
