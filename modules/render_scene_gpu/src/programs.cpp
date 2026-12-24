// A material's own program's pipelines: the scene's
// containers linked with the material at cook time, the one the
// build's driver reads made a shader, and the engine's own models'
// pipelines that run its code made again with it as a frame first wants
// each: the lit ones, the prepass's that cut or leave surfaces, and, from
// the shadow's container, the masked casters'; and for a material
// that moves its vertices, the prepass's depth and the solid casters' too.

#include "generated/program_scene_digest.h"
#include "pipelines.h"
#include "rawframe/base/bits128.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <span>
#include <string>
#include <string_view>
#include <utility>

namespace rawframe::render_scene_gpu {

namespace {

/// Which of a program material's containers the build's driver reads, as
/// the engine's own are chosen (RAWFRAME_SHADER_SUFFIX): Vulkan's
/// and WebGPU's, Metal's, or Direct3D 12's.
constexpr std::size_t kContainer = RAWFRAME_PROGRAM_CONTAINER;
static_assert(kContainer < material::kProgramContainers);

constexpr std::array<std::string_view, 30> kLabels = {"rawframe.scene.program.lit",
                                                      "rawframe.scene.program.masked",
                                                      "rawframe.scene.program.glass",
                                                      "rawframe.scene.program.lit.decaled",
                                                      "rawframe.scene.program.masked.decaled",
                                                      "rawframe.scene.program.glass.decaled",
                                                      "rawframe.scene.program.lit.multisampled",
                                                      "rawframe.scene.program.masked.multisampled",
                                                      "rawframe.scene.program.glass.multisampled",
                                                      "rawframe.scene.program.lit.decaled.multisampled",
                                                      "rawframe.scene.program.masked.decaled.multisampled",
                                                      "rawframe.scene.program.glass.decaled.multisampled",
                                                      "rawframe.scene.program.depth.masked",
                                                      "rawframe.scene.program.depth.surfaces",
                                                      "rawframe.scene.program.depth.surfaces.masked",
                                                      "rawframe.scene.program.depth.masked.multisampled",
                                                      "rawframe.scene.program.depth.surfaces.multisampled",
                                                      "rawframe.scene.program.depth.surfaces.masked.multisampled",
                                                      "rawframe.scene.program.shadows.masked",
                                                      "rawframe.scene.program.depth",
                                                      "rawframe.scene.program.depth.multisampled",
                                                      "rawframe.scene.program.shadows",
                                                      "rawframe.scene.program.depth.surfaces.bent",
                                                      "rawframe.scene.program.depth.surfaces.bent.masked",
                                                      "rawframe.scene.program.depth.surfaces.bent.multisampled",
                                                      "rawframe.scene.program.depth.surfaces.bent.masked.multisampled",
                                                      "rawframe.scene.program.water",
                                                      "rawframe.scene.program.water.decaled",
                                                      "rawframe.scene.program.water.multisampled",
                                                      "rawframe.scene.program.water.decaled.multisampled"};

/// What the device said refusing a program's `part`: the error and what it
/// names, one line.
std::string refusalOf(const result::Error& error, std::string_view part) {
    std::string made = std::string{part} + ": " + std::string{error.description()};
    for (const auto& each : error.context()) {
        made += ", " + std::string{each.key} + " " + std::string{each.value};
    }
    return made;
}

std::string textOf(const base::Bits128& digest) {
    std::string text(base::kBits128HexDigits, '0');
    base::formatBits128Hex(digest, std::span<char, base::kBits128HexDigits>{text.data(), text.size()});
    return text;
}

} // namespace

base::Bits128 programScene() noexcept {
    static const base::Bits128 kDigest =
        base::parseBits128Hex({reinterpret_cast<const char*>(kProgramScene.data()), base::kBits128HexDigits}).value;
    return kDigest;
}

void Pipelines::wantPrograms(std::span<const std::shared_ptr<const material::ProgramMaterial>> named,
                             std::span<const std::uint64_t> ids,
                             bool decaled,
                             bool sampled,
                             std::size_t most) {
    for (std::size_t place = 0; place < named.size(); ++place) {
        const std::shared_ptr<const material::ProgramMaterial>& kProgram = named[place];
        if (kProgram == nullptr) {
            continue;
        }
        if (most == 0 && !programs.contains(kProgram.get())) {
            continue;
        }
        auto [at, made] = programs.try_emplace(kProgram.get());
        most -= made ? 1 : 0;
        ProgramShading& shading = at->second;
        if (made) {
            shading.program = kProgram;
            shading.material = place < ids.size() ? ids[place] : 0;
            // Linked with another scene's shaders, it would read this one's
            // blocks and slots as theirs: drawn wrong, or not at all.
            if (kProgram->scene != programScene()) {
                shading.refused = true;
                shading.refusal = "linked with the scene shaders " + textOf(kProgram->scene) + ", not this engine's " +
                                  textOf(programScene());
                continue;
            }
            const auto kBytesOf = [](const std::vector<std::byte>& bytes) {
                return std::span<const std::uint8_t>{reinterpret_cast<const std::uint8_t*>(bytes.data()), bytes.size()};
            };
            for (const auto& [kBytes, kInto] : {std::pair{&kProgram->containers, &shading.shader},
                                                std::pair{&kProgram->shadows, &shading.shadowShader}}) {
                if (const result::Status kMade = makeShader(kBytesOf(kBytes->at(kContainer)), *kInto);
                    !shading.refused && !kMade.has_value()) {
                    shading.refused = true;
                    shading.refusal = refusalOf(kMade.error(), kBytes == &kProgram->containers ? "scene" : "shadow");
                }
            }
        }
        if (const char* into = std::getenv("RF_PROGRAMS"); made && into != nullptr) {
            static std::FILE* const kInto = std::fopen(into, "w");
            std::fprintf(kInto,
                         "%u %u %016llx %zu %zu\n",
                         shading.shader.index1,
                         shading.shadowShader.index1,
                         static_cast<unsigned long long>(shading.material),
                         kProgram->containers.at(kContainer).size(),
                         kProgram->shadows.at(kContainer).size());
            std::fflush(kInto);
        }
        // The prepass's surfaces are wanted once a view wants them.
        const bool kSurfaced = asked_.at(static_cast<std::size_t>(Effect::Surfaces));
        const bool kReflecting = asked_.at(static_cast<std::size_t>(Effect::Reflections));
        const bool kMirrorSampled = asked_.at(static_cast<std::size_t>(Effect::MultisampledMirror));
        const std::array<mrhiGraphicsPipelineDef, 2> kSurfacing = surfacing(prepass_);
        for (std::size_t variant = 0; variant < shading.variants.size() && !shading.refused; ++variant) {
            // The lit twelve, the prepass's six, then the masked casters';
            // then a moving material's depth, two, and its solid casters';
            // then the surfaces with the bent normals, four; then the lit
            // ones of a thickness that reaches behind, four (`variantOf`).
            const bool kLit = variant < 12;
            const bool kCasting = variant == 18 || variant == 21;
            const bool kWater = variant >= 26;
            const bool kBent = variant >= 22 && !kWater;
            const bool kMoving = variant > 18 && !kBent && !kWater;
            const bool kDepth = variant == 19 || variant == 20;
            const std::size_t kPrepass = kLit || variant >= 18 ? 0 : (variant - 12) % 3;
            const bool kDecaled = kWater ? variant % 2 == 1 : kLit && (variant % 6) >= 3;
            const bool kMultisampled = kLit     ? variant >= 6
                                       : kWater ? variant >= 28
                                       : kDepth ? variant == 20
                                       : kBent  ? variant >= 24
                                                : !kCasting && variant >= 15;
            if (shading.asked.at(variant) || (kDecaled && !decaled) || (kMultisampled && !sampled) ||
                (!kLit && variant < 18 && kPrepass > 0 && !kSurfaced) || (kMoving && !kProgram->moves) ||
                (kWater && !kProgram->reachesBehind) || (kBent && (kMultisampled ? !kMirrorSampled : !kReflecting))) {
                continue;
            }
            mrhiGraphicsPipelineDef def = kLit            ? shading_.at(variant % 3)
                                          : kWater        ? shading_[0]
                                          : variant == 18 ? cutCasting_
                                          : variant == 21 ? casting_
                                          : kDepth        ? prepass_
                                          : kBent         ? bentOf(kSurfacing.at(variant % 2), kLabels.at(variant))
                                          : kPrepass == 0 ? cut_
                                                          : kSurfacing.at(kPrepass - 1);
            def.shader = kCasting ? shading.shadowShader : shading.shader;
            def.label = kLabels.at(variant).data();
            def.labelLength = kLabels.at(variant).size();
            // A surface to all that is drawn after it.
            def.depthWrite = def.depthWrite || kWater;
            if (kDecaled) {
                def = decaledOf(def, kLabels.at(variant));
            }
            if (kMultisampled) {
                def.sampleCount = samples;
            }
            shading.asked.at(variant) = true;
            if (const result::Status kAsked = ask(def, shading.variants.at(variant)); !kAsked.has_value()) {
                shading.refused = true;
                shading.refusal = refusalOf(kAsked.error(), kLabels.at(variant));
            }
        }
        for (std::size_t variant = 0; variant < shading.variants.size() && !shading.refused; ++variant) {
            if (shading.asked.at(variant) && !shading.variants.at(variant).ready) {
                const auto kAnswered = answered({&shading.variants.at(variant)});
                if (!kAnswered.has_value()) {
                    shading.refused = true;
                    shading.refusal = refusalOf(kAnswered.error(), kLabels.at(variant));
                }
            }
        }
    }
}

bool Pipelines::programsMade(std::span<const std::shared_ptr<const material::ProgramMaterial>> named) const {
    return !programsWaiting() && std::ranges::all_of(named, [this](const auto& each) {
        return each == nullptr || programs.contains(each.get());
    });
}

bool Pipelines::programsWaiting() const {
    return std::ranges::any_of(programs, [](const auto& each) {
        const ProgramShading& kShading = each.second;
        if (kShading.refused) {
            return false;
        }
        for (std::size_t variant = 0; variant < kShading.variants.size(); ++variant) {
            if (kShading.asked.at(variant) && !kShading.variants.at(variant).ready) {
                return true;
            }
        }
        return false;
    });
}

void Pipelines::forgetPrograms() {
    for (auto at = programs.begin(); at != programs.end();) {
        ProgramShading& shading = at->second;
        bool answered = true;
        for (std::size_t variant = 0; variant < shading.variants.size(); ++variant) {
            answered = answered && (!shading.asked.at(variant) || shading.variants.at(variant).ready);
        }
        // Only this map holds it: no material names it any more. A
        // pipeline still being made is not let go mid-making; a refused
        // program's others are never answered, and stay.
        if (shading.program.use_count() != 1 || !answered) {
            ++at;
            continue;
        }
        for (std::size_t variant = 0; variant < shading.variants.size(); ++variant) {
            if (shading.asked.at(variant)) {
                static_cast<void>(mrhiDestroyGraphicsPipeline(native, shading.variants.at(variant).pipeline));
            }
        }
        static_cast<void>(mrhiDestroyShader(native, shading.shader));
        static_cast<void>(mrhiDestroyShader(native, shading.shadowShader));
        at = programs.erase(at);
    }
}

void Pipelines::tellRefused(RendererStatistics& statistics) const {
    statistics.programsHeld = programs.size();
    statistics.programsRefused = 0;
    for (const auto& [kProgram, kShading] : programs) {
        if (kShading.refused) {
            ++statistics.programsRefused;
            if (statistics.programRefusal.empty()) {
                statistics.programRefusal = kShading.refusal;
            }
        }
    }
}

std::vector<RefusedProgram> Pipelines::refusedPrograms() {
    std::vector<RefusedProgram> refused;
    for (auto& [program, shading] : programs) {
        if (shading.refused && !shading.told) {
            shading.told = true;
            refused.push_back({.material = shading.material,
                               .reason = shading.refusal,
                               .scene = shading.program->scene != programScene() ? std::optional{shading.program->scene}
                                                                                 : std::nullopt});
        }
    }
    return refused;
}

const Asked*
Pipelines::programPipeline(const material::ProgramMaterial* program, Shade shade, bool decaled, bool sampled) const {
    const auto kAt = programs.find(program);
    if (kAt == programs.end() || kAt->second.refused) {
        return nullptr;
    }
    const Asked& kVariant = kAt->second.variants.at(variantOf(shade, decaled, sampled));
    return kVariant.ready ? &kVariant : nullptr;
}

} // namespace rawframe::render_scene_gpu
