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
#include <numeric>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace rawframe::render_scene_gpu {

namespace {

/// Which of a program material's containers the build's driver reads, as
/// the engine's own are chosen (RAWFRAME_SHADER_SUFFIX): Vulkan's
/// and WebGPU's, Metal's, or Direct3D 12's.
constexpr std::size_t kContainer = RAWFRAME_PROGRAM_CONTAINER;
static_assert(kContainer < material::kProgramContainers);

constexpr std::array<std::string_view, kVariants> kLabels = {
    "rawframe.scene.program.lit",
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

/// The engine's own of another side than the fronts.
constexpr std::string_view kSidedLabel = "rawframe.scene.sided";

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

/// The shades of the shadows' passes, whose casters cull no face.
constexpr std::uint32_t kCasts = bitOf(Shade::Casting) | bitOf(Shade::CutCasting);

/// The faces a pipeline for `side` leaves out. The winding stays what it is:
/// the scene's shaders find a mirrored model's front themselves.
constexpr mrhiCullMode cullOf(std::size_t side) noexcept {
    return side == static_cast<std::size_t>(Side::Front)    ? mrhi_cullBack
           : side == static_cast<std::size_t>(Side::Turned) ? mrhi_cullFront
                                                            : mrhi_cullNone;
}

/// Where the variant `shade` is drawn with from `side` lies.
constexpr std::size_t placeOf(Shade shade, Side side, bool decaled, bool sampled) noexcept {
    const Side kSide = (bitOf(shade) & kCasts) != 0 ? Side::Both : side;
    return variantOf(shade, decaled, sampled) + (kVariants * static_cast<std::size_t>(kSide));
}

/// `shades` drawn from `side`, told to `shading`; whether any is new to it.
bool tell(ProgramShading& shading, Side side, std::uint32_t shades) noexcept {
    const std::array<std::uint32_t, kSides> kBefore = shading.shades;
    shading.shades.at(static_cast<std::size_t>(side)) |= shades & ~kCasts;
    shading.shades.at(static_cast<std::size_t>(Side::Both)) |= shades & kCasts;
    return shading.shades != kBefore;
}

/// Every shade a model of `kind` is drawn in, whatever a view's passes read,
/// and its shadow.
constexpr std::uint32_t shadesOf(Kind kind) noexcept {
    std::uint32_t shades = bitOf(castOf(kind));
    for (const auto& [kSurfaced, kBends] : {std::pair{false, false}, std::pair{true, false}, std::pair{true, true}}) {
        const Passes kPasses = passesOf(kind, kSurfaced, kBends);
        shades |= bitOf(kPasses.lit) | (kPasses.before.has_value() ? bitOf(*kPasses.before) : 0);
    }
    return shades;
}

/// Which of `shades` the engine's own draw for a model of `program`: the depth
/// of a whole surface that no code moves.
std::uint32_t leftOf(const material::ProgramMaterial& program, std::uint32_t shades) noexcept {
    return program.moves ? 0 : shades & bitOf(Shade::Depth);
}

/// Whether a pipeline that the last frame draws it with is asked for and not made:
/// of what only casts, its shadows', and `any` of whatever is asked for.
bool waits(const ProgramShading& shading, bool any) {
    for (std::size_t variant = 0; variant < shading.variants.size() && !shading.refused; ++variant) {
        const bool kDrawn = (bitOf(kShadeOf.at(variant % kVariants)) & kCasts) != 0
                                ? shading.casts || shading.turn == render::Turn::Now
                                : shading.turn == render::Turn::Now;
        if ((kDrawn || any) && shading.asked.at(variant) && !shading.variants.at(variant).ready) {
            return true;
        }
    }
    return false;
}

/// When a program is to be there, and whether a shadow is cast by it.
struct Wanted {
    render::Turn turn = render::Turn::Later;
    bool casts = false;
};

/// Of each of `frame`'s programs, by its place: those of what it draws, its mirror
/// too, and of its covers' and stands' `plants`, before those of a view to come.
std::vector<Wanted> wantedOf(const render_scene::SceneFrame& frame, const std::map<std::uint32_t, bool>& plants) {
    std::vector<Wanted> wanted(frame.programs.size());
    const auto kTake = [&wanted](std::uint32_t place, render::Turn turn) {
        if (place < wanted.size()) {
            wanted[place].turn = std::min(wanted[place].turn, turn);
        }
    };
    for (const render_scene::SceneNamed& kNamed : frame.named) {
        if (kNamed.why != render_scene::NamedFor::World) {
            kTake(kNamed.material, kNamed.why == render_scene::NamedFor::View ? render::Turn::Now : render::Turn::Soon);
        }
    }
    for (const auto& [kPlace, kStand] : plants) {
        kTake(kPlace, render::Turn::Now);
    }
    const render_scene::SceneFrame* const kMirrored = frame.mirror.has_value() ? frame.mirror->frame : nullptr;
    for (const render_scene::SceneFrame* const kSeen : {&frame, kMirrored}) {
        if (kSeen == nullptr) {
            continue;
        }
        for (const render_scene::SceneDraw& kDraw : kSeen->draws) {
            kTake(kDraw.material, render::Turn::Now);
        }
        for (const std::vector<render_scene::SceneDraw>* const kCasters :
             {&kSeen->shadows.casters, &kSeen->lightShadows.casters}) {
            for (const render_scene::SceneDraw& kCaster : *kCasters) {
                if (kCaster.material < wanted.size()) {
                    wanted[kCaster.material].casts = true;
                }
            }
        }
    }
    return wanted;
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

void Pipelines::askVariants(ProgramShading& shading,
                            const material::ProgramMaterial* program,
                            bool decaled,
                            bool sampled) {
    // The prepass's surfaces are wanted once a view wants them.
    const bool kSurfaced = asked_.at(static_cast<std::size_t>(Effect::Surfaces));
    const bool kReflecting = asked_.at(static_cast<std::size_t>(Effect::Reflections));
    const bool kMirrorSampled = asked_.at(static_cast<std::size_t>(Effect::MultisampledMirror));
    const std::array<mrhiGraphicsPipelineDef, 2> kSurfacing = surfacing(prepass_);
    for (std::size_t at = 0; at < shading.variants.size() && !shading.refused; ++at) {
        const std::size_t kSide = at / kVariants;
        const std::size_t variant = at % kVariants;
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
        if (shading.asked.at(at) || (shading.shades.at(kSide) & bitOf(kShadeOf.at(variant))) == 0 ||
            (kDecaled && !decaled) || (kMultisampled && !sampled) ||
            (!kLit && variant < 18 && kPrepass > 0 && !kSurfaced) ||
            (kMoving && program != nullptr && !program->moves) ||
            (kWater && program != nullptr && !program->reachesBehind) ||
            (kBent && (kMultisampled ? !kMirrorSampled : !kReflecting))) {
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
        const std::string_view kLabel = program != nullptr ? kLabels.at(variant) : kSidedLabel;
        if (program != nullptr) {
            def.shader = kCasting ? shading.shadowShader : shading.shader;
        }
        def.label = kLabel.data();
        def.labelLength = kLabel.size();
        def.cullMode = cullOf(kSide);
        // A surface to all that is drawn after it.
        def.depthWrite = def.depthWrite || kWater;
        if (kDecaled) {
            def = decaledOf(def, kLabel);
        }
        if (kMultisampled) {
            def.sampleCount = samples;
        }
        shading.asked.at(at) = true;
        if (const result::Status kAsked = ask(def, shading.variants.at(at)); !kAsked.has_value()) {
            shading.refused = true;
            shading.refusal = refusalOf(kAsked.error(), kLabel);
        }
    }
}

void Pipelines::tellLook(ProgramShading* shading, const material::ProgramMaterial* program, Look look) {
    const std::uint32_t kShades = shadesOf(look.kind);
    const bool kOwned = shading != nullptr && !shading->refused;
    if (kOwned) {
        static_cast<void>(tell(*shading, look.side, kShades));
    }
    // The engine's own first ones draw fronts and cast every shadow.
    if (look.side != Side::Front) {
        static_cast<void>(tell(sided, look.side, (kOwned ? leftOf(*program, kShades) : kShades) & ~kCasts));
    }
}

void Pipelines::wantSides(const Placed& placed, bool decaled, bool sampled) {
    for (const auto& [kKind, kRuns] : {std::pair{Kind::Whole, &placed.runs},
                                       std::pair{Kind::Cut, &placed.maskedRuns},
                                       std::pair{Kind::Water, &placed.waterRuns},
                                       std::pair{Kind::Glass, &placed.translucentRuns},
                                       std::pair{Kind::Glass, &placed.overSmokeRuns}}) {
        for (const Run& run : *kRuns) {
            const auto kHeld = programs.find(run.program);
            // Not held yet, it is told of by `wantPrograms`, which holds it.
            ProgramShading* const kOwn = kHeld != programs.end() ? &kHeld->second : nullptr;
            const std::array<std::uint32_t, kSides> kBefore =
                kOwn != nullptr ? kOwn->shades : std::array<std::uint32_t, kSides>{};
            tellLook(kOwn, run.program, {.kind = kKind, .side = run.side});
            if (kOwn != nullptr && kOwn->shades != kBefore) {
                askVariants(*kOwn, run.program, decaled, sampled);
                poll(*kOwn);
            }
        }
    }
    askVariants(sided, nullptr, decaled, sampled);
    poll(sided);
}

void Pipelines::poll(ProgramShading& shading) {
    for (std::size_t at = 0; at < shading.variants.size() && !shading.refused; ++at) {
        if (shading.asked.at(at) && !shading.variants.at(at).ready) {
            const auto kAnswered = answered({&shading.variants.at(at)});
            if (!kAnswered.has_value()) {
                shading.refused = true;
                shading.refusal = refusalOf(kAnswered.error(), kLabels.at(at % kVariants));
            }
        }
    }
}

bool Pipelines::wantPrograms(const render_scene::SceneFrame& frame, bool decaled, bool sampled) {
    const auto kBegan = std::chrono::steady_clock::now();
    const std::chrono::milliseconds kLongest = device->compilesWide() ? kLongestAskingCovered : kLongestAsking;
    bool full = false;
    bool all = true;
    // The materials of covers' and stands' plants, and whether of a stand's,
    // several of which may be drawn together.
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
    const auto kTellLooks =
        [&](std::uint32_t place, ProgramShading* shading, const material::ProgramMaterial* program) {
            tellLook(shading, program, lookOf(frame, place));
            if (const auto kPlants = plants.find(place); kPlants != plants.end()) {
                tellLook(shading, program, plantLookOf(frame, place));
                if (kPlants->second) {
                    tellLook(shading, program, plantLookOf(frame, place, true));
                }
            }
        };
    const std::vector<Wanted> kWanted = wantedOf(frame, plants);
    drawsNothing = frame.draws.empty() && plants.empty();
    std::vector<std::size_t> order(frame.programs.size());
    std::iota(order.begin(), order.end(), std::size_t{0});
    std::ranges::stable_sort(order, {}, [&kWanted](std::size_t place) {
        return kWanted[place].turn;
    });
    // Several materials may have one program: the first of its places that comes
    // is the earliest.
    std::set<const material::ProgramMaterial*> turned;
    for (const std::size_t place : order) {
        const std::shared_ptr<const material::ProgramMaterial>& kProgram = frame.programs[place];
        if (kProgram == nullptr) {
            kTellLooks(static_cast<std::uint32_t>(place), nullptr, nullptr);
            continue;
        }
        if (full && !programs.contains(kProgram.get())) {
            // The next frame asks for it: a picture waits for those it draws, and
            // for those whose shadow falls into it.
            all = all && !drawsNothing && kWanted[place].turn != render::Turn::Now && !kWanted[place].casts;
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
        if (turned.insert(kProgram.get()).second) {
            shading.turn = kWanted[place].turn;
            shading.casts = false;
            if (!shading.earliest.has_value() || shading.turn < *shading.earliest) {
                shading.earliest = shading.turn;
                if (device->builds() != nullptr) {
                    device->builds()->take(render::requestKey(shading.shader.index1, shading.shader.generation),
                                           shading.turn);
                }
            }
        }
        shading.casts = shading.casts || kWanted[place].casts;
        // Only those its models are drawn in: a shader takes long to compile,
        // and most of a program's are for models it never has.
        kTellLooks(static_cast<std::uint32_t>(place), &shading, kProgram.get());
        askVariants(shading, kProgram.get(), decaled, sampled);
        // Where each is compiled as it is asked for, all are: such a run's
        // pictures hold the same whatever a compiler took.
        full = full || (made && device->builds() != nullptr && std::chrono::steady_clock::now() - kBegan >= kLongest);
    }
    // Those of a material that changed meanwhile too, which nothing names now:
    // one never answered would be held, and waited for, for good.
    askVariants(sided, nullptr, decaled, sampled);
    poll(sided);
    for (auto& [program, shading] : programs) {
        poll(shading);
    }
    return all;
}

bool Pipelines::programsWaiting() const {
    return waits(sided, drawsNothing) || std::ranges::any_of(programs, [this](const auto& each) {
               return waits(each.second, drawsNothing);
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
    if (sided.refused && statistics.programRefusal.empty()) {
        statistics.programRefusal = sided.refusal;
    }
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

const Asked* Pipelines::programPipeline(
    const material::ProgramMaterial* program, Shade shade, Side side, bool decaled, bool sampled) const {
    const auto kAt = programs.find(program);
    if (kAt == programs.end() || kAt->second.refused) {
        return nullptr;
    }
    const Asked& kVariant = kAt->second.variants.at(placeOf(shade, side, decaled, sampled));
    return kVariant.ready ? &kVariant : nullptr;
}

const Asked* Pipelines::sidedPipeline(Shade shade, Side side, bool decaled, bool sampled) const {
    const Asked& kVariant = sided.variants.at(placeOf(shade, side, decaled, sampled));
    return side != Side::Front && kVariant.ready ? &kVariant : nullptr;
}

} // namespace rawframe::render_scene_gpu
