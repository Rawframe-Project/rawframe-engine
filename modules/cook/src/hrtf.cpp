#include "rawframe/cook/hrtf.h"

#include "rawframe/audio/hrtf.h"
#include "rawframe/cook/errors.h"

namespace rawframe::cook {

namespace {

/// The rate a set is read at to see that it is one.
constexpr std::uint32_t kReadAt = 48'000;

result::Result<std::string> normalize(const document::Value* settings) {
    if (settings != nullptr) {
        return std::unexpected<result::Error>{result::fail(result::ErrorClass::InvalidArgument,
                                                           kCookDomain,
                                                           code(CookError::BadSidecar),
                                                           "an HRTF set has no settings")
                                                  .error()};
    }
    return std::string{};
}

result::Result<Artifact> cookHrtf(std::span<const std::byte> source, std::string_view /*settings*/, Reads& /*reads*/) {
    RAWFRAME_TRY_ASSIGN(const std::shared_ptr<const audio::Hrtf> kSet, audio::Hrtf::load(source, kReadAt));
    return Artifact{.type = content::ResourceTypeId{audio::kHrtfType},
                    .representation = *content::RepresentationId::parse(audio::kHrtfRepresentation),
                    .bytes = {source.begin(), source.end()},
                    .subassets = {},
                    .report = {{"directions", static_cast<std::int64_t>(kSet->directions())}}};
}

} // namespace

Importer hrtfImporter() noexcept {
    return Importer{.identity = "rawframe.hrtf", .normalize = &normalize, .cook = &cookHrtf};
}

} // namespace rawframe::cook
