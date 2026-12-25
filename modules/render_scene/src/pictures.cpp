#include "pictures.h"

#include "rawframe/composition/composition.h"
#include "rawframe/game_content/game_content.h"
#include "rawframe/graph/graph.h"
#include "rawframe/physics3d/physics.h"
#include "rawframe/terrain/pictures.h"

#include <algorithm>
#include <map>
#include <set>
#include <string_view>

namespace rawframe::render_scene {

namespace {

constexpr diagnostics::EventIdentity kTextureUnknown{"scene", "material_texture_unknown"};
constexpr diagnostics::EventIdentity kGroundBare{"scene", "ground_texture_bare"};
constexpr diagnostics::EventIdentity kTexturesUnavailable{"scene", "textures_unavailable"};
constexpr diagnostics::EventIdentity kTextureUnread{"scene", "texture_unavailable"};
constexpr diagnostics::EventIdentity kTextureReloaded{"scene", "texture_reloaded"};
constexpr diagnostics::EventIdentity kTexturesRead{"scene", "textures_read"};
constexpr diagnostics::EventIdentity kPictureUnknown{"scene", "picture_unknown"};
constexpr diagnostics::EventIdentity kPictureUnread{"scene", "picture_unavailable"};
constexpr diagnostics::EventIdentity kTextureFollowed{"scene", "texture_followed"};

/// A larger texture has memory of its own on a device.
constexpr std::uint64_t kMostShared = 32ULL << 20U;

} // namespace

result::Status ScenePictures::read(composition::ParticipantContext& context,
                                   const world_kest::GameFiles& files,
                                   std::uint64_t budgetBytes,
                                   std::vector<SceneMaterial>& materials,
                                   std::vector<ScenePostProcessMaterial>& postProcesses) {
    std::set<std::uint64_t> sampled;
    std::vector<std::pair<std::uint64_t, SceneTexture*>> named;
    for (SceneMaterial& each : materials) {
        each.textures.forEach([&named, &each](SceneTexture& texture) {
            named.emplace_back(each.id, &texture);
        });
    }
    for (ScenePostProcessMaterial& each : postProcesses) {
        named.emplace_back(each.id, &each.texture);
    }
    for (const auto& [kMaterial, texture] : named) {
        if (texture->id == 0) {
            continue;
        }
        // A render texture is drawn and a ground's made, neither read.
        if (std::ranges::contains(
                files.description().renderTextures, texture->id, &world_kest::GameRenderTexture::id) ||
            std::ranges::contains(
                files.description().groundTextures, texture->id, &world_kest::GameGroundTexture::id)) {
            continue;
        }
        if (std::ranges::find(files.textures(), texture->id, &world_kest::GameTextureResource::id) ==
            files.textures().end()) {
            const auto kPath = std::ranges::find(files.materials(), kMaterial, &world_kest::GameMaterialResource::id);
            unknownTextures_.emplace_back(kPath != files.materials().end() ? kPath->path : std::string{},
                                          graph::nodeIdText(texture->id));
            texture->id = 0;
            continue;
        }
        sampled.insert(texture->id);
    }
    // Each ground's made whether a material samples it yet or not, so one
    // read again may; a terrain's all at once, however many lines name it.
    std::map<std::string_view, terrain::Pictures> terrains;
    for (const world_kest::GameGroundTexture& each : files.description().groundTextures) {
        const auto [kTerrain, kFirst] = terrains.try_emplace(each.path);
        if (kFirst) {
            const auto kNamed = std::ranges::find(files.description().meshes, each.path, &world_kest::GameMesh::path);
            const auto kMesh = kNamed == files.description().meshes.end()
                                   ? files.meshes().end()
                                   : std::ranges::find(files.meshes(), kNamed->id, &physics3d::BodyMesh::id);
            if (kMesh != files.meshes().end() && kMesh->ground != nullptr) {
                kTerrain->second = terrain::picturesOf(*kMesh->ground);
            }
        }
        // No two lines name the same four of a terrain.
        std::vector<texture::Texture>& weights = kTerrain->second.weights;
        if (each.four < weights.size()) {
            grounds_.emplace(each.id, std::make_shared<const texture::Texture>(std::move(weights[each.four])));
        } else {
            bareGrounds_.emplace_back(each.path, graph::nodeIdText(each.id));
        }
    }
    sampled_ = sampled.size();
    read_ = sampled;
    if (!context.has(game_content::kGameContent.name) || context.cpuExecutor() == nullptr) {
        return {};
    }
    RAWFRAME_TRY_ASSIGN(game_content::GameContent * content, context.capability(game_content::kGameContent));
    if (!content->held()) {
        return {};
    }
    RAWFRAME_TRY(content->admit(game_textures::textureRepresentations()));
    if (const std::shared_ptr<const content::ContentCatalog> kCatalog = content->store().catalog();
        kCatalog != nullptr) {
        for (const world_kest::GameTextureResource& each : files.textures()) {
            const auto kFound = kCatalog->lookup(content::ResourceId{each.texture});
            const std::uint64_t kBytes = kFound.has_value() && *kFound != nullptr ? (*kFound)->byteLength : 0;
            bytes_ += kBytes <= kMostShared ? kBytes : 0;
        }
        // No more than the materials' may take, and a World's pictures as much.
        bytes_ = std::min(bytes_, 2 * budgetBytes);
    }
    // What reading the sky's picture needs, when the World names one.
    pictures_ = game_textures::AskedTextures{game_textures::TextureReading{.store = &content->store(),
                                                                           .cpu = context.cpuExecutor(),
                                                                           .owner = context.owner(),
                                                                           .scope = &context.scope(),
                                                                           .clock = &context.clock()},
                                             files.textures(),
                                             budgetBytes};
    if (sampled.empty()) {
        return {};
    }
    std::vector<world_kest::GameTextureResource> declared;
    for (const world_kest::GameTextureResource& each : files.textures()) {
        if (sampled.contains(each.id)) {
            declared.push_back(each);
        }
    }
    auto textures = game_textures::GameTextures::create(content->store(),
                                                        *context.cpuExecutor(),
                                                        context.owner(),
                                                        context.scope(),
                                                        context.clock(),
                                                        std::move(declared),
                                                        budgetBytes);
    if (textures.has_value()) {
        textures_ = std::move(*textures);
    } else {
        unreadTextures_ = std::string{textures.error().description()};
    }
    return {};
}

void ScenePictures::start(const diagnostics::Emitter& emitter) {
    emitter_ = emitter;
    for (const auto& [kPath, kTexture] : unknownTextures_) {
        emitter_.log(diagnostics::Severity::Warning,
                     kTextureUnknown,
                     "a material samples a texture the game does not declare: it is sampled as white",
                     {diagnostics::field("material", kPath), diagnostics::field("texture", kTexture)});
    }
    for (const auto& [kPath, kTexture] : bareGrounds_) {
        emitter_.log(diagnostics::Severity::Warning,
                     kGroundBare,
                     "a ground texture's file is no terrain with such layers: it is sampled as white",
                     {diagnostics::field("terrain", kPath), diagnostics::field("texture", kTexture)});
    }
    if (unreadTextures_.has_value()) {
        emitter_.log(diagnostics::Severity::Warning,
                     kTexturesUnavailable,
                     "the materials' textures could not be asked for: they are sampled as white",
                     {diagnostics::field("reason", *unreadTextures_)});
    }
}

void ScenePictures::follow(const world_kest::GameFiles& files,
                           const std::vector<SceneMaterial>& materials,
                           const std::vector<ScenePostProcessMaterial>& postProcesses) noexcept {
    std::vector<std::uint64_t> sampled;
    for (const SceneMaterial& kMaterial : materials) {
        kMaterial.textures.forEach([&sampled](const SceneTexture& texture) {
            sampled.push_back(texture.id);
        });
    }
    for (const ScenePostProcessMaterial& kPost : postProcesses) {
        sampled.push_back(kPost.texture.id);
    }
    for (const std::uint64_t kId : sampled) {
        if (kId == 0 || read_.contains(kId) ||
            std::ranges::contains(files.description().groundTextures, kId, &world_kest::GameGroundTexture::id) ||
            std::ranges::contains(files.description().renderTextures, kId, &world_kest::GameRenderTexture::id)) {
            continue;
        }
        // Each once: a later reload finds it read.
        read_.insert(kId);
        emitter_.log(diagnostics::Severity::Info,
                     kTextureFollowed,
                     "a material read again samples a texture not read before: it is read now",
                     {diagnostics::field("texture", graph::nodeIdText(kId))});
        ask(kId);
    }
}

void ScenePictures::ask(std::uint64_t id) noexcept {
    const std::optional<result::Error> kNone = pictures_.ask(id);
    if (!kNone.has_value()) {
        return;
    }
    if (kNone->errorClass() == result::ErrorClass::NotFound) {
        emitter_.log(diagnostics::Severity::Warning,
                     kPictureUnknown,
                     "the World names a picture the game does not declare: it has none",
                     {diagnostics::field("texture", graph::nodeIdText(id))});
        return;
    }
    emitter_.log(diagnostics::Severity::Warning,
                 kPictureUnread,
                 "a picture the World names could not be asked for: it has none",
                 {diagnostics::field("texture", graph::nodeIdText(id)),
                  diagnostics::field("reason", std::string{kNone->description()})});
}

void ScenePictures::askAll(const SceneFrame& frame) noexcept {
    ask(frame.lights.environment);
    ask(frame.lights.nextEnvironment);
    ask(frame.grading.table);
    for (const SceneProbe& kProbe : frame.probes) {
        ask(kProbe.environment);
    }
    for (const SceneDecal& kDecal : frame.decals) {
        ask(kDecal.texture);
        ask(kDecal.normal);
    }
}

void ScenePictures::update(std::uint64_t tick) noexcept {
    for (const auto& [kId, kError] : pictures_.update(tick)) {
        emitter_.log(diagnostics::Severity::Warning,
                     kPictureUnread,
                     "a picture the World names could not be read: it has none",
                     {diagnostics::field("texture", graph::nodeIdText(kId)),
                      diagnostics::field("reason", std::string{kError.description()})});
    }
    if (textures_ == nullptr) {
        return;
    }
    const game_textures::TextureChanges kChanges = textures_->update(tick);
    for (const auto& [kId, kError] : kChanges.failed) {
        emitter_.log(diagnostics::Severity::Warning,
                     kTextureUnread,
                     "a material's texture could not be read: it is sampled as white",
                     {diagnostics::field("texture", graph::nodeIdText(kId)),
                      diagnostics::field("reason", std::string{kError.description()})});
    }
    for (const std::uint64_t kId : kChanges.reloaded) {
        emitter_.log(diagnostics::Severity::Info,
                     kTextureReloaded,
                     "a material's texture was replaced by its new revision",
                     {diagnostics::field("texture", graph::nodeIdText(kId))});
    }
    if (kChanges.read) {
        emitter_.log(diagnostics::Severity::Info,
                     kTexturesRead,
                     "the materials' textures were read",
                     {diagnostics::field("textures", static_cast<std::uint64_t>(textures_->counts().ready))});
    }
}

std::shared_ptr<const texture::Texture> ScenePictures::texture(std::uint64_t id, std::uint64_t tick) const {
    if (const auto kGround = grounds_.find(id); kGround != grounds_.end()) {
        return kGround->second;
    }
    if (auto picture = pictures_.texture(id, tick)) {
        return picture;
    }
    return textures_ != nullptr ? textures_->texture(id, tick) : nullptr;
}

std::optional<std::uint64_t> ScenePictures::reading() const noexcept {
    const std::optional<std::uint64_t> kPicture = pictures_.pending();
    return kPicture.has_value() || textures_ == nullptr ? kPicture : textures_->pending();
}

std::uint64_t ScenePictures::texturesReady() const noexcept {
    return textures_ != nullptr ? static_cast<std::uint64_t>(textures_->counts().ready) : 0;
}

} // namespace rawframe::render_scene
