#pragma once

// A Kest-scripted game as the engine loads it. Kest types give each
// component its fields and widths; this text gives what Kest cannot say yet:
// stable identity, which functions are systems, and what the World starts
// with. It is parsed, never executed:
//
//   # A comment runs to the end of its line.
//   program movers.kest
//   component 0d3f8a3e-7c55-4b8e-9d0e-2a61f3c4b5a1 game.position Position
//   component 5b1c9e22-4f07-4d3a-8c6b-91e7d2a0f4c8 game.velocity Velocity
//   system game.integrate simulation integrate write game.position read game.velocity
//   spawn 3 game.position x=0 y=0 game.velocity dx=1 dy=2
//
// `program` is relative to the description; a program that creates or names
// entities imports `rawframe.world`, and one that draws random numbers
// imports `rawframe.random`, both found through its `kest.project`. A
// `system` line takes an identity, a phase, the Kest function, then its
// columns in the function's order: `entities`, or `read`, `write`, `with`, or
// `without` before a component; `after` or `before` before another system of
// the same phase; and `random` before each stream it draws from. Every
// component may be inserted and removed by the program through
// `<Kest type>.insert` and `<Kest type>.remove`. A `spawn` line creates
// entities with the listed components; a field not given is zero. A
// `scene <file>` line names a scene document (rawframe/scene/scene.h)
// beside the description whose entities the World starts with too; its
// components are the description's, each with the layout the scene was
// authored against. A `prefab <16 hex digits> <file>` line names a scene a
// program may spawn, whole, while it runs, with `scene.spawn(<identity>)`
// from `rawframe.scene`. For networked play, `replicate` lists the components that replicate, `player`
// the components each connected player's entity starts with, and `input` the
// one component a player's input is written into; `input <component>
// perceived` also gives each player a `rawframe.replication.perception`
// (rawframe.replication's Perception) holding the moment its client saw
// when it gave the command being run, for lag-compensated queries such as
// physics2d.castRayAt. `predict` lists the
// player's components a client predicts, and a system marked `predicted` runs
// on predicting clients too, over the player alone; it may write
// no replicated component that is not predicted and draw from no World
// stream, whose state a client does not have. An `effect <name> predicted`
// or `effect <name> confirmed_only` line, optionally followed by `sound <16
// hex digits>` naming a declared sound, declares a presentation effect,
// which one predicted system with `emits <name>` emits through
// `Effects.<name>(entity)`; a predicting client delivers it once, a
// server keeps nothing of it. `nearby` lists replicated
// components of other entities a predicting client puts beside its player,
// as last heard, whenever it simulates again, so the player's steps meet
// them: a game with physics lists the three body components. It
// changes what a client predicts, never what it compares. `interpolate`
// lists the
// replicated components a client shows other entities' values of between
// the states it receives, a little in the past, rather than as each arrives.
// `own` lists replicated components sent only to the connection whose
// player holds them, never to another's: a player's input, whose
// tracked pose then reaches no other client but as what the game makes of
// it. An `interest` line makes what each connection is sent spatial: an entity
// whose component's coordinate fields lie within the radius of the player's
// is sent, one without the component is sent to every connection, and the
// player always is:
//
//   interest game.position x y within 40
//
// A `save <document> <component>...` line declares the game's save: the
// components it keeps of every persistent entity (world/persistent.h), a
// scene's entity carrying `rawframe.world.persistent` or one a program
// persists. A `save player <document> <component>...` line declares what
// each player keeps of their entity, among the components players start
// with, under the identity of the session they ask for. Where and when saves
// are kept is the operator's (`save.*`).
//
// An `admission <function>` line names the game's own admission rule, a
// function of the program the server asks about each client it would admit
// (rawframe.admission says its shape and answers); a game without one
// admits every client the engine does. It needs `replicate`.
//
// A `physics2d` line gives the World 2D physics: the game gains the
// engine's physics components, named `rawframe.physics2d.body`, `.pose`,
// `.velocity`, `.impulse`, and `.contact`, whose Kest types are
// rawframe.physics2d's, and a step in the simulation phase,
// `rawframe.physics2d.step`, that systems order themselves around with
// `before` and `after`:
//
//   physics2d gravity 0 -10 substeps 4
//
// A `physics3d` line does the same in three dimensions, with
// `rawframe.physics3d` components and step, three numbers of gravity, and
// y up. A game has one physics line at most.
//
//   physics3d gravity 0 -9.8 0
//
// `collision` lines are the collision document: classes, each a name
// and a durable identity of sixteen hex digits; rules between two classes,
// `collide`, `trigger`, or `ignore`; and the rule for every pair not ruled
// (`collide` unless said). A body's `collisionClass` in a spawn line may be
// written as the class's name:
//
//   collision class player 7a31c0de00000001
//   collision class coin 7a31c0de00000002
//   collision rule player coin trigger
//   collision default collide
//
// An `animator` line gives entities a graph to play: the game gains
// the engine's `rawframe.animation.animator` component (rawframe.animation's
// Animator), whose `graph` names the animator by its identity, or in a spawn
// line by its graph file. The graph is a document beside the description;
// its clips and their skeleton are found by resource identity, beside the
// description by their sidecars in development and in the game's content
// once cooked. `parameters` names the component whose fields, one of the
// same name for each of the graph's parameters, set them every step: a
// `float` from an f32, an `int` from a u32 or, where it names a state or a
// shot, from an enum's case of its name, a `bool` from a bool, and a `vec2`
// from `<name>.x` and `<name>.y`. `subset` names a mask document
// whose bones, with every bone above them, are all a dedicated server poses,
// so its hitboxes cost only what they read:
//
//   animator 51f0c0de00000001 walker.rfanim parameters game.gait
//   animator 51f0c0de00000002 archer.rfanim subset 5d0a7e3c91b24f68a0c3e7d1942b6f85
//
// An `entity` line names a component's fields that hold a
// `rawframe.world.Entity`, which a checkpoint writes as a reference rather
// than as numbers:
//
//   entity game.target who
//
// A `ui` line names the game's UI document, which puts UI nodes
// inside others, starts them, and has them show typed words; a
// client's UI reads it. It may say which view it is designed for, in
// logical pixels, and is then drawn larger or smaller with the view, but
// never less than `least` times its size:
//
//   ui game.ui designed 1920 1080 least 0.6

