#include "ahead.h"

#include "tables.h"

#include <maul-rhi/device.h>

namespace rawframe::render_scene_gpu {

namespace {

mrhiAccess wholeOf(mrhiResourceId resource, mrhiAccessKind kind) noexcept {
    return mrhiAccess{
        .resource = resource,
        .kind = kind,
        .range = {
            .baseMip = 0, .mipCount = MRHI_REMAINING, .baseLayer = 0, .layerCount = MRHI_REMAINING, .aspect = {}}};
}

/// Three commands of 32 bytes a write, not parted between two chunks.
constexpr std::uint64_t kWriteBytes = 100;
/// Less than this left is not worth looking for what else is lacking.
constexpr std::uint64_t kLeast = 4096;

/// What the open frame has room for still, as the device counts it, but for
/// what its own last passes take: its picture's to the screen and to its
/// reader, and its times'.
struct Left {
    std::uint64_t resources = 0;
    std::uint64_t accesses = 0;
    std::uint64_t writes = 0;
    std::uint64_t stagedBytes = 0;
    bool pass = false;
};

Left leftOf(mrhiDevice* native) noexcept {
    mrhiDeviceBudgets most{};
    mrhiFrameUsage used{};
    if (mrhiDevice_GetBudgets(native, &most) != mrhi_success ||
        mrhiDevice_GetFrameUsage(native, &used) != mrhi_success) {
        return {};
    }
    constexpr std::uint64_t kSpare = 64;
    constexpr std::uint64_t kSpareBytes = std::uint64_t{64} << 10U;
    const auto kLeft = [](std::uint64_t all, std::uint64_t taken, std::uint64_t spare) {
        return all - std::min(all, taken + spare);
    };
    return {.resources = kLeft(most.frameResources, used.frameResourceCount, kSpare),
            // Each access is a barrier at the most.
            .accesses = kLeft(std::min(most.frameAccesses, most.frameBarriers), used.frameAccessCount, kSpare),
            .writes = kLeft(most.frameCommandBytes, used.frameCommandBytes, kSpareBytes) / kWriteBytes,
            .stagedBytes = kLeft(most.frameUploadBytes, used.frameUploadBytes, kSpareBytes),
            .pass = used.framePassCount + kSpare < most.framePasses};
}

} // namespace

void Ahead::makeRoom(std::size_t meshes, std::size_t textures) {
    if (meshes <= held_.store().places() && textures <= textures_->places()) {
        return;
    }
    std::vector<std::uint64_t> namedMeshes;
    std::vector<std::uint64_t> namedTextures;
    for (const View& kView : views_) {
        for (const render_scene::SceneNamed& kNamed : kView.frame->named) {
            namedMeshes.push_back(kNamed.mesh);
            if (kNamed.material < kView.frame->textures.size()) {
                kView.frame->textures[kNamed.material].forEach([&](const render_scene::SceneTexture& texture) {
                    namedTextures.push_back(texture.id);
                });
            }
        }
    }
    std::ranges::sort(namedMeshes);
    std::ranges::sort(namedTextures);
    held_.makeRoomAhead(meshes, namedMeshes, *statistics_);
    textures_->makeRoomAhead(textures, namedTextures);
}

std::vector<Ahead::Lacking> Ahead::lacking() {
    std::vector<Lacking> lacking;
    std::vector<std::uint64_t> meshes;
    std::vector<std::uint64_t> textures;
    for (const View& kView : views_) {
        for (const render_scene::SceneNamed& kNamed : kView.frame->named) {
            if (kNamed.seen) {
                continue;
            }
            const bool kMesh = !held_.holds(kNamed.mesh);
            if (kMesh) {
                meshes.push_back(kNamed.mesh);
            }
            const bool kTextures =
                *kView.sampled && lackedTextures(*kView.frame, kNamed, *textures_, [&](std::uint64_t id) {
                    textures.push_back(id);
                });
            if (kMesh || kTextures) {
                lacking.push_back({.view = &kView, .named = &kNamed});
            }
        }
    }
    std::ranges::stable_sort(lacking, std::ranges::greater{}, [](const Lacking& each) {
        return each.named->size;
    });
    for (std::vector<std::uint64_t>* ids : {&meshes, &textures}) {
        std::ranges::sort(*ids);
        const auto kTwice = std::ranges::unique(*ids);
        ids->erase(kTwice.begin(), kTwice.end());
    }
    if (!lacking.empty()) {
        makeRoom(meshes.size(), textures.size());
    }
    return lacking;
}

result::Status Ahead::declare(render::Frame& open) {
    pass_.reset();
    if (views_.empty() || most_ == 0) {
        return {};
    }
    share_ = open.uploads->share(this, most_);
    held_.begin(&*share_);
    textures_->begin(*share_);
    const std::vector<Lacking> kLacking = lacking();
    if (kLacking.empty()) {
        return {};
    }
    const Left kLeft = leftOf(native_);
    std::uint64_t joins = kLeft.pass ? std::min(kLeft.resources, kLeft.accesses) : 0;
    std::uint64_t writes = writesLeft_;
    for (const Lacking& kEach : kLacking) {
        if (joins <= kMeshBuffers || writes <= kStreams) {
            noRoom_ = true;
            break;
        }
        if (share_->left() < kLeast) {
            break;
        }
        noRoom_ = noRoom_ || (held_.store().places() == 0 && !held_.holds(kEach.named->mesh));
        if (const std::size_t kBuffers = held_.prepare(kEach.named->mesh, *kEach.view->meshes); kBuffers > 0) {
            joins -= kBuffers;
            writes -= kStreams;
            ++statistics_->uploadsAhead;
        }
        if (!*kEach.view->sampled) {
            continue;
        }
        lackedTextures(*kEach.view->frame, *kEach.named, *textures_, [&](std::uint64_t id) {
            noRoom_ = noRoom_ || textures_->places() == 0;
            if (joins == 0 || writes == 0) {
                return;
            }
            if (const std::size_t kWrites = textures_->prepare(id, (*kEach.view->sampled)(id)); kWrites > 0) {
                --joins;
                writes -= std::min<std::uint64_t>(writes, kWrites);
                ++statistics_->uploadsAhead;
            }
        });
    }
    // Where one cannot join, nothing is loaded ahead in this frame, and what
    // the others declared stands.
    std::vector<mrhiAccess> taken;
    std::vector<mrhiAccess> drawn;
    if (!held_.import(taken, drawn).has_value() || !textures_->import().has_value()) {
        return {};
    }
    for (const std::uint64_t kTexture : textures_->uploading()) {
        taken.push_back(wholeOf(resourceOf(kTexture), mrhi_accessCopyDestination));
    }
    if (taken.empty()) {
        return {};
    }
    mrhiPassDef def = mrhiDefaultPassDef();
    def.passClass = mrhi_passTransfer;
    def.accesses = taken.data();
    def.accessCount = static_cast<std::uint32_t>(taken.size());
    def.neverCull = true;
    if (mrhiPassId made{}; mrhiAddPass(native_, &def, &made) == mrhi_success) {
        pass_ = made;
    }
    return {};
}

result::Status Ahead::record(render::Frame& /*open*/) {
    const Left kLeft = leftOf(native_);
    writesLeft_ = kLeft.writes;
    if (!pass_.has_value()) {
        return {};
    }
    const render::UploadTakes kMeshes = held_.takes();
    const render::UploadTakes kTextures = textures_->takes();
    const bool kRoom =
        kMeshes.writes + kTextures.writes <= kLeft.writes && kMeshes.staged + kTextures.staged <= kLeft.stagedBytes;
    noRoom_ = noRoom_ || !kRoom;
    written_ = mrhiPass_Begin(native_, *pass_) == mrhi_success && kRoom && held_.write(*pass_).has_value() &&
               textures_->write(render::requestKey(pass_->index1, pass_->generation)).has_value();
    static_cast<void>(mrhiPass_End(native_, *pass_));
    return {};
}

void Ahead::ended(bool submitted) noexcept {
    const bool kThere = submitted && pass_.has_value() && written_;
    held_.ended(kThere, *statistics_);
    const render::TextureStatistics kBefore = textures_->statistics();
    textures_->ended(kThere);
    statistics_->texturesUploaded += textures_->statistics().texturesUploaded - kBefore.texturesUploaded;
    statistics_->textureBytes += textures_->statistics().uploadBytes - kBefore.uploadBytes;
    statistics_->framesNoRoomAhead += submitted && noRoom_ ? 1 : 0;
    pass_.reset();
    written_ = false;
    noRoom_ = false;
}

} // namespace rawframe::render_scene_gpu
