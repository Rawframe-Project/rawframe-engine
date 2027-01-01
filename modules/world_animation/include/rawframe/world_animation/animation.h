#pragma once

// Animation in the World: one graph instance for each
// entity with an Animator, played once per tick by one system in the
// simulation phase, `rawframe.animation.step`, in entity order:
//
//   1. instances follow their entities: an entity that gained an Animator
//      gets an instance of its animator's graph, one that lost it or is
//      gone loses it, and one whose Animator names another animator, or
//      another relevance, starts again;
//   2. each instance takes its Animator's transition request, if it has
//      one, and its parameters from the fields of the game's
//      component its animator binds them to, as the last barrier committed
//      them (the parameter write; a value not of the parameter's
//      type is refused and counted, and the last one kept);
//   3. it advances by the tick,
//      and its Animator's `events` is written with the events it fired;
//   4. it is posed, and the pose kept in model space for the game's
//      queries until the next step; the fields its clips animate
//      are written onto the entity's components that have them.
//
// A dedicated server plays only animators whose relevance is `Simulation`;
// the rest have no instance there.
// Gameplay systems that set parameters run before the step; those that
// read poses or events, after. The same components give the same bits on
// every machine.

#include "rawframe/animation/instance.h"
#include "rawframe/composition/participant.h"
#include "rawframe/result/result.h"
#include "rawframe/schema/layout.h"
#include "rawframe/world/schedule.h"
#include "rawframe/world_animation/components.h"
#include "rawframe/world_runtime/simulation.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string_view>
#include <vector>

namespace rawframe::world_animation {

/// Where one lane of a parameter comes from: a field of the animator's
/// parameter component. A `vec2` has two, lane 0 its x and 1 its y.
struct ParameterField {
    animation::ParameterIndex parameter;
    std::uint8_t lane = 0;
    std::size_t offset = 0;
    schema::FieldType type = schema::FieldType::F32;
    /// For a u32 field that holds an enum's case, the number each case stands for;
    /// empty for a field that holds the parameter's own value.
    std::vector<std::uint32_t> cases = {};
};

/// One of the game's animators: a compiled graph, and where its parameters
/// come from.
/// Where one of a graph's properties is written: a field of a component on
/// the entity, an f32 or f64 for a `float` property and a u8, u32, or u64
/// for a `discrete` one, which is held within the field's range.
struct PropertyField {
    schema::ComponentTypeId component;
    std::size_t offset = 0;
    schema::FieldType type = schema::FieldType::F32;
};

struct AnimatorSettings {
    std::uint64_t id = 0;
    std::shared_ptr<const animation::CompiledGraph> graph;
    /// The game's component its parameters are read from; none for a graph
    /// that plays on its defaults.
    std::optional<schema::ComponentTypeId> parameters;
    std::vector<ParameterField> fields;
    /// Beside the graph's properties, each once.
    std::vector<PropertyField> properties;
    /// What a dedicated server poses: a byte for each bone of the graph's
    /// skeleton, nonzero for a bone it poses, the rest left at
    /// their bind; empty for every bone. A client poses them all.
    std::vector<std::uint8_t> subset;
};

struct AnimationSettings {
    /// Each identity once.
    std::vector<AnimatorSettings> animators;
    /// Plays only animators of `Simulation` relevance: a dedicated server.
    bool simulationOnly = false;
};

struct AnimationStatistics {
    std::uint64_t steps = 0;
    std::uint64_t instancesMade = 0;
    std::uint64_t instancesRemoved = 0;
    /// Animators naming no animator the game has, each counted when it
    /// first does.
    std::uint64_t animatorsRefused = 0;
    /// Parameter values not of their type, each refused.
    std::uint64_t parametersRefused = 0;
    std::uint64_t eventsFired = 0;
    /// Steps in which an instance crossed more events than it reports.
    std::uint64_t eventsOverflowed = 0;
    /// Transition requests made, and those that pushed an older one out.
    std::uint64_t requests = 0;
    std::uint64_t requestsDropped = 0;
    /// Steps that moved an entity by root motion, and modifier stages that
    /// turned bones, in the poses made.
    std::uint64_t rootMotions = 0;
    std::uint64_t stagesRun = 0;
    /// Poses made: of a step's figures, those something asked for.
    std::uint64_t poses = 0;
};

inline constexpr std::string_view kStepSystem = "rawframe.animation.step";

/// A state machine of an entity's graph as the last step left it: its
/// state, by its place from 0 among the machine's states, and how far the
/// transition into it has come, if one is under way (0 to 1).
struct MachineView {
    std::size_t state = 0;
    std::optional<double> progress;
};

/// A figure's pose as a frame shows it: the last step's, or `share` of the way
/// to it from the step's before. Good until the next step.
struct ShownPose {
    /// It may not stand yet: `into` and `standing` see to that.
    const animation::Pose* last = nullptr;
    /// None for a figure shown as the last step left it.
    const animation::Pose* before = nullptr;
    double share = 1;

