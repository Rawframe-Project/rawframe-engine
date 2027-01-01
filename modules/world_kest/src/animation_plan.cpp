#include "animation_plan.h"

#include "game_reads.h"
#include "rawframe/animation/clip.h"
#include "rawframe/animation/graph.h"
#include "rawframe/animation/instance.h"
#include "rawframe/animation/mask.h"
#include "rawframe/animation/packed.h"
#include "rawframe/animation/skeleton.h"
#include "rawframe/animation/springs.h"
#include "rawframe/world_kest/errors.h"
#include "rawframe/world_kest/layouts.h"
#include "rawframe/world_kest/program_check.h"

#include <algorithm>
#include <cstdint>
#include <iterator>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace rawframe::world_kest {

namespace {

std::unexpected<result::Error> refuse(std::string_view why, std::string_view graph) {
    return std::unexpected<result::Error>{
        result::fail(result::ErrorClass::InvalidArgument, kWorldKestDomain, code(WorldKestError::BadGameLine), why)
            .error()
            .withContext("graph", graph)};
}

/// The field's type as the World reads it, when it may carry a parameter of
/// `type`: a number of either width for a `float` or a `vec2` lane, a u32 or
/// an enum's case for an `int`, and a bool for a `bool`.
std::optional<schema::FieldType> carried(kest::FieldKind kind, animation::ParameterType type) {
    switch (type) {
    case animation::ParameterType::Float:
    case animation::ParameterType::Vec2:
        if (kind == kest::FieldKind::F32) {
            return schema::FieldType::F32;
        }
        if (kind == kest::FieldKind::F64) {
            return schema::FieldType::F64;
        }
        return std::nullopt;
    case animation::ParameterType::Int:
        return kind == kest::FieldKind::U32 || kind == kest::FieldKind::Tag ? std::optional{schema::FieldType::U32}
                                                                            : std::nullopt;
    case animation::ParameterType::Bool:
        return kind == kest::FieldKind::Bool ? std::optional{schema::FieldType::Bool} : std::nullopt;
    }
    return std::nullopt;
}

/// The field's type as the World writes it, when a track of `channel` may
/// play it: a number of either width for `float`, and a u8, u32, or u64
/// for `discrete`.
std::optional<schema::FieldType> played(kest::FieldKind kind, animation::Channel channel) {
    if (channel == animation::Channel::Float) {
        return carried(kind, animation::ParameterType::Float);
    }
    switch (kind) {
    case kest::FieldKind::U8:
        return schema::FieldType::U8;
    case kest::FieldKind::U32:
        return schema::FieldType::U32;
    case kest::FieldKind::U64:
        return schema::FieldType::U64;
    default:
        return std::nullopt;
    }
}

/// The clips, masks and skeletons a game's animators name, each read and kept
/// once however many name it, and the graphs, each compiled once.
class Documents {
public:
    explicit Documents(const GameFiles& files) noexcept : files_(files) {
    }

    result::Result<std::shared_ptr<const animation::Clip>> clip(base::Bits128 id) {
        RAWFRAME_TRY_ASSIGN(const std::shared_ptr<const animation::PackedClip> kPacked, packed(id));
        return std::shared_ptr<const animation::Clip>{kPacked, &kPacked->clip};
    }
    /// The same with its samples.
    result::Result<std::shared_ptr<const animation::PackedClip>> packed(base::Bits128 id) {
        std::shared_ptr<const animation::PackedClip>& kept = clips_[id];
        if (kept == nullptr) {
            RAWFRAME_TRY_ASSIGN(const std::string_view kBytes, files_.animationDocument(id));
            RAWFRAME_TRY_ASSIGN(animation::PackedClip made,
                                animation::readPackedClip(std::as_bytes(std::span{kBytes})));
            kept = std::make_shared<const animation::PackedClip>(std::move(made));
        }
        return kept;
    }
    result::Result<std::shared_ptr<const animation::Mask>> mask(base::Bits128 id) {
        return once(masks_, id, &animation::readMask);
    }
    result::Result<std::shared_ptr<const animation::Springs>> springs(base::Bits128 id) {
        return once(springs_, id, &animation::readSprings);
    }
    result::Result<std::shared_ptr<const animation::Skeleton>> skeleton(base::Bits128 id) {
        return once(skeletons_, id, &animation::readSkeleton);
    }
    /// The clip `id` by its other loop.
    result::Result<std::shared_ptr<const animation::Clip>> otherLoop(base::Bits128 id) {
        std::shared_ptr<const animation::Clip>& kept = others_[id];
        if (kept == nullptr) {
            RAWFRAME_TRY_ASSIGN(const std::shared_ptr<const animation::Clip> kClip, clip(id));
            RAWFRAME_TRY_ASSIGN(kept, animation::otherLoop(*kClip));
        }
        return kept;
    }

