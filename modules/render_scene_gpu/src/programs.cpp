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
#include <map>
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

constexpr std::uint32_t bitOf(Shade shade) noexcept {
    return 1U << static_cast<std::uint32_t>(shade);
}

/// Which shade each variant is for: `variantOf` read backwards.
constexpr std::array<Shade, kLabels.size()> kShadeOf = [] {
    std::array<Shade, kLabels.size()> made{};
    for (std::uint32_t shade = 0; shade <= static_cast<std::uint32_t>(Shade::Water); ++shade) {
        for (const bool kDecaled : {false, true}) {
            for (const bool kMultisampled : {false, true}) {
                made.at(variantOf(static_cast<Shade>(shade), kDecaled, kMultisampled)) = static_cast<Shade>(shade);
            }
        }
    }
    return made;
}();

/// What a pass before the lit one draws of a whole surface.
constexpr std::uint32_t kBeside = bitOf(Shade::Depth) | bitOf(Shade::Surfaces) | bitOf(Shade::BentSurfaces);

/// The shades a surface is drawn in that nothing shows through, `cut` by its
/// coverage or whole, and its shadow.
constexpr std::uint32_t shadesOf(bool cut) noexcept {
    return cut ? bitOf(Shade::Masked) | bitOf(Shade::Cut) | bitOf(Shade::CutSurfaces) | bitOf(Shade::CutBentSurfaces) |
                     bitOf(Shade::CutCasting)
               : bitOf(Shade::Lit) | kBeside | bitOf(Shade::Casting);
}

/// The shades the models of `program` are drawn in, as `placeDraws` tells them
/// apart.
std::uint32_t shadesOf(const material::ProgramMaterial& program, bool cut) noexcept {
    if (program.blend != material::Blend::Translucent && !program.transmits) {
        return shadesOf(cut);
    }
    return bitOf(Shade::CutCasting) | (program.reachesBehind ? bitOf(Shade::Water) | kBeside : bitOf(Shade::Glass));
}

/// Whether a pipeline of it is asked for and not made.
bool waits(const ProgramShading& shading) {
    for (std::size_t variant = 0; variant < shading.variants.size() && !shading.refused; ++variant) {
        if (shading.asked.at(variant) && !shading.variants.at(variant).ready) {
            return true;
        }
    }
    return false;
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

bool Pipelines::wantPrograms(std::span<const render_scene::SceneMaterial> materials) {
    render_scene::SceneFrame named;
    for (const render_scene::SceneMaterial& kEach : materials) {
        named.materials.push_back(kEach.blob);
        named.programs.push_back(kEach.program);
        named.materialIds.push_back(kEach.id);
    }
    return wantPrograms(named, false, false);
}

bool Pipelines::wantPrograms(const render_scene::SceneFrame& frame, bool decaled, bool sampled) {
    const auto kBegan = std::chrono::steady_clock::now();
    const std::chrono::milliseconds kLongest = device->compilesWide() ? kLongestAskingCovered : kLongestAsking;
    bool full = false;
    bool all = true;
    // A cover's and a stand's plants are never seen through, and what several of
    // a stand's materials share is cut whatever each of them says.
    std::map<std::uint32_t, bool> plants;
    for (const render_scene::SceneCover& kCover : frame.covers) {
        for (const auto& [kNamed, kPlace] : kCover.materials) {
            plants.try_emplace(kPlace, false);
        }
    }
    for (const render_scene::SceneStand& kStand : frame.stands) {
        for (const auto& [kNamed, kPlace] : kStand.materials) {
            plants[kPlace] = true;
        }
    }
    for (std::size_t place = 0; place < frame.programs.size(); ++place) {
        const std::shared_ptr<const material::ProgramMaterial>& kProgram = frame.programs[place];
        if (kProgram == nullptr) {
            continue;
        }
        if (full && !programs.contains(kProgram.get())) {
            all = false;
            continue;
        }
        auto [at, made] = programs.try_emplace(kProgram.get());
        ProgramShading& shading = at->second;
        if (made) {
            shading.program = kProgram;
            shading.material = place < frame.materialIds.size() ? frame.materialIds[place] : 0;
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
        // Only those its models are drawn in: a shader takes long to compile,
        // and most of a program's are for models it never has.
        const bool kCut = place < frame.materials.size() && frame.materials[place][14] > 0;
        shading.shades |= shadesOf(*kProgram, kCut);
        if (const auto kPlants = plants.find(static_cast<std::uint32_t>(place)); kPlants != plants.end()) {
            shading.shades |= shadesOf(kCut) | (kPlants->second ? shadesOf(true) : 0);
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
            if (shading.asked.at(variant) || (shading.shades & bitOf(kShadeOf.at(variant))) == 0 ||
                (kDecaled && !decaled) || (kMultisampled && !sampled) ||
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
        // Where each is compiled as it is asked for, all are: such a run's
        // pictures hold the same whatever a compiler took.
        full = full || (made && device->builds() != nullptr && std::chrono::steady_clock::now() - kBegan >= kLongest);
    }
    // Those of a material that changed meanwhile too, which nothing names now:
    // one never answered would be held, and waited for, for good.
    for (auto& [program, shading] : programs) {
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
    return all;
}

bool Pipelines::programsWaiting() const {
    return std::ranges::any_of(programs, [](const auto& each) {
        return waits(each.second);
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
