#include "ahead.h"

#include "tables.h"

#include <array>
#include <limits>
#include <maul-rhi/device.h>
#include <set>
#include <tuple>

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

void Ahead::makeRoom(const Places& all, const Places& coming) {
    const auto kFits = [this](const Places& places) {
        return places.meshes <= held_.store().places() && places.textures <= textures_->places();
    };
    if (!kFits(all)) {
        // Of what no model names any more.
        std::vector<std::uint64_t> meshes;
        std::vector<std::uint64_t> textures;
        for (const View& kView : views_) {
            for (const render_scene::SceneNamed& kNamed : kView.frame->named) {
                meshes.push_back(kNamed.mesh);
                forTextures(kView, kNamed, [&textures](std::uint64_t id) {
                    textures.push_back(id);
                });
            }
        }
        std::ranges::sort(meshes);
        std::ranges::sort(textures);
        held_.makeRoomAhead(all.meshes, meshes, render::kFramesAtRest, *statistics_);
        textures_->makeRoomAhead(all.textures, textures, render::kFramesAtRest);
    }
    const bool kRefused = refusedIn_.has_value() && held_.store().frame() < *refusedIn_ + render::kFramesAtRest;
    if (!kFits(coming) && !kRefused) {
        // Of what is held for no view: what one draws was used in this frame.
        held_.makeRoomAhead(coming.meshes, comingMeshes_, 0, *statistics_);
        textures_->makeRoomAhead(coming.textures, comingTextures_, 0);
    }
}

std::vector<Ahead::Lacking> Ahead::lacking() {
    std::vector<Lacking> lacking;
    std::set<std::uint64_t> meshes;
    std::set<std::uint64_t> textures;
    std::set<std::uint64_t> coming;
    std::set<std::uint64_t> comingTextures;
    Places places;
    for (const View& kView : views_) {
        for (const std::uint64_t kRoom : kView.frame->comingRooms) {
            if (!*kView.sampled) {
                break;
            }
            places.textures +=
                comingTextures.insert(kRoom).second && textures_->couldHold(kRoom, (*kView.sampled)(kRoom));
            if (!textures_->holds(kRoom) && textures.insert(kRoom).second) {
                lacking.push_back({.view = &kView, .room = kRoom});
            }
        }
        for (const render_scene::SceneNamed& kNamed : kView.frame->named) {
            if (kNamed.why == render_scene::NamedFor::View) {
                continue;
            }
            if (kNamed.why == render_scene::NamedFor::Coming) {
                // What never can be held asks for no place: it would have
                // another let go in every frame.
                places.meshes += coming.insert(kNamed.mesh).second && held_.couldHold(kNamed.mesh, *kView.meshes);
                forTextures(kView, kNamed, [&](std::uint64_t id) {
                    places.textures += comingTextures.insert(id).second && *kView.sampled &&
                                       textures_->couldHold(id, (*kView.sampled)(id));
                });
            }
            const bool kMesh = !held_.holds(kNamed.mesh);
            if (kMesh) {
                meshes.insert(kNamed.mesh);
            }
            bool lacksTextures = false;
            forTextures(kView, kNamed, [&](std::uint64_t id) {
                if (*kView.sampled && !textures_->holds(id)) {
                    lacksTextures = true;
                    textures.insert(id);
                }
            });
            if (kMesh || lacksTextures) {
                lacking.push_back({.view = &kView, .named = &kNamed});
            }
        }
    }
    comingMeshes_.assign(coming.begin(), coming.end());
    comingTextures_.assign(comingTextures.begin(), comingTextures.end());
    // What a view to come would draw goes before the rest, its rooms' pictures
    // first: there are few, and each lights all that is in its room.
    std::ranges::stable_sort(lacking, std::ranges::greater{}, [](const Lacking& each) {
        return each.named == nullptr
                   ? std::tuple{true, render_scene::NamedFor::Coming, std::numeric_limits<float>::max()}
                   : std::tuple{false, each.named->why, each.named->size};
    });
    if (!lacking.empty()) {
        makeRoom({.meshes = meshes.size(), .textures = textures.size()}, places);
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
    const auto kBring = [&](const View& view, std::uint64_t id, bool coming) {
        if (textures_->holds(id)) {
            return;
        }
        noRoom_ = noRoom_ || textures_->places() == 0;
        if (joins == 0 || writes == 0) {
            return;
        }
        if (const std::size_t kWrites = textures_->prepare(id, (*view.sampled)(id)); kWrites > 0) {
            --joins;
            writes -= std::min<std::uint64_t>(writes, kWrites);
            ++statistics_->uploadsAhead;
            if (coming) {
                refusedIn_.reset();
            }
        } else if (coming && textures_->places() > 0 && textures_->couldHold(id, (*view.sampled)(id))) {
            refusedIn_ = held_.store().frame();
        }
    };
    for (const Lacking& kEach : kLacking) {
        if (joins <= kKept || writes <= kStreams) {
            noRoom_ = true;
            break;
        }
        if (share_->left() < kLeast) {
            break;
        }
        if (kEach.named == nullptr) {
            kBring(*kEach.view, kEach.room, true);
            continue;
        }
        const bool kComing = kEach.named->why == render_scene::NamedFor::Coming;
        noRoom_ = noRoom_ || (held_.store().places() == 0 && !held_.holds(kEach.named->mesh));
        if (const std::size_t kBuffers = held_.prepare(kEach.named->mesh, *kEach.view->meshes); kBuffers > 0) {
            joins -= kBuffers;
            writes -= kStreams;
            ++statistics_->uploadsAhead;
            if (kComing) {
                refusedIn_.reset();
            }
        } else if (kComing && held_.store().places() > 0 && held_.couldHold(kEach.named->mesh, *kEach.view->meshes)) {
            refusedIn_ = held_.store().frame();
        }
        if (!*kEach.view->sampled) {
            continue;
        }
        forTextures(*kEach.view, *kEach.named, [&](std::uint64_t id) {
            kBring(*kEach.view, id, kComing);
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
    // On a queue of its own, since no pass of this frame waits for it. A copy
    // some pass does wait for goes with the others: a card that hands work
    // from one queue to another stands still in between, and the first copy
    // of a frame would wait for the whole frame before.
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
