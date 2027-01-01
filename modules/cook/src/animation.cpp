#include "rawframe/cook/animation.h"

#include "dead_ends.h"
#include "rawframe/animation/clip.h"
#include "rawframe/animation/graph.h"
#include "rawframe/animation/mask.h"
#include "rawframe/animation/packed.h"
#include "rawframe/animation/resources.h"
#include "rawframe/animation/skeleton.h"
#include "rawframe/animation/springs.h"
#include "rawframe/animation/variant.h"
#include "rawframe/cook/errors.h"

namespace rawframe::cook {

namespace {

std::unexpected<result::Error> refuse(std::string_view why) {
    return result::fail(result::ErrorClass::InvalidArgument, kCookDomain, code(CookError::BadSidecar), why);
}

/// Takes no settings.
result::Result<std::string> normalize(const document::Value* settings) {
    if (settings != nullptr) {
        return refuse("an animation document takes no settings");
    }
    return std::string{};
}

/// A clip with its samples, for the skeleton it names where that is among the sources.
result::Result<Artifact> cookClip(std::string_view text, Reads& reads) {
    RAWFRAME_TRY_ASSIGN(const animation::Clip kClip, animation::readClip(text));
    std::optional<animation::Skeleton> skeleton;
    if (kClip.skeleton.has_value()) {
        RAWFRAME_TRY_ASSIGN(const std::optional<std::span<const std::byte>> kBytes,
                            reads.source(content::ResourceId{*kClip.skeleton}));
        // One that does not read is refused where it is cooked itself.
        auto made = kBytes.has_value()
                        ? animation::readSkeleton({reinterpret_cast<const char*>(kBytes->data()), kBytes->size()})
                        : result::Result<animation::Skeleton>{};
        if (kBytes.has_value() && made.has_value()) {
            skeleton = std::move(*made);
        }
    }
    RAWFRAME_TRY_ASSIGN(std::vector<std::byte> made,
                        animation::packClip(kClip,
                                            skeleton.has_value() ? &*skeleton : nullptr,
                                            kClip.skeleton.value_or(base::Bits128{})));
    return Artifact{.type = content::ResourceTypeId{animation::kClipType},
                    .representation = *content::RepresentationId::parse(animation::kClipRepresentation),
                    .bytes = std::move(made)};
}

/// The graph a variant makes of the one it names: a graph like any other.
result::Result<Artifact> cookVariant(std::string_view text, Reads& reads) {
    RAWFRAME_TRY_ASSIGN(const animation::GraphVariant kVariant, animation::readVariant(text));
    RAWFRAME_TRY_ASSIGN(const std::span<const std::byte> kBytes, reads.file(kVariant.graph));
    const std::string_view kBase{reinterpret_cast<const char*>(kBytes.data()), kBytes.size()};
    if (animation::documentKind(kBase) != animation::DocumentKind::Graph) {
        return std::unexpected<result::Error>{result::fail(result::ErrorClass::InvalidArgument,
                                                           kCookDomain,
                                                           code(CookError::BadReference),
                                                           "a variant is of a graph, never of another variant")
                                                  .error()
                                                  .withContext("name", kVariant.graph)};
    }
    RAWFRAME_TRY_ASSIGN(animation::Graph base, animation::readGraph(kBase));
    RAWFRAME_TRY_ASSIGN(const animation::Graph kMade, animation::varied(std::move(base), kVariant));
    RAWFRAME_TRY_ASSIGN(const std::string kText, animation::writeGraph(kMade));
    const auto kWritten = std::as_bytes(std::span{kText.data(), kText.size()});
    return Artifact{.type = content::ResourceTypeId{animation::kGraphType},
                    .representation = *content::RepresentationId::parse(animation::kGraphRepresentation),
                    .bytes = {kWritten.begin(), kWritten.end()}};
}

result::Result<Artifact> cookAnimation(std::span<const std::byte> source, std::string_view, Reads& reads) {
    const std::string_view kText{reinterpret_cast<const char*>(source.data()), source.size()};
    const std::optional<animation::DocumentKind> kKind = animation::documentKind(kText);
    if (!kKind.has_value()) {
        return refuse("an animation document is a skeleton, a clip, a graph, a variant of one, a mask, or springs");
    }
    base::Bits128 type;
    std::string_view representation;
    std::optional<animation::Graph> graph;
    switch (*kKind) {
    case animation::DocumentKind::Skeleton:
        RAWFRAME_TRY(animation::readSkeleton(kText));
        type = animation::kSkeletonType;
        representation = animation::kSkeletonRepresentation;
        break;
    case animation::DocumentKind::Clip:
        return cookClip(kText, reads);
    case animation::DocumentKind::Graph: {
        RAWFRAME_TRY_ASSIGN(graph, animation::readGraph(kText));
        type = animation::kGraphType;
        representation = animation::kGraphRepresentation;
        break;
    }
    case animation::DocumentKind::Mask:
        RAWFRAME_TRY(animation::readMask(kText));
        type = animation::kMaskType;
        representation = animation::kMaskRepresentation;
        break;
    case animation::DocumentKind::Springs:
        RAWFRAME_TRY(animation::readSprings(kText));
        type = animation::kSpringsType;
        representation = animation::kSpringsRepresentation;
        break;
    case animation::DocumentKind::Variant:
        return cookVariant(kText, reads);
    }
    Artifact made{.type = content::ResourceTypeId{type},
                  .representation = *content::RepresentationId::parse(representation),
                  .bytes = {source.begin(), source.end()}};
    if (graph.has_value()) {
        tellDeadEnds(*graph, made);
    }
    return made;
}

} // namespace

Importer animationImporter() noexcept {
    return Importer{.identity = "rawframe.animation", .normalize = &normalize, .cook = &cookAnimation};
}

} // namespace rawframe::cook
