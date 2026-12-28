#pragma once

// What a client knows of the entities that hang on another (fastening.h): the
// attachments and poses it heard, and which of them the server left to it to
// work out. A server that casts shots back to what a client showed keeps one for
// each connection, told what it sent, so both know of the same states by the
// same steps; it asks for no poses, and tells and gets values of no bytes.
// Private to the module.

#include "rawframe/result/result.h"
#include "rawframe/world_replication/codec.h"
#include "rawframe/world_replication/fastening.h"
#include "rawframe/world_replication/records.h"

#include <cstddef>
#include <cstdint>
#include <limits>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <tuple>
#include <utility>
#include <vector>

namespace rawframe::world_replication {

/// How long a chain of attachments a server leaves to a client, and a client
/// follows: a lamp on a coach on a train is two links.
inline constexpr std::size_t kMostLinks = 32;

class Hangers {
public:
    /// With `bare`, no poses are worked out, only for whom and when.
    [[nodiscard]] result::Status
    prepare(std::span<const Fastening> rules, std::span<const ComponentCodec> table, bool bare = false);

    /// Whether anything of the component is to be told here: never, where no
    /// attachment replicates.
    [[nodiscard]] bool attaches(std::size_t component) const noexcept {
        return !kinds_.empty() && roles_[component].attachmentOf != kNone;
    }
    [[nodiscard]] bool poses(std::size_t component) const noexcept {
        return !kinds_.empty() && roles_[component].poseOf != kNone;
    }
    /// The entity the attachment in memory names.
    [[nodiscard]] world::EntityHandle carrierOf(std::size_t component, const std::byte* attachment) const noexcept {
        return kinds_[roles_[component].attachmentOf].rule.carrierOf(attachment);
    }

    /// An attachment came with the state of `tick`, or with no value is gone;
    /// `carrier` is the ID of what it names, nought for none. `waited` here and
    /// below is as the record says.
    void attached(std::uint32_t net,
                  std::size_t component,
                  std::uint64_t tick,
                  std::optional<std::span<const std::byte>> value,
                  std::uint32_t carrier,
                  std::uint64_t waited);
    /// The server spoke of a pose in the state of `tick`: its value, or none
    /// where it is gone. `settle` says what is shown of it.
    void posed(std::uint32_t net,
               std::size_t component,
               std::uint64_t tick,
               Says says,
               std::optional<std::span<const std::byte>> value,
               std::uint64_t waited);
    /// The IDs from `first` to before `end` are no one's any more.
    void retire(std::uint32_t first, std::uint64_t end);
    void reset() noexcept;
    /// About what it holds, for one without poses.
    [[nodiscard]] std::size_t heldBytes() const noexcept {
        return known_.size() * (sizeof(Key) + sizeof(Known) + kNode) + byCarrier_.size() * (sizeof(Key) + kNode);
    }

    struct Shown {
        std::uint32_t net = 0;
        std::size_t component = 0;
        /// No earlier than that of any shown before of this pose, whose place
        /// it takes.
        std::uint64_t tick = 0;
        /// That of the one shown before, which it takes the place of where they
        /// are the same.
        std::uint64_t before = 0;
        /// In memory layout, valid until the next call; none where it is gone.
        std::optional<std::span<const std::byte>> value;
        /// As the record says that it follows from.
        std::uint64_t waited = 0;
        /// Placed by its carrier's pose, and not what the server said.
        bool workedOut = false;
    };
    /// Appends the poses to show after a state: those it brought, and those
    /// that follow from what it brought, carriers before what hangs on them.
    /// That of `except`, the player this client predicts, is only ever what the
    /// server said.
    ///
    /// What a pose is follows from the newest the server said of three things,
    /// in whatever order it came: of the pose, of the attachment, and what the
    /// carrier's pose is by the same rule. Where the pose is said to hang and
    /// one of the other two is of a later tick, it is placed by them, and else
    /// it is what was said. So once a client has the newest of each, it has the
    /// server's.
    void settle(std::uint32_t except, std::vector<Shown>& into);

private:
    static constexpr std::size_t kNode = 32;
    static constexpr std::uint32_t kNone = std::numeric_limits<std::uint32_t>::max();
    struct Role {
        std::uint32_t attachmentOf = kNone;
        std::uint32_t poseOf = kNone;
    };
    struct Kind {
        Fastening rule;
        std::size_t pose = 0;
        std::size_t poseSize = 0;
    };
    /// A kind and an entity's ID.
    using Key = std::pair<std::uint32_t, std::uint32_t>;
    /// What is known of one entity, for one kind.
    struct Known {
        /// The attachment, in memory layout, and whether it has one; whom it names, and
        /// the tick of the state that brought it.
        std::vector<std::byte> attachment;
        bool hangs = false;
        std::uint32_t carrier = 0;
        std::uint64_t attachedAt = 0;
        std::uint64_t attachedWaited = 0;
        /// What the server said last of the pose, in the state of which tick.
        Says says = Says::Gone;
        std::vector<std::byte> told;
        std::uint64_t toldAt = 0;
        std::uint64_t toldWaited = 0;
        /// What the pose is, and whether it is there, and as of which tick.
        std::vector<std::byte> pose;
        bool there = false;
        std::uint64_t at = 0;
        std::uint64_t waited = 0;
        /// The latest tick one was shown for.
        std::uint64_t shownFor = 0;
        /// The turns it was last found due in, spoken of, and settled.
        std::uint64_t due = 0;
        std::uint64_t spoken = 0;
        std::uint64_t settled = 0;
    };

    /// What its pose is may be another this turn, said as often as it may be.
    Known& due(Key key);

    bool bare_ = false;
    std::vector<Kind> kinds_;
    /// By replication table index.
    std::vector<Role> roles_;
    std::map<Key, Known> known_;
    /// A kind, a carrier's ID, and the ID of what hangs on it.
    std::set<std::tuple<std::uint32_t, std::uint32_t, std::uint32_t>> byCarrier_;
    std::vector<Key> due_;
    /// One state is one turn.
    std::uint64_t turn_ = 1;
    std::vector<std::map<Key, Known>::iterator> chain_;
    std::vector<std::byte> placed_;
};

} // namespace rawframe::world_replication
