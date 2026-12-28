#include "asked_meshes.h"

#include <algorithm>
#include <utility>

namespace rawframe::render_scene {

namespace {

/// What one mesh read alone may take: as much as the device takes of one.
constexpr std::uint64_t kMostBytes = std::uint64_t{1} << 30U;

result::Result<assets::DecodedForm> decodeMesh(const content::VerifiedContent& content) {
    RAWFRAME_TRY_ASSIGN(mesh::Mesh decoded, mesh::decode(content.bytes()));
    return assets::DecodedForm{.value = std::make_shared<const mesh::Mesh>(std::move(decoded)),
                               .bytes = content.bytes().size()};
}

} // namespace

AskedMeshes::AskedMeshes(const game_textures::TextureReading& reading, const world_kest::GameFiles& files)
    : reading_(reading) {
    for (std::size_t at = 0; at < files.meshes().size(); ++at) {
        resources_.emplace(files.meshes()[at].id, files.meshResources()[at]);
    }
}

result::Result<AskedMeshes::Read> AskedMeshes::read(const content::PinnedResourceRef& resource) const {
    Read made;
    RAWFRAME_TRY_ASSIGN(
        made.set,
        assets::AssetSet::create(*reading_->store,
                                 *reading_->cpu,
                                 reading_->owner,
                                 *reading_->scope,
                                 *reading_->clock,
                                 {.type = resource.resource.type, .decode = &decodeMesh, .budgetBytes = kMostBytes}));
    RAWFRAME_TRY_ASSIGN(made.requester, made.set->request(resource));
    return made;
}

void AskedMeshes::ask(std::uint64_t id) {
    if (const auto kResource = resources_.find(id); reading_.has_value() && kResource != resources_.end()) {
        if (!asked_.contains(id)) {
            asked_.emplace(id, read(kResource->second));
        }
    }
}

std::vector<AskedMeshes::Answer> AskedMeshes::update(std::uint64_t tick) {
    std::vector<Answer> answers;
    for (auto at = asked_.begin(); at != asked_.end();) {
        auto& [id, read] = *at;
        if (!read.has_value()) {
            answers.push_back({.id = id, .mesh = std::unexpected<result::Error>{std::move(read).error()}});
        } else {
            read->set->update(tick);
            const assets::Readiness kReadiness = read->set->readiness(read->requester);
            if (kReadiness == assets::Readiness::Failed) {
                answers.push_back(
                    {.id = id, .mesh = std::unexpected<result::Error>{read->set->failure(read->requester)->clone()}});
            } else if (const auto kHandle = read->set->handle(read->requester);
                       kReadiness == assets::Readiness::Ready && kHandle.has_value()) {
                answers.push_back({.id = id, .mesh = assets::Assets<mesh::Mesh>{*read->set}.share(*kHandle, tick)});
            } else {
                ++at;
                continue;
            }
        }
        at = asked_.erase(at);
    }
    return answers;
}

} // namespace rawframe::render_scene