    /// The compiled graph of an animator's document and its clips' skeleton, by the
    /// document's path; none until one is kept there.
    struct Compiled {
        std::shared_ptr<const animation::CompiledGraph> graph;
        std::shared_ptr<const animation::Skeleton> skeleton;
        std::optional<base::Bits128> skeletonId;
        animation::Graph document;
    };
    [[nodiscard]] Compiled& compiled(const std::string& path) {
        return compiled_[path];
    }

    /// The clips its graphs play, bound to their skeleton.
    [[nodiscard]] animation::BoundClips& bound() noexcept {
        return bound_;
    }

private:
    template <typename Document> using Kept = std::map<base::Bits128, std::shared_ptr<const Document>>;

    template <typename Document, typename Limits>
    result::Result<std::shared_ptr<const Document>>
    once(Kept<Document>& all, base::Bits128 id, result::Result<Document> (*read)(std::string_view, const Limits&)) {
        std::shared_ptr<const Document>& kept = all[id];
        if (kept == nullptr) {
            RAWFRAME_TRY_ASSIGN(const std::string_view kText, files_.animationDocument(id));
            RAWFRAME_TRY_ASSIGN(Document made, read(kText, Limits{}));
            kept = std::make_shared<const Document>(std::move(made));
        }
        return kept;
    }

