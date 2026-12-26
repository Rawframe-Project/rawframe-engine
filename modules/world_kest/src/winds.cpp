#include "winds.h"

#include "rawframe/physics2d/components.h"
#include "rawframe/physics3d/components.h"
#include "rawframe/world/world.h"
#include "rawframe/world_kest/errors.h"
#include "rawframe/world_kest/layouts.h"

#include <array>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <span>
#include <utility>

namespace rawframe::world_kest {

namespace {

constexpr diagnostics::EventIdentity kNoVelocity{"world_kest", "wind_source_without_velocity"};

constexpr kest::Parameter kReal{kest::Slot::F64};
constexpr std::array<kest::Parameter, 3> kPlaceTakes = {kReal, kReal, kReal};
constexpr std::array<kest::Parameter, 1> kAirGives = {kest::Parameter{kest::Slot::Value, "rawframe.wind.Air"}};

/// `Wind.at(x, y, z)`.
void windDoor(kest::DoorCall& call, void* context) noexcept {
    const auto* const kWinds = static_cast<const GameWinds*>(context);
    call.spendFuel(kWinds != nullptr ? kWinds->sources() : 0);
    const wind::Vec kAir =
        kWinds != nullptr ? kWinds->field()->at({call.real(0), call.real(1), call.real(2)}) : wind::Vec{};
    if (!call.answerValue(std::as_bytes(std::span{kAir}))) {
        call.fail("the program's Air is not the engine's");
    }
}

class WindSystem final : public world::System {
public:
    explicit WindSystem(GameWinds& owner) noexcept : owner_(&owner) {
    }
    result::Status run(world::SystemContext& context) noexcept override {
        owner_->gather(context.world, context.emitter);
        return {};
    }

private:
    GameWinds* owner_;
};

} // namespace

std::unique_ptr<GameWinds> GameWinds::of(const GameDescription& game) {
    auto made = std::make_unique<GameWinds>();
    // The description was refused with two winds.
    if (const auto kWinds = componentsOf(game, "rawframe.model.Wind"); !kWinds.empty()) {
        made->windId_ = kWinds.front()->id;
    }
    for (const GameComponent* source : componentsOf(game, "rawframe.model.WindSource")) {
        made->sourceIds_.push_back(source->id);
    }
    return made->windId_.has_value() || !made->sourceIds_.empty() ? std::move(made) : nullptr;
}

GameWinds::GameWinds() noexcept = default;

GameWinds::~GameWinds() = default;

result::Status GameWinds::declareSystems(const schema::SchemaRegistry& registry,
                                         std::vector<world::SystemDeclaration>& systems) noexcept {
    const auto kQuery = [&](schema::ComponentTypeId id,
                            std::size_t size) -> result::Result<std::optional<world::ColumnQuery>> {
        const auto kFound = registry.find(id);
        if (!kFound.has_value()) {
            return std::nullopt;
        }
        if (registry.descriptor(*kFound).size != size) {
            return result::fail(result::ErrorClass::InvalidArgument,
                                kWorldKestDomain,
                                code(WorldKestError::BadGameLine),
                                "the program's rawframe.model wind is not the engine's");
        }
        reads_.push_back(*kFound);
        const std::array<world::ColumnTerm, 1> kTerms = {world::ColumnTerm{*kFound, world::Access::Read}};
        RAWFRAME_TRY_ASSIGN(world::ColumnQuery query, world::ColumnQuery::resolve(kTerms, registry));
        return std::optional{std::move(query)};
    };
    reads_.clear();
    sources_.clear();
    if (windId_.has_value()) {
        RAWFRAME_TRY_ASSIGN(wind_, kQuery(*windId_, sizeof(wind::Wind)));
    }
    for (const schema::ComponentTypeId kId : sourceIds_) {
        RAWFRAME_TRY_ASSIGN(std::optional<world::ColumnQuery> query, kQuery(kId, sizeof(wind::WindSource)));
        if (query.has_value()) {
            sources_.push_back(*std::move(query));
        }
    }
    for (auto& [kId, into] : {std::pair{physics3d::Pose3D::kComponentTypeId, &pose_},
                              std::pair{physics3d::Velocity3D::kComponentTypeId, &velocity_},
                              std::pair{physics2d::Pose2D::kComponentTypeId, &flatPose_},
                              std::pair{physics2d::Velocity2D::kComponentTypeId, &flatVelocity_}}) {
        into->reset();
        if (const auto kFound = registry.find(kId); kFound.has_value()) {
            *into = *kFound;
            reads_.push_back(*kFound);
        }
    }
    system_ = std::make_unique<WindSystem>(*this);
    systems.push_back(world::SystemDeclaration{.identity = kWindSystem,
                                               .phase = world::Phase::BeginTick,
                                               .reads = reads_,
                                               .first = true,
                                               .system = system_.get()});
    return {};
}

bool GameWinds::place(const world::World& world, world::EntityHandle entity, wind::Placed& placed) const {
    if (const auto* const kPose =
            pose_ ? static_cast<const physics3d::Pose3D*>(world.getErased(entity, *pose_)) : nullptr;
        kPose != nullptr) {
        placed.place = {kPose->x, kPose->y, kPose->z};
        placed.rotation = {kPose->qx, kPose->qy, kPose->qz, kPose->qw};
        return true;
    }
    const auto* const kFlat =
        flatPose_ ? static_cast<const physics2d::Pose2D*>(world.getErased(entity, *flatPose_)) : nullptr;
    if (kFlat == nullptr) {
        return false;
    }
    placed.place = {kFlat->x, kFlat->y, 0};
    // The turn that takes a source's forward, -Z, to the pose's +x: a quarter
    // about y, then by the pose's angle about z, of which this is twice the
    // half angle's cosine and sine; of any length, as a source's turn may be.
    const float kLength = std::sqrt((kFlat->c * kFlat->c) + (kFlat->s * kFlat->s));
    const bool kBack = kFlat->s == 0 && kFlat->c < 0;
    const float kCosine = kBack ? 0 : kLength > 0 ? kLength + kFlat->c : 1;
    const float kSine = kBack ? 1 : kFlat->s;
    placed.rotation = {kSine, -kCosine, kSine, kCosine};
    return true;
}

bool GameWinds::move(const world::World& world, world::EntityHandle entity, wind::Placed& placed) const {
    if (const auto* const kGoes =
            velocity_ ? static_cast<const physics3d::Velocity3D*>(world.getErased(entity, *velocity_)) : nullptr;
        kGoes != nullptr) {
        placed.velocity = {kGoes->x, kGoes->y, kGoes->z};
        return true;
    }
    if (const auto* const kFlat =
            flatVelocity_ ? static_cast<const physics2d::Velocity2D*>(world.getErased(entity, *flatVelocity_))
                          : nullptr;
        kFlat != nullptr) {
        placed.velocity = {kFlat->x, kFlat->y, 0};
        return true;
    }
    return false;
}

void GameWinds::gather(world::World& world, diagnostics::Emitter& emitter) {
    // The first in the World's order, as the picture takes it.
    std::optional<wind::Wind> blows;
    if (wind_.has_value()) {
        wind_->forEachChunk(world, [&](const world::ColumnChunk& chunk) {
            if (!blows.has_value() && !chunk.entities.empty()) {
                std::memcpy(&blows.emplace(), chunk.columns[0], sizeof(wind::Wind));
            }
        });
    }
    placed_.clear();
    const world::World& kWorld = world;
    for (world::ColumnQuery& query : sources_) {
        query.forEachChunk(world, [&](const world::ColumnChunk& chunk) {
            for (std::size_t row = 0; row < chunk.entities.size(); ++row) {
                const world::EntityHandle kEntity = chunk.entities[row];
                wind::Placed placed;
                if (!place(kWorld, kEntity, placed)) {
                    continue;
                }
                std::memcpy(
                    &placed.source, chunk.columns[0] + (row * sizeof(wind::WindSource)), sizeof(wind::WindSource));
                if (!move(kWorld, kEntity, placed) && placed.source.carry > 0 && !told_) {
                    told_ = true;
                    emitter.log(diagnostics::Severity::Warning,
                                kNoVelocity,
                                "a WindSource with a carry drags no air along: its entity has no velocity "
                                "(rawframe.physics3d.velocity, or physics2d's) to say how fast it goes",
                                {diagnostics::field("entity", std::uint64_t{kEntity.slot}),
                                 diagnostics::field("x", placed.place[0]),
                                 diagnostics::field("y", placed.place[1]),
                                 diagnostics::field("z", placed.place[2])});
                }
                placed_.push_back(placed);
            }
        });
    }
    *made_ = wind::Field{blows.value_or(wind::Wind{}), placed_};
}

const std::shared_ptr<const wind::Field>& GameWinds::field() const noexcept {
    return field_;
}

std::size_t GameWinds::sources() const noexcept {
    return placed_.size();
}

result::Status addWindDoors(kest::DoorTable& doors, const GameWinds* winds) {
    return doors.add(kest::Door{.name = "Wind.at",
                                .function = &windDoor,
                                .context = const_cast<GameWinds*>(winds),
                                .takes = kPlaceTakes,
                                .gives = kAirGives,
                                .safeForUntrusted = true});
}

} // namespace rawframe::world_kest
