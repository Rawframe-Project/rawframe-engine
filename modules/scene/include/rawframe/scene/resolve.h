#pragma once

// Instances resolved: a scene with every instance replaced
// by the entities it brings. Each source scene is resolved first, its own
// instances included; its entities take the ids the mapping gives them, and
// references among them follow; then the patch is applied in order. What
// comes out is a scene of entities alone, in the scene's order, then each
// instance's in its source's order.

#include "rawframe/base/bits128.h"
#include "rawframe/result/result.h"
#include "rawframe/scene/scene.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>

namespace rawframe::scene {

/// The most scenes deep one instance may reach through others.
inline constexpr std::size_t kMaximumInstanceDepth = 16;

/// The scene a resource identity names, for an instance's source.
using SceneSource = std::function<result::Result<Scene>(base::Bits128 scene)>;

/// The most that the scenes of one `ResolvedScenes` come to, in bytes: what
/// they hold, again for each instance that brings it, and whatever else is
/// made of them and taken from the same sum.
inline constexpr std::uint64_t kMaximumResolvedBytes = std::uint64_t{512} * 1024 * 1024;

/// What `scene`'s own entities take in memory, near enough to bound it.
[[nodiscard]] std::size_t bytesOf(const Scene& scene) noexcept;

/// The scenes instances have named, each read and resolved once however many
/// name it, for one scene or for several resolved after each other; and a
/// count of what all of them have come to, taken before it is made.
class ResolvedScenes {
public:
    struct Each {
        Scene scene;
        /// How many scenes deep its instances reach.
        std::size_t depth = 0;
        std::size_t bytes = 0;
    };

    explicit ResolvedScenes(std::uint64_t most = kMaximumResolvedBytes) noexcept : most_(most) {
    }

    /// Takes `bytes`, `count` times over. Refused (`instance_invalid`), with
    /// nothing taken, when it all comes to more than the most.
    [[nodiscard]] result::Status take(std::uint64_t bytes, std::uint64_t count = 1);

    std::map<base::Bits128, Each> scenes;

private:
    std::uint64_t most_;
    std::uint64_t taken_ = 0;
};

/// Refused (`instance_invalid`) when the mapping is not exactly the source's
/// entities, an override sets or removes a component its entity lacks or
/// adds one it has, a reference names an entity an override removed, a scene instances itself however far down,
/// instances reach deeper than kMaximumInstanceDepth, the scenes come to more than kMaximumResolvedBytes, or two scenes
/// were authored against different layouts of one component; and with `source`'s error when a source cannot be had.
[[nodiscard]] result::Result<Scene> resolveInstances(const Scene& scene, const SceneSource& source);
/// The same with the scenes `kept` has, and keeps.
[[nodiscard]] result::Result<Scene>
resolveInstances(const Scene& scene, const SceneSource& source, ResolvedScenes& kept);

} // namespace rawframe::scene