    const GameFiles& files_;
    Kept<animation::PackedClip> clips_;
    Kept<animation::Clip> others_;
    Kept<animation::Mask> masks_;
    Kept<animation::Springs> springs_;
    Kept<animation::Skeleton> skeletons_;
    std::map<std::string, Compiled> compiled_;
    animation::BoundClips bound_;
};

/// Reads and compiles the graph at `path` with the clips and masks it names.
result::Result<Documents::Compiled>
compiledGraph(const GameFiles& files, Documents& documents, const std::string& path) {
    RAWFRAME_TRY_ASSIGN(const std::string_view kGraphText, files.animatorGraph(path));
    auto graph = animation::readGraph(kGraphText);
    if (!graph.has_value()) {
        return within(std::move(graph).error(), path);
    }
    std::vector<animation::NamedClip> clips;
    std::optional<base::Bits128> skeletonId;
    // A clip refused: told of itself, and of the first node that plays it.
    const auto kOfClip = [&](result::Error error, base::Bits128 id) {
        return within(
            ofDocument(std::move(error), "clip", id, files.animationPath(id)), path, animation::nodeNaming(*graph, id));
    };
    for (const base::Bits128 kId : animation::clipsOf(*graph)) {
        const auto kPacked = documents.packed(kId);
        auto clip = documents.clip(kId);
        if (!clip.has_value()) {
            return kOfClip(std::move(clip).error(), kId);
        }
        if ((*clip)->skeleton.has_value()) {
            if (skeletonId.has_value() && *skeletonId != *(*clip)->skeleton) {
                return kOfClip(result::fail(result::ErrorClass::InvalidArgument,
                                            kWorldKestDomain,
                                            code(WorldKestError::BadGameLine),
                                            "an animator's clips animate one skeleton")
                                   .error(),
                               kId);
            }
            skeletonId = (*clip)->skeleton;
        }
        animation::NamedClip named{.id = kId,
                                   .clip = *clip,
                                   .other = nullptr,
                                   .samples = (*kPacked)->samples,
                                   .otherSamples = (*kPacked)->other,
                                   .path = std::string{files.animationPath(kId)}};
        const bool kOther = std::ranges::any_of(graph->nodes, [&](const animation::GraphNode& node) {
            const auto* kNode = std::get_if<animation::ClipNode>(&node.node);
            return kNode != nullptr && kNode->clip == kId && kNode->loop.value_or((*clip)->loop) != (*clip)->loop;
        });
        if (kOther) {
            auto other = documents.otherLoop(kId);
            if (!other.has_value()) {
                return kOfClip(std::move(other).error(), kId);
            }
            named.other = *other;
        }
        clips.push_back(std::move(named));
    }
    // A graph of property clips alone poses no bone.
    auto skeleton = std::make_shared<const animation::Skeleton>();
    if (skeletonId.has_value()) {
        auto read = documents.skeleton(*skeletonId);
        if (!read.has_value()) {
            return within(
                ofDocument(std::move(read).error(), "document", *skeletonId, files.animationPath(*skeletonId)), path);
        }
        skeleton = *read;
    }
    std::vector<animation::NamedMask> masks;
    for (const base::Bits128 kId : animation::masksOf(*graph)) {
        auto mask = documents.mask(kId);
        if (!mask.has_value()) {
            return within(std::move(mask).error(), path);
        }
        masks.push_back(animation::NamedMask{.id = kId, .mask = *mask});
    }
    std::vector<animation::NamedSprings> springs;
    if (const std::optional<base::Bits128> kId = animation::springsOf(*graph)) {
        auto named = documents.springs(*kId);
        if (!named.has_value()) {
            return within(ofDocument(std::move(named).error(), "document", *kId, files.animationPath(*kId)), path);
        }
        springs.push_back(animation::NamedSprings{.id = *kId, .springs = *named});
    }
    auto compiled = animation::CompiledGraph::compile(
        *graph, *skeleton, skeletonId.value_or(base::Bits128{}), clips, masks, {}, &documents.bound(), springs);
    if (!compiled.has_value()) {
        return within(std::move(compiled).error(), path);
    }
    return Documents::Compiled{.graph = std::move(*compiled),
                               .skeleton = std::move(skeleton),
                               .skeletonId = skeletonId,
                               .document = *std::move(graph)};
}

result::Result<world_animation::AnimatorSettings> animatorSettings(const GameFiles& files,
                                                                   Documents& documents,
                                                                   std::span<const kest::TypeLayout> layouts,
                                                                   const GameAnimator& animator) {
    const GameDescription& game = files.description();
    Documents::Compiled& known = documents.compiled(animator.path);
    if (known.graph == nullptr) {
        RAWFRAME_TRY_ASSIGN(known, compiledGraph(files, documents, animator.path));
    }
    const std::shared_ptr<const animation::Skeleton>& skeleton = known.skeleton;
    const std::optional<base::Bits128>& skeletonId = known.skeletonId;
    world_animation::AnimatorSettings settings{.id = animator.id, .graph = known.graph};
    // Each field the clips animate: a game component's, by its identity,
    // and a field of the kind its track plays, by its name.
    for (const animation::CompiledGraph::Property& property : settings.graph->properties()) {
        const auto kComponent =
            std::ranges::find(game.components, schema::ComponentTypeId{property.binding.component}, &GameComponent::id);
        const kest::TypeLayout* layout = kComponent != game.components.end()
                                             ? &layouts[static_cast<std::size_t>(kComponent - game.components.begin())]
                                             : nullptr;
        const auto kField = layout != nullptr
                                ? std::ranges::find(layout->fields, property.binding.field, &kest::Field::name)
                                : std::vector<kest::Field>::const_iterator{};
        const std::optional<schema::FieldType> kType =
            layout != nullptr && kField != layout->fields.end() ? played(kField->kind, property.channel) : std::nullopt;
        if (!kType.has_value()) {
            return std::unexpected<result::Error>{
                refuse("a field an animator's clips animate is a game component's, of a kind its track plays",
                       animator.path)
                    .error()
                    .withContext("field", property.binding.field)};
        }
        settings.properties.push_back(
            world_animation::PropertyField{.component = kComponent->id, .offset = kField->offset, .type = *kType});
    }
    if (animator.subset.has_value()) {
        if (!skeletonId.has_value()) {
            return refuse("an animator whose clips animate no bone has no subset of them", animator.path);
        }
        auto mask = documents.mask(*animator.subset);
        if (!mask.has_value()) {
            return within(std::move(mask).error(), animator.path);
        }
        auto subset = animation::boneSubset(**mask, *skeleton, *skeletonId);
        if (!subset.has_value()) {
            return within(std::move(subset).error(), animator.path);
        }
        settings.subset = std::move(*subset);
    }
    if (animator.parameters.empty()) {
        return settings;
    }
    const GameComponent* const kComponent = componentNamed(game, animator.parameters);
    settings.parameters = kComponent->id;
    RAWFRAME_TRY_ASSIGN(ParameterFields read,
                        parameterFields(layouts[static_cast<std::size_t>(kComponent - game.components.data())],
                                        known.document,
                                        animator.path));
    settings.fields = std::move(read.fields);
    return settings;
}

} // namespace

