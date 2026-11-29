#include "cursor.h"

#include "rawframe/composition/composition.h"
#include "rawframe/game_content/game_content.h"
#include "rawframe/game_textures/asked.h"
#include "rawframe/game_textures/game_textures.h"
#include "rawframe/graph/graph.h"
#include "rawframe/texture/texture.h"
#include "rawframe/view/cursor.h"
#include "rawframe/world_kest/cursor_doors.h"
#include "rawframe/world_kest/game_files.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace rawframe::world_ui {

namespace {

using diagnostics::EventIdentity;

constexpr EventIdentity kCursorUnshown{"world_ui", "cursor_image_refused"};
constexpr EventIdentity kCursorSummary{"world_ui", "cursor_summary"};
/// The decoded levels a cursor's texture may hold.
constexpr std::uint64_t kCursorBudgetBytes = std::uint64_t{1} << 20U;
/// The largest side a cursor's image has, as the window takes it.
constexpr std::uint32_t kMostCursorSide = 128;
/// The refused textures remembered, each told once while remembered.
constexpr std::size_t kMostRefused = 16;
constexpr std::string_view kMaybe[] = {world_kest::kPresentedCursor.name,
                                       view::kCursor.name,
                                       world_kest::kGameFiles.name,
                                       game_content::kGameContent.name};
constexpr std::uint32_t kServer = composition::only(composition::TargetRole::DedicatedServer);

/// Carries what the first player's present systems ask of the cursor to
/// the window's cursor, each frame it changes, reading an image from the
/// game's textures.
class CursorParticipant final : public composition::Participant {
public:
    result::Status load(composition::ParticipantContext& context) {
        if (!context.has(world_kest::kPresentedCursor.name) || !context.has(view::kCursor.name)) {
            return {};
        }
        RAWFRAME_TRY_ASSIGN(asked_, context.capability(world_kest::kPresentedCursor));
        RAWFRAME_TRY_ASSIGN(window_, context.capability(view::kCursor));
        std::optional<game_textures::TextureReading> reading;
        std::vector<world_kest::GameTextureResource> declared;
        if (context.has(world_kest::kGameFiles.name)) {
            RAWFRAME_TRY_ASSIGN(const world_kest::GameFiles* files, context.capability(world_kest::kGameFiles));
            declared = files->textures();
        }
        if (context.has(game_content::kGameContent.name) && context.cpuExecutor() != nullptr) {
            RAWFRAME_TRY_ASSIGN(game_content::GameContent * content, context.capability(game_content::kGameContent));
            if (content->held()) {
                RAWFRAME_TRY(content->admit(game_textures::textureRepresentations()));
                reading = game_textures::TextureReading{.store = &content->store(),
                                                        .cpu = context.cpuExecutor(),
                                                        .owner = context.owner(),
                                                        .scope = &context.scope(),
                                                        .clock = &context.clock()};
            }
        }
        textures_ = game_textures::AskedTextures{reading, std::move(declared), kCursorBudgetBytes};
        return {};
    }

    result::Status start(composition::ParticipantContext& context) noexcept override {
        emitter_ = context.emitter();
        return {};
    }

    void runHostPhase(composition::HostPhase /*phase*/, const composition::HostFrame& /*frame*/) noexcept override {
        if (asked_ == nullptr) {
            return;
        }
        ++tick_;
        for (const auto& [kId, kError] : textures_.update(tick_)) {
            refused(kId, kError.description());
        }
        if (asked_->revision == seen_ && !waiting_) {
            return;
        }
        seen_ = asked_->revision;
        waiting_ = false;
        view::Cursor& window = *window_;
        // The window is asked again only for what changes in it.
        bool changed = false;
        if (const auto kMode = static_cast<view::CursorMode>(asked_->mode); window.mode != kMode) {
            window.mode = kMode;
            changed = true;
        }
        if (asked_->texture == 0) {
            const auto kShape = static_cast<view::CursorShape>(asked_->shape);
            if (window.shape != kShape || !window.images.empty()) {
                window.shape = kShape;
                window.images.clear();
                changed = true;
            }
        } else {
            changed = image(window) || changed;
        }
        if (changed) {
            ++window.revision;
            ++changes_;
        }
    }

