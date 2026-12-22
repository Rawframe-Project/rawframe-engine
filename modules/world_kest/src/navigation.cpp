#include "navigation.h"

#include <algorithm>
#include <array>
#include <bit>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <optional>
#include <utility>

namespace rawframe::world_kest {

namespace {

constexpr diagnostics::EventIdentity kNavigationSummary{"world_kest", "navigation_summary"};
constexpr diagnostics::EventIdentity kNavigationGridSummary{"world_kest", "navigation_grid_summary"};

/// A tile's side, in cells.
constexpr std::int32_t kTileCells = 64;

/// The way's next step, as `rawframe.navigation.Step` lays it out.
struct Step {
    double x = 0;
    double y = 0;
    double z = 0;
    float remaining = 0;
    bool found = false;
};

constexpr kest::Parameter kReal{kest::Slot::F64};
constexpr std::array<kest::Parameter, 6> kNextTakes = {kReal, kReal, kReal, kReal, kReal, kReal};
constexpr std::array<kest::Parameter, 1> kNextGives = {kest::Parameter{kest::Slot::Value, "rawframe.navigation.Step"}};

constexpr std::array<kest::Parameter, 7> kWithinTakes = {
    kReal, kReal, kReal, kReal, kReal, kReal, kest::Parameter{kest::Slot::U64}};
constexpr std::array<kest::Parameter, 1> kAreaTakes = {kest::Parameter{kest::Slot::Text}};
constexpr std::array<kest::Parameter, 1> kAreaGives = {kest::Parameter{kest::Slot::U32}};

/// The next step from the call's first six arguments, under `costs`.
void answerNext(kest::DoorCall& call, GameNavmesh* owner, const navigation::PathCosts* costs) noexcept {
    const navigation::Point kFrom{call.real(0), call.real(1), call.real(2)};
    const navigation::Point kTo{call.real(3), call.real(4), call.real(5)};
    Step step{.x = kFrom[0], .y = kFrom[1], .z = kFrom[2]};
    navigation::Navmesh* const kNavmesh = owner != nullptr ? owner->navmesh() : nullptr;
    if (kNavmesh != nullptr) {
        const auto kPath = kNavmesh->path(kFrom, kTo, 2, costs);
        if (kPath.has_value() && !kPath->points.empty()) {
            const navigation::Point& kNext = kPath->points.size() > 1 ? kPath->points[1] : kPath->points[0];
            step = Step{.x = kNext[0],
                        .y = kNext[1],
                        .z = kNext[2],
                        .remaining = static_cast<float>(kPath->length),
                        .found = kPath->end == navigation::PathEnd::Reached};
        }
    }
    if (!call.answerValue(std::as_bytes(std::span{&step, 1}))) {
        call.fail("the program's Step is not the engine's");
    }
}

/// `Navigation.next(fromX, fromY, fromZ, toX, toY, toZ)`.
void nextDoor(kest::DoorCall& call, void* context) noexcept {
    auto* const kOwner = static_cast<GameNavmesh*>(context);
    answerNext(call, kOwner, kOwner != nullptr ? &kOwner->costs() : nullptr);
}

/// `Navigation.nextWithin(fromX, fromY, fromZ, toX, toY, toZ, usable)`.
void nextWithinDoor(kest::DoorCall& call, void* context) noexcept {
    auto* const kOwner = static_cast<GameNavmesh*>(context);
    navigation::PathCosts costs = kOwner != nullptr ? kOwner->costs() : navigation::PathCosts{};
    costs.usable = static_cast<std::uint64_t>(call.integer(6));
    answerNext(call, kOwner, &costs);
}

/// `Navigation.flow(fromX, fromY, fromZ, toX, toY, toZ)`.
void flowDoor(kest::DoorCall& call, void* context) noexcept {
    auto* const kOwner = static_cast<GameNavmesh*>(context);
    const navigation::Point kFrom{call.real(0), call.real(1), call.real(2)};
    const navigation::Point kTo{call.real(3), call.real(4), call.real(5)};
    Step step{.x = kFrom[0], .y = kFrom[1], .z = kFrom[2]};
    if (kOwner != nullptr) {
        if (const auto kFlow = kOwner->flow(kFrom, kTo); kFlow.has_value() && kFlow->found) {
            step = Step{.x = kFlow->toward[0],
                        .y = kFlow->toward[1],
                        .z = kFlow->toward[2],
                        .remaining = static_cast<float>(kFlow->remaining),
                        .found = true};
        }
    }
    if (!call.answerValue(std::as_bytes(std::span{&step, 1}))) {
        call.fail("the program's Step is not the engine's");
    }
}

/// `Navigation.area(name)`.
void areaDoor(kest::DoorCall& call, void* context) noexcept {
    const auto* const kAreas = static_cast<const std::vector<GameArea>*>(context);
    std::int64_t number = 0;
    if (kAreas != nullptr) {
        const auto kFound = std::ranges::find(*kAreas, call.text(0), &GameArea::name);
        number = kFound != kAreas->end() ? 2 + (kFound - kAreas->begin()) : 0;
    }
    call.answerInteger(number);
}

/// The way's next turn across a grid, as `rawframe.navigation.GridStep`
/// lays it out.
constexpr std::array<kest::Parameter, 6> kGridTakes = {
    kest::Parameter{kest::Slot::U64}, kReal, kReal, kReal, kReal, kest::Parameter{kest::Slot::Bool}};
constexpr std::array<kest::Parameter, 1> kGridGives = {
    kest::Parameter{kest::Slot::Value, "rawframe.navigation.GridStep"}};

/// The cell a point of the map lies in, its meters from the map's top-left
/// corner with +Y up; none outside the grid.
std::optional<navigation::GridCell> cellAt(const navigation::Grid& grid, double cell, double x, double y) noexcept {
    const double kColumn = std::floor(x / cell);
    const double kRow = std::floor(-y / cell);
    if (!std::isfinite(kColumn) || !std::isfinite(kRow) || kColumn < 0 || kRow < 0 || kColumn >= grid.columns() ||
        kRow >= grid.rows()) {
        return std::nullopt;
    }
    return navigation::GridCell{.column = static_cast<std::int32_t>(kColumn), .row = static_cast<std::int32_t>(kRow)};
}

/// `Navigation.gridNext(tilemap, fromX, fromY, toX, toY, diagonal)`.
void gridNextDoor(kest::DoorCall& call, void* context) noexcept {
    auto* const kGrids = static_cast<GameGrids*>(context);
    const double kFromX = call.real(1);
    const double kFromY = call.real(2);
    const GridStep kStep = kGrids != nullptr ? kGrids->step(static_cast<std::uint64_t>(call.integer(0)),
                                                            kFromX,
                                                            kFromY,
                                                            call.real(3),
                                                            call.real(4),
                                                            call.boolean(5))
                                             : GridStep{.x = kFromX, .y = kFromY};
    if (!call.answerValue(std::as_bytes(std::span{&kStep, 1}))) {
        call.fail("the program's GridStep is not the engine's");
    }
}

/// `Navigation.gridFlow(tilemap, fromX, fromY, toX, toY, diagonal)`.
void gridFlowDoor(kest::DoorCall& call, void* context) noexcept {
    auto* const kGrids = static_cast<GameGrids*>(context);
    const double kFromX = call.real(1);
    const double kFromY = call.real(2);
    const GridStep kStep = kGrids != nullptr ? kGrids->flowStep(static_cast<std::uint64_t>(call.integer(0)),
                                                                kFromX,
                                                                kFromY,
                                                                call.real(3),
                                                                call.real(4),
                                                                call.boolean(5))
                                             : GridStep{.x = kFromX, .y = kFromY};
    if (!call.answerValue(std::as_bytes(std::span{&kStep, 1}))) {
        call.fail("the program's GridStep is not the engine's");
    }
}

/// The bake as a system of the World.
class BakeSystem final : public world::System {
public:
    explicit BakeSystem(GameNavmesh& owner) noexcept : owner_(&owner) {
    }
    result::Status run(world::SystemContext& context) noexcept override {
        owner_->bake(context.world);
        return {};
    }

private:
    GameNavmesh* owner_;
};

constexpr std::array<std::string_view, 1> kAfter = {physics3d::kStepSystem};

/// The avoid system, before the 3D physics step.
class AvoidSystem final : public world::System {
public:
    explicit AvoidSystem(GameNavmesh& owner) noexcept : owner_(&owner) {
    }
    result::Status run(world::SystemContext& context) noexcept override {
        return owner_->avoid(context.world,
                             static_cast<double>(context.rate.seconds) / static_cast<double>(context.rate.ticks));
    }

private:
    GameNavmesh* owner_;
};

constexpr std::array<std::string_view, 1> kBeforeTheStep = {physics3d::kStepSystem};

constexpr std::array<schema::ComponentField, 5> kAgentFields = {{
    {"radius", offsetof(NavigationAgent, radius), schema::FieldType::F32},
    {"maxSpeed", offsetof(NavigationAgent, maxSpeed), schema::FieldType::F32},
    {"priority", offsetof(NavigationAgent, priority), schema::FieldType::F32},
    {"velocityX", offsetof(NavigationAgent, velocityX), schema::FieldType::F32},
    {"velocityZ", offsetof(NavigationAgent, velocityZ), schema::FieldType::F32},
}};

constexpr schema::ComponentLayout kAgentLayout{.id = NavigationAgent::kComponentTypeId,
                                               .name = NavigationAgent::kComponentName,
                                               .scriptType = "Agent",
                                               .size = sizeof(NavigationAgent),
                                               .alignment = alignof(NavigationAgent),
                                               .fields = kAgentFields};

constexpr std::array<schema::ComponentField, 2> kAvoidLayersFields = {{
    {"layers", offsetof(NavigationAvoidLayers, layers), schema::FieldType::U32},
    {"ignores", offsetof(NavigationAvoidLayers, ignores), schema::FieldType::U32},
}};

constexpr schema::ComponentLayout kAvoidLayersLayout{.id = NavigationAvoidLayers::kComponentTypeId,
                                                     .name = NavigationAvoidLayers::kComponentName,
                                                     .scriptType = "AvoidLayers",
                                                     .size = sizeof(NavigationAvoidLayers),
                                                     .alignment = alignof(NavigationAvoidLayers),
                                                     .fields = kAvoidLayersFields};

constexpr std::array<schema::ComponentField, 4> kObstacleFields = {{
    {"radius", offsetof(NavigationObstacle, radius), schema::FieldType::F32},
    {"halfX", offsetof(NavigationObstacle, halfX), schema::FieldType::F32},
    {"halfZ", offsetof(NavigationObstacle, halfZ), schema::FieldType::F32},
    {"layers", offsetof(NavigationObstacle, layers), schema::FieldType::U32},
}};

constexpr schema::ComponentLayout kObstacleLayout{.id = NavigationObstacle::kComponentTypeId,
                                                  .name = NavigationObstacle::kComponentName,
                                                  .scriptType = "Obstacle",
                                                  .size = sizeof(NavigationObstacle),
                                                  .alignment = alignof(NavigationObstacle),
                                                  .fields = kObstacleFields};

/// Avoidance's ranges (Maul Nav's): a coordinate within a trillion meters
/// of the origin, a speed or radius within a million.
constexpr double kFarthest = 1.0e12;
constexpr double kFastest = 1.0e6;
constexpr double kWidest = 1.0e6;

/// An entity's id for avoidance, which orders neighbours at equal
/// distances.
std::uint64_t avoidanceId(world::EntityHandle entity) noexcept {
    return (std::uint64_t{entity.slot} << 32U) | entity.generation;
}

/// Adds each of `from` to `into` that is not there yet.
void addEach(std::vector<schema::ComponentRuntimeId>& into, const std::vector<schema::ComponentRuntimeId>& from) {
    for (const schema::ComponentRuntimeId kId : from) {
        if (std::ranges::find(into, kId) == into.end()) {
            into.push_back(kId);
        }
    }
}

constexpr std::array<schema::ComponentField, 1> kSurfaceFields = {{
    {"area", offsetof(NavigationSurface, area), schema::FieldType::U8},
}};

constexpr schema::ComponentLayout kSurfaceLayout{.id = NavigationSurface::kComponentTypeId,
                                                 .name = NavigationSurface::kComponentName,
                                                 .scriptType = "Surface",
                                                 .size = sizeof(NavigationSurface),
                                                 .alignment = alignof(NavigationSurface),
                                                 .fields = kSurfaceFields};

constexpr std::array<schema::ComponentField, 4> kVolumeFields = {{
    {"area", offsetof(NavigationVolume, area), schema::FieldType::U8},
    {"halfX", offsetof(NavigationVolume, halfX), schema::FieldType::F32},
    {"halfY", offsetof(NavigationVolume, halfY), schema::FieldType::F32},
    {"halfZ", offsetof(NavigationVolume, halfZ), schema::FieldType::F32},
}};

constexpr schema::ComponentLayout kVolumeLayout{.id = NavigationVolume::kComponentTypeId,
                                                .name = NavigationVolume::kComponentName,
                                                .scriptType = "Volume",
                                                .size = sizeof(NavigationVolume),
                                                .alignment = alignof(NavigationVolume),
                                                .fields = kVolumeFields};

} // namespace

const schema::ComponentLayout& navigationVolumeLayout() noexcept {
    return kVolumeLayout;
}

const schema::ComponentLayout& navigationSurfaceLayout() noexcept {
    return kSurfaceLayout;
}

const schema::ComponentLayout& navigationAgentLayout() noexcept {
    return kAgentLayout;
}

const schema::ComponentLayout& navigationAvoidLayersLayout() noexcept {
    return kAvoidLayersLayout;
}

const schema::ComponentLayout& navigationObstacleLayout() noexcept {
    return kObstacleLayout;
}

bool readNavigationLine(std::span<const std::string_view> words, GameNavigation& into) {
    for (std::size_t at = 0; at < words.size(); at += 2) {
        if (at + 1 >= words.size()) {
            return false;
        }
        const std::string_view kWhat = words[at];
        // The search's nodes are a whole number, within Maul Nav's bound.
        if (kWhat == "nodes") {
            const std::string_view kNodes = words[at + 1];
            std::int32_t nodes = 0;
            const auto kRead = std::from_chars(kNodes.data(), kNodes.data() + kNodes.size(), nodes);
            if (kRead.ec != std::errc{} || kRead.ptr != kNodes.data() + kNodes.size() || nodes < 1 ||
                nodes > navigation::kMostSearchNodes) {
                return false;
            }
            into.nodes = nodes;
            continue;
        }
        double* const kInto = kWhat == "radius"   ? &into.radius
                              : kWhat == "height" ? &into.height
                              : kWhat == "step"   ? &into.step
                              : kWhat == "slope"  ? &into.slope
                              : kWhat == "cell"   ? &into.cell
                              : kWhat == "length" ? &into.length
                                                  : nullptr;
        const std::string_view kValue = words[at + 1];
        double value = 0;
        const auto kRead = std::from_chars(kValue.data(), kValue.data() + kValue.size(), value);
        if (kInto == nullptr || kRead.ec != std::errc{} || kRead.ptr != kValue.data() + kValue.size() ||
            !std::isfinite(value) || !(value > 0) || (kInto == &into.length && value > navigation::kLongestPath)) {
            return false;
        }
        *kInto = value;
    }
    return true;
}

GameNavmesh::GameNavmesh(const GameNavigation& navigation) noexcept
    : navigation_(navigation), system_(std::make_unique<BakeSystem>(*this)) {
    for (std::size_t at = 0; at < navigation_.areas.size(); ++at) {
        costs_.perMeter[2 + at] = navigation_.areas[at].perMeter;
        costs_.entering[2 + at] = navigation_.areas[at].entering;
    }
}

const navigation::PathCosts& GameNavmesh::costs() const noexcept {
    return costs_;
}

GameNavmesh::~GameNavmesh() = default;

void GameNavmesh::attach(const physics3d::Physics3DQueries* queries) noexcept {
    queries_ = queries;
}

result::Status GameNavmesh::declareSystems(const schema::SchemaRegistry& registry,
                                           std::vector<world::SystemDeclaration>& systems) noexcept {
    // The surfaces, where the game names areas.
    if (registry.find(NavigationSurface::kComponentTypeId).has_value()) {
        RAWFRAME_TRY_ASSIGN(surfaceQuery_, world::Query<world::Read<NavigationSurface>>::resolve(registry));
        bakeReads_ = surfaceQuery_->reads();
    }
    // The volumes, where the World has poses.
    if (registry.find(NavigationVolume::kComponentTypeId).has_value() &&
        registry.find(physics3d::Pose3D::kComponentTypeId).has_value()) {
        RAWFRAME_TRY_ASSIGN(
            volumeQuery_,
            (world::Query<world::Read<NavigationVolume>, world::Read<physics3d::Pose3D>>::resolve(registry)));
        for (const schema::ComponentRuntimeId kRead : volumeQuery_->reads()) {
            if (std::ranges::find(bakeReads_, kRead) == bakeReads_.end()) {
                bakeReads_.push_back(kRead);
            }
        }
    }
    systems.push_back(world::SystemDeclaration{.identity = kNavigationBakeSystem,
                                               .phase = world::Phase::Simulation,
                                               .reads = bakeReads_,
                                               .after = kAfter,
                                               .system = system_.get()});
    // Agents, where the game has them.
    if (!registry.find(NavigationAgent::kComponentTypeId).has_value()) {
        return {};
    }
    RAWFRAME_TRY_ASSIGN(agentQuery_, AgentQuery::resolve(registry));
    RAWFRAME_TRY_ASSIGN(layeredAgentQuery_, LayeredAgentQuery::resolve(registry));
    RAWFRAME_TRY_ASSIGN(obstacleQuery_, ObstacleQuery::resolve(registry));
    RAWFRAME_TRY_ASSIGN(movingObstacleQuery_, MovingObstacleQuery::resolve(registry));
    RAWFRAME_TRY_ASSIGN(avoidance_, navigation::Avoidance::create({}));
    avoidingRoom_ = navigation::AvoidanceSettings{}.maximumAgents;
    avoidWrites_ = agentQuery_->writes();
    avoidReads_.clear();
    addEach(avoidReads_, agentQuery_->reads());
    addEach(avoidReads_, layeredAgentQuery_->reads());
    addEach(avoidReads_, obstacleQuery_->reads());
    addEach(avoidReads_, movingObstacleQuery_->reads());
    // What it writes it reads too.
    std::erase_if(avoidReads_, [this](schema::ComponentRuntimeId read) {
        return std::ranges::find(avoidWrites_, read) != avoidWrites_.end();
    });
    avoidSystem_ = std::make_unique<AvoidSystem>(*this);
    systems.push_back(world::SystemDeclaration{.identity = kNavigationAvoidSystem,
                                               .phase = world::Phase::Simulation,
                                               .reads = avoidReads_,
                                               .writes = avoidWrites_,
                                               .before = kBeforeTheStep,
                                               .system = avoidSystem_.get()});
    return {};
}

void GameNavmesh::beginTick() noexcept {
    flowGoals_.clear();
}

std::optional<navigation::FlowStep> GameNavmesh::flow(const navigation::Point& from, const navigation::Point& goal) {
    const auto kFinite = [](const navigation::Point& point) {
        return std::isfinite(point[0]) && std::isfinite(point[1]) && std::isfinite(point[2]);
    };
    if (navmesh_ == nullptr || !kFinite(from) || !kFinite(goal)) {
        return std::nullopt;
    }
    auto asked = std::ranges::find(flowGoals_, goal, &AskedGoal::goal);
    if (asked == flowGoals_.end()) {
        if (flowGoals_.size() >= kFlowGoalsPerTick) {
            ++flowsSpent_;
            return std::nullopt;
        }
        asked = flowGoals_.insert(flowGoals_.end(), AskedGoal{.goal = goal});
    }
    if (asked->refused) {
        return std::nullopt;
    }
    const auto kRefuse = [this, asked]() -> std::optional<navigation::FlowStep> {
        asked->refused = true;
        ++flowsRefused_;
        return std::nullopt;
    };
    ++flowAskings_;
    auto kept = std::ranges::find(flows_, goal, &KeptFlow::goal);
    if (kept == flows_.end() || kept->field == nullptr || !kept->field->current(*navmesh_)) {
        if (kept == flows_.end()) {
            if (flows_.size() < kFlowGoalsPerTick) {
                kept = flows_.emplace(flows_.end());
            } else {
                kept = std::ranges::min_element(flows_, {}, &KeptFlow::asked);
            }
        }
        kept->goal = goal;
        // Room for all the navmesh holds, made again larger when it grew.
        const navigation::FlowSettings kRoom = navmesh_->flowRoom();
        if (kept->field == nullptr || kept->room.polygons < kRoom.polygons || kept->room.tiles < kRoom.tiles ||
            kept->room.links < kRoom.links) {
            auto made = navigation::NavmeshFlow::create(kRoom);
            if (!made.has_value()) {
                kept->field = nullptr;
                return kRefuse();
            }
            kept->field = std::move(*made);
            kept->room = kRoom;
        }
        const std::array<navigation::Point, 1> kGoals = {goal};
        if (!navmesh_->buildFlow(*kept->field, kGoals, 2, &costs_).has_value()) {
            return kRefuse();
        }
        ++flowBuilds_;
    }
    kept->asked = flowAskings_;
    auto step = navmesh_->flowStep(*kept->field, from, 2);
    if (!step.has_value()) {
        return std::nullopt;
    }
    return *step;
}

result::Status GameNavmesh::avoid(world::World& world, double seconds) {
    rows_.clear();
    agentQuery_->forEach(world,
                         [this](world::EntityHandle entity,
                                NavigationAgent& agent,
                                const physics3d::Pose3D& pose,
                                physics3d::Velocity3D& velocity) {
                             rows_.push_back(
                                 AgentRow{.entity = entity, .agent = &agent, .pose = &pose, .velocity = &velocity});
                         });
    layeredAgentQuery_->forEach(
        world,
        [this](world::EntityHandle entity,
               NavigationAgent& agent,
               const physics3d::Pose3D& pose,
               physics3d::Velocity3D& velocity,
               const NavigationAvoidLayers& layers) {
            rows_.push_back(
                AgentRow{.entity = entity, .agent = &agent, .pose = &pose, .velocity = &velocity, .layers = layers});
        });
    obstacleCount_ = 0;
    obstaclePoints_ = 0;
    obstacleQuery_->forEach(
        world, [this](world::EntityHandle entity, const NavigationObstacle& obstacle, const physics3d::Pose3D& pose) {
            addObstacle(entity, obstacle, pose, nullptr);
        });
    movingObstacleQuery_->forEach(world,
                                  [this](world::EntityHandle entity,
                                         const NavigationObstacle& obstacle,
                                         const physics3d::Pose3D& pose,
                                         const physics3d::Velocity3D& velocity) {
                                      addObstacle(entity, obstacle, pose, &velocity);
                                  });
    agents_.clear();
    for (const AgentRow& row : rows_) {
        // The game's velocity is where the agent would go; the World's
        // ground is its (x, z).
        agents_.push_back(navigation::AvoidingAgent{.position = {.x = row.pose->x, .y = row.pose->z},
                                                    .velocity = {.x = row.agent->velocityX, .y = row.agent->velocityZ},
                                                    .preferred = {.x = row.velocity->x, .y = row.velocity->z},
                                                    .radius = row.agent->radius,
                                                    .maxSpeed = row.agent->maxSpeed,
                                                    .priority = row.agent->priority,
                                                    .id = avoidanceId(row.entity),
                                                    .layers = row.layers.layers,
                                                    .ignores = row.layers.ignores});
    }
    velocities_.resize(agents_.size());
    // More agents than it has room for: made again larger.
    if (agents_.size() > avoidingRoom_) {
        const std::size_t kRoom = std::bit_ceil(agents_.size());
        RAWFRAME_TRY_ASSIGN(avoidance_, navigation::Avoidance::create({.maximumAgents = kRoom}));
        avoidingRoom_ = kRoom;
    }
    RAWFRAME_TRY(avoidance_->avoid(agents_,
                                   seconds,
                                   velocities_,
                                   std::span<const navigation::AvoidingObstacle>{obstacles_.data(), obstacleCount_}));
    obstaclesAvoided_ += obstacleCount_;
    for (std::size_t at = 0; at < rows_.size(); ++at) {
        const auto kX = static_cast<float>(velocities_[at].x);
        const auto kZ = static_cast<float>(velocities_[at].y);
        rows_[at].velocity->x = kX;
        rows_[at].velocity->z = kZ;
        rows_[at].agent->velocityX = kX;
        rows_[at].agent->velocityZ = kZ;
    }
    avoided_ += rows_.size();
    return {};
}

void GameNavmesh::addObstacle(world::EntityHandle entity,
                              const NavigationObstacle& obstacle,
                              const physics3d::Pose3D& pose,
                              const physics3d::Velocity3D* velocity) {
    const double kRadius = obstacle.radius;
    const double kHalfX = obstacle.halfX;
    const double kHalfZ = obstacle.halfZ;
    const bool kCircle = kRadius > 0;
    const double kVelocityX = velocity != nullptr ? velocity->x : 0;
    const double kVelocityZ = velocity != nullptr ? velocity->z : 0;
    const auto kWithin = [](double value, double bound) {
        return std::isfinite(value) && std::abs(value) <= bound;
    };
    // A circle's radius, or a box's halves and the reach of its corners,
    // within avoidance's ranges, its velocity within them, and its turn
    // finite.
    const bool kSized =
        kCircle ? kRadius <= kWidest : kHalfX > 0 && kHalfZ > 0 && kWithin(kHalfX, kWidest) && kWithin(kHalfZ, kWidest);
    const double kReach = kCircle ? 0 : kHalfX + kHalfZ;
    const std::size_t kPoints = kCircle ? 1 : 4;
    if (!kSized || !kWithin(pose.x, kFarthest - kReach) || !kWithin(pose.z, kFarthest - kReach) ||
        !kWithin(kVelocityX, kFastest) || !kWithin(kVelocityZ, kFastest) || !std::isfinite(pose.qx) ||
        !std::isfinite(pose.qy) || !std::isfinite(pose.qz) || !std::isfinite(pose.qw) ||
        obstaclePoints_ + kPoints > navigation::AvoidanceSettings{}.maximumObstaclePoints) {
        ++obstaclesLeftOut_;
        return;
    }
    // A box's corners, made before it is kept: the box's X axis turned by
    // the pose, on the ground, as a volume's; its Z axis a quarter turn
    // from it. Taken in that order the corners go counterclockwise on the
    // ground's (x, z).
    std::array<navigation::Ground, 4> corners{};
    if (!kCircle) {
        const double kQx = pose.qx;
        const double kQy = pose.qy;
        const double kQz = pose.qz;
        const double kQw = pose.qw;
        double alongX = 1 - (2 * ((kQy * kQy) + (kQz * kQz)));
        double alongZ = 2 * ((kQx * kQz) - (kQw * kQy));
        const double kLength = std::sqrt((alongX * alongX) + (alongZ * alongZ));
        if (!(kLength > 1e-6)) {
            alongX = 1;
            alongZ = 0;
        } else {
            alongX /= kLength;
            alongZ /= kLength;
        }
        constexpr std::array<std::array<double, 2>, 4> kSides{{{-1, -1}, {1, -1}, {1, 1}, {-1, 1}}};
        for (std::size_t at = 0; at < kSides.size(); ++at) {
            const double kAcross = kSides[at][0];
            const double kAlong = kSides[at][1];
            corners[at] = {.x = pose.x + (kAcross * kHalfX * alongX) - (kAlong * kHalfZ * alongZ),
                           .y = pose.z + (kAcross * kHalfX * alongZ) + (kAlong * kHalfZ * alongX)};
        }
        // Maul Nav refuses a polygon two of whose corners are one point, or
        // whose turn rounds to none, and with it the whole avoidance: a box
        // too thin for its place is left out, by Maul Nav's own sums in its
        // order.
        double twiceArea = 0;
        for (std::size_t at = 0; at < corners.size(); ++at) {
            const navigation::Ground& kFrom = corners[at];
            const navigation::Ground& kTo = corners[(at + 1) % corners.size()];
            if (kFrom.x == kTo.x && kFrom.y == kTo.y) {
                ++obstaclesLeftOut_;
                return;
            }
            twiceArea += (kFrom.x * kTo.y) - (kFrom.y * kTo.x);
        }
        if (!(twiceArea > 0)) {
            ++obstaclesLeftOut_;
            return;
        }
    }
    if (obstacleCount_ == obstacles_.size()) {
        obstacles_.emplace_back();
    }
    navigation::AvoidingObstacle& made = obstacles_[obstacleCount_];
    ++obstacleCount_;
    obstaclePoints_ += kPoints;
    made.velocity = {.x = kVelocityX, .y = kVelocityZ};
    made.id = avoidanceId(entity);
    made.layers = obstacle.layers;
    made.points.clear();
    if (kCircle) {
        made.radius = kRadius;
        made.points.push_back({.x = pose.x, .y = pose.z});
        return;
    }
    made.radius = 0;
    made.points.assign(corners.begin(), corners.end());
}

std::optional<GameNavmesh::PlacedVolume> GameNavmesh::place(const NavigationVolume& volume,
                                                            const physics3d::Pose3D& pose) const {
    const double kHalfX = volume.halfX;
    const double kHalfY = volume.halfY;
    const double kHalfZ = volume.halfZ;
    if (!(kHalfX > 0) || !(kHalfY > 0) || !(kHalfZ > 0) || !std::isfinite(kHalfX) || !std::isfinite(kHalfY) ||
        !std::isfinite(kHalfZ) || !std::isfinite(pose.x) || !std::isfinite(pose.y) || !std::isfinite(pose.z) ||
        !std::isfinite(pose.qx) || !std::isfinite(pose.qy) || !std::isfinite(pose.qz) || !std::isfinite(pose.qw)) {
        return std::nullopt;
    }
    // The box's X axis turned by the pose, on the ground: its turn about +Y
    // alone. Straight up or a pose with no turn leaves it unturned.
    const double kQx = pose.qx;
    const double kQy = pose.qy;
    const double kQz = pose.qz;
    const double kQw = pose.qw;
    double alongX = 1 - (2 * ((kQy * kQy) + (kQz * kQz)));
    double alongZ = 2 * ((kQx * kQz) - (kQw * kQy));
    const double kLength = std::sqrt((alongX * alongX) + (alongZ * alongZ));
    if (!(kLength > 1e-6)) {
        alongX = 1;
        alongZ = 0;
    } else {
        alongX /= kLength;
        alongZ /= kLength;
    }
    PlacedVolume placed;
    placed.volume.minY = pose.y - kHalfY;
    placed.volume.maxY = pose.y + kHalfY;
    if (volume.area == 0) {
        placed.volume.kind = navigation::VolumeKind::Closed;
    } else if (volume.area >= 2 && volume.area < 2 + navigation_.areas.size()) {
        placed.volume.area = volume.area;
    }
    placed.box = {{{pose.x, placed.volume.minY, pose.z}, {pose.x, placed.volume.maxY, pose.z}}};
    constexpr std::array<std::pair<double, double>, 4> kCorners = {{{-1, -1}, {1, -1}, {1, 1}, {-1, 1}}};
    for (const auto& [kSideX, kSideZ] : kCorners) {
        // The box's Z axis on the ground is its X axis a quarter turn on.
        const double kX = pose.x + (kSideX * kHalfX * alongX) - (kSideZ * kHalfZ * alongZ);
        const double kZ = pose.z + (kSideX * kHalfX * alongZ) + (kSideZ * kHalfZ * alongX);
        placed.volume.ring.push_back({kX, kZ});
        placed.box[0][0] = std::min(placed.box[0][0], kX);
        placed.box[0][2] = std::min(placed.box[0][2], kZ);
        placed.box[1][0] = std::max(placed.box[1][0], kX);
        placed.box[1][2] = std::max(placed.box[1][2], kZ);
    }
    return placed;
}

void GameNavmesh::bake(world::World& world) {
    if (queries_ == nullptr) {
        return;
    }
    const std::uint64_t kRevision = queries_->staticRevision();
    std::map<world::EntityHandle, std::uint8_t> surfaces;
    if (surfaceQuery_.has_value()) {
        surfaceQuery_->forEach(world, [&surfaces](world::EntityHandle entity, const NavigationSurface& surface) {
            surfaces.emplace(entity, surface.area);
        });
    }
    std::map<world::EntityHandle, PlacedVolume> volumes;
    if (volumeQuery_.has_value()) {
        volumeQuery_->forEach(world,
                              [this, &volumes](world::EntityHandle entity,
                                               const NavigationVolume& volume,
                                               const physics3d::Pose3D& pose) {
                                  if (std::optional<PlacedVolume> placed = place(volume, pose); placed.has_value()) {
                                      volumes.emplace(entity, std::move(*placed));
                                  }
                              });
    }
    if (baked_ && kRevision == revision_ && surfaces == surfaces_ && volumes == volumes_) {
        return;
    }
    revision_ = kRevision;
    baked_ = true;
    queries_->staticGeometry(geometry_);
    std::map<world::EntityHandle, Box> boxes;
    for (const physics3d::StaticShape& kShape : geometry_.shapes) {
        boxes.emplace(kShape.entity, Box{kShape.low, kShape.high});
    }
    // The ground every change covers, before it and after.
    std::optional<Box> changed;
    const auto kGrow = [&changed](const Box& box) {
        if (!changed.has_value()) {
            changed = box;
            return;
        }
        for (std::size_t axis = 0; axis < 3; ++axis) {
            (*changed)[0][axis] = std::min((*changed)[0][axis], box[0][axis]);
            (*changed)[1][axis] = std::max((*changed)[1][axis], box[1][axis]);
        }
    };
    const auto kAreaOf = [](const std::map<world::EntityHandle, std::uint8_t>& from, world::EntityHandle entity) {
        const auto kFound = from.find(entity);
        return kFound != from.end() ? kFound->second : std::uint8_t{0};
    };
    for (const auto& [kEntity, kBox] : boxes) {
        const auto kBefore = boxes_.find(kEntity);
        if (kBefore == boxes_.end() || kBefore->second != kBox ||
            kAreaOf(surfaces, kEntity) != kAreaOf(surfaces_, kEntity)) {
            kGrow(kBox);
            if (kBefore != boxes_.end()) {
                kGrow(kBefore->second);
            }
        }
    }
    for (const auto& [kEntity, kBox] : boxes_) {
        if (!boxes.contains(kEntity)) {
            kGrow(kBox);
        }
    }
    for (const auto& [kEntity, kVolume] : volumes) {
        const auto kBefore = volumes_.find(kEntity);
        if (kBefore == volumes_.end() || !(kBefore->second == kVolume)) {
            kGrow(kVolume.box);
            if (kBefore != volumes_.end()) {
                kGrow(kBefore->second.box);
            }
        }
    }
    for (const auto& [kEntity, kVolume] : volumes_) {
        if (!volumes.contains(kEntity)) {
            kGrow(kVolume.box);
        }
    }
    boxes_ = std::move(boxes);
    surfaces_ = std::move(surfaces);
    volumes_ = std::move(volumes);
    if (!changed.has_value()) {
        return;
    }
    if (navmesh_ == nullptr) {
        // The tile grid starts a tile short of the first geometry's low
        // corner, and stays there.
        const double kTile = navigation_.cell * kTileCells;
        auto made = navigation::Navmesh::create(
            navigation::Settings{.origin = {(*changed)[0][0] - kTile, (*changed)[0][1], (*changed)[0][2] - kTile},
                                 .cellSize = navigation_.cell,
                                 .cellHeight = navigation_.cell / 2,
                                 .tileCells = kTileCells,
                                 .agent = {.radius = navigation_.radius,
                                           .height = navigation_.height,
                                           .step = navigation_.step,
                                           .maxSlope = navigation_.slope},
                                 .searchNodes = navigation_.nodes,
                                 .longestPath = navigation_.length});
        if (!made.has_value()) {
            ++refused_;
            return;
        }
        navmesh_ = std::move(*made);
    }
    // Each triangle's area, its body's surface's: plain ground for none,
    // and for an area the game does not name.
    std::vector<std::uint8_t> areas(geometry_.indices.size() / 3, std::uint8_t{1});
    for (const physics3d::StaticShape& kShape : geometry_.shapes) {
        const std::uint8_t kArea = kAreaOf(surfaces_, kShape.entity);
        if (kArea < 2 || kArea >= 2 + navigation_.areas.size()) {
            continue;
        }
        const std::size_t kFirst = kShape.firstIndex / 3;
        for (std::size_t triangle = 0; triangle < kShape.indexCount / 3 && kFirst + triangle < areas.size();
             ++triangle) {
            areas[kFirst + triangle] = kArea;
        }
    }
    const std::array<navigation::Mesh, 1> kInput = {
        navigation::Mesh{.vertices = geometry_.vertices, .indices = geometry_.indices, .areas = std::move(areas)}};
    // Every volume, in entity order, the last holding a cell winning.
    std::vector<navigation::Volume> volumeInput;
    volumeInput.reserve(volumes_.size());
    for (const auto& [kEntity, kVolume] : volumes_) {
        volumeInput.push_back(kVolume.volume);
    }
    if (!navmesh_
             ->bake(kInput,
                    navigation::Area{.minX = (*changed)[0][0],
                                     .minZ = (*changed)[0][2],
                                     .maxX = (*changed)[1][0],
                                     .maxZ = (*changed)[1][2]},
                    volumeInput)
             .has_value()) {
        ++refused_;
    }
}

navigation::Navmesh* GameNavmesh::navmesh() noexcept {
    return navmesh_.get();
}

GameNavmeshStatistics GameNavmesh::statistics() const noexcept {
    GameNavmeshStatistics statistics{.avoided = avoided_,
                                     .obstacles = obstaclesAvoided_,
                                     .obstaclesLeftOut = obstaclesLeftOut_,
                                     .bakesRefused = refused_,
                                     .flowBuilds = flowBuilds_,
                                     .flowsSpent = flowsSpent_,
                                     .flowsRefused = flowsRefused_};
    if (navmesh_ != nullptr) {
        const navigation::NavmeshStatistics& kBaked = navmesh_->statistics();
        statistics.bakes = kBaked.bakes;
        statistics.tilesBaked = kBaked.tilesBaked;
        statistics.tiles = kBaked.tiles;
        statistics.polygons = kBaked.polygons;
        statistics.searches = kBaked.searches;
        statistics.fingerprint = navmesh_->fingerprint();
    }
    return statistics;
}

void GameNavmesh::report(diagnostics::Emitter& emitter) const {
    const GameNavmeshStatistics kNavigation = statistics();
    std::array<char, 16> fingerprint{};
    for (std::size_t index = 0; index < fingerprint.size(); ++index) {
        fingerprint[index] = "0123456789abcdef"[(kNavigation.fingerprint >> (4U * (15U - index))) & 0xFU];
    }
    emitter.log(diagnostics::Severity::Info,
                kNavigationSummary,
                "what the navmesh held and was asked",
                {diagnostics::field("bakes", kNavigation.bakes),
                 diagnostics::field("bakesRefused", kNavigation.bakesRefused),
                 diagnostics::field("tilesBaked", kNavigation.tilesBaked),
                 diagnostics::field("tiles", static_cast<std::uint64_t>(kNavigation.tiles)),
                 diagnostics::field("polygons", kNavigation.polygons),
                 diagnostics::field("searches", kNavigation.searches),
                 diagnostics::field("avoided", kNavigation.avoided),
                 diagnostics::field("obstacles", kNavigation.obstacles),
                 diagnostics::field("obstaclesLeftOut", kNavigation.obstaclesLeftOut),
                 diagnostics::field("flowBuilds", kNavigation.flowBuilds),
                 diagnostics::field("flowsSpent", kNavigation.flowsSpent),
                 diagnostics::field("flowsRefused", kNavigation.flowsRefused),
                 diagnostics::field("fingerprint", std::string_view{fingerprint.data(), fingerprint.size()})});
}

GameGrids::GameGrids(std::vector<GameTilemapResource> tilemaps) noexcept : tilemaps_(std::move(tilemaps)) {
}

navigation::Grid* GameGrids::grid(std::uint64_t id) {
    if (const auto kMade = grids_.find(id); kMade != grids_.end()) {
        return kMade->second.get();
    }
    const auto kTilemap = std::ranges::find(tilemaps_, id, &GameTilemapResource::id);
    if (kTilemap == tilemaps_.end() || kTilemap->map == nullptr) {
        return nullptr;
    }
    const tilemap::Tilemap& kMap = *kTilemap->map;
    navigation::GridSettings settings{.columns = static_cast<std::int32_t>(kMap.columns),
                                      .rows = static_cast<std::int32_t>(kMap.rows),
                                      .cellSize = kMap.cell,
                                      .costs = {}};
    settings.costs.reserve(kMap.tiles.size());
    for (const std::uint16_t kTile : kMap.tiles) {
        double cost = 1;
        if (kTile != tilemap::kEmpty) {
            if (std::ranges::binary_search(kMap.solid, kTile)) {
                cost = 0;
            } else if (const auto kCosted =
                           std::ranges::lower_bound(kMap.costs, kTile, {}, &tilemap::Tilemap::Cost::tile);
                       kCosted != kMap.costs.end() && kCosted->tile == kTile) {
                cost = kCosted->perMeter;
            }
        }
        settings.costs.push_back(cost);
    }
    auto made = navigation::Grid::create(settings);
    // A tilemap that is no grid is asked again in vain, so it is kept as none.
    std::unique_ptr<navigation::Grid>& kept = grids_[id];
    if (made.has_value()) {
        kept = std::move(*made);
    }
    return kept.get();
}

GridStep GameGrids::step(std::uint64_t id, double fromX, double fromY, double toX, double toY, bool diagonal) {
    GridStep made{.x = fromX, .y = fromY};
    navigation::Grid* const kGrid = grid(id);
    if (kGrid == nullptr) {
        return made;
    }
    const double kCell = cell(id);
    const auto kFrom = cellAt(*kGrid, kCell, fromX, fromY);
    const auto kTo = cellAt(*kGrid, kCell, toX, toY);
    if (!kFrom.has_value() || !kTo.has_value()) {
        return made;
    }
    const auto kPath = kGrid->path(*kFrom, *kTo, diagonal ? navigation::GridMoves::Eight : navigation::GridMoves::Four);
    // From a closed cell, or a search that left the start, no way on.
    if (!kPath.has_value() || kPath->end == navigation::PathEnd::OffMesh || kPath->cells.empty() ||
        (kPath->end != navigation::PathEnd::Reached && kPath->cells.size() < 2)) {
        return made;
    }
    const bool kReached = kPath->end == navigation::PathEnd::Reached;
    // The end itself once nothing turns before it; else the middle of the
    // cell the way turns at next.
    if (kReached && kPath->cells.size() <= 2) {
        return GridStep{.x = toX, .y = toY, .remaining = static_cast<float>(kPath->length), .found = true};
    }
    const navigation::GridCell kNext = kPath->cells[1];
    return GridStep{.x = (kNext.column + 0.5) * kCell,
                    .y = -(kNext.row + 0.5) * kCell,
                    .remaining = static_cast<float>(kPath->length),
                    .found = kReached};
}

void GameGrids::beginTick() noexcept {
    flowGoals_.clear();
}

void GameGrids::report(diagnostics::Emitter& emitter) const {
    if (flowAskings_ == 0) {
        return;
    }
    emitter.log(diagnostics::Severity::Info,
                kNavigationGridSummary,
                "the flow fields built across tilemaps",
                {diagnostics::field("flowBuilds", flowBuilds_), diagnostics::field("flowsSpent", flowsSpent_)});
}

void NavigationTicks::begin(world::SystemContext& context) noexcept {
    if (tick_ == context.tick.value) {
        return;
    }
    tick_ = context.tick.value;
    if (navmesh_ != nullptr) {
        navmesh_->beginTick();
    }
    if (grids_ != nullptr) {
        grids_->beginTick();
    }
}

GridStep GameGrids::flowStep(std::uint64_t id, double fromX, double fromY, double toX, double toY, bool diagonal) {
    GridStep made{.x = fromX, .y = fromY};
    navigation::Grid* const kGrid = grid(id);
    if (kGrid == nullptr || static_cast<std::size_t>(kGrid->columns()) * static_cast<std::size_t>(kGrid->rows()) >
                                kMostGridFlowCellsAsked) {
        return made;
    }
    const double kCell = cell(id);
    const auto kFrom = cellAt(*kGrid, kCell, fromX, fromY);
    const auto kTo = cellAt(*kGrid, kCell, toX, toY);
    if (!kFrom.has_value() || !kTo.has_value()) {
        return made;
    }
    const GridGoal kGoal{.id = id, .cell = *kTo, .diagonal = diagonal};
    if (!std::ranges::contains(flowGoals_, kGoal)) {
        if (flowGoals_.size() >= kGridFlowGoalsPerTick) {
            ++flowsSpent_;
            return made;
        }
        flowGoals_.push_back(kGoal);
    }
    ++flowAskings_;
    auto kept = std::ranges::find(flows_, kGoal, &KeptGridFlow::goal);
    if (kept == flows_.end()) {
        kept = flows_.size() < kGridFlowGoalsPerTick ? flows_.emplace(flows_.end())
                                                     : std::ranges::min_element(flows_, {}, &KeptGridFlow::asked);
        *kept = KeptGridFlow{.goal = kGoal};
        auto field = navigation::GridFlow::create(kMostGridFlowCellsAsked);
        const std::array<navigation::GridCell, 1> kGoals = {*kTo};
        // One refused stays kept with no field, and is not tried again
        // while it is kept.
        if (field.has_value() &&
            kGrid->buildFlow(**field, kGoals, diagonal ? navigation::GridMoves::Eight : navigation::GridMoves::Four)
                .has_value()) {
            kept->field = std::move(*field);
            ++flowBuilds_;
        }
    }
    if (kept->field == nullptr) {
        return made;
    }
    kept->asked = flowAskings_;
    const auto kStep = kGrid->flowStep(*kept->field, *kFrom);
    if (!kStep.has_value() || !kStep->found) {
        return made;
    }
    // In the goal's cell, the goal itself; else the next cell's middle.
    if (kStep->arrived) {
        return GridStep{.x = toX, .y = toY, .remaining = static_cast<float>(kStep->cost), .found = true};
    }
    return GridStep{.x = (kStep->next.column + 0.5) * kCell,
                    .y = -(kStep->next.row + 0.5) * kCell,
                    .remaining = static_cast<float>(kStep->cost),
                    .found = true};
}

double GameGrids::cell(std::uint64_t id) const noexcept {
    const auto kTilemap = std::ranges::find(tilemaps_, id, &GameTilemapResource::id);
    return kTilemap != tilemaps_.end() && kTilemap->map != nullptr ? kTilemap->map->cell : 0;
}

result::Status addGridDoors(kest::DoorTable& doors, GameGrids* grids) {
    RAWFRAME_TRY(doors.add(kest::Door{.name = "Navigation.gridFlow",
                                      .function = &gridFlowDoor,
                                      .context = grids,
                                      .takes = kGridTakes,
                                      .gives = kGridGives,
                                      .safeForUntrusted = true}));
    return doors.add(kest::Door{.name = "Navigation.gridNext",
                                .function = &gridNextDoor,
                                .context = grids,
                                .takes = kGridTakes,
                                .gives = kGridGives,
                                .safeForUntrusted = true});
}

result::Status addNavigationDoors(kest::DoorTable& doors, GameNavmesh* navmesh, const std::vector<GameArea>* areas) {
    RAWFRAME_TRY(doors.add(kest::Door{.name = "Navigation.next",
                                      .function = &nextDoor,
                                      .context = navmesh,
                                      .takes = kNextTakes,
                                      .gives = kNextGives,
                                      .safeForUntrusted = true}));
    // A new goal builds a field over the whole navmesh, but a tick asks for
    // no more than kFlowGoalsPerTick goals.
    RAWFRAME_TRY(doors.add(kest::Door{.name = "Navigation.flow",
                                      .function = &flowDoor,
                                      .context = navmesh,
                                      .takes = kNextTakes,
                                      .gives = kNextGives,
                                      .safeForUntrusted = true}));
    RAWFRAME_TRY(doors.add(kest::Door{.name = "Navigation.nextWithin",
                                      .function = &nextWithinDoor,
                                      .context = navmesh,
                                      .takes = kWithinTakes,
                                      .gives = kNextGives,
                                      .safeForUntrusted = true}));
    // The names are the game's, known to a client too.
    return doors.add(kest::Door{.name = "Navigation.area",
                                .function = &areaDoor,
                                .context = const_cast<std::vector<GameArea>*>(areas),
                                .takes = kAreaTakes,
                                .gives = kAreaGives,
                                .safeForUntrusted = true});
}

} // namespace rawframe::world_kest