#include "rawframe/base/bits128.h"
#include "rawframe/physics/collision.h"
#include "rawframe/result/result.h"
#include "rawframe/schema/stable_id.h"
#include "rawframe/world/column_query.h"
#include "rawframe/world/lifecycle.h"
#include "rawframe/world/schedule.h"
#include "rawframe/world_replication/messages.h"
#include "rawframe/world_replication/prediction.h"
#include "rawframe/world_replication/records.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <numeric>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace rawframe::world_kest {

/// The most lines a game description may have: enough to name as many of
/// two kinds as a cooked game may, with what else it says.
inline constexpr std::size_t kMaximumGameLines = 64 * 1024;
/// The bytes of a description, and the words of one of its lines.
inline constexpr std::size_t kMaximumGameBytes = std::size_t{8} * 1024 * 1024;
inline constexpr std::size_t kMaximumGameWords = 4096;
/// The components it declares, the engine's among them; also the names each
/// list of components may hold (`replicate`, `player` and the like), and the
/// fields its `entity` lines name.
inline constexpr std::size_t kMaximumGameComponents = 4096;
/// Its systems, and its present and frame systems together.
inline constexpr std::size_t kMaximumGameSystems = 4096;
/// The most entities one spawn line may create.
/// The most entities one spawn line makes, and all of them together.
inline constexpr std::uint32_t kMaximumSpawnCount = 1U << 20U;
/// The most parts a tick's physics is worked out in, and the most bodies a World
/// may have room for: each takes some 12 KB, and a client makes the room that a
/// stranger's game asks for.
inline constexpr std::uint32_t kMaximumPhysicsSubsteps = 64;
inline constexpr std::uint32_t kMaximumPhysicsBodies = 16'384;
/// The `extension_points_per_game_max`.
inline constexpr std::size_t kMaximumExtensionPoints = 64;
/// The `mod_api_surface_bytes_max`: the bytes of the words
/// of a game's Mod API lines, a space after each.
inline constexpr std::size_t kMaximumModApiSurfaceBytes = 16 * 1024;

struct GameComponent {
    schema::ComponentTypeId id;
    std::string name;
    std::string kestType;
};

struct GameColumn {
    world::Access access = world::Access::Read;
    std::string component;
    /// The archetype's entities rather than a component.
    bool entities = false;
};

struct GameSystem {
    std::string identity;
    world::Phase phase = world::Phase::Simulation;
    std::string entry;
    std::vector<GameColumn> columns;
    std::vector<std::string> after;
    std::vector<std::string> before;
    /// World random streams, drawn from by place through `rawframe.random`.
    std::vector<std::string> randomStreams;
    /// Components it reads on any entity, from `lookup <component>` pairs:
    /// never one it writes.
    std::vector<std::string> lookups;
    /// Components whose every holder it reads whole, from `scan
    /// <component>` pairs: each lent after its columns as a count,
    /// the values, and their entities, in World order, as the run began.
    std::vector<std::string> scans;
    /// What came and went since it last ran, from `added <component>`,
    /// `removed <component>` and `destroyed`, in line order: each lent after
    /// its scans. None names a component for `destroyed`.
    struct Lifecycle {
        world::LifecycleKind kind = world::LifecycleKind::Added;
        std::string component;
    };
    std::vector<Lifecycle> lifecycle;
    /// Runs on predicting clients too, over the player alone.
    bool predicted = false;
    /// The effects it emits, from `emits <name>` pairs; only a
    /// predicted system emits, and each effect has one emitter.
    std::vector<std::string> emits;
    /// The queues it writes and reads, from `writes <queue>` and `reads
    /// <queue>` pairs; never a predicted system's.
    std::vector<std::string> writes;
    std::vector<std::string> reads;
};

/// The most lifecycle terms one system takes.
inline constexpr std::size_t kMaximumLifecycleTerms = 8;

