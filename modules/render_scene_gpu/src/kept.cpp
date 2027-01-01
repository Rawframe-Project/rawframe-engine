#include "kept.h"

#include "pipelines.h"
#include "rawframe/base/laps.h"
#include "tables.h"

#include <algorithm>
#include <bit>
#include <utility>

namespace rawframe::render_scene_gpu {

std::vector<std::uint64_t> looksOf(const render_scene::SceneFrame& scene,
                                   const render::DeviceTextures& textures,
                                   const Pipelines& pipelines,
                                   std::uint64_t picture) {
    std::vector<std::uint64_t> looks;
    looks.reserve(scene.materials.size());
    for (std::size_t at = 0; at < scene.materials.size(); ++at) {
        std::uint64_t look = 0;
        for (const float kEach : scene.materials[at]) {
            look = mixed(look, std::bit_cast<std::uint32_t>(kEach));
        }
        const auto kSampled = [&](const render_scene::SceneTexture& texture) {
            // A place with none counts too, so that what is in one is not
            // taken for the same in another.
            look = mixed(look, texture.id);
            if (texture.id == 0) {
                return;
            }
            look = mixed(
                look, (static_cast<std::uint64_t>(texture.filter) << 8U) | static_cast<std::uint64_t>(texture.address));
            const std::shared_ptr<const texture::Texture> kImage = textures.image(texture.id);
            look = mixed(look, reinterpret_cast<std::uintptr_t>(kImage.get()));
            look = kImage == nullptr && textures.resource(texture.id) != 0 ? mixed(look, picture) : look;
        };
        if (at < scene.textures.size()) {
            const render_scene::SceneTextures& kTextures = scene.textures[at];
            for (const render_scene::SceneTexture* const kEach :
                 {&kTextures.base, &kTextures.packed, &kTextures.emission, &kTextures.normal}) {
                kSampled(*kEach);
            }
            std::ranges::for_each(kTextures.own, kSampled);
        }
        const material::ProgramMaterial* const kProgram =
            at < scene.programs.size() ? scene.programs[at].get() : nullptr;
        look = mixed(look, reinterpret_cast<std::uintptr_t>(kProgram));
        // One for each side a caster may be drawn from.
        for (const Side kSide : {Side::Front, Side::Turned, Side::Both}) {
            const bool kMade = kProgram != nullptr &&
                               pipelines.programPipeline(kProgram, Shade::CutCasting, kSide, false, false) != nullptr;
            look = mixed(look, kMade ? 1 : 0);
        }
        looks.push_back(look);
    }
    return looks;
}

KeptSquares::KeptSquares(mrhiDevice* native) noexcept : native_(native) {
}

KeptSquares::~KeptSquares() {
    destroy();
}

void KeptSquares::destroy() noexcept {
    // Maul RHI retires what a frame still uses once the frame is done.
    for (mrhiTextureId* const kEach : {&stillMap_, &shownMap_}) {
        if (native_ != nullptr && kEach->index1 != 0) {
            static_cast<void>(mrhiDestroyTexture(native_, *kEach));
        }
        *kEach = {};
    }
    side_ = 0;
    held_.clear();
}

void KeptSquares::plan(const render_scene::SceneLightShadows& shadows,
                       const std::map<std::uint64_t, const HeldMesh*>& usable,
                       std::span<const std::uint64_t> looks) {
    base::Lap lap;
    if (side_ != shadows.side) {
        held_.clear();
    }
    coming_.clear();
    anew_.clear();
    begun_.clear();
    std::uint64_t lastMesh = 0;
    std::uint64_t lastSource = 0;
    for (const render_scene::ShadowSlot& kSlot : shadows.slots) {
        Held now{.x = kSlot.x,
                 .y = kSlot.y,
                 .side = kSlot.side,
                 .still = kSlot.still,
                 .moved = kSlot.casterCount > kSlot.stillCount};
        for (const render_scene::SceneDraw& kDraw :
             std::span{shadows.casters}.subspan(kSlot.firstCaster, kSlot.stillCount)) {
            if (lastMesh != kDraw.mesh) {
                const auto kFound = usable.find(kDraw.mesh);
                lastMesh = kDraw.mesh;
                lastSource =
                    kFound != usable.end() ? reinterpret_cast<std::uintptr_t>(kFound->second->source.get()) : 0;
            }
            now.look = mixed(mixed(now.look, lastSource), kDraw.material < looks.size() ? looks[kDraw.material] : 0);
        }
        const auto kHad = std::ranges::find_if(held_, [&now](const Held& held) {
            return held.x == now.x && held.y == now.y && held.side == now.side;
        });
        const bool kSame = kHad != held_.end() && kHad->still == now.still && kHad->look == now.look;
        anew_.push_back(kSame ? 0 : 1);
        begun_.push_back(kSame && !kHad->moved && !now.moved ? 0 : 1);
        coming_.push_back(now);
    }
    lap.to("kept: squares planned", static_cast<double>(shadows.slots.size()));
}

void KeptSquares::drop() noexcept {
    held_.clear();
    coming_.clear();
    anew_.clear();
    begun_.clear();
}

std::span<const std::uint8_t> KeptSquares::anew() const noexcept {
    return anew_;
}

std::span<const std::uint8_t> KeptSquares::begun() const noexcept {
    return begun_;
}

bool KeptSquares::anyAnew() const noexcept {
    return std::ranges::contains(anew_, 1);
}

bool KeptSquares::anyBegun() const noexcept {
    return std::ranges::contains(begun_, 1);
}

bool KeptSquares::empty() const noexcept {
    return held_.empty();
}

result::Status KeptSquares::declare(std::uint32_t side) {
    if (side_ != side) {
        destroy();
        for (mrhiTextureId* const kEach : {&stillMap_, &shownMap_}) {
            mrhiTextureDef def = mrhiDefaultTextureDef();
            def.format = kShadowFormat;
            def.width = side;
            def.height = side;
            def.usage = mrhi_textureSampled | mrhi_textureRenderTarget;
            if (const mrhiResult kMade = mrhiCreateTexture(native_, &def, kEach); kMade != mrhi_success) {
                destroy();
                return failed("the lights' kept shadows could not be made", kMade);
            }
        }
        side_ = side;
    }
    still_ = {};
    for (const auto& [kWanted, kTexture, kInto] :
         {std::tuple{anyBegun(), stillMap_, &still_}, std::tuple{true, shownMap_, &shown_}}) {
        if (!kWanted) {
            continue;
        }
        if (const mrhiResult kImported = mrhiImportTexture(native_, kTexture, kInto); kImported != mrhi_success) {
            return failed("the lights' kept shadows could not join the frame", kImported);
        }
    }
    return {};
}

mrhiResourceId KeptSquares::still() const noexcept {
    return still_;
}

mrhiResourceId KeptSquares::shown() const noexcept {
    return shown_;
}

void KeptSquares::ended(bool submitted) noexcept {
    // A frame that was not may have been any part of the way.
    held_.clear();
    if (submitted) {
        std::swap(held_, coming_);
    }
    coming_.clear();
}

} // namespace rawframe::render_scene_gpu
