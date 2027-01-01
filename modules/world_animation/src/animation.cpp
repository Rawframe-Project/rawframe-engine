#include "rawframe/world_animation/animation.h"

#include "figures_state.h"
#include "rawframe/base/assert.h"
#include "rawframe/base/platform.h"
#include "rawframe/base/sha256.h"
#include "rawframe/world/query.h"
#include "rawframe/world_animation/errors.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <map>
#include <set>
#include <tuple>
#include <utility>
#if RAWFRAME_THREADS
#include <thread>
#endif

namespace rawframe::world_animation {

namespace {

std::unexpected<result::Error> invalid(std::string_view why) {
    return result::fail(
        result::ErrorClass::InvalidArgument, kWorldAnimationDomain, code(WorldAnimationError::InvalidSettings), why);
}

std::size_t sizeOf(schema::FieldType type) noexcept {
    switch (type) {
    case schema::FieldType::U8:
    case schema::FieldType::I8:
    case schema::FieldType::Bool:
        return 1;
    case schema::FieldType::U32:
    case schema::FieldType::F32:
        return 4;
    case schema::FieldType::U64:
    case schema::FieldType::F64:
        return 8;
    }
    return 8;
}

/// A property's value written into its field, a whole number held within
/// the field's range.
void write(std::byte* data, const PropertyField& field, double value) noexcept {
    std::byte* at = data + field.offset;
    const auto kWhole = [value](double most) {
        return std::clamp(std::trunc(value), 0.0, most);
    };
    switch (field.type) {
    case schema::FieldType::U8:
    case schema::FieldType::Bool: {
        const auto kMade = static_cast<std::uint8_t>(kWhole(255.0));
        std::memcpy(at, &kMade, sizeof kMade);
        return;
    }
    case schema::FieldType::I8: {
        const auto kMade = static_cast<std::int8_t>(std::clamp(std::trunc(value), -128.0, 127.0));
        std::memcpy(at, &kMade, sizeof kMade);
        return;
    }
    case schema::FieldType::U32: {
        const auto kMade = static_cast<std::uint32_t>(kWhole(4294967295.0));
        std::memcpy(at, &kMade, sizeof kMade);
        return;
    }
    case schema::FieldType::U64: {
        const auto kMade = static_cast<std::uint64_t>(kWhole(4294967295.0));
        std::memcpy(at, &kMade, sizeof kMade);
        return;
    }
    case schema::FieldType::F32: {
        const auto kMade = static_cast<float>(value);
        std::memcpy(at, &kMade, sizeof kMade);
        return;
    }
    case schema::FieldType::F64:
        std::memcpy(at, &value, sizeof value);
        return;
    }
}

/// A field's value as a parameter lane takes it.
double read(const std::byte* data, const ParameterField& field) noexcept {
    const std::byte* at = data + field.offset;
    switch (field.type) {
    case schema::FieldType::U8:
    case schema::FieldType::Bool: {
        std::uint8_t value = 0;
        std::memcpy(&value, at, sizeof value);
        return value;
    }
    case schema::FieldType::I8: {
        std::int8_t value = 0;
        std::memcpy(&value, at, sizeof value);
        return value;
    }
    case schema::FieldType::U32: {
        std::uint32_t value = 0;
        std::memcpy(&value, at, sizeof value);
        if (!field.cases.empty()) {
            return value < field.cases.size() ? field.cases[value] : 0;
        }
        return static_cast<double>(std::bit_cast<std::int32_t>(value));
    }
    case schema::FieldType::U64: {
        std::uint64_t value = 0;
        std::memcpy(&value, at, sizeof value);
        return static_cast<double>(std::bit_cast<std::int64_t>(value));
    }
    case schema::FieldType::F32: {
        float value = 0;
        std::memcpy(&value, at, sizeof value);
        return value;
    }
    case schema::FieldType::F64: {
        double value = 0;
        std::memcpy(&value, at, sizeof value);
        return value;
    }
    }
    return 0.0;
}

/// The thread of a World's last step, the only one that may ask for its poses:
/// where there is one thread alone, always this one.
class SteppingThread {
public:
#if RAWFRAME_THREADS
    void mark() noexcept {
        last_ = std::this_thread::get_id();
    }
    [[nodiscard]] bool here() const noexcept {
        return last_ == std::this_thread::get_id();
    }

private:
    std::thread::id last_;
#else
    void mark() noexcept {
    }
    [[nodiscard]] bool here() const noexcept {
        return true;
    }
#endif
};

} // namespace

animation::Transform ShownPose::bone(std::size_t at) const noexcept {
    const animation::Transform kTo = last->bone(at);
    if (before == nullptr) {
        return kTo;
    }
    // Along the way and by the shorter turn. Two steps lie so near each other
    // that the straight way between two turns is as good as the round one.
    const animation::Transform kFrom = before->bone(at);
    double along = 0;
    for (std::size_t each = 0; each < 4; ++each) {
        along += kFrom.rotation.at(each) * kTo.rotation.at(each);
    }
    // Not `std::lerp`, whose care for what is not finite costs more than all
    // else here: a hundred figures of sixty bones are blended each frame.
    const auto kBetween = [this](double from, double to) {
        return from + ((to - from) * share);
    };
    animation::Transform made;
    double square = 0;
    for (std::size_t each = 0; each < 4; ++each) {
        const double kTurn = kFrom.rotation.at(each);
        made.rotation.at(each) = kBetween(along < 0 ? -kTurn : kTurn, kTo.rotation.at(each));
        square += made.rotation.at(each) * made.rotation.at(each);
    }
    const double kUnit = 1 / std::sqrt(square);
    for (double& each : made.rotation) {
        each *= kUnit;
    }
    for (std::size_t axis = 0; axis < 3; ++axis) {
        made.translation.at(axis) = kBetween(kFrom.translation.at(axis), kTo.translation.at(axis));
        made.scale.at(axis) = kBetween(kFrom.scale.at(axis), kTo.scale.at(axis));
    }
    return made;
}

struct WorldAnimation::State {
    AnimationSettings settings;
    schema::ComponentRuntimeId animatorComponent;
    /// Each animator's parameter component, beside `settings.animators`.
    std::vector<std::optional<schema::ComponentRuntimeId>> parameters;
    std::vector<schema::ComponentRuntimeId> reads;
    std::vector<schema::ComponentRuntimeId> writes;
    std::optional<world::Query<world::Read<Animator>>> query;
    /// None in a World without root motion.
    std::optional<schema::ComponentKey<RootMotion>> rootMotion;
    /// Each animator's property components, beside its properties.
    std::vector<std::vector<schema::ComponentRuntimeId>> properties;
    std::vector<std::optional<double>> values;
    std::unique_ptr<world::System> system;