/// Presentation state, from a `presentation <component>... on
/// <component>` line: components a client that draws attaches, zeroed, to
/// each entity it mirrors that has the `on` component, and that only its
/// `present` and `frame` systems write. Never replicated, predicted, or on a server.
/// `on player` attaches them to the client's own player alone. Without `on`
/// nothing attaches them: they are on what those systems make themselves.
struct GamePresentation {
    std::vector<std::string> components;
    /// Nothing for `on player`, and for a line without `on`.
    std::optional<std::string> on;
    /// Whether the client attaches them, which a line without `on` leaves to
    /// the systems.
    bool attached = true;
};

/// What the player feels of an effect, from a trailing `felt
/// <haptic> <amplitude> <hertz> <milliseconds>`: the haptic output of the
/// game's action set, its amplitude above nought and at most one, its
/// frequency from nought (the device's own) to 1000 hertz, and 1 to 5000
/// milliseconds.
struct GameFelt {
    std::string haptic;
    float amplitude = 1;
    float frequency = 0;
    std::uint32_t milliseconds = 0;
};

/// A presentation effect predicted systems emit, from an
/// `effect <name> predicted|confirmed_only` line: a program emits it with
/// `Effects.<name>(entity)`, and a predicting client delivers it once.
struct GameEffect {
    std::string name;
    world_replication::EffectClass effectClass = world_replication::EffectClass::Predicted;
    /// The declared sound a client plays where the effect's player is, from
    /// a trailing `sound <16 hex digits>`; nought for none.
    std::uint64_t sound = 0;
    std::optional<GameFelt> felt;
};

/// Effect kinds a game declares at most.
inline constexpr std::size_t kMaximumEffects = 64;

/// A guaranteed message, from a `message <lower_snake name> <Kest
/// type>` line: a value of the type a server system sends one player
/// through `Messages.<name>(to, value)`, every player through
/// `MessagesToAll.<name>(value)`, or every player who sees an entity through
/// `MessagesSeeing.<name>(entity, value)`. It arrives on the game's event
/// lane after the tick commits, and the player's present systems read it
/// through `ReceivedCount.<name>()` and `Received.<name>(index)`. It holds
/// no entity: one would name the server's World.
struct GameMessage {
    std::string name;
    std::string kestType;
    /// From `holders <component>` on the line: the component whose holders
    /// `MessagesHolding.<name>(value)` sends to; empty for none.
    std::string holders;
    /// From `unreliable` or `unreliable_ordered` after the type: each in a
    /// datagram of its own, at most kMaximumUnreliableValue bytes.
    world_replication::Delivery delivery = world_replication::Delivery::Guaranteed;
};

/// Messages a game declares at most.
inline constexpr std::size_t kMaximumMessages = 64;

/// A queue between a server's systems, from `queue <name> <Kest type> lasts
/// <ticks> [holds <count>]`: values of the type its writers write and its
/// readers read, each kept the ticks it lasts, at most `holds` at once.
struct GameQueue {
    std::string name;
    std::string kestType;
    std::uint32_t lasts = 1;
    std::uint32_t holds = 1024;
};

/// Queues a game declares at most.
inline constexpr std::size_t kMaximumGameQueues = 64;

/// A player's command, from a `command <lower_snake name> <Kest
/// type>` line: a value of the type a client's sample function sends
/// through `Commands.<name>(value)`, which arrives at the server on the
/// game's command lane and which the server's systems read on the next tick
/// through `CommandCount.<name>()`, `Command.<name>(index)`, and
/// `CommandFrom.<name>(index)`, the sending player's entity. It holds no
/// entity: one would name the client's World. Untrusted: the server checks
/// its size and how many wait before any system reads it.
struct GameCommand {
    std::string name;
    std::string kestType;
    /// From `unreliable` or `unreliable_ordered` after the type: each in a
    /// datagram of its own, at most kMaximumUnreliableValue bytes.
    world_replication::Delivery delivery = world_replication::Delivery::Guaranteed;
};

/// Commands a game declares at most.
inline constexpr std::size_t kMaximumCommands = 64;

struct GameFieldValue {
    std::string field;
    std::string value;
};

struct GameSpawnComponent {
    std::string component;
    std::vector<GameFieldValue> fields;
};

struct GameSpawn {
    std::uint32_t count = 0;
    std::vector<GameSpawnComponent> components;
};

/// A collision class: a name for lines and spawns, and its durable identity.
struct GameCollisionClass {
    std::string name;
    std::uint64_t id = 0;
};

struct GameCollisionRule {
    std::string first;
    std::string second;
    physics::CollisionRule rule = physics::CollisionRule::Collide;
};

/// The game's physics, in two dimensions or three, and how its world is set
/// up.
struct GamePhysics {
    std::uint8_t dimensions = 2;
    float gravityX = 0;
    float gravityY = -10;
    float gravityZ = 0;
    std::uint32_t substeps = 4;
    /// How many bodies its World has room for at once.
    std::uint32_t bodies = 4096;
};

