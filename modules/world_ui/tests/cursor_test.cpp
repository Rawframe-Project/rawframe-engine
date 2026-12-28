// rawframe.world_ui.cursor composed as a client composes it: the window's
// cursor is asked again only when what it shows changes, never while a
// texture is still being read; a texture that cannot be a cursor is told
// once while remembered; and of those, only the last sixteen are.

#include "rawframe/composition/composition.h"
#include "rawframe/content/store.h"
#include "rawframe/diagnostics/router.h"
#include "rawframe/diagnostics/sink.h"
#include "rawframe/game_content/game_content.h"
#include "rawframe/game_textures/game_textures.h"
#include "rawframe/test/test.h"
#include "rawframe/texture/texture.h"
#include "rawframe/view/cursor.h"
#include "rawframe/world_kest/cursor_doors.h"
#include "rawframe/world_kest/game_files.h"
#include "rawframe/world_ui/registrar.h"

#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#if RAWFRAME_THREADS
#include <thread>
#endif

using namespace rawframe;

namespace {

/// The cursor's own texture, 2 by 2, and seventeen too wide to be a cursor.
constexpr std::uint64_t kArrow = 0xa1;
constexpr std::uint64_t kFirstWide = 0xb0;
constexpr std::size_t kWide = 17;

std::vector<std::byte> cooked(std::uint32_t width, std::uint32_t height) {
    texture::Texture made{.format = texture::Format::Rgba8Srgb};
    made.levels.push_back(
        texture::Level{.width = width,
                       .height = height,
                       .bytes = std::vector<std::byte>(std::size_t{width} * height * 4, std::byte{9})});
    return *texture::encode(made);
}

std::string hex32(std::uint64_t low) {
    std::array<char, 33> text{};
    std::snprintf(text.data(), text.size(), "%016llx%016llx", 0ULL, static_cast<unsigned long long>(low));
    return text.data();
}

/// A client's cooked content: the textures, held in memory, each the
/// resource its sidecar names.
class Content final : public game_content::GameContent {
public:
    Content() {
        RAWFRAME_EXPECT(io_.admitOwner(execution::OwnerId{1}, {.maximumPendingTasks = 64}).has_value());
        std::vector<std::pair<std::string, std::vector<std::byte>>> held;
        std::vector<content::ManifestEntry> entries;
        const auto kAdd = [&](std::uint64_t resource, std::vector<std::byte> bytes) {
            const std::string kLocator = hex32(resource);
            entries.push_back(content::ManifestEntry{
                .id = content::ResourceId{base::Bits128{.high = 0, .low = resource}},
                .type = content::ResourceTypeId{texture::kTextureType},
                .representation = *content::RepresentationId::parse(texture::kTextureRepresentation),
                .byteLength = bytes.size(),
                .digest = content::ContentDigest::of(bytes),
                .locator = kLocator});
            held.emplace_back(kLocator, std::move(bytes));
        };
        kAdd(kArrow, cooked(2, 2));
        for (std::size_t wide = 0; wide < kWide; ++wide) {
            kAdd(kFirstWide + wide, cooked(129, 1));
        }
        std::vector<content::ContentSource> sources;
        sources.push_back(std::move(*content::ContentSource::memory(std::move(held))));
        store_ =
            std::move(*content::ContentStore::create(io_, execution::OwnerId{1}, root_, clock_, std::move(sources)));
        const std::vector<content::BoundManifest> kManifests = {{.entries = std::move(entries), .source = 0}};
        store_->publish(*content::ContentCatalog::build(kManifests, game_textures::textureRepresentations(), 1, 1));
    }
    ~Content() override {
        store_.reset();
        io_.stop();
    }
    Content(const Content&) = delete;
    Content& operator=(const Content&) = delete;

    content::ContentStore& store() noexcept override {
        return *store_;
    }
    bool held() const noexcept override {
        return true;
    }
    bool followed() const noexcept override {
        return false;
    }
    result::Status admit(std::span<const content::AdmittedRepresentation> /*representations*/) override {
        return {};
    }
    const std::optional<base::Sha256Digest>& compositionId() const noexcept override {
        return compositionId_;
    }
    const game_content::ComposedBuild* composedGame() const noexcept override {
        return nullptr;
    }
    std::span<const game_content::ComposedBuild> composedMods() const noexcept override {
        return {};
    }

    /// Runs the store's reads on this thread, where there are no workers.
    bool runOne() noexcept {
        return io_.runOne();
    }

private:
    execution::ManualClock clock_;
    execution::CancellationScope root_{clock_};
    execution::Executor io_{execution::ExecutorSettings{.kind = execution::ExecutorKind::BlockingIo, .workers = 1}};
    std::unique_ptr<content::ContentStore> store_;
    std::optional<base::Sha256Digest> compositionId_;
};

/// A game declaring the textures, each by a sidecar naming its resource.
world_kest::GameFiles game() {
    std::vector<std::pair<std::string, std::string>> held;
    std::string description = "program shown.kest\n";
    const auto kDeclare = [&](std::uint64_t id, std::uint64_t resource) {
        const std::string kImage = "t" + std::to_string(id) + ".png";
        std::array<char, 17> name{};
        std::snprintf(name.data(), name.size(), "%016llx", static_cast<unsigned long long>(id));
        description += "texture " + std::string{name.data()} + " " + kImage + "\n";
        held.emplace_back(kImage + ".rfmeta",
                          "{\n  \"schema\": 1,\n  \"resourceId\": \"" + hex32(resource) +
                              "\",\n  \"importer\": \"rawframe.texture\"\n}\n");
    };
    kDeclare(kArrow, kArrow);
    for (std::size_t wide = 0; wide < kWide; ++wide) {
        kDeclare(kFirstWide + wide, kFirstWide + wide);
    }
    held.emplace_back("shown.kest", "module shown\n");
    held.emplace_back("shown.game", std::move(description));
    auto files = world_kest::GameFiles::fromHeld("shown.game", std::move(held));
    RAWFRAME_EXPECT(files.has_value());
    return files.has_value() ? std::move(*files) : world_kest::GameFiles{};
}

/// The refusals told, by texture.
class Refusals final : public diagnostics::Sink {
public:
    void accept(const diagnostics::Record& record) noexcept override {
        if (record.identity.code == "cursor_image_refused") {
            ++told;
        }
    }
    std::size_t told = 0;
};

} // namespace