    /// The pose, into one of its own; it stands.
    void into(animation::Pose& shown) const;
    /// Where one bone of it stands in the model, one the skeleton has. All of a figure
    /// between two steps is worked out for it.
    [[nodiscard]] animation::Transform standing(std::size_t at) const;
};

/// How near its pose a small figure is drawn (`ShownPoses::nearly`), in the units of
/// its model.
struct Nearly {
    /// How far off a point of it may be, as its last movement foretells.
    double error = 0;
    /// How far from a bone lies what hangs on it.
    double reach = 0;
    /// The longest it goes from pose to pose. Under two ticks, it is posed as `shown`
    /// has it.
    double seconds = 0;
};

/// Where a figure stands in a picture, for what hangs on it.
struct Standing {
    std::array<double, 3> position{};
    std::array<double, 4> rotation{0.0, 0.0, 0.0, 1.0};
    /// How large its model is drawn, the largest of its axes.
    double scale = 1;
    /// The air's way there, in meters a second.
    std::array<double, 3> wind{};
    /// How often it was put somewhere instead of going there (world::Jumps).
    std::uint32_t jumps = 0;
};

/// The figures of a World as a frame shows them: what drawing asks.
class ShownPoses {
public:
    ShownPoses() = default;
    ShownPoses(const ShownPoses&) = delete;
    ShownPoses& operator=(const ShownPoses&) = delete;
    virtual ~ShownPoses() = default;

    /// The entity's pose, as the frame being shown has it, which may lie between two
    /// steps; no pose for an entity not played here.
    [[nodiscard]] virtual ShownPose shown(world::EntityHandle entity) const noexcept = 0;
    /// The same of a figure so small that it may lie between two poses some ticks
    /// apart, which spares it those between.
    [[nodiscard]] virtual ShownPose nearly(world::EntityHandle entity, const Nearly& /*to*/) const noexcept {
        return shown(entity);
    }
    /// Each bone of the entity's pose by its target identity, in the same
    /// order, which a skinned mesh's joints name; none for an entity
    /// not played here.
    [[nodiscard]] virtual std::span<const base::Bits128> bones(world::EntityHandle entity) const noexcept = 0;
    /// Puts what hangs on the figure, its graph's springs, onto `shown`, the pose a
    /// picture has it in, by `weight` from nought to one. Nothing hangs where nobody
    /// draws.
    virtual void hang(world::EntityHandle /*entity*/,
                      const Standing& /*standing*/,
                      double /*weight*/,
                      animation::Pose& /*shown*/) const {
    }

protected:
    ShownPoses(ShownPoses&&) = default;
    ShownPoses& operator=(ShownPoses&&) = default;
};

struct FiguresState;

/// What the last step left, for the game's queries. A pose is made as it is first
/// asked for: a figure whose pose nothing asks for has its time, transitions,
/// events, root motion, and animated fields, and costs nothing for its bones.
///
/// So a question writes, though it is const: it keeps the pose it made. Systems that
/// ask may not run beside each other, nor beside kStepSystem, and no component they
/// declare says so. Only from the World's
/// thread, between steps or from a system: a picture is made on another, and asks
/// `Figures`.
class AnimationQueries : public ShownPoses {
public:
    /// The entity's pose, which stands, in its skeleton's order, or null for an
    /// entity not played here. Made here if nothing asked before, which writes.
    [[nodiscard]] virtual const animation::Pose* pose(world::EntityHandle entity) const noexcept = 0;
    /// Made as `pose` makes it.
    [[nodiscard]] ShownPose shown(world::EntityHandle entity) const noexcept override = 0;
    /// The events the entity's graph fired in the last step, in order.
    [[nodiscard]] virtual std::span<const animation::GraphEvent> events(world::EntityHandle entity) const noexcept = 0;
    /// How much the entity's graph counts that is in the event `event`, one that
    /// lasts, as the last step left it; none where it is in none.
    [[nodiscard]] virtual std::optional<double> during(world::EntityHandle entity,
                                                       std::uint64_t event) const noexcept = 0;
    /// The state machine that is the graph node of id `node`; none for an
    /// entity not played here, or a node that is no state machine the
    /// output reaches.
    [[nodiscard]] virtual std::optional<MachineView> machine(world::EntityHandle entity,
                                                             std::uint64_t node) const noexcept = 0;
    /// The same of a one-shot node, as the last step left it.
    [[nodiscard]] virtual std::optional<animation::ShotView> shot(world::EntityHandle entity,
                                                                  std::uint64_t node) const noexcept = 0;

private:
    friend class Figures;
    /// Gives `Figures` what the poses are made from (`Figures::take`).
    virtual void lend(FiguresState& into) const = 0;
};

class WorldAnimation final : public world_runtime::SystemContributor, public AnimationQueries {
public:
    /// Refuses (`InvalidSettings`) an animator without a graph or named
    /// twice, and a parameter field of a lane its parameter lacks or bound
    /// twice.
    [[nodiscard]] static result::Result<std::unique_ptr<WorldAnimation>> create(AnimationSettings settings);
    ~WorldAnimation() override;

