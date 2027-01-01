// The clips, masks and skeletons that a game's animators reach, each read once by
// its identity and named by where it was read from.

#include "game_reads.h"
#include "rawframe/animation/clip.h"
#include "rawframe/animation/graph.h"
#include "rawframe/animation/mask.h"
#include "rawframe/animation/skeleton.h"
#include "rawframe/animation/springs.h"
#include "rawframe/world_kest/errors.h"
#include "rawframe/world_kest/game_files.h"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace rawframe::world_kest {

namespace {

/// The most clips and skeletons a game's animators reach.
constexpr std::size_t kMaximumAnimationDocuments = 4096;

} // namespace

result::Error ofDocument(result::Error error, std::string_view key, base::Bits128 id, std::string_view path) {
    error = std::move(error).withContext(key, hexOf(id));
    return path.empty() ? std::move(error) : std::move(error).withContext("path", path);
}

std::unexpected<result::Error> within(result::Error error, std::string_view graph, std::optional<std::uint64_t> node) {
    if (node.has_value()) {
        error = std::move(error).withContext("node", hexOf(base::Bits128{0, *node}).substr(16));
    }
    return std::unexpected<result::Error>{std::move(error).withContext("graph", graph)};
}

result::Status
GameFiles::readAnimations(const std::function<result::Result<Named>(base::Bits128, animation::DocumentKind)>& read) {
    std::vector<Named> found;
    // Reads `id` as a document of `kind` unless it has been, and says
    // whether it was new.
    const auto kReadOnce = [&found, &read](base::Bits128 id, animation::DocumentKind kind) -> result::Result<bool> {
        if (std::ranges::contains(found, id, &Named::identity)) {
            return false;
        }
        if (found.size() == kMaximumAnimationDocuments) {
            return unreadable("a game's animators reach more than 4,096 clips and skeletons", "");
        }
        auto made = read(id, kind);
        if (!made.has_value()) {
            return std::unexpected<result::Error>{ofDocument(std::move(made).error(), "document", id, {})};
        }
        if (animation::documentKind(made->text) != kind) {
            return std::unexpected<result::Error>{
                ofDocument(result::fail(result::ErrorClass::NotFound,
                                        kWorldKestDomain,
                                        code(WorldKestError::UnreadableFile),
                                        "an animation document is not of the kind that names it expects")
                               .error(),
                           "document",
                           id,
                           made->name)};
        }
        made->identity = id;
        found.push_back(std::move(*made));
        return true;
    };
    // The document last found, as read, or its refusal told of it.
    const auto kRead = [&found](auto made) {
        if (!made.has_value()) {
            made = std::unexpected<result::Error>{
                ofDocument(std::move(made).error(), "document", *found.back().identity, found.back().name)};
        }
        return made;
    };
    const auto kReadMask = [&](base::Bits128 id) -> result::Status {
        RAWFRAME_TRY_ASSIGN(const bool kNew, kReadOnce(id, animation::DocumentKind::Mask));
        if (kNew) {
            RAWFRAME_TRY(kRead(animation::readMask(found.back().text)));
        }
        return {};
    };
    const auto kReadClip = [&](base::Bits128 id) -> result::Status {
        RAWFRAME_TRY_ASSIGN(const bool kNew, kReadOnce(id, animation::DocumentKind::Clip));
        if (kNew) {
            RAWFRAME_TRY_ASSIGN(const animation::Clip kMade, kRead(animation::readClip(found.back().text)));
            if (kMade.skeleton.has_value()) {
                RAWFRAME_TRY(kReadOnce(*kMade.skeleton, animation::DocumentKind::Skeleton));
            }
        }
        return {};
    };
    const auto kReadSprings = [&](base::Bits128 id) -> result::Status {
        RAWFRAME_TRY_ASSIGN(const bool kNew, kReadOnce(id, animation::DocumentKind::Springs));
        if (kNew) {
            RAWFRAME_TRY(kRead(animation::readSprings(found.back().text)));
        }
        return {};
    };
    for (const Named& graph : graphs_) {
        auto parsed = animation::readGraph(graph.text);
        if (!parsed.has_value()) {
            return within(std::move(parsed).error(), graph.name);
        }
        for (const base::Bits128 kMask : animation::masksOf(*parsed)) {
            if (auto made = kReadMask(kMask); !made.has_value()) {
                return within(std::move(made).error(), graph.name, animation::nodeNaming(*parsed, kMask));
            }
        }
        if (const std::optional<base::Bits128> kSprings = animation::springsOf(*parsed)) {
            if (auto made = kReadSprings(*kSprings); !made.has_value()) {
                return within(std::move(made).error(), graph.name);
            }
        }
        for (const base::Bits128 kClip : animation::clipsOf(*parsed)) {
            if (auto made = kReadClip(kClip); !made.has_value()) {
                return within(std::move(made).error(), graph.name, animation::nodeNaming(*parsed, kClip));
            }
        }
    }
    // Each animator's server subset, a mask its graph need not name.
    for (const GameAnimator& animator : description_.animators) {
        if (animator.subset.has_value()) {
            if (auto made = kReadMask(*animator.subset); !made.has_value()) {
                return within(std::move(made).error(), animator.path);
            }
        }
    }
    std::ranges::sort(found, {}, &Named::identity);
    animations_ = std::move(found);
    return {};
}

result::Result<std::string_view> GameFiles::animatorGraph(std::string_view path) const {
    const auto kFound = std::ranges::find(graphs_, path, &Named::name);
    if (kFound == graphs_.end()) {
        return unreadable("no animator of the game's names that graph", path);
    }
    return std::string_view{kFound->text};
}

const GameFiles::Named* GameFiles::animationOf(base::Bits128 id) const noexcept {
    const auto kFound = std::ranges::lower_bound(animations_, std::optional{id}, {}, &Named::identity);
    return kFound == animations_.end() || kFound->identity != id ? nullptr : &*kFound;
}

result::Result<std::string_view> GameFiles::animationDocument(base::Bits128 id) const {
    const Named* const kFound = animationOf(id);
    if (kFound == nullptr) {
        return unreadable("no clip or skeleton the game's animators reach has that identity", hexOf(id));
    }
    return std::string_view{kFound->text};
}

std::string_view GameFiles::animationPath(base::Bits128 id) const noexcept {
    const Named* const kFound = animationOf(id);
    return kFound == nullptr ? std::string_view{} : std::string_view{kFound->name};
}

} // namespace rawframe::world_kest
