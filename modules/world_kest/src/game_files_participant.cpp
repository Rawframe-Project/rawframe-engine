#include "game_files_participant.h"

#include "rawframe/composition/composition.h"
#include "rawframe/game_content/game_content.h"
#include "rawframe/world_kest/errors.h"
#include "rawframe/world_kest/game_files.h"

#include <memory>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace rawframe::world_kest {

namespace {

constexpr diagnostics::EventIdentity kGameFault{"world_kest", "game_fault"};

/// The faults of a description past the one it is refused by, which the Host
/// tells.
void tell(diagnostics::Emitter emitter, std::span<const result::Error> faults) {
    for (const result::Error& fault : faults) {
        std::string context;
        for (const result::ContextField& each : fault.context()) {
            context += (context.empty() ? "" : "; ") + std::string{each.key} + ": " + std::string{each.value};
        }
        emitter.log(diagnostics::Severity::Error,
                    kGameFault,
                    fault.description(),
                    {diagnostics::field("context", std::string_view{context})});
    }
}

constexpr std::string_view kProvides[] = {kGameFiles.name};
constexpr std::string_view kMaybe[] = {game_content::kGameContent.name, kLoadingPlace.name};

class GameFilesParticipant final : public composition::Participant {
public:
    composition::CapabilityObject provide(std::string_view capability) noexcept override {
        if (capability == kGameFiles.name) {
            return composition::provideAs<GameFiles>(files);
        }
        return {};
    }

    GameFiles files;
};

result::Result<composition::ParticipantOwner> make(composition::ParticipantContext& context,
                                                   MeshReading reading) noexcept {
    auto participant = std::make_unique<GameFilesParticipant>();
    const execution::Helpers kHelpers{
        .executor = context.cpuExecutor(), .owner = context.owner(), .scope = &context.scope()};
    LoadingPlace* loading = nullptr;
    if (context.has(kLoadingPlace.name)) {
        RAWFRAME_TRY_ASSIGN(loading, context.capability(kLoadingPlace));
    }
    const auto kPath = context.configuration().path("kest.game");
    const auto kResource = context.configuration().text("kest.game_resource");
    if (kPath && kResource) {
        return result::fail(result::ErrorClass::InvalidArgument,
                            kWorldKestDomain,
                            code(WorldKestError::UnknownName),
                            "a game is named by kest.game or kest.game_resource, not both");
    }
    // From files there is no picture, since their images are not cooked: said
    // before they are read, so that the engine's own bar does not wait for it.
    if (loading != nullptr && !kResource) {
        loading->answer(nullptr);
    }
    if (kPath) {
        game_content::GameContent* content = nullptr;
        if (context.has(game_content::kGameContent.name)) {
            RAWFRAME_TRY_ASSIGN(content, context.capability(game_content::kGameContent));
        }
        std::vector<result::Error> faults;
        const auto kTaken = [&](result::Result<GameFiles> files) -> result::Status {
            tell(context.emitter(), faults);
            RAWFRAME_TRY_ASSIGN(participant->files, std::move(files));
            return {};
        };
        // From the files the host holds when it holds some: the
        // description's directory's files.
        if (const composition::HeldFiles* held = context.heldFiles()) {
            const std::string_view kHeld = *kPath;
            const std::size_t kSlash = kHeld.rfind('/');
            const std::string_view kDirectory = kSlash == std::string_view::npos ? "" : kHeld.substr(0, kSlash);
            std::vector<std::pair<std::string, std::string>> files;
            for (auto& [path, bytes] : held->under(kDirectory)) {
                files.emplace_back(std::move(path),
                                   std::string{reinterpret_cast<const char*>(bytes.data()), bytes.size()});
            }
            const std::string_view kName = kSlash == std::string_view::npos ? kHeld : kHeld.substr(kSlash + 1);
            RAWFRAME_TRY(kTaken(GameFiles::fromHeld(kName, std::move(files), content, kHelpers, reading, &faults)));
        } else {
#if RAWFRAME_FILE_SYSTEM
            if (result::Status read =
                    kTaken(GameFiles::fromDirectory(std::string{*kPath}, content, reading, kHelpers, &faults));
                !read.has_value()) {
                return std::unexpected<result::Error>{std::move(read).error().withPath("kest.game", *kPath)};
            }
#else
            return result::fail(result::ErrorClass::FailedPrecondition,
                                kWorldKestDomain,
                                code(WorldKestError::UnreadableFile),
                                "kest.game names a file, and there are none here; name kest.game_resource or hold it");
#endif
        }
    } else if (kResource) {
        const base::Bits128Parse kId = base::parseBits128Hex(*kResource);
        if (!kId.parsed || kId.value == base::Bits128{} || !context.has(game_content::kGameContent.name)) {
            return result::fail(result::ErrorClass::InvalidArgument,
                                kWorldKestDomain,
                                code(WorldKestError::UnknownName),
                                "kest.game_resource is a resource identity of the Runtime's content");
        }
        RAWFRAME_TRY_ASSIGN(game_content::GameContent * content, context.capability(game_content::kGameContent));
        RAWFRAME_TRY_ASSIGN(
            participant->files,
            GameFiles::fromContent(*content, content::ResourceId{kId.value}, kHelpers, loading, reading));
    }
    // An editor's preview hides a layer, which its client sees only
    // replicated; its server is told the same, so both agree.
    RAWFRAME_TRY_ASSIGN(const bool kLayers, context.configuration().truth("kest.replicate_layers", false));
    if (kLayers) {
        participant->files.replicateLayers();
    }
    return composition::ParticipantOwner{participant.release()};
}

result::Result<composition::ParticipantOwner> makeGameFiles(composition::ParticipantContext& context) noexcept {
    return make(context, MeshReading::Cooked);
}

result::Result<composition::ParticipantOwner> makeServerGameFiles(composition::ParticipantContext& context) noexcept {
    return make(context, MeshReading::Solid);
}

constexpr std::uint32_t kServer = composition::only(composition::TargetRole::DedicatedServer);

} // namespace

void registerGameFiles(composition::ParticipantRegistrar& registrar) noexcept {
    // One or the other, by the role the composition is for: a dedicated
    // server draws nothing, and holds no mesh for it.
    registrar.submit(composition::ParticipantDeclaration{
        .identity = "rawframe.world_kest.game_files",
        .factory = &makeGameFiles,
        .scope = composition::LifetimeScope::Runtime,
        .providedCapabilities = kProvides,
        .optionalCapabilities = kMaybe,
        .eligibility = {.roles = ~kServer},
        .executor = {.cpu = true, .quota = {.maximumPendingTasks = 64}},
        .lifecycle = {.stopBudget = execution::MonotonicDuration::fromMilliseconds(10)},
        .observabilityIdentity = "world_kest.game_files",
        .budgetOwner = "world",
    });
    registrar.submit(composition::ParticipantDeclaration{
        .identity = "rawframe.world_kest.server_game_files",
        .factory = &makeServerGameFiles,
        .scope = composition::LifetimeScope::Runtime,
        .providedCapabilities = kProvides,
        .optionalCapabilities = kMaybe,
        .eligibility = {.roles = kServer},
        .executor = {.cpu = true, .quota = {.maximumPendingTasks = 64}},
        // A large game's solid shapes are a hundred megabytes.
        .lifecycle = {.stopBudget = execution::MonotonicDuration::fromMilliseconds(100)},
        .observabilityIdentity = "world_kest.game_files",
        .budgetOwner = "world",
    });
}

} // namespace rawframe::world_kest