    struct Playing {
        std::uint64_t animator = 0;
        std::uint8_t relevance = 0;
        std::size_t settings = 0;
        animation::GraphInstance instance;
        /// The last step's pose, once something asked for it.
        animation::Pose pose;
        bool posed = false;
        /// The step before's, while frames are shown between steps: its pose where
        /// that was asked for, else what it is made from; neither for one that just
        /// began.
        animation::Pose before;
        bool posedBefore = false;
        std::optional<animation::GraphInstance> earlier;
        bool rootedBefore = false;
        std::vector<animation::GraphEvent> events;
        /// Its root motion as the last step left it, where the entity takes it.
        std::optional<RootMotion> moved;
    };
    /// How far the frame shown is from the last step to the next; none where
    /// none is shown between them.
    std::optional<double> share;
    SteppingThread thread;
    std::map<world::EntityHandle, Playing> playing;
    /// What ended in the last step with a graph that its entity plays no more, of an
    /// entity that plays none now.
    std::map<world::EntityHandle, std::vector<animation::GraphEvent>> left;
    std::set<world::EntityHandle> refused;
    const world::World* world = nullptr;
    Poser poser;
    /// How long the last step's tick was, in seconds.
    double tick = 0;
    /// For what holds figures of it to know them by (`FiguresState::of`).
    std::shared_ptr<const std::uint64_t> self = std::make_shared<const std::uint64_t>(0);
    std::vector<std::pair<world::EntityHandle, const Animator*>> rows;
    AnimationStatistics statistics;