result::Result<ParameterFields>
parameterFields(const kest::TypeLayout& layout, const animation::Graph& graph, std::string_view path) {
    ParameterFields made;
    for (std::uint32_t index = 0; index < graph.parameters.size(); ++index) {
        const animation::Parameter& declared = graph.parameters[index];
        const bool kPair = declared.type == animation::ParameterType::Vec2;
        for (std::uint8_t lane = 0; lane < (kPair ? 2U : 1U); ++lane) {
            const std::string kName = kPair ? declared.name + (lane == 0 ? ".x" : ".y") : declared.name;
            const auto kField = std::ranges::find(layout.fields, kName, &kest::Field::name);
            const std::optional<schema::FieldType> kType =
                kField != layout.fields.end() ? carried(kField->kind, declared.type) : std::nullopt;
            if (!kType.has_value()) {
                return std::unexpected<result::Error>{
                    refuse("an animator's parameters component has a field of each parameter's type, by its name", path)
                        .error()
                        .withContext("field", kName)};
            }
            world_animation::ParameterField field{
                .parameter = {index}, .lane = lane, .offset = kField->offset, .type = *kType};
            if (kField->kind == kest::FieldKind::Tag) {
                auto cases = animation::caseNumbers(graph, declared.id, kField->cases);
                if (!cases.has_value()) {
                    return within(std::move(cases).error().withContext("field", kName), path);
                }
                field.cases = std::move(cases->numbers);
                std::ranges::move(cases->unsaid, std::back_inserter(made.unsaid));
            }
            made.fields.push_back(std::move(field));
        }
    }
    return made;
}

result::Result<std::vector<std::pair<std::uint64_t, std::string>>> checkAnimator(const GameDescription& game,
                                                                                 const kest::Program& program,
                                                                                 const GameAnimator& animator,
                                                                                 const animation::Graph& graph) {
    if (animator.parameters.empty()) {
        return std::vector<std::pair<std::uint64_t, std::string>>{};
    }
    const GameComponent* const kComponent = componentNamed(game, animator.parameters);
    RAWFRAME_TRY_ASSIGN(const kest::TypeLayout kLayout, componentLayout(game, program, *kComponent));
    RAWFRAME_TRY_ASSIGN(ParameterFields read, parameterFields(kLayout, graph, animator.path));
    return std::move(read.unsaid);
}

result::Result<std::optional<world_animation::AnimationSettings>>
animationSettings(const GameFiles& files, std::span<const kest::TypeLayout> layouts) {
    if (files.description().animators.empty()) {
        return std::optional<world_animation::AnimationSettings>{};
    }
    world_animation::AnimationSettings settings;
    Documents documents{files};
    for (const GameAnimator& animator : files.description().animators) {
        RAWFRAME_TRY_ASSIGN(world_animation::AnimatorSettings made,
                            animatorSettings(files, documents, layouts, animator));
        settings.animators.push_back(std::move(made));
    }
    return std::optional{std::move(settings)};
}

} // namespace rawframe::world_kest