    /// Contributes kStepSystem. The registry must hold the Animator at the
    /// engine's size and every animator's parameter component, large
    /// enough for its fields.
    [[nodiscard]] result::Status declareSystems(const schema::SchemaRegistry& registry,
                                                std::vector<world::SystemDeclaration>& systems) noexcept override;
    /// Readies it for a World of `registry` that no schedule steps, such as
    /// a client's mirror of a server's World, refused as
    /// `declareSystems` refuses.
    [[nodiscard]] result::Status bind(const schema::SchemaRegistry& registry) noexcept;
    /// One step of `world`, whose registry it was bound to, `rate`'s tick
    /// long, outside any schedule: what kStepSystem does in one.
    [[nodiscard]] result::Status play(world::World& world, world::TickRate rate);

    /// The frame shown from now is `share` of a tick after the last step, 0 to
    /// 1. Its figures are that far from the pose of the step before to the
    /// last one's, so their limbs go on evenly at any frame rate, a tick
    /// late. Until told, and for a figure that just began, it is the last.
    void show(double share) noexcept;

    [[nodiscard]] AnimationStatistics statistics() const noexcept;
    /// Every pose and event of the last step, digested in entity order:
    /// equal on two machines exactly when they played the same. Worked out as it
    /// is asked for.
    [[nodiscard]] std::uint64_t digest() const noexcept;

    [[nodiscard]] const animation::Pose* pose(world::EntityHandle entity) const noexcept override;
    [[nodiscard]] ShownPose shown(world::EntityHandle entity) const noexcept override;
    [[nodiscard]] std::span<const base::Bits128> bones(world::EntityHandle entity) const noexcept override;
    [[nodiscard]] std::span<const animation::GraphEvent> events(world::EntityHandle entity) const noexcept override;
    [[nodiscard]] std::optional<double> during(world::EntityHandle entity, std::uint64_t event) const noexcept override;
    [[nodiscard]] std::optional<MachineView> machine(world::EntityHandle entity,
                                                     std::uint64_t node) const noexcept override;
    [[nodiscard]] std::optional<animation::ShotView> shot(world::EntityHandle entity,
                                                          std::uint64_t node) const noexcept override;

    struct State;
    explicit WorldAnimation(std::unique_ptr<State> state) noexcept;

private:
    void lend(FiguresState& into) const override;

    std::unique_ptr<State> state_;
};

/// What the loaded game says about animation; provided by the participant
/// that loads a game.
class AnimationPlan {
public:
    AnimationPlan() = default;
    AnimationPlan(const AnimationPlan&) = delete;
    AnimationPlan& operator=(const AnimationPlan&) = delete;
    virtual ~AnimationPlan() = default;

    /// None for a game without animators.
    [[nodiscard]] virtual const std::optional<AnimationSettings>& animation() const noexcept = 0;
    /// Whether the game runs in this process's World: false for a process
    /// that plays it on a server elsewhere, which animates only the World
    /// it mirrors.
    [[nodiscard]] virtual bool simulated() const noexcept {
        return true;
    }
    /// Where the game's scripts ask about poses and events, from the
    /// animation made for it until it goes (null).
    virtual void attach(const AnimationQueries* queries) noexcept = 0;
};

inline constexpr composition::Capability<AnimationPlan> kAnimationPlan{"rawframe.animation.plan"};

/// The animation a process plays its local players' Worlds with,
/// for what draws them. Only from the thread that runs the host's
/// phases.
class PresentedPoses {
public:
    PresentedPoses() = default;
    PresentedPoses(const PresentedPoses&) = delete;
    PresentedPoses& operator=(const PresentedPoses&) = delete;
    virtual ~PresentedPoses() = default;

    /// What played `world` last; null for a World not presented here, or
    /// a game without animators.
    [[nodiscard]] virtual const AnimationQueries* posesOf(const world::World& world) const noexcept = 0;
};

inline constexpr composition::Capability<PresentedPoses> kPresentedPoses{"rawframe.animation.presented_poses"};

} // namespace rawframe::world_animation