    result::Status step(world::World& stepped, world::TickRate rate) {
        // Another World (a checkpoint restored): its entities are not ours.
        if (&stepped != world) {
            playing.clear();
            refused.clear();
            world = &stepped;
        }
        ++statistics.steps;
        thread.mark();
        rows.clear();
        query->forEach(stepped, [this](world::EntityHandle entity, const Animator& animator) {
            rows.emplace_back(entity, &animator);
        });
        std::ranges::sort(rows, {}, [](const auto& row) {
            return row.first;
        });
        const auto kHas = [this](world::EntityHandle entity) {
            return std::ranges::binary_search(rows, entity, {}, [](const auto& row) {
                return row.first;
            });
        };
        statistics.instancesRemoved += std::erase_if(playing, [&kHas](const auto& each) {
            return !kHas(each.first);
        });
        std::erase_if(refused, [&kHas](world::EntityHandle entity) {
            return !kHas(entity);
        });
        const double kDelta = static_cast<double>(rate.seconds) / static_cast<double>(rate.ticks);
        tick = kDelta;
        left.clear();
        for (const auto& [kEntity, animator] : rows) {
            const std::uint64_t kRequest = animator->request;
            // Written only where it changes: replication looks again at what
            // was handed out to be written.
            const auto kFired = [&stepped, kEntity, animator, kRequest](std::uint32_t events) {
                if (animator->events != events || kRequest != 0) {
                    Animator& written = *stepped.get(kEntity, *stepped.registry().key<Animator>());
                    written.events = events;
                    written.request = 0;
                }
            };
            const RootMotion* before =
                rootMotion.has_value() ? std::as_const(stepped).get(kEntity, *rootMotion) : nullptr;
            const auto kMoved = [this, &stepped, kEntity, before](const RootMotion& made) {
                if (std::memcmp(before, &made, sizeof made) != 0) {
                    *stepped.get(kEntity, *rootMotion) = made;
                }
            };
            // As the last step left it: before it goes on in another graph, and before the
            // game's parameters come in, which a stage reaches by.
            if (const auto kPlaying = playing.find(kEntity); kPlaying != playing.end()) {
                keepBefore(kPlaying->second);
            }
            std::vector<animation::GraphEvent> ended;
            Playing* played = play(kEntity, *animator, ended);
            if (played == nullptr) {
                kFired(static_cast<std::uint32_t>(ended.size()));
                statistics.eventsFired += ended.size();
                if (!ended.empty()) {
                    left.emplace(kEntity, std::move(ended));
                }
                if (before != nullptr) {
                    RootMotion still = *before;
                    still.moveX = still.moveY = still.moveZ = 0.0;
                    still.turnX = still.turnY = still.turnZ = 0.0;
                    still.turnW = 1.0;
                    kMoved(still);
                }
                continue;
            }
            if (kRequest != 0) {
                ++statistics.requests;
                statistics.requestsDropped += played->instance.request(kRequest) ? 0 : 1;
            }
            takeParameters(stepped, kEntity, *played);
            played->events = std::move(ended);
            if (!played->instance.advance(kDelta, played->events)) {
                ++statistics.eventsOverflowed;
            }
            kFired(static_cast<std::uint32_t>(played->events.size()));
            statistics.eventsFired += played->events.size();
            played->posed = false;
            played->moved.reset();
            if (before != nullptr) {
                RootMotion moved = *before;
                commitMotion(played->instance.rootMotion(), moved);
                kMoved(moved);
                ++statistics.rootMotions;
                played->moved = moved;
            }
            writeProperties(stepped, kEntity, *played);
        }
        return {};
    }

    /// Keeps the pose the last step left as the step's before, or what it would be
    /// made from, where a frame may lie between the two.
    void keepBefore(Playing& played) const {
        if (!share.has_value()) {
            return;
        }
        played.posedBefore = played.posed;
        played.rootedBefore = played.moved.has_value();
        if (played.posed) {
            std::swap(played.before, played.pose);
            played.earlier.reset();
        } else {
            played.earlier = played.instance;
        }
    }