    void stop() noexcept override {
        if (asked_ == nullptr || changes_ == 0) {
            return;
        }
        emitter_.log(diagnostics::Severity::Info,
                     kCursorSummary,
                     "what the window's cursor was asked",
                     {diagnostics::field("changes", changes_),
                      diagnostics::field("images", images_),
                      diagnostics::field("imagesRefused", imagesRefused_)});
    }

private:
    /// Puts the asked texture into `window` as its image, or, while it is
    /// being read, keeps what it shows and looks again next frame. A
    /// texture that cannot be a cursor leaves the shape. True when what
    /// `window` shows changed.
    bool image(view::Cursor& window) {
        const std::uint64_t kId = asked_->texture;
        if (const std::optional<result::Error> kNone = textures_.ask(kId)) {
            refused(kId, kNone->description());
            return shape(window);
        }
        const std::shared_ptr<const texture::Texture> kTexture = textures_.texture(kId, tick_);
        if (kTexture == nullptr) {
            // Read on the CPU executor: looked at each frame until it is.
            waiting_ = !failed(kId);
            return false;
        }
        const texture::Level& kBase = kTexture->levels.front();
        if ((kTexture->format != texture::Format::Rgba8 && kTexture->format != texture::Format::Rgba8Srgb) ||
            kTexture->faces != 1 || kTexture->depth != 1) {
            refused(kId,
                    "a cursor is a texture of 8-bit RGBA texels: import it with \"exact\": true, or the cook "
                    "compresses it to BC7");
        } else if (kBase.width > kMostCursorSide || kBase.height > kMostCursorSide) {
            refused(kId, "a cursor is at most 128 texels a side");
        } else if (asked_->hotspotX >= kBase.width || asked_->hotspotY >= kBase.height) {
            refused(kId, "a cursor's hotspot is inside its image");
        } else {
            view::CursorImage made{.width = kBase.width, .height = kBase.height};
            made.pixels.resize(kBase.bytes.size());
            for (std::size_t at = 0; at < kBase.bytes.size(); ++at) {
                made.pixels[at] = static_cast<std::uint8_t>(kBase.bytes[at]);
            }
            // The same image at the same hotspot asks the window nothing.
            if (window.images.size() == 1 && window.images[0].width == made.width &&
                window.images[0].height == made.height && window.images[0].pixels == made.pixels &&
                window.hotspotX == asked_->hotspotX && window.hotspotY == asked_->hotspotY) {
                return false;
            }
            window.images.assign(1, std::move(made));
            window.hotspotX = asked_->hotspotX;
            window.hotspotY = asked_->hotspotY;
            ++images_;
            return true;
        }
        return shape(window);
    }

    /// Lets go of the image `window` shows, for its shape; true when it
    /// showed one.
    static bool shape(view::Cursor& window) {
        const bool kShowed = !window.images.empty();
        window.images.clear();
        return kShowed;
    }

    /// Whether reading `id` failed: it is never ready.
    [[nodiscard]] bool failed(std::uint64_t id) const {
        for (const std::uint64_t kFailed : failed_) {
            if (kFailed == id) {
                return true;
            }
        }
        return false;
    }

    /// Tells once that `id` cannot be a cursor, while it is remembered.
    void refused(std::uint64_t id, std::string_view why) {
        if (failed(id)) {
            return;
        }
        ++imagesRefused_;
        if (failed_.size() == kMostRefused) {
            failed_.erase(failed_.begin());
        }
        failed_.push_back(id);
        emitter_.log(
            diagnostics::Severity::Warning,
            kCursorUnshown,
            "a cursor image could not be shown: the cursor keeps its shape",
            {diagnostics::field("texture", graph::nodeIdText(id)), diagnostics::field("reason", std::string{why})});
    }

    world_kest::PresentedCursor* asked_ = nullptr;
    view::Cursor* window_ = nullptr;
    game_textures::AskedTextures textures_{std::nullopt, {}, 0};
    std::vector<std::uint64_t> failed_;
    std::uint64_t tick_ = 0;
    std::uint64_t seen_ = 0;
    bool waiting_ = false;
    std::uint64_t changes_ = 0;
    std::uint64_t images_ = 0;
    std::uint64_t imagesRefused_ = 0;
    diagnostics::Emitter emitter_;
};

result::Result<composition::ParticipantOwner> make(composition::ParticipantContext& context) noexcept {
    auto participant = std::make_unique<CursorParticipant>();
    RAWFRAME_TRY(participant->load(context));
    return composition::ParticipantOwner{participant.release()};
}

} // namespace

void registerCursor(composition::ParticipantRegistrar& registrar) noexcept {
    registrar.submit(composition::ParticipantDeclaration{
        .identity = "rawframe.world_ui.cursor",
        .factory = &make,
        .scope = composition::LifetimeScope::World,
        .optionalCapabilities = kMaybe,
        .eligibility = {.roles = ~kServer},
        // A cursor's image is decoded on the CPU executor.
        .executor = {.cpu = true, .quota = {.maximumPendingTasks = 4}},
        // Stopping only says what the cursor was asked.
        .lifecycle = {.stopBudget = execution::MonotonicDuration::fromMilliseconds(10)},
        .observabilityIdentity = "world_ui.cursor",
        .budgetOwner = "ui",
        .hostPhases = composition::hostPhaseBit(composition::HostPhase::PresentationExtract),
    });
}

} // namespace rawframe::world_ui
