#include "physics_doors.h"

#include "rawframe/world_replication/perception.h"

#include <algorithm>
#include <array>
#include <optional>
#include <span>
#include <type_traits>

namespace rawframe::world_kest {

namespace {

constexpr kest::Parameter kReal{kest::Slot::F64};
constexpr kest::Parameter kFloat{kest::Slot::F32};
constexpr kest::Parameter kClass{kest::Slot::U64};
constexpr kest::Parameter kSeen{kest::Slot::Value, "rawframe.replication.Perception"};

constexpr std::array<kest::Parameter, 4> kRayTakes = {kReal, kReal, kFloat, kFloat};
constexpr std::array<kest::Parameter, 5> kRayAtTakes = {kReal, kReal, kFloat, kFloat, kSeen};
constexpr std::array<kest::Parameter, 5> kRayAmongTakes = {kClass, kReal, kReal, kFloat, kFloat};
constexpr std::array<kest::Parameter, 6> kRayAtAmongTakes = {kClass, kReal, kReal, kFloat, kFloat, kSeen};
constexpr std::array<kest::Parameter, 1> kRayGives = {
    kest::Parameter{kest::Slot::Value, "rawframe.physics2d.RayHit2D"}};

constexpr std::array<kest::Parameter, 6> kRay3Takes = {kReal, kReal, kReal, kFloat, kFloat, kFloat};
constexpr std::array<kest::Parameter, 7> kRay3AtTakes = {kReal, kReal, kReal, kFloat, kFloat, kFloat, kSeen};
constexpr std::array<kest::Parameter, 7> kRay3AmongTakes = {kClass, kReal, kReal, kReal, kFloat, kFloat, kFloat};
constexpr std::array<kest::Parameter, 8> kRay3AtAmongTakes = {
    kClass, kReal, kReal, kReal, kFloat, kFloat, kFloat, kSeen};
constexpr std::array<kest::Parameter, 1> kRay3Gives = {
    kest::Parameter{kest::Slot::Value, "rawframe.physics3d.RayHit3D"}};

constexpr kest::Parameter kIndex{kest::Slot::U32};
constexpr std::array<kest::Parameter, 6> kCircleTakes = {kClass, kReal, kReal, kFloat, kFloat, kFloat};
constexpr std::array<kest::Parameter, 5> kOverlapCircleTakes = {kClass, kReal, kReal, kFloat, kIndex};
constexpr std::array<kest::Parameter, 1> kOverlapGives = {
    kest::Parameter{kest::Slot::Value, "rawframe.physics2d.Overlap2D"}};
constexpr std::array<kest::Parameter, 8> kSphereTakes = {kClass, kReal, kReal, kReal, kFloat, kFloat, kFloat, kFloat};
constexpr std::array<kest::Parameter, 6> kOverlapSphereTakes = {kClass, kReal, kReal, kReal, kFloat, kIndex};
constexpr std::array<kest::Parameter, 1> kOverlap3Gives = {
    kest::Parameter{kest::Slot::Value, "rawframe.physics3d.Overlap3D"}};

constexpr kest::Parameter kProbe2{kest::Slot::Value, "rawframe.physics2d.Probe2D"};
constexpr kest::Parameter kPose2{kest::Slot::Value, "rawframe.physics2d.Pose2D"};
constexpr kest::Parameter kProbe3{kest::Slot::Value, "rawframe.physics3d.Probe3D"};
constexpr kest::Parameter kPose3{kest::Slot::Value, "rawframe.physics3d.Pose3D"};
constexpr kest::Parameter kEntity{kest::Slot::Value, "rawframe.world.Entity"};
constexpr std::array<kest::Parameter, 3> kPoseAtTakes = {kEntity, kPose2, kSeen};
constexpr std::array<kest::Parameter, 3> kPose3AtTakes = {kEntity, kPose3, kSeen};
constexpr std::array<kest::Parameter, 2> kMetTakes = {kEntity, kIndex};
constexpr std::array<kest::Parameter, 1> kMetGives = {kEntity};
constexpr std::array<kest::Parameter, 1> kPoseGives = {kPose2};
constexpr std::array<kest::Parameter, 1> kPose3Gives = {kPose3};
constexpr std::array<kest::Parameter, 5> kShapeTakes = {kClass, kProbe2, kPose2, kFloat, kFloat};
constexpr std::array<kest::Parameter, 6> kShapeEachTakes = {kClass, kProbe2, kPose2, kFloat, kFloat, kIndex};
constexpr std::array<kest::Parameter, 4> kOverlapShapeTakes = {kClass, kProbe2, kPose2, kIndex};
constexpr std::array<kest::Parameter, 6> kEachTakes = {kClass, kReal, kReal, kFloat, kFloat, kIndex};
constexpr std::array<kest::Parameter, 6> kShape3Takes = {kClass, kProbe3, kPose3, kFloat, kFloat, kFloat};
constexpr std::array<kest::Parameter, 7> kShapeEach3Takes = {kClass, kProbe3, kPose3, kFloat, kFloat, kFloat, kIndex};
constexpr std::array<kest::Parameter, 4> kOverlapShape3Takes = {kClass, kProbe3, kPose3, kIndex};
constexpr std::array<kest::Parameter, 8> kEach3Takes = {kClass, kReal, kReal, kReal, kFloat, kFloat, kFloat, kIndex};

/// Takes back what one connection was sent, no further than it was sent, and
/// everything without a connection. Who saw nothing takes nothing back: tick
/// nought is what a client says that has nothing to show, and one that lies
/// too, not the oldest moment kept.
class SentGate final : public physics::RewindGate {
public:
    SentGate(const world_replication::InterestHistory* interest, const world_replication::Perception& seen) noexcept
        : interest_(interest), seen_(seen) {
    }
    [[nodiscard]] std::optional<std::uint64_t> since(world::EntityHandle entity) const noexcept override {
        if (seen_.baseTick == 0) {
            return std::nullopt;
        }
        return interest_ != nullptr ? interest_->sentSince(seen_.viewer, entity, seen_.baseTick)
                                    : std::optional<std::uint64_t>{0};
    }
    [[nodiscard]] std::optional<Own> own(world::EntityHandle entity) const noexcept override {
        const auto kLate = interest_ != nullptr ? interest_->lateStatesSeen(seen_, entity) : std::nullopt;
        return kLate.has_value()
                   ? std::optional{Own{.base = kLate->from, .fraction = kLate->fraction, .ticks = kLate->ticks}}
                   : std::nullopt;
    }

private:
    /// None for a moment no connection claimed.
    const world_replication::InterestHistory* interest_;
    world_replication::Perception seen_;
};

/// The moment a Perception names, gated by whether it saw anything, and by
/// what its connection was sent when a connection claimed it and the doors know
/// who was sent what.
struct Seen {
    physics::Moment moment;
    std::optional<SentGate> gate;
};

/// Reads the Perception argument into `seen`; false if it is not the
/// engine's.
[[nodiscard]] bool readSeen(kest::DoorCall& call, std::size_t argument, const PhysicsDoorContext& doors, Seen& seen) {
    world_replication::Perception perception;
    if (!call.value(argument, std::as_writable_bytes(std::span{&perception, 1}))) {
        call.fail("the program's Perception is not the engine's");
        return false;
    }
    const world_replication::InterestHistory* const kInterest = perception.viewer != 0 ? doors.interest : nullptr;
    const world_replication::StatesSeen kStates =
        kInterest != nullptr
            ? kInterest->statesSeen(perception)
            : world_replication::StatesSeen{.from = perception.baseTick, .fraction = perception.fraction};
    seen.moment = physics::Moment{.base = kStates.from,
                                  .fraction = kStates.fraction,
                                  .ticks = kStates.ticks,
                                  .gate = &seen.gate.emplace(kInterest, perception),
                                  .viewer = kInterest != nullptr ? kInterest->playerOf(perception.viewer)
                                                                 : world::EntityHandle{}};
    return true;
}

/// A 2D ray door: `Among` doors take the class first; `At` doors take the
/// moment seen last.
template <bool Among, bool At> void rayDoor(kest::DoorCall& call, void* context) noexcept {
    const PhysicsDoorContext& doors = *static_cast<const PhysicsDoorContext*>(context);
    const physics2d::Physics2DQueries* const kQueries = doors.queries;
    if (kQueries == nullptr) {
        call.fail("this World has no physics to ask");
        return;
    }
    constexpr std::size_t kFirst = Among ? 1 : 0;
    const std::uint64_t kAmong = Among ? static_cast<std::uint64_t>(call.integer(0)) : physics::kEveryClass;
    physics2d::RayHit2D hit;
    if constexpr (At) {
        Seen seen;
        if (!readSeen(call, kFirst + 4, doors, seen)) {
            return;
        }
        hit = kQueries->castRayAt(call.real(kFirst),
                                  call.real(kFirst + 1),
                                  static_cast<float>(call.real(kFirst + 2)),
                                  static_cast<float>(call.real(kFirst + 3)),
                                  seen.moment,
                                  kAmong);
    } else {
        hit = kQueries->castRay(call.real(kFirst),
                                call.real(kFirst + 1),
                                static_cast<float>(call.real(kFirst + 2)),
                                static_cast<float>(call.real(kFirst + 3)),
                                kAmong);
    }
    if (!call.answerValue(std::as_bytes(std::span{&hit, 1}))) {
        call.fail("the program's RayHit2D is not the engine's");
    }
}

/// The same in three dimensions.
template <bool Among, bool At> void ray3Door(kest::DoorCall& call, void* context) noexcept {
    const PhysicsDoorContext& doors = *static_cast<const PhysicsDoorContext*>(context);
    const physics3d::Physics3DQueries* const kQueries = doors.queries3d;
    if (kQueries == nullptr) {
        call.fail("this World has no physics to ask");
        return;
    }
    constexpr std::size_t kFirst = Among ? 1 : 0;
    const std::uint64_t kAmong = Among ? static_cast<std::uint64_t>(call.integer(0)) : physics::kEveryClass;
    physics3d::RayHit3D hit;
    if constexpr (At) {
        Seen seen;
        if (!readSeen(call, kFirst + 6, doors, seen)) {
            return;
        }
        hit = kQueries->castRayAt(call.real(kFirst),
                                  call.real(kFirst + 1),
                                  call.real(kFirst + 2),
                                  static_cast<float>(call.real(kFirst + 3)),
                                  static_cast<float>(call.real(kFirst + 4)),
                                  static_cast<float>(call.real(kFirst + 5)),
                                  seen.moment,
                                  kAmong);
    } else {
        hit = kQueries->castRay(call.real(kFirst),
                                call.real(kFirst + 1),
                                call.real(kFirst + 2),
                                static_cast<float>(call.real(kFirst + 3)),
                                static_cast<float>(call.real(kFirst + 4)),
                                static_cast<float>(call.real(kFirst + 5)),
                                kAmong);
    }
    if (!call.answerValue(std::as_bytes(std::span{&hit, 1}))) {
        call.fail("the program's RayHit3D is not the engine's");
    }
}

/// `Physics2D.castCircle(among, x, y, radius, towardX, towardY)`.
void circleDoor(kest::DoorCall& call, void* context) noexcept {
    const PhysicsDoorContext& doors = *static_cast<const PhysicsDoorContext*>(context);
    if (doors.queries == nullptr) {
        call.fail("this World has no physics to ask");
        return;
    }
    const physics2d::RayHit2D kHit = doors.queries->castCircle(call.real(1),
                                                               call.real(2),
                                                               static_cast<float>(call.real(3)),
                                                               static_cast<float>(call.real(4)),
                                                               static_cast<float>(call.real(5)),
                                                               static_cast<std::uint64_t>(call.integer(0)));
    if (!call.answerValue(std::as_bytes(std::span{&kHit, 1}))) {
        call.fail("the program's RayHit2D is not the engine's");
    }
}

/// `Physics3D.castSphere(among, x, y, z, radius, towardX, towardY, towardZ)`.
void sphereDoor(kest::DoorCall& call, void* context) noexcept {
    const PhysicsDoorContext& doors = *static_cast<const PhysicsDoorContext*>(context);
    if (doors.queries3d == nullptr) {
        call.fail("this World has no physics to ask");
        return;
    }
    const physics3d::RayHit3D kHit = doors.queries3d->castSphere(call.real(1),
                                                                 call.real(2),
                                                                 call.real(3),
                                                                 static_cast<float>(call.real(4)),
                                                                 static_cast<float>(call.real(5)),
                                                                 static_cast<float>(call.real(6)),
                                                                 static_cast<float>(call.real(7)),
                                                                 static_cast<std::uint64_t>(call.integer(0)));
    if (!call.answerValue(std::as_bytes(std::span{&kHit, 1}))) {
        call.fail("the program's RayHit3D is not the engine's");
    }
}

/// What each shape a question is told of costs its program, in the work
/// `DoorCall::spendFuel` counts: as much as some sixty instructions.
constexpr std::uint64_t kShapeWork = std::uint64_t{64} * 64;

/// A question in bytes: its door, then what it was asked.
class Question {
public:
    explicit Question(kest::DoorFunction door) noexcept {
        add(door);
    }
    template <typename Value> void add(const Value& value) noexcept {
        static_assert(std::is_trivially_copyable_v<Value>);
        const auto kBytes = std::as_bytes(std::span{&value, 1});
        std::ranges::copy(kBytes, bytes_.begin() + static_cast<std::ptrdiff_t>(size_));
        size_ += kBytes.size();
    }
    [[nodiscard]] std::span<const std::byte> bytes() const noexcept {
        return std::span{bytes_}.first(size_);
    }

private:
    std::array<std::byte, 160> bytes_{};
    std::size_t size_ = 0;
};

/// The answer to `question`: the one held, or what `ask` writes into it, charged
/// for the shapes the physics told it of.
template <typename Ask>
const HeldAnswers::Answer&
answerTo(kest::DoorCall& call, HeldAnswers& held, const Question& question, const auto& queries, Ask ask) {
    const auto [kAnswer, kHeld] = held.of(question.bytes());
    if (!kHeld) {
        ask(*kAnswer);
        call.spendFuel(kShapeWork * queries.toldLast());
    }
    return *kAnswer;
}

/// Answers with how many bodies overlap, and the one at `index`.
void answerOverlap(kest::DoorCall& call, const HeldAnswers::Answer& answer, std::int64_t index) noexcept {
    // Both dimensions answer with the same layout.
    static_assert(sizeof(physics2d::Overlap2D) == sizeof(physics3d::Overlap3D));
    const auto kAt = static_cast<std::size_t>(index);
    const physics2d::Overlap2D kFound{.count = static_cast<std::uint32_t>(answer.found.size()),
                                      .entity = kAt < answer.found.size() ? answer.found[kAt] : world::EntityHandle{}};
    if (!call.answerValue(std::as_bytes(std::span{&kFound, 1}))) {
        call.fail("the program's overlap answer is not the engine's");
    }
}

/// An overlap door: how many bodies overlap, and the one at the index
/// asked, the last argument.
template <bool Three> void overlapDoor(kest::DoorCall& call, void* context) noexcept {
    PhysicsDoorContext& doors = *static_cast<PhysicsDoorContext*>(context);
    const std::uint64_t kAmong = static_cast<std::uint64_t>(call.integer(0));
    Question question{&overlapDoor<Three>};
    question.add(kAmong);
    constexpr std::size_t kLast = Three ? 5 : 4;
    for (std::size_t at = 1; at < kLast; ++at) {
        question.add(call.real(at));
    }
    if constexpr (Three) {
        if (doors.queries3d == nullptr) {
            call.fail("this World has no physics to ask");
            return;
        }
        answerOverlap(call,
                      answerTo(call,
                               doors.held,
                               question,
                               *doors.queries3d,
                               [&](HeldAnswers::Answer& into) {
                                   doors.queries3d->overlapSphere(call.real(1),
                                                                  call.real(2),
                                                                  call.real(3),
                                                                  static_cast<float>(call.real(4)),
                                                                  kAmong,
                                                                  into.found);
                               }),
                      call.integer(kLast));
    } else {
        if (doors.queries == nullptr) {
            call.fail("this World has no physics to ask");
            return;
        }
        answerOverlap(
            call,
            answerTo(call,
                     doors.held,
                     question,
                     *doors.queries,
                     [&](HeldAnswers::Answer& into) {
                         doors.queries->overlapCircle(
                             call.real(1), call.real(2), static_cast<float>(call.real(3)), kAmong, into.found);
                     }),
            call.integer(kLast));
    }
}

/// What differs between the dimensions for the doors below.
struct Flat {
    using Probe = physics2d::Probe2D;
    using Pose = physics2d::Pose2D;
    using Hit = physics2d::RayHit2D;
    using Overlap = physics2d::Overlap2D;
    static constexpr std::size_t kAxes = 2;
    [[nodiscard]] static const physics2d::Physics2DQueries* in(const PhysicsDoorContext& doors) noexcept {
        return doors.queries;
    }
    [[nodiscard]] static auto& hits(auto& answer) noexcept {
        return answer.hits2d;
    }
};
struct Deep {
    using Probe = physics3d::Probe3D;
    using Pose = physics3d::Pose3D;
    using Hit = physics3d::RayHit3D;
    using Overlap = physics3d::Overlap3D;
    static constexpr std::size_t kAxes = 3;
    [[nodiscard]] static const physics3d::Physics3DQueries* in(const PhysicsDoorContext& doors) noexcept {
        return doors.queries3d;
    }
    [[nodiscard]] static auto& hits(auto& answer) noexcept {
        return answer.hits3d;
    }
};

/// `poseAt(entity, now, seen)`.
template <typename Of> void poseAtDoor(kest::DoorCall& call, void* context) noexcept {
    const PhysicsDoorContext& doors = *static_cast<const PhysicsDoorContext*>(context);
    const auto* const kQueries = Of::in(doors);
    if (kQueries == nullptr) {
        call.fail("this World has no physics to ask");
        return;
    }
    world::EntityHandle entity;
    typename Of::Pose now;
    if (!call.value(0, std::as_writable_bytes(std::span{&entity, 1})) ||
        !call.value(1, std::as_writable_bytes(std::span{&now, 1}))) {
        call.fail("the program's Entity or pose is not the engine's");
        return;
    }
    Seen seen;
    if (!readSeen(call, 2, doors, seen)) {
        return;
    }
    const typename Of::Pose kThen = kQueries->poseAt(entity, now, seen.moment);
    if (!call.answerValue(std::as_bytes(std::span{&kThen, 1}))) {
        call.fail("the program's pose is not the engine's");
    }
}

/// Who began, or ended, to overlap the first argument in the last step, the
/// second argument's in turn.
template <typename Of, bool Exited> void metDoor(kest::DoorCall& call, void* context) noexcept {
    const auto* const kQueries = Of::in(*static_cast<const PhysicsDoorContext*>(context));
    if (kQueries == nullptr) {
        call.fail("this World has no physics to ask");
        return;
    }
    world::EntityHandle entity;
    if (!call.value(0, std::as_writable_bytes(std::span{&entity, 1}))) {
        call.fail("the program's Entity is not the engine's");
        return;
    }
    const auto kWhich = static_cast<std::uint32_t>(call.integer(1));
    const world::EntityHandle kMet = Exited ? kQueries->exited(entity, kWhich) : kQueries->entered(entity, kWhich);
    if (!call.answerValue(std::as_bytes(std::span{&kMet, 1}))) {
        call.fail("the program's Entity is not the engine's");
    }
}

/// Answers with the hit at `index`, none past the last.
template <typename Of>
void answerHit(kest::DoorCall& call, const HeldAnswers::Answer& answer, std::int64_t index) noexcept {
    const auto& kHits = Of::hits(answer);
    const auto kAt = static_cast<std::size_t>(index);
    const typename Of::Hit kHit = kAt < kHits.size() ? kHits[kAt] : typename Of::Hit{};
    if (!call.answerValue(std::as_bytes(std::span{&kHit, 1}))) {
        call.fail("the program's hit is not the engine's");
    }
}

/// Reads a shape and where it is, the second and third arguments.
template <typename Of>
[[nodiscard]] bool readShape(kest::DoorCall& call, typename Of::Probe& probe, typename Of::Pose& pose) {
    if (!call.value(1, std::as_writable_bytes(std::span{&probe, 1})) ||
        !call.value(2, std::as_writable_bytes(std::span{&pose, 1}))) {
        call.fail("the program's probe or pose is not the engine's");
        return false;
    }
    return true;
}

/// `castShape(among, probe, from, toward...)`, and `castShapeEach`, which
/// takes an index after them.
template <typename Of, bool Each> void shapeDoor(kest::DoorCall& call, void* context) noexcept {
    PhysicsDoorContext& doors = *static_cast<PhysicsDoorContext*>(context);
    const auto* const kQueries = Of::in(doors);
    if (kQueries == nullptr) {
        call.fail("this World has no physics to ask");
        return;
    }
    typename Of::Probe probe;
    typename Of::Pose from;
    if (!readShape<Of>(call, probe, from)) {
        return;
    }
    std::array<float, Of::kAxes> toward{};
    for (std::size_t axis = 0; axis < Of::kAxes; ++axis) {
        toward[axis] = static_cast<float>(call.real(3 + axis));
    }
    const auto kAmong = static_cast<std::uint64_t>(call.integer(0));
    if constexpr (Each) {
        Question question{&shapeDoor<Of, Each>};
        question.add(kAmong);
        question.add(probe);
        question.add(from);
        question.add(toward);
        answerHit<Of>(call,
                      answerTo(call,
                               doors.held,
                               question,
                               *kQueries,
                               [&](HeldAnswers::Answer& into) {
                                   kQueries->castShapeEach(probe, from, toward, kAmong, Of::hits(into));
                               }),
                      call.integer(3 + Of::kAxes));
    } else {
        const typename Of::Hit kHit = kQueries->castShape(probe, from, toward, kAmong);
        call.spendFuel(kShapeWork * kQueries->toldLast());
        if (!call.answerValue(std::as_bytes(std::span{&kHit, 1}))) {
            call.fail("the program's hit is not the engine's");
        }
    }
}

/// `overlapShape(among, probe, at, index)`.
template <typename Of> void overlapShapeDoor(kest::DoorCall& call, void* context) noexcept {
    PhysicsDoorContext& doors = *static_cast<PhysicsDoorContext*>(context);
    const auto* const kQueries = Of::in(doors);
    if (kQueries == nullptr) {
        call.fail("this World has no physics to ask");
        return;
    }
    typename Of::Probe probe;
    typename Of::Pose at;
    if (!readShape<Of>(call, probe, at)) {
        return;
    }
    const auto kAmong = static_cast<std::uint64_t>(call.integer(0));
    Question question{&overlapShapeDoor<Of>};
    question.add(kAmong);
    question.add(probe);
    question.add(at);
    answerOverlap(call,
                  answerTo(call,
                           doors.held,
                           question,
                           *kQueries,
                           [&](HeldAnswers::Answer& into) {
                               kQueries->overlapShape(probe, at, kAmong, into.found);
                           }),
                  call.integer(3));
}

/// `castRayEach(among, origin..., toward..., index)`.
template <typename Of> void eachDoor(kest::DoorCall& call, void* context) noexcept {
    PhysicsDoorContext& doors = *static_cast<PhysicsDoorContext*>(context);
    const auto* const kQueries = Of::in(doors);
    if (kQueries == nullptr) {
        call.fail("this World has no physics to ask");
        return;
    }
    const auto kAmong = static_cast<std::uint64_t>(call.integer(0));
    constexpr std::size_t kLast = 1 + 2 * Of::kAxes;
    Question question{&eachDoor<Of>};
    question.add(kAmong);
    for (std::size_t at = 1; at < kLast; ++at) {
        question.add(call.real(at));
    }
    const HeldAnswers::Answer& kAnswer =
        answerTo(call, doors.held, question, *kQueries, [&](HeldAnswers::Answer& into) {
            if constexpr (Of::kAxes == 3) {
                kQueries->castRayEach(call.real(1),
                                      call.real(2),
                                      call.real(3),
                                      static_cast<float>(call.real(4)),
                                      static_cast<float>(call.real(5)),
                                      static_cast<float>(call.real(6)),
                                      kAmong,
                                      into.hits3d);
            } else {
                kQueries->castRayEach(call.real(1),
                                      call.real(2),
                                      static_cast<float>(call.real(3)),
                                      static_cast<float>(call.real(4)),
                                      kAmong,
                                      into.hits2d);
            }
        });
    answerHit<Of>(call, kAnswer, call.integer(kLast));
}

} // namespace

void HeldAnswers::begin(world::SystemContext& /*context*/) noexcept {
    forget();
    running_ = true;
}

void HeldAnswers::end(bool /*kept*/) noexcept {
    forget();
    running_ = false;
}

void HeldAnswers::forget() noexcept {
    for (Answer& each : answers_) {
        each.question.clear();
        each.asked = 0;
    }
}

std::pair<HeldAnswers::Answer*, bool> HeldAnswers::of(std::span<const std::byte> question) {
    ++asked_;
    if (const auto kSame = std::ranges::find_if(answers_,
                                                [&](const Answer& each) {
                                                    return std::ranges::equal(each.question, question);
                                                });
        kSame != answers_.end()) {
        kSame->asked = asked_;
        return {&*kSame, true};
    }
    Answer& oldest = *std::ranges::min_element(answers_, {}, &Answer::asked);
    oldest.question.clear();
    if (running_) {
        oldest.question.assign(question.begin(), question.end());
        oldest.asked = asked_;
    }
    return {&oldest, false};
}

result::Status addPhysicsDoors(kest::DoorTable& doors, std::uint8_t dimensions, const PhysicsDoorContext* context) {
    auto* const kContext = const_cast<PhysicsDoorContext*>(context);
    if (dimensions == 3) {
        RAWFRAME_TRY(doors.add(kest::Door{.name = "Physics3D.castRay",
                                          .function = &ray3Door<false, false>,
                                          .context = kContext,
                                          .takes = kRay3Takes,
                                          .gives = kRay3Gives}));
        RAWFRAME_TRY(doors.add(kest::Door{.name = "Physics3D.castRayAt",
                                          .function = &ray3Door<false, true>,
                                          .context = kContext,
                                          .takes = kRay3AtTakes,
                                          .gives = kRay3Gives}));
        RAWFRAME_TRY(doors.add(kest::Door{.name = "Physics3D.castRayAmong",
                                          .function = &ray3Door<true, false>,
                                          .context = kContext,
                                          .takes = kRay3AmongTakes,
                                          .gives = kRay3Gives}));
        RAWFRAME_TRY(doors.add(kest::Door{.name = "Physics3D.castRayAtAmong",
                                          .function = &ray3Door<true, true>,
                                          .context = kContext,
                                          .takes = kRay3AtAmongTakes,
                                          .gives = kRay3Gives}));
        RAWFRAME_TRY(doors.add(kest::Door{.name = "Physics3D.entered",
                                          .function = &metDoor<Deep, false>,
                                          .context = kContext,
                                          .takes = kMetTakes,
                                          .gives = kMetGives}));
        RAWFRAME_TRY(doors.add(kest::Door{.name = "Physics3D.exited",
                                          .function = &metDoor<Deep, true>,
                                          .context = kContext,
                                          .takes = kMetTakes,
                                          .gives = kMetGives}));
        RAWFRAME_TRY(doors.add(kest::Door{.name = "Physics3D.poseAt",
                                          .function = &poseAtDoor<Deep>,
                                          .context = kContext,
                                          .takes = kPose3AtTakes,
                                          .gives = kPose3Gives}));
        RAWFRAME_TRY(doors.add(kest::Door{.name = "Physics3D.castSphere",
                                          .function = &sphereDoor,
                                          .context = kContext,
                                          .takes = kSphereTakes,
                                          .gives = kRay3Gives}));
        RAWFRAME_TRY(doors.add(kest::Door{.name = "Physics3D.castShape",
                                          .function = &shapeDoor<Deep, false>,
                                          .context = kContext,
                                          .takes = kShape3Takes,
                                          .gives = kRay3Gives}));
        RAWFRAME_TRY(doors.add(kest::Door{.name = "Physics3D.castShapeEach",
                                          .function = &shapeDoor<Deep, true>,
                                          .context = kContext,
                                          .takes = kShapeEach3Takes,
                                          .gives = kRay3Gives}));
        RAWFRAME_TRY(doors.add(kest::Door{.name = "Physics3D.castRayEach",
                                          .function = &eachDoor<Deep>,
                                          .context = kContext,
                                          .takes = kEach3Takes,
                                          .gives = kRay3Gives}));
        RAWFRAME_TRY(doors.add(kest::Door{.name = "Physics3D.overlapShape",
                                          .function = &overlapShapeDoor<Deep>,
                                          .context = kContext,
                                          .takes = kOverlapShape3Takes,
                                          .gives = kOverlap3Gives}));
        return doors.add(kest::Door{.name = "Physics3D.overlapSphere",
                                    .function = &overlapDoor<true>,
                                    .context = kContext,
                                    .takes = kOverlapSphereTakes,
                                    .gives = kOverlap3Gives});
    }
    RAWFRAME_TRY(doors.add(kest::Door{.name = "Physics2D.castRay",
                                      .function = &rayDoor<false, false>,
                                      .context = kContext,
                                      .takes = kRayTakes,
                                      .gives = kRayGives}));
    RAWFRAME_TRY(doors.add(kest::Door{.name = "Physics2D.castRayAt",
                                      .function = &rayDoor<false, true>,
                                      .context = kContext,
                                      .takes = kRayAtTakes,
                                      .gives = kRayGives}));
    RAWFRAME_TRY(doors.add(kest::Door{.name = "Physics2D.castRayAmong",
                                      .function = &rayDoor<true, false>,
                                      .context = kContext,
                                      .takes = kRayAmongTakes,
                                      .gives = kRayGives}));
    RAWFRAME_TRY(doors.add(kest::Door{.name = "Physics2D.castRayAtAmong",
                                      .function = &rayDoor<true, true>,
                                      .context = kContext,
                                      .takes = kRayAtAmongTakes,
                                      .gives = kRayGives}));
    RAWFRAME_TRY(doors.add(kest::Door{.name = "Physics2D.entered",
                                      .function = &metDoor<Flat, false>,
                                      .context = kContext,
                                      .takes = kMetTakes,
                                      .gives = kMetGives}));
    RAWFRAME_TRY(doors.add(kest::Door{.name = "Physics2D.exited",
                                      .function = &metDoor<Flat, true>,
                                      .context = kContext,
                                      .takes = kMetTakes,
                                      .gives = kMetGives}));
    RAWFRAME_TRY(doors.add(kest::Door{.name = "Physics2D.poseAt",
                                      .function = &poseAtDoor<Flat>,
                                      .context = kContext,
                                      .takes = kPoseAtTakes,
                                      .gives = kPoseGives}));
    RAWFRAME_TRY(doors.add(kest::Door{.name = "Physics2D.castCircle",
                                      .function = &circleDoor,
                                      .context = kContext,
                                      .takes = kCircleTakes,
                                      .gives = kRayGives}));
    RAWFRAME_TRY(doors.add(kest::Door{.name = "Physics2D.castShape",
                                      .function = &shapeDoor<Flat, false>,
                                      .context = kContext,
                                      .takes = kShapeTakes,
                                      .gives = kRayGives}));
    RAWFRAME_TRY(doors.add(kest::Door{.name = "Physics2D.castShapeEach",
                                      .function = &shapeDoor<Flat, true>,
                                      .context = kContext,
                                      .takes = kShapeEachTakes,
                                      .gives = kRayGives}));
    RAWFRAME_TRY(doors.add(kest::Door{.name = "Physics2D.castRayEach",
                                      .function = &eachDoor<Flat>,
                                      .context = kContext,
                                      .takes = kEachTakes,
                                      .gives = kRayGives}));
    RAWFRAME_TRY(doors.add(kest::Door{.name = "Physics2D.overlapShape",
                                      .function = &overlapShapeDoor<Flat>,
                                      .context = kContext,
                                      .takes = kOverlapShapeTakes,
                                      .gives = kOverlapGives}));
    return doors.add(kest::Door{.name = "Physics2D.overlapCircle",
                                .function = &overlapDoor<false>,
                                .context = kContext,
                                .takes = kOverlapCircleTakes,
                                .gives = kOverlapGives});
}

} // namespace rawframe::world_kest
