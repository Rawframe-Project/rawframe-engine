#include "rawframe/audio/acoustics.h"

#include "rawframe/base/hex64.h"
#include "rawframe/document/errors.h"
#include "rawframe/document/json.h"
#include "rawframe/document/record.h"

#include <algorithm>
#include <array>
#include <string>

namespace rawframe::audio {

namespace {

using document::invalid;
using document::Record;
using document::Value;

constexpr std::array<std::string_view, 3> kDocumentFields = {"kind", "formatVersion", "materials"};
constexpr std::array<std::string_view, 2> kMaterialFields = {"id", "transmission"};

} // namespace

result::Result<std::vector<DeclaredMaterial>> readAcoustics(std::string_view text) {
    RAWFRAME_TRY_ASSIGN(const Value kRoot, document::parseCanonical(text));
    const Value* version = kRoot.find("formatVersion");
    if (version == nullptr || version->integer() != 1) {
        return invalid("formatVersion", "the format version is 1");
    }
    RAWFRAME_TRY_ASSIGN(const Record kRecord, Record::of(kRoot, kDocumentFields, "$"));
    RAWFRAME_TRY_ASSIGN(const std::string_view kKind, kRecord.text("kind"));
    if (kKind != "audio.acoustics") {
        return invalid(kRecord.pathOf("kind"), "the kind is audio.acoustics");
    }
    RAWFRAME_TRY_ASSIGN(const Value* materials, kRecord.required("materials", Value::Kind::Array));
    if (materials->items().empty() || materials->items().size() > kMaximumDeclaredMaterials) {
        return invalid(kRecord.pathOf("materials"), "an acoustics document declares 1 to 1,023 materials");
    }
    std::vector<DeclaredMaterial> declared;
    declared.reserve(materials->items().size());
    for (std::size_t index = 0; index < materials->items().size(); ++index) {
        const std::string kPath = kRecord.pathOf("materials") + "[" + std::to_string(index) + "]";
        RAWFRAME_TRY_ASSIGN(const Record kMaterial, Record::of(materials->items()[index], kMaterialFields, kPath));
        RAWFRAME_TRY_ASSIGN(const std::string_view kId, kMaterial.text("id"));
        const auto kParsed = base::parseHex64(kId);
        if (!kParsed || *kParsed == 0) {
            return invalid(kMaterial.pathOf("id"), "an identity is 16 lowercase hexadecimal digits, not all nought");
        }
        if (std::ranges::contains(declared, *kParsed, &DeclaredMaterial::id)) {
            return invalid(kMaterial.pathOf("id"), "a material's identity is used once");
        }
        RAWFRAME_TRY_ASSIGN(const Value* transmission, kMaterial.required("transmission", Value::Kind::Array));
        const std::string kBands = kMaterial.pathOf("transmission");
        if (transmission->items().size() != 3) {
            return invalid(kBands, "a material lets through a share of each of three bands");
        }
        DeclaredMaterial made{.id = *kParsed};
        for (std::size_t band = 0; band < 3; ++band) {
            const auto kShare = transmission->items()[band].real();
            if (!kShare || !(*kShare >= 0 && *kShare <= 1)) {
                return invalid(kBands + "[" + std::to_string(band) + "]", "a share is a number nought to one");
            }
            made.material.transmission[band] = static_cast<float>(*kShare);
        }
        declared.push_back(made);
    }
    return declared;
}

} // namespace rawframe::audio