    /// The pose `instance` stands in, in model space, without the root's motion
    /// where the entity takes it.
    void pose(const Playing& played, const animation::GraphInstance& instance, bool rooted, animation::Pose& into) {
        const std::vector<std::uint8_t>& subset = settings.animators[played.settings].subset;
        statistics.stagesRun +=
            poser.pose(instance,
                       {.subset = settings.simulationOnly ? std::span{subset} : std::span<const std::uint8_t>{},
                        .simulationOnly = settings.simulationOnly},
                       rooted,
                       into);
        ++statistics.poses;
    }

    /// The entity where it is played, to be asked about its pose, which writes.
    Playing* askedAbout(world::EntityHandle entity) {
        const auto kFound = playing.find(entity);
        RAWFRAME_ASSERT(kFound == playing.end() || thread.here(),
                        "a pose is asked for on the thread that steps its World");
        return kFound == playing.end() ? nullptr : &kFound->second;
    }

    /// The last step's pose, made if nothing has asked for it yet.
    const animation::Pose& posed(Playing& played) {
        if (!played.posed) {
            pose(played, played.instance, played.moved.has_value(), played.pose);
            played.posed = true;
        }
        return played.pose;
    }
    /// The step before's; null for one that just began.
    const animation::Pose* posedBefore(Playing& played) {
        if (!played.posedBefore && played.earlier.has_value()) {
            pose(played, *played.earlier, played.rootedBefore, played.before);
            played.posedBefore = true;
        }
        return played.posedBefore ? &played.before : nullptr;
    }

    /// The fields the instance's clips animate, onto the entity's
    /// components that have them.
    void writeProperties(world::World& stepped, world::EntityHandle entity, const Playing& played) {
        const std::vector<schema::ComponentRuntimeId>& components = properties[played.settings];
        if (components.empty()) {
            return;
        }
        poser.properties(played.instance, values);
        const std::vector<PropertyField>& fields = settings.animators[played.settings].properties;
        for (std::size_t at = 0; at < values.size(); ++at) {
            if (!values[at].has_value()) {
                continue;
            }
            const auto* before = static_cast<const std::byte*>(stepped.getErased(entity, components[at]));
            if (before == nullptr) {
                continue;
            }
            // Written only where the field changes, as the animator is.
            PropertyField alone = fields[at];
            alone.offset = 0;
            std::array<std::byte, sizeof(double)> made{};
            write(made.data(), alone, *values[at]);
            if (std::memcmp(before + fields[at].offset, made.data(), sizeOf(alone.type)) != 0) {
                write(static_cast<std::byte*>(stepped.writeErased(entity, components[at])), fields[at], *values[at]);
            }
        }
    }

    /// A step's move onto its entity's RootMotion, and onto the whole.
    static void commitMotion(const animation::Transform& move, RootMotion& moved) {
        moved.moveX = move.translation[0];
        moved.moveY = move.translation[1];
        moved.moveZ = move.translation[2];
        moved.turnX = move.rotation[0];
        moved.turnY = move.rotation[1];
        moved.turnZ = move.rotation[2];
        moved.turnW = move.rotation[3];
        animation::Transform whole{.translation = {moved.travelX, moved.travelY, moved.travelZ},
                                   .rotation = {moved.facingX, moved.facingY, moved.facingZ, moved.facingW}};
        const bool kFacing = std::ranges::all_of(whole.rotation,
                                                 [](double each) {
                                                     return std::isfinite(each);
                                                 }) &&
                             whole.rotation != std::array<double, 4>{};
        whole.rotation = kFacing ? whole.rotation : std::array<double, 4>{0.0, 0.0, 0.0, 1.0};
        whole = animation::composed(whole, move);
        moved.travelX = whole.translation[0];
        moved.travelY = whole.translation[1];
        moved.travelZ = whole.translation[2];
        moved.facingX = whole.rotation[0];
        moved.facingY = whole.rotation[1];
        moved.facingZ = whole.rotation[2];
        moved.facingW = whole.rotation[3];
    }