RAWFRAME_TEST(TheCursorIsAskedOnlyForWhatChangesAndARefusalIsToldOnceWhileRemembered) {
    Refusals refusals;
    std::array<diagnostics::Sink*, 1> sinks{&refusals};
    diagnostics::Router router{diagnostics::RouterSettings{.minimumSeverity = diagnostics::Severity::Debug}, sinks};
    Content content;
    world_kest::GameFiles files = game();
    world_kest::PresentedCursor asked;
    view::Cursor window;

    const std::array<composition::RegistrarEntry, 1> kRegistrars = {
        composition::RegistrarEntry{"world_ui", &world_ui::registerParticipants, world_ui::kScopes}};
    constexpr std::array<std::string_view, 4> kLentNames = {world_kest::kPresentedCursor.name,
                                                            view::kCursor.name,
                                                            world_kest::kGameFiles.name,
                                                            game_content::kGameContent.name};
    std::vector<composition::Problem> problems;
    auto plan = composition::compose(
        composition::CompositionRequest{.registrars = kRegistrars,
                                        .lent = kLentNames,
                                        .shutdownBudget = execution::MonotonicDuration::fromSeconds(1)},
        problems);
    RAWFRAME_EXPECT(plan.has_value() && problems.empty());
    if (!plan.has_value()) {
        return;
    }
    execution::ManualClock clock;
    execution::CancellationScope root{clock};
    execution::Executor cpu{execution::ExecutorSettings{.kind = execution::ExecutorKind::Cpu, .workers = 1}};
    execution::Executor io{execution::ExecutorSettings{.kind = execution::ExecutorKind::BlockingIo, .workers = 1}};
    const std::array<composition::LentCapability, 4> kLent = {
        composition::LentCapability{world_kest::kPresentedCursor.name, composition::provideAs(asked)},
        composition::LentCapability{view::kCursor.name, composition::provideAs(window)},
        composition::LentCapability{world_kest::kGameFiles.name, composition::provideAs(files)},
        composition::LentCapability{game_content::kGameContent.name,
                                    composition::provideAs<game_content::GameContent>(content)}};
    composition::Composition composition{*plan,
                                         composition::HostServices{.clock = &clock,
                                                                   .scope = &root,
                                                                   .cpu = &cpu,
                                                                   .blockingIo = &io,
                                                                   .emitter = router.emitter(),
                                                                   .lent = kLent}};
    RAWFRAME_EXPECT(composition.start().has_value());
    std::uint64_t iteration = 0;
    const auto kFrame = [&] {
        composition.runHostPhase(composition::HostPhase::PresentationExtract,
                                 composition::HostFrame{.iteration = ++iteration});
    };
    const auto kAsk = [&](std::uint64_t texture) {
        asked.texture = texture;
        ++asked.revision;
        kFrame();
    };
    // Frames until `done` holds, the texture's read let finish between
    // them, within ten seconds.
    const auto kSettle = [&](auto done) {
        const auto kDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        while (!done() && std::chrono::steady_clock::now() < kDeadline) {
#if RAWFRAME_THREADS
            std::this_thread::yield();
#else
            while (content.runOne() || cpu.runOne()) {
            }
#endif
            kFrame();
        }
        return done();
    };

    // Asked for its image, the window is not asked again while the texture
    // is read, however many frames that takes, and once when it shows.
    kAsk(kArrow);
    RAWFRAME_EXPECT(window.revision == 0 && window.images.empty());
    RAWFRAME_EXPECT(kSettle([&] {
        return !window.images.empty();
    }));
    RAWFRAME_EXPECT(window.revision == 1 && window.images.size() == 1 && window.images[0].width == 2);
    // Asked the same again, the window is not.
    kAsk(kArrow);
    RAWFRAME_EXPECT(window.revision == 1);

    // Seventeen textures too wide to be a cursor: each told once, however
    // often it is asked for, and the window asked only when the first lets
    // go of the image it showed.
    for (std::size_t wide = 0; wide < kWide; ++wide) {
        const std::size_t kBefore = refusals.told;
        kAsk(kFirstWide + wide);
        RAWFRAME_EXPECT(kSettle([&] {
            return refusals.told == kBefore + 1;
        }));
        kAsk(kFirstWide + wide);
        kAsk(kFirstWide + wide);
        RAWFRAME_EXPECT(refusals.told == kBefore + 1);
    }
    RAWFRAME_EXPECT(refusals.told == kWide && window.revision == 2 && window.images.empty());
    // Sixteen are remembered: the first, forgotten, is told again, and the
    // last is not.
    kAsk(kFirstWide);
    RAWFRAME_EXPECT(refusals.told == kWide + 1);
    kAsk(kFirstWide + kWide - 1);
    RAWFRAME_EXPECT(refusals.told == kWide + 1 && window.revision == 2);

    composition.stop();
    cpu.stop();
    io.stop();
}