/// A kind of ground an `area <name> <per meter> [enter <cost>]` line
/// names: what a meter of it costs a path, and what stepping into it from
/// another costs. Its number is its place among the area lines from 2;
/// 1 is plain ground.
struct GameArea {
    std::string name;
    double perMeter = 1;
    double entering = 0;
};

/// The most area lines a game has: Maul Nav's areas 2 to 63.
inline constexpr std::size_t kMaximumGameAreas = 62;

/// From a `navigation [radius <m>] [height <m>] [step <m>] [slope <degrees>]
/// [cell <m>] [nodes <count>] [length <m>]` line, which needs a `physics3d`
/// line: one navmesh for one agent, baked on the server from the static
/// bodies, with the agent's size, a cell's side on the ground and how far one
/// search goes.
struct GameNavigation {
    double radius = 0.4;
    double height = 1.8;
    double step = 0.4;
    double slope = 45;
    double cell = 0.2;
    /// How far one search goes: the polygons it may visit, and the longest
    /// path it finds in meters.
    std::int32_t nodes = 8192;
    double length = 1000;
    std::vector<GameArea> areas;
};

/// The collision document, by line.
struct GameCollision {
    std::vector<GameCollisionClass> classes;
    std::vector<GameCollisionRule> rules;
    physics::CollisionRule fallback = physics::CollisionRule::Collide;
};

/// Spatial interest: the position component, its coordinate fields, and the
/// radius within which the player is sent another entity.
struct GameInterest {
    std::string component;
    std::vector<std::string> axes;
    double radius = 0;
};

/// A component field holding an entity, by its path in the Kest type.
struct GameEntityField {
    std::string component;
    std::string field;
};

/// What is said of a number field for its authors, by a game's
/// `field` line or the engine of its own types' fields: the least and most
/// it should take, its unit, whether it is a color (0xRRGGBBAA), and names
/// for some of its values. Hints only, which an editor shows and an agent
/// reads in `authoring.describe`: an operation may still set any value the
/// field's type holds.
struct GameFieldHint {
    std::string component;
    std::string field;
    std::optional<double> least;
    std::optional<double> most;
    std::string unit;
    bool color = false;
    std::vector<std::pair<std::int64_t, std::string>> labels;
    /// The kind of the game's asset the field holds by its identity
    /// (`texture`, `mesh`, `material`, `sound`, `font`, `prefab`, `label`),
    /// empty for none.
    std::string asset;
};

/// How a client makes its input from a player's controls: a Kest program whose
/// function `entry` fills the input component from committed actions and the UI's
/// presses, and the `input.actions` document those actions are of. Paths are beside the
/// description. Clients read them; a server never opens either.
struct GameControls {
    /// Empty for a game played through its UI alone.
    std::string actions;
    std::string program;
    std::string entry;
};

/// A declared sound, by the identity emitters name it by.
struct GameSound {
    std::uint64_t id = 0;
    /// Its `audio.sound` document, beside the description.
    std::string path;
};

/// How a client sounds the game: its mixer layout, its sounds, and the
/// acoustic materials its static bodies are made of. Clients read the
/// files; a server never opens them.
struct GameAudio {
    std::string mixer;
    std::vector<GameSound> sounds;
    /// From an `acoustics <file>` line: its `audio.acoustics` document,
    /// beside the description; empty for none.
    std::string acoustics;
    /// From a `music <file>` line: its `audio.music` document, beside the
    /// description; empty for none.
    std::string music;
};

/// A scene a program may spawn at run time with `Scene.spawn`, by the
/// identity it is declared with.
struct GamePrefab {
    std::uint64_t id = 0;
    /// Its scene document, beside the description.
    std::string path;
};

/// A mesh a body may be made of, by the identity a
/// `rawframe.physics3d.mesh` names it by.
struct GameMesh {
    std::uint64_t id = 0;
    /// Its source beside the description, which the cook makes a mesh
    /// resource (`rawframe.mesh`, or `rawframe.blockout` from a blockout);
    /// a process reads the resource.
    std::string path;
};

/// Whether `importer` makes the mesh resource a game's `mesh` line names:
/// a glTF's, a blockout's, or a terrain's.
[[nodiscard]] constexpr bool makesMeshes(std::string_view importer) noexcept {
    return importer == "rawframe.mesh" || importer == "rawframe.blockout" || importer == "rawframe.terrain";
}

/// A picture a `rawframe.canvas.Sprite` shows, by the identity the
/// sprite names it by. Its source beside the description is an image the
/// cook makes a texture resource of (`rawframe.texture`).
struct GameTexture {
    std::uint64_t id = 0;
    std::string path;
};

/// A level's tiles a `rawframe.canvas.Tilemap` draws, by the
/// identity the component names it by. Its source beside the description is
/// a tilemap document the cook keeps as a resource
/// (`rawframe.tilemap`).
struct GameTilemap {
    std::uint64_t id = 0;
    std::string path;
};

/// A timeline a `rawframe.sequence.Player` plays, by the identity
/// the player names it by. Its source beside the description is a sequence
/// document the cook keeps as a resource (`rawframe.sequence`).
struct GameSequence {
    std::uint64_t id = 0;
    std::string path;
};

