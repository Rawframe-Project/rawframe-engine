#pragma once

// Entities that follow a parent's pose (Attach2D, Attach3D): the same in 2D
// and 3D but for how a pose is taken on, which `placed` of each says.

#include "rawframe/physics/attached.h"
#include "rawframe/physics/rewind.h"
#include "rawframe/result/result.h"
#include "rawframe/schema/registry.h"
#include "rawframe/world/entity.h"
#include "rawframe/world/jumps.h"
#include "rawframe/world/query.h"
#include "rawframe/world/schedule.h"
#include "rawframe/world/world.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <map>
#include <optional>
#include <set>
#include <string_view>
#include <utility>
#include <vector>

namespace rawframe::physics {

/// The step puts what is attached at its parent's pose, so what runs after it
/// reads whoever rides where they are. But a rider is let out by a command,
/// which holds only after the barrier: by then the step has put them in their
/// old seat, over the pose gameplay wrote for them. So the tick is settled by
/// the seats as they are after it, and no tick ends with one in a seat they
/// were let out of.
template <schema::Component Attach, schema::Component Pose, schema::Component Body> class Attachments {
public:
    Attachments() = default;
    // Its systems know where it is.
    Attachments(const Attachments&) = delete;
    Attachments& operator=(const Attachments&) = delete;

    /// `historyTicks` poses of what carries a rider are kept, for poseAt.
    [[nodiscard]] result::Status resolve(const schema::SchemaRegistry& registry, std::uint32_t historyTicks) {
        historyTicks_ = historyTicks;
        RAWFRAME_TRY_ASSIGN(query_, (world::Query<world::Read<Attach>, world::Change<Pose>>::resolve(registry)));
        RAWFRAME_TRY_ASSIGN(attach_, registry.find(Attach::kComponentTypeId));
        RAWFRAME_TRY_ASSIGN(pose_, registry.find(Pose::kComponentTypeId));
        RAWFRAME_TRY_ASSIGN(body_, registry.find(Body::kComponentTypeId));
        reads_ = query_->reads();
        reads_.push_back(pose_);
        reads_.push_back(body_);
        // Only a game that says its jumps has the component.
        if (const auto kJumps = registry.find(world::Jumps::kComponentTypeId); kJumps.has_value()) {
            jumps_ = *kJumps;
            reads_.push_back(*jumps_);
        }
        writes_ = query_->writes();
        return {};
    }

    /// What the step must declare it reads; it writes the poses too, where
    /// they change, as the step does already.
    [[nodiscard]] std::vector<schema::ComponentRuntimeId> reads() const {
        return query_->reads();
    }

    /// Contributes what runs about the step: `begin` as the tick begins, which
    /// notes the riders' poses, and `settle` after the barrier.
    void
    declareSystems(std::string_view begin, std::string_view settle, std::vector<world::SystemDeclaration>& systems) {
        systems.push_back(world::SystemDeclaration{
            .identity = begin, .phase = world::Phase::BeginTick, .reads = reads_, .first = true, .system = &begin_});
        systems.push_back(world::SystemDeclaration{.identity = settle,
                                                   .phase = world::Phase::Commit,
                                                   .reads = reads_,
                                                   .writes = writes_,
                                                   .first = true,
                                                   .system = &settle_});
    }

    /// Puts every attached entity at its parent's pose and offset, parents
    /// before children, and adds to `refused` each attachment that newly
    /// cannot follow.
    void follow(world::World& world, std::uint64_t& refused) {
        gather(world);
        stepped_ = true;
        followed_.clear();
        for (const Row& row : rows_) {
            const auto kBegan = std::ranges::lower_bound(began_, row.entity, {}, &Began::entity);
            const bool kWritten =
                kBegan != began_.end() && kBegan->entity == row.entity && !same(kBegan->pose, *row.pose);
            followed_.push_back(Followed{.entity = row.entity,
                                         .attach = *row.attach,
                                         .wrote = kWritten ? std::optional{*row.pose} : std::nullopt});
        }
        parentsFirst(rows_, &Row::parent);
        std::set<world::EntityHandle> refusedNow;
        for (const Row& row : rows_) {
            if (row.parent() == row.entity) {
                continue;
            }
            if (!place(world, row)) {
                refusedNow.insert(row.entity);
                refused += refused_.contains(row.entity) ? 0U : 1U;
            }
        }
        refused_ = std::move(refusedNow);
        for (Followed& each : followed_) {
            if (each.wrote.has_value()) {
                each.given = *poseOf(world, each.entity);
                if (same(each.given, *each.wrote)) {
                    each.wrote.reset();
                }
            }
        }
    }

    /// Where `entity`, which is at `now`, was shown to `moment`'s viewer; `bodies`
    /// gives the kept poses of one with a body, or nothing.
    template <typename Bodies>
    [[nodiscard]] Pose
    poseAt(world::EntityHandle entity, const Pose& now, const Moment& moment, Bodies bodies) const noexcept {
        // Up to what carries them all, through no more seats than there are.
        const auto kSeatOf = [this](world::EntityHandle each) {
            const auto kFound = std::ranges::lower_bound(seats_, each, {}, &Seat::entity);
            return kFound != seats_.end() && kFound->entity == each ? &*kFound : nullptr;
        };
        std::vector<const Attach*> seats;
        world::EntityHandle carrier = entity;
        for (const Seat* seat = kSeatOf(entity); seat != nullptr; seat = kSeatOf(carrier)) {
            if (seats.size() == seats_.size()) {
                return now;
            }
            seats.push_back(&seat->attach);
            carrier = seat->attach.parent;
        }
        const PosesKept<Pose>* kept = bodies(carrier);
        if (const auto kCarrier = carriers_.find(carrier); kept == nullptr && kCarrier != carriers_.end()) {
            kept = &kCarrier->second;
        }
        if (kept == nullptr || kept->poses.empty()) {
            return now;
        }
        PoseThen<Pose> then;
        if (carrier != moment.viewer) {
            then = poseThen(*kept, carrier, moment, between(moment, lastTick_, historyTicks_), lastTick_);
        }
        // What is not taken back is where it is: after the step that is further
        // on than the last pose kept.
        if (!then.pose.has_value() && (seats.empty() || !then.discontinuous)) {
            return now;
        }
        // One kept for less long than that is at the first there is. Its rotation
        // made unit, and then down again, each in the one above.
        Pose at = placed(then.pose.value_or(kept->poses[kept->since.value_or(lastTick_) % historyTicks_]), Attach{});
        for (; !seats.empty(); seats.pop_back()) {
            at = placed(at, *seats.back());
        }
        return at;
    }

private:
    /// Who is seated in what as the last tick ended.
    struct Seat {
        world::EntityHandle entity;
        Attach attach;
    };

    struct Row {
        world::EntityHandle entity;
        const Attach* attach = nullptr;
        world::Cell<Pose> pose;
        std::size_t depth = 0;

        [[nodiscard]] world::EntityHandle parent() const noexcept {
            return attach->parent;
        }
    };

    struct Began {
        world::EntityHandle entity;
        Pose pose;
    };

    /// One the step went by the seat of: the pose gameplay had written for it
    /// in that tick, where the step gave it another, and that.
    struct Followed {
        world::EntityHandle entity;
        Attach attach;
        std::optional<Pose> wrote;
        Pose given{};
    };

    class Begin final : public world::System {
    public:
        explicit Begin(Attachments& owner) noexcept : owner_(&owner) {
        }
        result::Status run(world::SystemContext& context) noexcept override {
            owner_->begin(context.world);
            return {};
        }

    private:
        Attachments* owner_;
    };

    class Settle final : public world::System {
    public:
        explicit Settle(Attachments& owner) noexcept : owner_(&owner) {
        }
        result::Status run(world::SystemContext& context) noexcept override {
            owner_->settle(context.world, context.tick.value);
            return {};
        }

    private:
        Attachments* owner_;
    };

    /// Whether they are one, bit for bit, as a Cell holds them.
    template <typename Value> [[nodiscard]] static bool same(const Value& left, const Value& right) noexcept {
        return std::memcmp(&left, &right, sizeof(Value)) == 0;
    }

    // Read through a const World: a read hands nothing out to be written, so
    // what replication let sleep stays asleep.
    [[nodiscard]] const Pose* poseOf(const world::World& world, world::EntityHandle entity) const noexcept {
        return entity.isNull() ? nullptr : static_cast<const Pose*>(world.getErased(entity, pose_));
    }

    void gather(world::World& world) {
        rows_.clear();
        query_->forEach(world, [this](world::EntityHandle entity, const Attach& attach, world::Cell<Pose> pose) {
            rows_.push_back(Row{.entity = entity, .attach = &attach, .pose = pose});
        });
    }

    /// Whether `row` could follow. One whose parent rests is not written, and
    /// stays asleep.
    [[nodiscard]] bool place(const world::World& world, const Row& row) const {
        const Pose* const kParent = poseOf(world, row.parent());
        if (row.depth == kAttachedInARing || kParent == nullptr || world.getErased(row.entity, body_) != nullptr) {
            return false;
        }
        row.pose.set(placed(*kParent, *row.attach));
        return true;
    }

    void begin(world::World& world) {
        gather(world);
        stepped_ = false;
        began_.clear();
        for (const Row& row : rows_) {
            began_.push_back(Began{.entity = row.entity, .pose = *row.pose});
        }
        std::ranges::sort(began_, {}, &Began::entity);
    }

    /// Who was let out since the step, or whose vehicle is gone, is where
    /// gameplay put them, and stays where the step left them if it put them
    /// nowhere; who got another seat is in it. Whoever hangs on one of them goes
    /// along. Nobody else is touched: what ran after the step may have moved
    /// them.
    void settle(world::World& world, std::uint64_t tick) {
        if (!stepped_) {
            return;
        }
        gather(world);
        if (!std::ranges::equal(rows_, followed_, [&](const Row& row, const Followed& each) {
                return row.entity == each.entity && same(*row.attach, each.attach) &&
                       (!each.wrote.has_value() || poseOf(world, row.parent()) != nullptr);
            })) {
            reseat(world);
        }
        if (historyTicks_ != 0) {
            keep(world, tick);
        }
    }

    void reseat(world::World& world) {
        std::set<world::EntityHandle> moved;
        for (const Followed& each : followed_) {
            const Pose* const kPose = each.wrote.has_value() ? poseOf(world, each.entity) : nullptr;
            const auto* const kAttach =
                static_cast<const Attach*>(std::as_const(world).getErased(each.entity, attach_));
            if (kPose != nullptr && same(*kPose, each.given) &&
                (kAttach == nullptr || kAttach->parent == each.entity || poseOf(world, kAttach->parent) == nullptr)) {
                *static_cast<Pose*>(world.writeErased(each.entity, pose_)) = *each.wrote;
                moved.insert(each.entity);
            }
        }
        std::ranges::sort(followed_, {}, &Followed::entity);
        parentsFirst(rows_, &Row::parent);
        for (const Row& row : rows_) {
            const auto kFound = std::ranges::lower_bound(followed_, row.entity, {}, &Followed::entity);
            const bool kSeated =
                kFound != followed_.end() && kFound->entity == row.entity && same(kFound->attach, *row.attach);
            if (row.parent() != row.entity && (!kSeated || moved.contains(row.parent())) && place(world, row)) {
                moved.insert(row.entity);
            }
        }
    }

    /// Keeps who is seated in what, and where what carries them is, but for the
    /// bodies, whose poses the physics keeps. It takes no more room than those may.
    void keep(const world::World& world, std::uint64_t tick) {
        lastTick_ = tick;
        seats_.clear();
        for (const Row& row : rows_) {
            if (row.parent() != row.entity && !row.parent().isNull() && world.getErased(row.entity, body_) == nullptr) {
                seats_.push_back(Seat{.entity = row.entity, .attach = *row.attach});
            }
        }
        std::ranges::sort(seats_, {}, &Seat::entity);
        std::set<world::EntityHandle> carrying;
        for (const Seat& seat : seats_) {
            const world::EntityHandle kCarrier = seat.attach.parent;
            if (!std::ranges::binary_search(seats_, kCarrier, {}, &Seat::entity) &&
                world.getErased(kCarrier, body_) == nullptr && poseOf(world, kCarrier) != nullptr) {
                carrying.insert(kCarrier);
            }
        }
        std::erase_if(carriers_, [&carrying](const auto& each) {
            return !carrying.contains(each.first);
        });
        const std::size_t kMost = kMaximumCompensationHistoryBytes / (sizeof(Pose) * historyTicks_);
        for (const world::EntityHandle kCarrier : carrying) {
            if (carriers_.size() >= kMost && !carriers_.contains(kCarrier)) {
                continue;
            }
            const auto* const kJumps =
                jumps_ ? static_cast<const world::Jumps*>(world.getErased(kCarrier, *jumps_)) : nullptr;
            carriers_[kCarrier].tell(
                tick, *poseOf(world, kCarrier), kJumps != nullptr ? kJumps->count : 0, historyTicks_);
        }
    }

    std::optional<world::Query<world::Read<Attach>, world::Change<Pose>>> query_;
    schema::ComponentRuntimeId attach_{};
    schema::ComponentRuntimeId pose_{};
    schema::ComponentRuntimeId body_{};
    std::optional<schema::ComponentRuntimeId> jumps_;
    std::vector<schema::ComponentRuntimeId> reads_;
    std::vector<schema::ComponentRuntimeId> writes_;
    // All of these are of one tick alone, so a World taken up from a checkpoint,
    // which lies between two, goes on as this one does.
    std::vector<Row> rows_;
    std::vector<Began> began_;
    std::vector<Followed> followed_;
    bool stepped_ = false;
    /// The attachments refused last step, so each is counted once.
    std::set<world::EntityHandle> refused_;
    std::uint32_t historyTicks_ = 0;
    // These reach back, for poseAt alone. No checkpoint holds them, as it holds
    // no body's poses of before: a World taken up from one takes nobody further
    // back than to it.
    std::uint64_t lastTick_ = 0;
    std::vector<Seat> seats_;
    std::map<world::EntityHandle, PosesKept<Pose>> carriers_;
    Begin begin_{*this};
    Settle settle_{*this};
};

} // namespace rawframe::physics
