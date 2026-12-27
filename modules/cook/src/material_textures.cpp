#include "material_textures.h"

#include "rawframe/material/canvas.h"
#include "rawframe/material/instance.h"
#include "rawframe/material/material.h"
#include "rawframe/material/post_process.h"

#include <cstddef>
#include <optional>
#include <string>

namespace rawframe::cook {

namespace {

result::Result<std::string_view> textAt(std::string_view path, Reads& reads) {
    RAWFRAME_TRY_ASSIGN(const std::span<const std::byte> kBytes, reads.file(path));
    return std::string_view{reinterpret_cast<const char*>(kBytes.data()), kBytes.size()};
}

/// As `cookMaterial` compiles it: folded where the blob can, and as a program
/// where not. Each slot `overridden` names is sampled in place of the program's.
result::Result<std::set<std::uint64_t>> texturesOfSurface(const graph::Document& document,
                                                          const material::InstanceValues& overridden) {
    std::set<std::uint64_t> sampled;
    const bool kOverrides = overridden.textures != material::InstanceValues{}.textures;
    if (const auto kFolded = material::compileQualities(document); kFolded.has_value() && !kOverrides) {
        for (const material::Material& each : *kFolded) {
            for (const material::SampledTexture* texture :
                 {&each.textures.base, &each.textures.packed, &each.textures.emission, &each.textures.normal}) {
                sampled.insert(texture->id);
            }
        }
    } else {
        RAWFRAME_TRY_ASSIGN(const material::GeneratedSlang kProgram, material::generateSlang(document));
        for (std::size_t slot = 0; slot < kProgram.textures.size(); ++slot) {
            const std::uint64_t kInstead = overridden.textures.at(slot);
            sampled.insert(kInstead != 0 ? kInstead : kProgram.textures[slot].texture.id);
        }
    }
    sampled.erase(0);
    return sampled;
}

} // namespace

result::Result<std::set<std::uint64_t>> texturesOf(std::string_view path, std::string_view importer, Reads& reads) {
    RAWFRAME_TRY_ASSIGN(const std::string_view kText, textAt(path, reads));
    if (importer == "rawframe.postprocess") {
        RAWFRAME_TRY_ASSIGN(const graph::Document kDocument, material::readPostProcess(kText));
        RAWFRAME_TRY_ASSIGN(const material::PostProcess kCompiled, material::compilePostProcess(kDocument));
        return kCompiled.sampled.id != 0 ? std::set{kCompiled.sampled.id} : std::set<std::uint64_t>{};
    }
    if (importer == "rawframe.canvasmaterial") {
        RAWFRAME_TRY_ASSIGN(const graph::Document kDocument, material::readCanvas(kText));
        RAWFRAME_TRY_ASSIGN(const material::CanvasMaterial kCompiled, material::compileCanvas(kDocument));
        return kCompiled.sampled.id != 0 ? std::set{kCompiled.sampled.id} : std::set<std::uint64_t>{};
    }
    if (!material::namesBase(kText)) {
        RAWFRAME_TRY_ASSIGN(const graph::Document kDocument, material::readMaterial(kText));
        return texturesOfSurface(kDocument, {});
    }
    RAWFRAME_TRY_ASSIGN(const material::InstanceDocument kInstance, material::readInstance(kText));
    // Its base lies relative to the instance.
    const std::size_t kFolder = path.rfind('/');
    const std::string kBasePath =
        std::string{kFolder == std::string_view::npos ? std::string_view{} : path.substr(0, kFolder + 1)} +
        kInstance.base;
    RAWFRAME_TRY_ASSIGN(const std::string_view kBaseText, textAt(kBasePath, reads));
    RAWFRAME_TRY_ASSIGN(const graph::Document kBase, material::readMaterial(kBaseText));
    RAWFRAME_TRY_ASSIGN(const material::InstanceValues kValues, material::instanceValues(kBase, kInstance.overrides));
    RAWFRAME_TRY_ASSIGN(const std::optional<graph::Document> kVariant,
                        material::switchedVariant(kBase, kInstance.overrides));
    return texturesOfSurface(kVariant.has_value() ? *kVariant : kBase, kValues);
}

} // namespace rawframe::cook