/// A visual effect, by the identity the game's components name it by. Its
/// source beside the description is a `particles.vfx` document
/// the cook keeps as a resource (`rawframe.vfx`).
struct GameVfx {
    std::uint64_t id = 0;
    std::string path;
};

/// What grows on the game's grounds, by the identity a
/// `rawframe.model.Cover` names it by. Its source beside the description is
/// a cover document the cook keeps as a resource (`rawframe.cover`), which
/// only a client reads.
struct GameCover {
    std::uint64_t id = 0;
    std::string path;
};

/// Plants at given places, by the identity a `rawframe.model.Stand` names
/// them by. Its source beside the description is a stand document the cook
/// packs into a resource (`rawframe.stand`), which only a client reads.
struct GameStand {
    std::uint64_t id = 0;
    std::string path;
};

/// What the places of a box see, by the identity a `rawframe.model.LightVolume`
/// names it by. Its source beside the description is a light volume's document
/// the cook works them out from (`rawframe.light_volume`), which only a client
/// reads.
struct GameVolume {
    std::uint64_t id = 0;
    std::string path;
};

/// A sound's analysis (its tempo, beats, onsets, and loudness), by the
/// identity the doors of `rawframe.analysis` name it by. Its source beside
/// the description is the sound itself, which its sidecar asks the cook to
/// analyze (`"analyze": true`) and maps the subasset `analysis/sound` of:
/// the analysis is that resource, read the same by every process, the
/// server's among them.
struct GameAnalysis {
    std::uint64_t id = 0;
    std::string path;
};

/// A font UI text is shown in, by the identity a `rawframe.ui.Node`'s
/// `font` names it by. Its source beside the description is a TrueType or
/// OpenType font the cook rebuilds through its sanitizer (`rawframe.font`).
struct GameFont {
    std::uint64_t id = 0;
    std::string path;
};

/// Words a `rawframe.ui.Node` shows, by the identity its `text` names
/// them by: a key of a string table a `text` line names, and the names of
/// the arguments its message may read, at most two, which the node's
/// `textValue` and `textSecond` give.
struct GameLabel {
    std::uint64_t id = 0;
    std::string table;
    std::string key;
    std::vector<std::string> arguments;
};

/// When a render texture's view is drawn: every
/// frame, or when its view asks, by a new `request`.
enum class RenderTextureUpdate : std::uint8_t {
    EveryFrame,
    OnDemand
};

/// A render texture, by the identity a material names it
/// by as it would a texture: a picture `width` by `height` pixels that a
/// `rawframe.model.View` draws a camera's view into as `update` has it,
/// nothing cooked.
struct GameRenderTexture {
    std::uint64_t id = 0;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    RenderTextureUpdate update = RenderTextureUpdate::EveryFrame;
};

/// The limit points for render textures, profile values: the most
/// a game declares, and the most pixels a side.
inline constexpr std::size_t kMaximumRenderTextures = 8;
inline constexpr std::uint32_t kMaximumRenderTextureSide = 4096;

/// A terrain's layers as a texture, by the identity a material names it by:
/// the weights of four of them, a channel each, a texel a sample, made from
/// the terrain as the game loads and nothing cooked. `four` is which four,
/// nought the first.
struct GameGroundTexture {
    std::uint64_t id = 0;
    std::uint32_t four = 0;
    std::string path;
};

/// The most fours of layers a line may name: a terrain has at most sixteen.
inline constexpr std::uint32_t kMaximumGroundFours = 4;

/// A local player's region of the window:
/// its left and top edges and its width and height, each a fraction
/// of the window's from nought to one, inside it.
struct GameRegion {
    float x = 0;
    float y = 0;
    float width = 1;
    float height = 1;
};

/// A region in pixels of a window, from its top left.
struct RegionPixels {
    std::uint32_t x = 0;
    std::uint32_t y = 0;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
};

/// `region` in pixels of a window `width` by `height` (the declared
/// rounding): each edge at the nearest pixel, so regions sharing an
/// edge tile the window exactly; a region too small for a pixel has none.
[[nodiscard]] RegionPixels pixelsOf(const GameRegion& region, std::uint32_t width, std::uint32_t height) noexcept;

/// The view a game's UI is designed for, in logical pixels: in a larger or
/// a smaller one it is drawn as much larger or smaller as fits both ways,
/// but never less than `least` times its size.
struct GameUiDesign {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    float least = 0;
};

/// The `constrained` aspect policy: each local player's view
/// is the largest rectangle of `width` by `height`'s shape centered in its
/// region, the rest of the region bars (letterbox or pillarbox) of the
/// declared color, 8-bit sRGB. Without one a view fills its region
/// (`fill`).
struct GameAspect {
    std::uint32_t width = 16;
    std::uint32_t height = 9;
    std::array<std::uint8_t, 3> bars{};
};

/// `region` constrained to `aspect`'s shape: the largest rectangle of it
/// centered inside, its edges on whole pixels (the left and top bars the
/// smaller by a pixel where they cannot be equal).
[[nodiscard]] RegionPixels constrainedTo(const RegionPixels& region, const GameAspect& aspect) noexcept;

