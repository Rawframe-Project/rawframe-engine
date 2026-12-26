#include "rawframe/world_kest/loading_picture.h"

#include "description_words.h"
#include "rawframe/base/hex64.h"
#include "rawframe/document/json.h"
#include "rawframe/document/record.h"

#include <algorithm>
#include <array>
#include <string>
#include <utility>

namespace rawframe::world_kest {

namespace {

using document::invalid;
using document::Record;
using document::Value;

/// Past any screen, in views and in pixels.
constexpr double kMostShare = 1000;
constexpr double kMostPixels = 100'000;

constexpr std::array<std::string_view, 5> kDocumentFields = {"kind", "formatVersion", "ground", "fade", "layers"};
constexpr std::array<std::string_view, 11> kLayerFields = {
    "name", "on", "image", "color", "fit", "x", "y", "width", "height", "sway", "every"};
constexpr std::array<std::string_view, 2> kExtentFields = {"from", "to"};
constexpr std::size_t kMostName = 64;

/// `#rrggbbaa`, lowercase, as 0xRRGGBBAA.
result::Result<std::uint32_t> colorOf(const Record& record, std::string_view field) {
    RAWFRAME_TRY_ASSIGN(const std::string_view kText, record.text(field));
    const auto kValue = kText.size() == 9 && kText.front() == '#'
                            ? base::parseHex64(std::string(8, '0') + std::string{kText.substr(1)})
                            : std::nullopt;
    if (!kValue.has_value()) {
        return invalid(record.pathOf(field), "a color is # and 8 lowercase hexadecimal digits, #rrggbbaa");
    }
    return static_cast<std::uint32_t>(*kValue);
}

/// `<number>`, `<number>%`, or both as `50%+20` and `50%-20`.
std::optional<LoadingLength> lengthOf(std::string_view word) {
    LoadingLength length;
    if (const std::size_t kShare = word.find('%'); kShare != std::string_view::npos) {
        const auto kPercent = parseReal(word.substr(0, kShare), -kMostShare, kMostShare);
        if (!kPercent.has_value()) {
            return std::nullopt;
        }
        length.share = static_cast<float>(*kPercent / 100);
        word = word.substr(kShare + 1);
        if (word.empty()) {
            return length;
        }
        if (word.size() < 2 || (word[0] != '+' && word[0] != '-') || word[1] == '-') {
            return std::nullopt;
        }
        word.remove_prefix(word[0] == '+' ? 1 : 0);
    }
    const auto kPixels = parseReal(word, -kMostPixels, kMostPixels);
    if (!kPixels.has_value()) {
        return std::nullopt;
    }
    length.pixels = static_cast<float>(*kPixels);
    return length;
}

result::Result<LoadingLength> lengthAt(const Value& value, const std::string& path) {
    const auto kLength = value.kind() == Value::Kind::String ? lengthOf(*value.text()) : std::nullopt;
    if (!kLength.has_value()) {
        return invalid(path, "a length is written as \"40\", \"50%\" or \"50%-20\"");
    }
    return *kLength;
}

/// One length, or two as `{"from": ..., "to": ...}`; `into` as it is where the
/// layer has none.
result::Status readExtent(const Value& layer, const Record& record, std::string_view field, LoadingExtent& into) {
    const Value* const kSaid = layer.find(field);
    if (kSaid == nullptr) {
        return {};
    }
    const LoadingExtent kFallback = into;
    const std::string kPath = record.pathOf(field);
    if (kSaid->kind() == Value::Kind::Object) {
        RAWFRAME_TRY_ASSIGN(const Record kEnds, Record::of(*kSaid, kExtentFields, kPath));
        for (const auto& [kName, kInto] : {std::pair{"from", &into.from}, std::pair{"to", &into.to}}) {
            RAWFRAME_TRY_ASSIGN(const Value* end, kEnds.required(kName, Value::Kind::String));
            RAWFRAME_TRY_ASSIGN(*kInto, lengthAt(*end, kEnds.pathOf(kName)));
        }
        if (into.from == into.to) {
            return document::notCanonical(kPath, "a length that does not move is written once");
        }
        return {};
    }
    RAWFRAME_TRY_ASSIGN(into.from, lengthAt(*kSaid, kPath));
    into.to = into.from;
    if (into.from == kFallback.from) {
        return document::notCanonical(kPath, "a default is left out");
    }
    return {};
}

result::Result<LoadingFit> fitOf(const Record& record, bool image) {
    RAWFRAME_TRY_ASSIGN(const auto kText, record.optionalText("fit"));
    if (!kText.has_value()) {
        return LoadingFit::Fill;
    }
    if (image && *kText == "cover") {
        return LoadingFit::Cover;
    }
    if (image && *kText == "contain") {
        return LoadingFit::Contain;
    }
    return invalid(record.pathOf("fit"), "an image's fit is cover or contain, and a color has none");
}

result::Result<LoadingLayer> layerOf(const Value& value, std::string path, const std::vector<LoadingLayer>& before) {
    RAWFRAME_TRY_ASSIGN(const Record kRecord, Record::of(value, kLayerFields, std::move(path)));
    LoadingLayer layer;
    RAWFRAME_TRY_ASSIGN(const std::string_view kName, kRecord.text("name"));
    if (kName.empty() || kName.size() > kMostName || std::ranges::contains(before, kName, &LoadingLayer::name)) {
        return invalid(kRecord.pathOf("name"), "a layer's name is its own, and 64 bytes at the most");
    }
    layer.name = kName;
    RAWFRAME_TRY_ASSIGN(const auto kOn, kRecord.optionalText("on"));
    if (kOn.has_value()) {
        const auto kFound = std::ranges::find(before, *kOn, &LoadingLayer::name);
        if (kFound == before.end()) {
            return invalid(kRecord.pathOf("on"), "a layer lies on one before it");
        }
        layer.on = static_cast<std::size_t>(kFound - before.begin());
    }
    RAWFRAME_TRY_ASSIGN(const auto kImage, kRecord.optionalText("image"));
    if (kImage.has_value()) {
        layer.image = base::parseHex64(*kImage).value_or(0);
        if (layer.image == 0) {
            return invalid(kRecord.pathOf("image"), "an image is a texture line's 16 hexadecimal digits");
        }
    }
    if (value.find("color") != nullptr || !kImage.has_value()) {
        RAWFRAME_TRY_ASSIGN(layer.color, colorOf(kRecord, "color"));
        if (kImage.has_value() && layer.color == 0xFFFFFFFF) {
            return document::notCanonical(kRecord.pathOf("color"), "a default is left out");
        }
    }
    RAWFRAME_TRY_ASSIGN(layer.fit, fitOf(kRecord, kImage.has_value()));
    RAWFRAME_TRY(readExtent(value, kRecord, "x", layer.x));
    RAWFRAME_TRY(readExtent(value, kRecord, "y", layer.y));
    RAWFRAME_TRY(readExtent(value, kRecord, "width", layer.width));
    RAWFRAME_TRY(readExtent(value, kRecord, "height", layer.height));
    RAWFRAME_TRY_ASSIGN(const double kSway, kRecord.real("sway", layer.sway));
    RAWFRAME_TRY_ASSIGN(const double kEvery, kRecord.real("every", layer.every));
    if (!(kSway >= 0 && kSway <= 1000) || !(kEvery >= 0.1 && kEvery <= 3600)) {
        return invalid(kRecord.path(), "a sway is 0 to 1000 pixels, once every 0.1 to 3600 seconds");
    }
    layer.sway = static_cast<float>(kSway);
    layer.every = static_cast<float>(kEvery);
    return layer;
}

} // namespace

result::Result<LoadingLayers> readLoading(std::string_view text) {
    RAWFRAME_TRY_ASSIGN(const Value kRoot, document::parseCanonical(text));
    // The version first: a document of another version is not read further.
    const Value* const kVersion = kRoot.find("formatVersion");
    if (kVersion == nullptr || kVersion->integer() != 1) {
        return invalid("formatVersion", "the format version is 1");
    }
    RAWFRAME_TRY_ASSIGN(const Record kRecord, Record::of(kRoot, kDocumentFields, "$"));
    RAWFRAME_TRY_ASSIGN(const std::string_view kKind, kRecord.text("kind"));
    if (kKind != "ui.loading") {
        return invalid(kRecord.pathOf("kind"), "the kind is ui.loading");
    }
    LoadingLayers read;
    RAWFRAME_TRY_ASSIGN(read.ground, colorOf(kRecord, "ground"));
    RAWFRAME_TRY_ASSIGN(const double kFade, kRecord.real("fade", read.fade));
    if (!(kFade >= 0 && kFade <= 10)) {
        return invalid(kRecord.pathOf("fade"), "a loading fades in 0 to 10 seconds");
    }
    read.fade = static_cast<float>(kFade);
    RAWFRAME_TRY_ASSIGN(const Value* layers, kRecord.required("layers", Value::Kind::Array));
    if (layers->items().size() > kMaximumLoadingLayers) {
        return invalid(kRecord.pathOf("layers"), "a loading has 16 layers at the most");
    }
    for (std::size_t at = 0; at < layers->items().size(); ++at) {
        RAWFRAME_TRY_ASSIGN(
            LoadingLayer layer,
            layerOf(layers->items()[at], kRecord.pathOf("layers") + "[" + std::to_string(at) + "]", read.layers));
        read.layers.push_back(std::move(layer));
    }
    return read;
}

} // namespace rawframe::world_kest