    /// The entity's instance as its Animator now says, made or made again
    /// as needed; null when it plays nothing here.
    Playing* play(world::EntityHandle entity, const Animator& animator, std::vector<animation::GraphEvent>& ended) {
        const auto kSettings = std::ranges::lower_bound(settings.animators, animator.graph, {}, &AnimatorSettings::id);
        const bool kKnown = kSettings != settings.animators.end() && kSettings->id == animator.graph &&
                            animator.relevance <= static_cast<std::uint8_t>(animation::Relevance::Simulation);
        auto found = playing.find(entity);
        if (found != playing.end() && kKnown && found->second.animator != animator.graph &&
            found->second.relevance == animator.relevance && found->second.instance.become(kSettings->graph, ended)) {
            // The same graph with other clips: it goes on in it.
            found->second.animator = animator.graph;
            found->second.settings = static_cast<std::size_t>(kSettings - settings.animators.begin());
        }
        if (found != playing.end() &&
            (!kKnown || found->second.animator != animator.graph || found->second.relevance != animator.relevance)) {
            found->second.instance.leave(ended);
            playing.erase(found);
            ++statistics.instancesRemoved;
            found = playing.end();
        }
        if (!kKnown) {
            statistics.animatorsRefused += refused.insert(entity).second ? 1U : 0U;
            return nullptr;
        }
        refused.erase(entity);
        if (settings.simulationOnly &&
            animator.relevance != static_cast<std::uint8_t>(animation::Relevance::Simulation)) {
            return nullptr;
        }
        if (found == playing.end()) {
            found = playing
                        .emplace(entity,
                                 Playing{.animator = animator.graph,
                                         .relevance = animator.relevance,
                                         .settings = static_cast<std::size_t>(kSettings - settings.animators.begin()),
                                         .instance = animation::GraphInstance{kSettings->graph},
                                         .events = {}})
                        .first;
            ++statistics.instancesMade;
        }
        return &found->second;
    }