/// A split-screen layout: the regions `players` local
/// players see the game in, in the players' order, each composed over
/// those before it.
struct GameLayout {
    std::uint32_t players = 0;
    std::vector<GameRegion> regions;
};

/// A surface material a `rawframe.model.Model` names, by the
/// identity the model names it by. Its source beside the description is a
/// material document the cook compiles (`rawframe.material`).
struct GameMaterial {
    std::uint64_t id = 0;
    std::string path;
};

/// An animator: a graph an entity's
/// `rawframe.animation.animator` plays by the identity its line gives it.
struct GameAnimator {
    std::uint64_t id = 0;
    /// Its graph document, beside the description, which names its clips
    /// and they their skeleton, each by resource identity.
    std::string path;
    /// The game's component the graph's parameters are read from, a field
    /// for each by its name; none for a graph that plays on its defaults.
    std::string parameters;
    /// The mask whose bones, and every bone above them, a dedicated server
    /// poses; none for all of them.
    std::optional<base::Bits128> subset;
};

/// A save document: its name and the components it keeps of the
/// game's persistent entities.
struct GameSave {
    std::string document;
    std::vector<std::string> components;
};

/// Who may mod a game: no one, the mods the game approves by
/// subject, or any correctly signed one meeting its Mod API.
enum class ModPolicy : std::uint8_t {
    Closed,
    Curated,
    Open,
};

/// One extension point of a game's Mod API. A `data` point,
/// from `extension <name> data <component> multi|exclusive [required]`,
/// takes declarative values of one component, never executed. An
/// `event` point, from `extension <name> event <component> after <system>
/// [write <component>]... multi|exclusive [required]`, takes handlers: Kest
/// functions of a mod's own untrusted machine, run as systems right after
/// the game's system, over the entities holding the event's component, which
/// they read, and the components the point lets them write. A
/// `service` point, from `extension <name> service <component> exclusive
/// [required]`, takes one provider: a Kest function of a mod's machine that
/// the game calls through the door `Mods.<name>(value: T) -> T`, T the
/// component's type, and that rewrites the value it is lent. A
/// `replacement` point, from `extension <name> replacement <system>
/// exclusive [required]`, lets one mod run its own function in place of a
/// game system's, over the same columns in the same place of the schedule,
/// on the mod's machine; a predicted system is never replaceable.
struct GameExtensionPoint {
    enum class Kind : std::uint8_t {
        Data,
        Event,
        Service,
        Replacement
    };
    /// Its identity is `<namespace>/<name>`.
    std::string name;
    Kind kind = Kind::Data;
    /// The component each contribution is a value of, that an event's
    /// entities hold, or whose type a service call takes and answers; for a
    /// replacement, the game system it replaces.
    std::string accepts;
    /// An event's: the game system its handlers run after, and what they
    /// may write.
    std::string after;
    std::vector<std::string> writes;
    /// At most one contribution; otherwise any number.
    bool exclusive = false;
    /// For an exclusive point, from a `prefer <point> <publisher/name>...`
    /// line: when several mods claim it, the first of these that does keeps
    /// it, and the others' claims on it are set aside.
    std::vector<std::string> preferred;
    /// At least one contribution, or the Composition is invalid.
    bool required = false;
};

/// A game's Mod API surface: its policy from a `mods
/// closed|curated|open` line (closed without one), its namespace and
/// version from a `modapi <namespace> <version>` line, the mods a curated
/// game approves from `approve <publisher/name>` lines, and its points.
struct GameModApi {
    ModPolicy policy = ModPolicy::Closed;
    std::string modNamespace;
    std::uint32_t version = 0;
    std::vector<std::string> approved;
    std::vector<GameExtensionPoint> points;
};

/// A setting of the engine's that the game sets for itself (settings.h), from
/// a `setting <key> <value>` line.
struct GameSetting {
    std::string key;
    std::string value;
};

/// The places of a list's things in the order of their names, by which one is
/// found in steps that grow with the logarithm of how many there are: a
/// description may hold thousands and name each many times.
class NameIndex {
public:
    template <typename Named, typename Name> void make(const std::vector<Named>& named, Name name) {
        order_.resize(named.size());
        std::iota(order_.begin(), order_.end(), std::uint32_t{0});
        // Of two with one name the first is found.
        std::ranges::sort(order_, {}, [&](std::uint32_t at) {
            return std::pair{std::string_view{std::invoke(name, named[at])}, at};
        });
    }
    /// The one of `named`, as it was indexed, whose name is `wanted`, or none.
    /// `looked` counts the names compared. A list that grew since is searched
    /// from its front.
    template <typename Named, typename Name>
    [[nodiscard]] const Named*
    find(const std::vector<Named>& named, Name name, std::string_view wanted, std::size_t* looked = nullptr) const {
        const auto kCounted = [&](std::uint32_t at) {
            if (looked != nullptr) {
                ++*looked;
            }
            return std::string_view{std::invoke(name, named[at])};
        };
        if (order_.size() != named.size()) {
            const auto kFound = std::ranges::find(named, wanted, name);
            return kFound == named.end() ? nullptr : &*kFound;
        }
        const auto kFound = std::ranges::lower_bound(order_, wanted, {}, kCounted);
        return kFound == order_.end() || kCounted(*kFound) != wanted ? nullptr : &named[*kFound];
    }

private:
    std::vector<std::uint32_t> order_;
};

/// Where the names of a description's lists are: its components' by their
/// names, and its files' by their paths.
struct GameNames {
    NameIndex components;
    NameIndex meshes;
    NameIndex stands;
    NameIndex tilemaps;
    NameIndex sequences;
    NameIndex vfx;
    NameIndex covers;
    NameIndex volumes;
    NameIndex textures;
    NameIndex materials;
    NameIndex animators;
};

struct GameDescription {
    std::string program;
    std::vector<GameComponent> components;
    std::vector<GameSystem> systems;
    /// Systems of `present <identity> <entry> <pairs>` lines: run by
    /// a client that draws over the World it mirrors, once a game tick, in
    /// line order, writing only presentation components.
    std::vector<GameSystem> presented;
    /// Systems of `frame <identity> <entry> <pairs>` lines: run by the same
    /// client in every frame it draws, after the present systems of that
    /// frame, in line order, writing only presentation components.
    std::vector<GameSystem> framed;
    std::vector<GamePresentation> presentation;
    std::vector<GameEffect> effects;
    std::vector<GameMessage> messages;
    std::vector<GameQueue> queues;
    std::vector<GameCommand> commands;
    std::vector<GameSpawn> spawns;
    /// Scene documents (rawframe/scene/scene.h) whose entities the World
    /// starts with, beside any `spawn` lines, from `scene <file>` lines.
    std::vector<std::string> scenes;
    /// Scatter documents (rawframe/scatter/scatter.h) whose copies of a
    /// prefab the World starts with, each placed, from `scatter <file>`
    /// lines.
    std::vector<std::string> scatters;
    /// Scenes a program spawns at run time, from `prefab <16 hex digits>
    /// <file>` lines.
    std::vector<GamePrefab> prefabs;
    /// From `mesh <16 hex digits> <file>` lines.
    std::vector<GameMesh> meshes;
    /// From `texture <16 hex digits> <file>` lines.
    std::vector<GameTexture> textures;
    /// From `tilemap <16 hex digits> <file>` lines.
    std::vector<GameTilemap> tilemaps;
    /// From `sequence <16 hex digits> <file>` lines.
    std::vector<GameSequence> sequences;
    /// From `vfx <16 hex digits> <file>` lines.
    std::vector<GameVfx> vfx;
    /// From `cover <16 hex digits> <file>` lines.
    std::vector<GameCover> covers;
    /// From `stand <16 hex digits> <file>` lines.
    std::vector<GameStand> stands;
    /// From `volume <16 hex digits> <file>` lines.
    std::vector<GameVolume> volumes;
    /// From `analysis <16 hex digits> <file>` lines.
    std::vector<GameAnalysis> analyses;
    /// From `rendertexture <16 hex digits> <width> <height> [every_frame |
    /// on_demand]` lines.
    std::vector<GameRenderTexture> renderTextures;
    /// From `groundtexture <16 hex digits> weights [<which four>] <terrain
    /// file>` lines, each file one a `mesh` line names.
    std::vector<GameGroundTexture> groundTextures;
    /// From `material <16 hex digits> <file>` lines.
    std::vector<GameMaterial> materials;
    /// From `layout <players> (<x> <y> <width> <height>)...` lines,
    /// one a count of players from two.
    std::vector<GameLayout> layouts;
    /// From an `aspect <width> <height> [<red> <green> <blue>]` line:
    /// every local player's view constrained to the shape, between
    /// bars of the color (black unless named); none fills.
    std::optional<GameAspect> aspect;
    /// From `animator <16 hex digits> <graph file> [parameters <component>]
    /// [subset <32 hex digits>]` lines.
    std::vector<GameAnimator> animators;
    /// Networked play: what replicates, what a player starts with, and
    /// which component a player's input is written into.
    std::vector<std::string> replicated;
    std::vector<std::string> player;
    std::string input;
    /// Each command carries the moment its client saw, which the player's
    /// `rawframe.replication.perception` holds when the command runs.
    bool inputPerceived = false;
    /// The player's components a client predicts from its own input.
    std::vector<std::string> predicted;
    /// Components of other entities a predicting client steps its player
    /// among.
    std::vector<std::string> nearby;
    /// Components shown between states on every entity but the player's.
    std::vector<std::string> interpolated;
    /// Replicated components sent only to the connection whose player
    /// holds them (`own`): a player's input, say, whose tracked pose
    /// no other client then sees.
    std::vector<std::string> own;
    std::vector<GameEntityField> entityFields;
    /// The `field` lines, in line order.
    std::vector<GameFieldHint> fieldHints;
    std::optional<GameInterest> interest;
    /// Entities one connection may hold at once, from a `mapped <count>`
    /// line: a game whose every client sees all of a large World,
    /// as Quarry's land, asks for more than the default 4,096.
    std::size_t mapped = world_replication::kMappedByDefault;
    std::optional<GamePhysics> physics;
    std::optional<GameNavigation> navigation;
    /// From a `waypoints` line: the game places waypoints and roads, a graph
    /// its programs ask the way across.
    bool waypoints = false;
    GameCollision collision;
    /// From an `actions <file>` line and a `sample <program> <entry>` line,
    /// which come together and need an `input` line.
    std::optional<GameControls> controls;
    /// From a `mixer <file>` line, and `sound <16 hex digits> <file>` lines
    /// and an `acoustics <file>` line, which need it.
    std::optional<GameAudio> audio;
    /// String tables and translations a client's text comes
    /// from, from `text <file>` lines, each a document the cook makes a
    /// resource of (`rawframe.text`); a process reads the resources by
    /// identity, and a dedicated server not at all.
    std::vector<std::string> texts;
    /// From `font <16 hex digits> <file>` lines.
    std::vector<GameFont> fonts;
    /// The `ui.styles` document a client's UI classes come from,
    /// from a `styles <file>` line; empty for none.
    std::string styles;
    /// The `ui.document` that nests a client's UI nodes, starts them, and
    /// says which words they show, from a `ui <file>` line; empty
    /// for none.
    std::string ui;
    /// From the same line's `designed <width> <height> [least <times>]`.
    std::optional<GameUiDesign> uiDesign;
    /// The `ui.loading` document that says what a client shows while the game
    /// loads (loading_picture.h), from a `loading <file>` line; empty for the
    /// engine's own ground and bar.
    std::string loading;
    std::vector<GameSetting> settings;
    /// The game's own notices, of what it did not make itself, from a
    /// `notices <file>` line: an export puts them in its LICENSES.txt.
    std::string notices;
    /// From `label <16 hex digits> <table> <key> [<argument>]` lines, each
    /// table one a `text` line names.
    std::vector<GameLabel> labels;
    /// The project's default locale, from a `locale <tag>` line; empty for
    /// each table's source locale. A client checks the tag.
    std::string locale;
    /// Who may mod the game and where.
    GameModApi mods;
    /// The program's admission rule, from an `admission <function>` line;
    /// empty admits every client the engine does.
    std::string admission;
    /// What a save keeps, from a `save <document> <component>...` line;
    /// no document, no save.
    GameSave save;
    /// What each player's save keeps of their entity, from a `save player
    /// <document> <component>...` line.
    GameSave playerSave;
    /// Of the lists above, made once every line is read.
    GameNames names;
};