    /// Parameters from the fields the animator binds them to, as committed.
    void takeParameters(const world::World& stepped, world::EntityHandle entity, Playing& played) {
        const std::optional<schema::ComponentRuntimeId>& component = parameters[played.settings];
        if (!component.has_value()) {
            return;
        }
        const auto* data = static_cast<const std::byte*>(stepped.getErased(entity, *component));
        if (data == nullptr) {
            return;
        }
        const std::vector<ParameterField>& fields = settings.animators[played.settings].fields;
        for (std::size_t at = 0; at < fields.size();) {
            const animation::ParameterIndex kParameter = fields[at].parameter;
            animation::ParameterValue value = played.instance.get(kParameter);
            for (; at < fields.size() && fields[at].parameter == kParameter; ++at) {
                value[fields[at].lane] = read(data, fields[at]);
            }
            if (!played.instance.set(kParameter, value).has_value()) {
                ++statistics.parametersRefused;
            }
        }
    }
};

namespace {

class Step final : public world::System {
public:
    explicit Step(WorldAnimation::State& state) noexcept : state_(&state) {
    }
    result::Status run(world::SystemContext& context) noexcept override {
        return state_->step(context.world, context.rate);
    }

private:
    WorldAnimation::State* state_;
};

} // namespace

WorldAnimation::WorldAnimation(std::unique_ptr<State> state) noexcept : state_(std::move(state)) {
}

WorldAnimation::~WorldAnimation() = default;

result::Result<std::unique_ptr<WorldAnimation>> WorldAnimation::create(AnimationSettings settings) {
    std::ranges::sort(settings.animators, {}, &AnimatorSettings::id);
    for (std::size_t at = 0; at < settings.animators.size(); ++at) {
        AnimatorSettings& animator = settings.animators[at];
        if (animator.graph == nullptr || (at > 0 && settings.animators[at - 1].id == animator.id)) {
            return invalid("animation settings: each animator once, with its graph");
        }
        if (!animator.subset.empty() && animator.subset.size() != animator.graph->bindPose().size()) {
            return invalid("animation settings: a subset has a byte for each bone");
        }
        const std::span<const animation::CompiledGraph::Property> kProperties = animator.graph->properties();
        if (animator.properties.size() != kProperties.size()) {
            return invalid("animation settings: a field for each of the graph's properties");
        }
        for (std::size_t property = 0; property < kProperties.size(); ++property) {
            const schema::FieldType kType = animator.properties[property].type;
            const bool kFloat = kType == schema::FieldType::F32 || kType == schema::FieldType::F64;
            const bool kWhole =
                kType == schema::FieldType::U8 || kType == schema::FieldType::U32 || kType == schema::FieldType::U64;
            if (kProperties[property].channel == animation::Channel::Float ? !kFloat : !kWhole) {
                return invalid("animation settings: a float property in an f32 or f64 field, and a discrete one in a "
                               "u8, u32, or u64");
            }
        }
        std::ranges::sort(animator.fields, {}, [](const ParameterField& field) {
            return std::tuple{field.parameter, field.lane};
        });
        for (std::size_t field = 0; field < animator.fields.size(); ++field) {
            const ParameterField& each = animator.fields[field];
            const bool kLane =
                each.parameter.value < animator.graph->parameterCount() &&
                each.lane <
                    (animator.graph->declaration(each.parameter).type == animation::ParameterType::Vec2 ? 2U : 1U);
            const bool kOnce = field == 0 || animator.fields[field - 1].parameter != each.parameter ||
                               animator.fields[field - 1].lane != each.lane;
            const bool kCases = each.cases.empty() ||
                                (each.type == schema::FieldType::U32 && kLane &&
                                 animator.graph->declaration(each.parameter).type == animation::ParameterType::Int);
            if (!kLane || !kOnce || !kCases || !animator.parameters.has_value()) {
                return invalid("animation settings: a parameter's lanes each bound once, from the animator's "
                               "parameter component, an int alone from an enum's case");
            }
        }
    }
    auto state = std::make_unique<State>();
    state->settings = std::move(settings);
    return std::make_unique<WorldAnimation>(std::move(state));
}

result::Status WorldAnimation::declareSystems(const schema::SchemaRegistry& registry,
                                              std::vector<world::SystemDeclaration>& systems) noexcept {
    RAWFRAME_TRY(bind(registry));
    State& state = *state_;
    state.system = std::make_unique<Step>(state);
    systems.push_back(world::SystemDeclaration{.identity = kStepSystem,
                                               .phase = world::Phase::Simulation,
                                               .reads = state.reads,
                                               .writes = state.writes,
                                               .system = state.system.get()});
    return {};
}

result::Status WorldAnimation::bind(const schema::SchemaRegistry& registry) noexcept {
    State& state = *state_;
    const auto kAnimator = registry.find(Animator::kComponentTypeId);
    if (!kAnimator.has_value() || registry.descriptor(*kAnimator).size != sizeof(Animator) ||
        !registry.descriptor(*kAnimator).plainData) {
        return invalid("the World does not hold the engine's animation component");
    }
    state.animatorComponent = *kAnimator;
    RAWFRAME_TRY_ASSIGN(state.query, (world::Query<world::Read<Animator>>::resolve(registry)));
    state.parameters.clear();
    state.reads.clear();
    for (const AnimatorSettings& animator : state.settings.animators) {
        if (!animator.parameters.has_value()) {
            state.parameters.emplace_back();
            continue;
        }
        const auto kComponent = registry.find(*animator.parameters);
        if (!kComponent.has_value() || !registry.descriptor(*kComponent).plainData ||
            !std::ranges::all_of(animator.fields, [&](const ParameterField& field) {
                return field.offset + sizeOf(field.type) <= registry.descriptor(*kComponent).size;
            })) {
            return invalid("the World does not hold an animator's parameter component, or its fields");
        }
        state.parameters.emplace_back(*kComponent);
        if (!std::ranges::contains(state.reads, *kComponent)) {
            state.reads.push_back(*kComponent);
        }
    }
    state.writes = {state.animatorComponent};
    state.properties.clear();
    for (const AnimatorSettings& animator : state.settings.animators) {
        std::vector<schema::ComponentRuntimeId>& components = state.properties.emplace_back();
        for (const PropertyField& field : animator.properties) {
            const auto kComponent = registry.find(field.component);
            if (!kComponent.has_value() || !registry.descriptor(*kComponent).plainData ||
                field.offset + sizeOf(field.type) > registry.descriptor(*kComponent).size) {
                return invalid("the World does not hold a component an animator's clips animate, or its field");
            }
            components.push_back(*kComponent);
            if (!std::ranges::contains(state.writes, *kComponent)) {
                state.writes.push_back(*kComponent);
            }
        }
    }
    // What the step writes it may read too.
    std::erase_if(state.reads, [&state](schema::ComponentRuntimeId component) {
        return std::ranges::contains(state.writes, component);
    });
    state.rootMotion.reset();
    if (const auto kMotion = registry.find(RootMotion::kComponentTypeId)) {
        RAWFRAME_TRY_ASSIGN(state.rootMotion, registry.key<RootMotion>());
        state.writes.push_back(*kMotion);
    }
    return {};
}

result::Status WorldAnimation::play(world::World& world, world::TickRate rate) {
    if (!state_->query.has_value()) {
        return invalid("animation is played in a World it was bound to");
    }
    return state_->step(world, rate);
}

void WorldAnimation::show(double share) noexcept {
    state_->share = std::clamp(share, 0.0, 1.0);
}

AnimationStatistics WorldAnimation::statistics() const noexcept {
    return state_->statistics;
}

std::uint64_t WorldAnimation::digest() const noexcept {
    if (state_->statistics.steps == 0) {
        return 0;
    }
    base::Sha256 digested;
    for (auto& [kEntity, played] : state_->playing) {
        digested.update(std::as_bytes(std::span{&kEntity, 1}));
        if (played.moved.has_value()) {
            digested.update(std::as_bytes(std::span{&*played.moved, 1}));
        }
        const animation::Pose& posed = state_->posed(played);
        for (std::size_t at = 0; at < posed.size(); ++at) {
            const animation::Transform bone = posed.bone(at);
            digested.update(std::as_bytes(std::span{bone.translation}));
            digested.update(std::as_bytes(std::span{bone.rotation}));
            digested.update(std::as_bytes(std::span{bone.scale}));
        }
        for (const animation::GraphEvent& event : played.events) {
            digested.update(std::as_bytes(std::span{&event.event, 1}));
            if (event.edge != animation::EventEdge::Moment) {
                digested.update(std::as_bytes(std::span{&event.edge, 1}));
            }
        }
    }
    const base::Sha256Digest kDigest = digested.finish();
    std::uint64_t digest = 0;
    for (std::size_t at = 0; at < 8; ++at) {
        digest = (digest << 8U) | std::to_integer<std::uint64_t>(kDigest[at]);
    }
    return digest;
}

const animation::Pose* WorldAnimation::pose(world::EntityHandle entity) const noexcept {
    State::Playing* const kPlayed = state_->askedAbout(entity);
    return kPlayed != nullptr ? &state_->posed(*kPlayed) : nullptr;
}

ShownPose WorldAnimation::shown(world::EntityHandle entity) const noexcept {
    State::Playing* const kPlayed = state_->askedAbout(entity);
    if (kPlayed == nullptr) {
        return {};
    }
    // At a share of one the frame shows the last pose itself, so the one before is not made.
    const double kShare = state_->share.value_or(1);
    const animation::Pose* const kBefore = kShare < 1 ? state_->posedBefore(*kPlayed) : nullptr;
    return {.last = &state_->posed(*kPlayed), .before = kBefore, .share = kBefore != nullptr ? kShare : 1};
}

std::span<const base::Bits128> WorldAnimation::bones(world::EntityHandle entity) const noexcept {
    const auto kFound = state_->playing.find(entity);
    return kFound == state_->playing.end() ? std::span<const base::Bits128>{} : kFound->second.instance.graph().bones();
}

void WorldAnimation::lend(FiguresState& into) const {
    const State& state = *state_;
    into.share = state.share;
    into.tick = state.tick;
    const bool kSame = into.of == state.self;
    if (kSame && into.step == state.statistics.steps) {
        return;
    }
    const bool kNext = kSame && into.step + 1 == state.statistics.steps;
    if (!kSame) {
        into.figures.clear();
    }
    into.of = state.self;
    into.step = state.statistics.steps;
    into.simulationOnly = state.settings.simulationOnly;
    std::erase_if(into.figures, [&state](const auto& each) {
        return !state.playing.contains(each.first);
    });
    for (const auto& [kEntity, kPlayed] : state.playing) {
        auto found = into.figures.find(kEntity);
        const bool kHeld = found != into.figures.end();
        if (!kHeld) {
            found = into.figures
                        .emplace(kEntity, FiguresState::Figure{.last = FiguresState::At{.instance = kPlayed.instance}})
                        .first;
        }
        FiguresState::Figure& figure = found->second;
        // Written over what stood there, so a figure's room is made once.
        figure.between = kPlayed.posedBefore || kPlayed.earlier.has_value();
        // One not asked for a second is out of sight, or near.
        if (!figure.between ||
            (figure.way != nullptr && static_cast<double>(into.step - figure.way->known) * into.tick > 1)) {
            figure.way = nullptr;
        }
        if (figure.between && !figure.before.has_value()) {
            figure.before = figure.last;
        }
        if (figure.between && kHeld && kNext) {
            // What was the last is the step before's, with its pose if one was made.
            std::swap(figure.last, *figure.before);
        } else if (figure.between) {
            FiguresState::At& before = *figure.before;
            before.instance = kPlayed.earlier.value_or(kPlayed.instance);
            before.rooted = kPlayed.rootedBefore;
            before.posed = kPlayed.posedBefore;
            before.pose = kPlayed.posedBefore ? kPlayed.before : animation::Pose{};
        }
        figure.last.instance = kPlayed.instance;
        figure.last.rooted = kPlayed.moved.has_value();
        figure.last.posed = kPlayed.posed;
        if (kPlayed.posed) {
            figure.last.pose = kPlayed.pose;
        }
        if (into.simulationOnly) {
            figure.subset = state.settings.animators[kPlayed.settings].subset;
        }
    }
}

std::span<const animation::GraphEvent> WorldAnimation::events(world::EntityHandle entity) const noexcept {
    if (const auto kLeft = state_->left.find(entity); kLeft != state_->left.end()) {
        return kLeft->second;
    }
    const auto kFound = state_->playing.find(entity);
    return kFound == state_->playing.end() ? std::span<const animation::GraphEvent>{} : kFound->second.events;
}

std::optional<double> WorldAnimation::during(world::EntityHandle entity, std::uint64_t event) const noexcept {
    const auto kFound = state_->playing.find(entity);
    return kFound == state_->playing.end() ? std::nullopt : kFound->second.instance.during(event);
}

std::optional<MachineView> WorldAnimation::machine(world::EntityHandle entity, std::uint64_t node) const noexcept {
    const auto kFound = state_->playing.find(entity);
    if (kFound == state_->playing.end()) {
        return std::nullopt;
    }
    const animation::GraphInstance& instance = kFound->second.instance;
    const std::optional<std::size_t> kStep = instance.graph().step(node);
    if (!kStep.has_value() || !instance.graph().steps()[*kStep].machine.has_value()) {
        return std::nullopt;
    }
    MachineView view{.state = instance.state(*kStep), .progress = std::nullopt};
    if (const auto kUnderWay = instance.transition(*kStep)) {
        const double kDuration = instance.graph().steps()[*kStep].machine->moves[kUnderWay->first].duration;
        view.progress = kDuration > 0.0 ? std::min(kUnderWay->second / kDuration, 1.0) : 1.0;
    }
    return view;
}

std::optional<animation::ShotView> WorldAnimation::shot(world::EntityHandle entity, std::uint64_t node) const noexcept {
    const auto kFound = state_->playing.find(entity);
    if (kFound == state_->playing.end()) {
        return std::nullopt;
    }
    const std::optional<std::size_t> kStep = kFound->second.instance.graph().step(node);
    return kStep.has_value() ? kFound->second.instance.shot(*kStep) : std::nullopt;
}

} // namespace rawframe::world_animation