/// The component `game` declares as `name`, or none.
[[nodiscard]] const GameComponent* componentNamed(const GameDescription& game, std::string_view name);

/// The fields `entity` lines name, by their component's name; views of `game`.
[[nodiscard]] std::map<std::string_view, std::set<std::string_view>> entityFieldsOf(const GameDescription& game);

/// Parses a description. Refuses (`invalid_argument`, with the line number as
/// context) an unknown keyword, a malformed ID or phase, a missing or second
/// `program`, a column or spawn naming a component the text does not declare,
/// and more bytes, lines, words on a line, components or systems than the
/// bounds above. A bound is told once, by the first line past it. The Error is the first fault's;
/// `more`, if given, gets the others, `kMaximumGameFaults` in all: the lines
/// wrong by themselves, and then the names nobody declares. What may follow
/// from a fault is not told beside it.
[[nodiscard]] result::Result<GameDescription> parseGame(std::string_view text,
                                                        std::vector<result::Error>* more = nullptr);

/// The faults one reading of a description tells at the most.
inline constexpr std::size_t kMaximumGameFaults = 20;

/// What authors are told of `component`'s fields: the engine's hints
/// for the engine type it is of, then the game's `field` lines for it, a
/// line for a field in place of the engine's.
[[nodiscard]] std::vector<GameFieldHint> fieldHintsOf(const GameDescription& game, const GameComponent& component);

/// The path, as the description names its files, of the file `named` that
/// the document at `document` names beside itself: `named` from the
/// document's directory, `.` and `..` taken away.
[[nodiscard]] std::string pathBeside(std::string_view document, std::string_view named);

/// Every scene file the description names: its scene lines', then its
/// prefabs', each once.
[[nodiscard]] std::vector<std::string> sceneNames(const GameDescription& game);

/// A spawn line's value with the game's names made identities: a collision
/// class's name as a body's `collisionClass`, a mesh's file as a
/// `rawframe.physics3d.mesh`'s `mesh`, an animator's graph file as a
/// `rawframe.animation.animator`'s `graph`, a texture's file as the
/// `texture` of a component of `rawframe.canvas.Sprite`'s type, and a
/// tilemap's file as a `rawframe.physics2d.tiles`'s `tilemap` or that of a
/// component of `rawframe.canvas.Tilemap`'s type, and a sequence's
/// file as the `sequence` of a component of `rawframe.sequence.Player`'s
/// type. Anything else as written.
[[nodiscard]] std::string
spawnValue(const GameDescription& game, std::string_view component, const GameFieldValue& value);

} // namespace rawframe::world_kest
