#include "rawframe/physics2d/physics.h"

#include "bodies.h"
#include "characters.h"
#include "drives.h"
#include "joints.h"
#include "kept.h"
#include "rawframe/base/assert.h"
#include "rawframe/execution/step_workers.h"
#include "rawframe/physics/attachments.h"
#include "rawframe/physics/filters.h"
#include "rawframe/physics/joint_refusals.h"
#include "rawframe/physics/rewind.h"
#include "rawframe/physics/step_overlaps.h"
#include "rawframe/physics2d/components.h"
#include "rawframe/physics2d/errors.h"
#include "rawframe/world/jumps.h"
#include "rawframe/world/query.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <map>
#include <maul2d/maul2d.h>
#include <optional>
#include <ranges>
#include <span>
#include <string_view>
#include <tuple>
#include <utility>

namespace rawframe::physics2d {

namespace {

/// The awake bodies from which workers help with a step. Timed on an Apple M5
/// Pro with crates that touch one another: by 256 they save nothing, by 384 a
/// sixth of the step.
constexpr std::size_t kLeastAwake = 320;

std::unexpected<result::Error> refuse(result::ErrorClass errorClass, Physics2DError error, std::string_view why) {
    return result::fail(errorClass, kPhysics2DDomain, code(error), why);
}

constexpr diagnostics::EventIdentity kJointRefused{"physics2d", "joint_refused"};

} // namespace

struct Physics2D::State {
    Physics2DSettings settings;
    /// The collision document as Maul2D's filter bits.
    physics::CollisionFilters filters;
    /// Entity pairs whose overlap was told this step, so a pair meeting
    /// through two sensors is told once.
    std::vector<std::pair<world::EntityHandle, world::EntityHandle>> toldEntered;
    std::vector<std::pair<world::EntityHandle, world::EntityHandle>> toldExited;
    std::vector<std::pair<world::EntityHandle, world::EntityHandle>> toldInside;
    /// What began and ended to overlap in the last step.
    physics::StepOverlaps lastMet;
    /// The last tick stepped.
    std::uint64_t lastTick = 0;
    bool stepped = false;
    mutable std::uint64_t raysRewound = 0;
    mutable std::uint64_t rewindsClamped = 0;
    m2World* physics = nullptr;
    Physics2DStatistics statistics;
    std::map<world::EntityHandle, Mapped> mapped;
    /// Counts the bodies made, made anew and taken away.
    std::uint64_t reachVersion = 0;
    std::optional<world::Query<world::Read<Body2D>, world::Change<Pose2D>, world::Change<Velocity2D>>> bodies;
    std::optional<schema::ComponentRuntimeId> impulse;
    std::optional<schema::ComponentRuntimeId> target;
    std::optional<schema::ComponentRuntimeId> contact;
    std::optional<schema::ComponentRuntimeId> character;
    std::optional<schema::ComponentRuntimeId> jumps;
    std::optional<schema::ComponentRuntimeId> tilesShape;
    /// Each settings tilemap's solid runs, by its identity.
    std::map<std::uint64_t, std::vector<tilemap::SolidRun>> tilemaps;
    /// What the physics world was made with, and what a snapshot of it is
    /// taken under (`setupOf`), worked out when first asked.
    m2WorldDef madeAs{};
    /// Who helps with a step; outlives the physics.
    std::unique_ptr<execution::StepWorkers> workers;
    mutable std::optional<base::Sha256Digest> setup;
    std::optional<world::Query<world::Write<Joint2D>>> jointQuery;
    physics::Attachments<Attach2D, Pose2D, Body2D> attachments;
    std::optional<Drives> drives;
    DynamicBodies dynamicBodies;
    std::map<world::EntityHandle, MappedJoint> joints;
    physics::JointRefusals jointRefusals;
    std::vector<std::pair<world::EntityHandle, Joint2D*>> jointRows;
    /// Whose each live shape is, by its index; the generation tells a
    /// reused index from the shape an event names.
    ShapeOwners owners;
    /// Those of the bodies removed since the last report, which tells whom each
    /// was in.
    ShapeOwners departed;
    /// Live sensor shapes, in entity order.
    std::vector<m2ShapeId> sensors;
    std::vector<m2ShapeId> overlaps;
    /// Scratch for overlap queries, which are const.
    mutable std::vector<m2ShapeId> overlapShapes;
    /// Scratch for rays that tell every hit.
    mutable std::vector<m2CastHit> rayHits;
    mutable std::vector<std::pair<world::EntityHandle, std::uint32_t>> met;
    /// How many shapes the last question had told it (`toldLast`).
    mutable std::size_t told = 0;
    std::vector<m2ContactData> touching;
    std::vector<schema::ComponentRuntimeId> reads;
    std::vector<schema::ComponentRuntimeId> writes;
    std::unique_ptr<world::System> system;
    std::vector<Row> rows;

    ~State() {
        if (physics != nullptr) {
            m2DestroyWorld(physics);
        }
    }

    [[nodiscard]] bool make(const Row& row, Mapped& into) {
        const Body2D& body = *row.body;
        into.made = body;
        into.pose = *row.pose;
        into.velocity = *row.velocity;
        ++reachVersion;
        into.body = {};
        into.shape = {};
        into.trigger = {};
        into.pieces.clear();
        into.tilemap = tilemapOf(row);
        into.kept.since.reset();
        into.character = row.character != nullptr;
        into.halfHeight = halfHeightOf(row);
        into.riding = {};
        const auto kClass = filters.classIndex(body.collisionClass);
        const std::vector<tilemap::SolidRun>* kRuns = nullptr;
        if (body.shape == static_cast<std::uint8_t>(Shape::Tiles)) {
            const auto kFound = tilemaps.find(into.tilemap);
            kRuns = kFound != tilemaps.end() && !kFound->second.empty() ? &kFound->second : nullptr;
        }
        into.refused = !makeable(body, *row.pose, *row.velocity) || !kClass.has_value() ||
                       (body.shape == static_cast<std::uint8_t>(Shape::Tiles) && kRuns == nullptr);
        into.reach = kRuns != nullptr ? reachOf(*kRuns) : reachOf(body);
        if (into.refused) {
            ++statistics.bodiesRefused;
            return false;
        }
        m2BodyDef definition = m2DefaultBodyDef();
        definition.type = static_cast<m2BodyType>(body.motion);
        definition.position = m2Pos2{row.pose->x, row.pose->y};
        definition.rotation = rotationOf(*row.pose);
        definition.linearVelocity = m2Vec2{row.velocity->x, row.velocity->y};
        definition.angularVelocity = row.velocity->angular;
        definition.linearDamping = body.linearDamping;
        definition.angularDamping = body.angularDamping;
        definition.motionLocks.angularZ = body.fixedRotation;
        definition.enableBullet = body.bullet;
        definition.dominance = body.dominance;
        m2BodyId kBody{};
        if (m2CreateBody(physics, &definition, &kBody) != m2_success) {
            into.refused = true;
            ++statistics.bodiesRefused;
            return false;
        }
        m2ShapeDef shape = m2DefaultShapeDef();
        shape.density = body.density;
        shape.friction = body.friction;
        shape.restitution = body.restitution;
        shape.isSensor = body.sensor;
        const physics::ClassFilter& filter = filters.filter(*kClass);
        shape.categoryBits =
            body.sensor ? physics::CollisionFilters::sensorBit(*kClass) : physics::CollisionFilters::solidBit(*kClass);
        shape.maskBits = body.sensor ? filter.sensorMask : filter.solidMask;
        if (into.character) {
            shape.maskBits &= ~physics::kCharacterQuery;
        }
        // The shape made, or the null shape where Maul2D refused it.
        const auto kShape = [&](const m2ShapeDef& definitionOf) {
            m2ShapeId made{};
            m2Result result = m2_success;
            if (body.shape == static_cast<std::uint8_t>(Shape::Circle)) {
                const m2Circle kCircle{.center = {0, 0}, .radius = body.width};
                result = m2CreateCircleShape(physics, kBody, &definitionOf, &kCircle, &made);
            } else if (body.shape == static_cast<std::uint8_t>(Shape::Box)) {
                const m2Polygon kBox = m2MakeBox(body.width, body.height);
                result = m2CreatePolygonShape(physics, kBody, &definitionOf, &kBox, &made);
            } else {
                const m2Capsule kCapsule{
                    .point1 = {0, -into.halfHeight}, .point2 = {0, into.halfHeight}, .radius = body.width};
                result = m2CreateCapsuleShape(physics, kBody, &definitionOf, &kCapsule, &made);
            }
            return result == m2_success ? made : m2ShapeId{};
        };
        if (kRuns != nullptr) {
            return makeTiles(row.entity, *kRuns, kBody, shape, into);
        }
        const m2ShapeId kMade = kShape(shape);
        m2ShapeId twin{};
        if (kMade.index1 != 0 && !body.sensor && filter.triggerMask != 0) {
            m2ShapeDef sensor = shape;
            sensor.isSensor = true;
            sensor.density = 0;
            sensor.categoryBits = physics::CollisionFilters::sensorBit(*kClass);
            sensor.maskBits = filter.triggerMask;
            twin = kShape(sensor);
        }
        if (kMade.index1 == 0 || (!body.sensor && filter.triggerMask != 0 && twin.index1 == 0)) {
            // A body made a moment ago, with nothing joined to it yet.
            static_cast<void>(m2DestroyBody(physics, kBody));
            into.refused = true;
            ++statistics.bodiesRefused;
            return false;
        }
        into.body = kBody;
        into.shape = kMade;
        into.trigger = twin;
        owners[kMade.index1] = {kMade.generation, row.entity};
        if (twin.index1 != 0) {
            owners[twin.index1] = {twin.generation, row.entity};
        }
        ++statistics.bodiesMade;
        return true;
    }

    /// A tiles body's shapes, a box for each run, from the map's top-left
    /// at the body's origin. Tiles never trigger: they have no twin.
    [[nodiscard]] bool makeTiles(world::EntityHandle entity,
                                 const std::vector<tilemap::SolidRun>& runs,
                                 m2BodyId body,
                                 const m2ShapeDef& shape,
                                 Mapped& into) {
        std::vector<m2ShapeId> pieces;
        pieces.reserve(runs.size());
        for (const tilemap::SolidRun& kRun : runs) {
            const auto kLeft = static_cast<float>(kRun.left);
            const auto kRight = static_cast<float>(kRun.left + kRun.width);
            const auto kTop = static_cast<float>(kRun.top);
            const auto kBottom = static_cast<float>(kRun.top - kRun.height);
            const std::array<m2Vec2, 4> kCorners = {
                m2Vec2{kLeft, kBottom}, m2Vec2{kRight, kBottom}, m2Vec2{kRight, kTop}, m2Vec2{kLeft, kTop}};
            m2Polygon box{};
            m2ShapeId made{};
            if (m2MakePolygon(kCorners.data(), static_cast<std::int32_t>(kCorners.size()), 0, &box) != m2_success ||
                m2CreatePolygonShape(physics, body, &shape, &box, &made) != m2_success) {
                // A body made a moment ago, with nothing joined to it yet.
                static_cast<void>(m2DestroyBody(physics, body));
                into.refused = true;
                ++statistics.bodiesRefused;
                return false;
            }
            pieces.push_back(made);
        }
        into.body = body;
        into.shape = pieces.front();
        into.pieces.assign(pieces.begin() + 1, pieces.end());
        for (const m2ShapeId kMade : pieces) {
            owners[kMade.index1] = {kMade.generation, entity};
        }
        ++statistics.bodiesMade;
        return true;
    }

    /// Whether this step has not told this pair of entities yet, and now has.
    [[nodiscard]] static bool firstTelling(std::vector<std::pair<world::EntityHandle, world::EntityHandle>>& told,
                                           world::EntityHandle one,
                                           world::EntityHandle other) {
        const auto kPair = one < other ? std::pair{one, other} : std::pair{other, one};
        const auto kAt = std::lower_bound(told.begin(), told.end(), kPair);
        if (kAt != told.end() && *kAt == kPair) {
            return false;
        }
        told.insert(kAt, kPair);
        return true;
    }

    /// The entity whose body a shape is, or the null entity for a shape
    /// already gone.
    [[nodiscard]] world::EntityHandle ownerOf(m2ShapeId shape) const {
        const auto kOwner = owners.find(shape.index1);
        return kOwner != owners.end() && kOwner->second.first == shape.generation ? kOwner->second.second
                                                                                  : world::EntityHandle{};
    }

    /// The entity a shape was of as an overlap of it ended, one removed since
    /// the last report too.
    [[nodiscard]] world::EntityHandle ownerAtEnd(m2ShapeId shape) const {
        const world::EntityHandle kOwner = ownerOf(shape);
        const auto kWas = departed.find(shape.index1);
        return kOwner.isNull() && kWas != departed.end() && kWas->second.first == shape.generation ? kWas->second.second
                                                                                                   : kOwner;
    }

    /// The query filter that sees the shapes of the class `among`, its
    /// solids and sensors by its two bits, or all.
    [[nodiscard]] std::optional<m2QueryFilter> amongFilter(std::uint64_t among) const noexcept {
        m2QueryFilter filter{.categoryBits = ~std::uint64_t{0}, .maskBits = ~std::uint64_t{0}, .sensorsBlock = true};
        if (among == physics::kEveryClass) {
            return filter;
        }
        const auto kClass = filters.classIndex(among);
        if (!kClass.has_value()) {
            return std::nullopt;
        }
        filter.maskBits = physics::CollisionFilters::solidBit(*kClass) | physics::CollisionFilters::sensorBit(*kClass);
        return filter;
    }

    /// Every hit `ask` finds, one a shape, the nearest first; good until the next.
    template <typename Ask> [[nodiscard]] std::span<const m2CastHit> everyHit(Ask ask) const {
        rayHits.resize(std::max<std::size_t>(rayHits.size(), 16));
        std::int32_t total = ask(std::span{rayHits});
        if (static_cast<std::size_t>(total) > rayHits.size()) {
            rayHits.resize(static_cast<std::size_t>(total));
            total = ask(std::span{rayHits});
        }
        told = static_cast<std::size_t>(total);
        return std::span{rayHits}.first(std::min(told, rayHits.size()));
    }
    /// The bodies of `hits`, which come the nearest first, but for `without`: into
    /// `met`, each with its first hit's place and in their order. One of several
    /// shapes, or with a sensor twin, is met at the first.
    void bodiesMet(std::span<const m2CastHit> hits, world::EntityHandle without) const {
        met.clear();
        for (std::size_t at = 0; at < hits.size(); ++at) {
            const world::EntityHandle kOwner = ownerOf(hits[at].shapeId);
            if (!kOwner.isNull() && kOwner != without) {
                met.emplace_back(kOwner, static_cast<std::uint32_t>(at));
            }
        }
        std::ranges::sort(met);
        met.erase(std::ranges::unique(met, {}, &std::pair<world::EntityHandle, std::uint32_t>::first).begin(),
                  met.end());
        std::ranges::sort(met, {}, &std::pair<world::EntityHandle, std::uint32_t>::second);
    }

    /// What `ask` finds of the class `among`, with the bodies in `met`.
    template <typename Ask>
    [[nodiscard]] std::span<const m2CastHit>
    everyBody(std::uint64_t among, world::EntityHandle without, Ask ask) const {
        told = 0;
        met.clear();
        const auto kFilter = amongFilter(among);
        if (!kFilter.has_value()) {
            return {};
        }
        const std::span<const m2CastHit> kHits = everyHit([&](std::span<m2CastHit> into) {
            return ask(*kFilter, into);
        });
        bodiesMet(kHits, without);
        return kHits;
    }

    /// `met` of `hits`, as a script reads them, into `into`.
    void tellMet(std::span<const m2CastHit> hits, std::vector<RayHit2D>& into) const {
        into.clear();
        for (const auto& [kEntity, kAt] : met) {
            into.push_back(hitOf(true, hits[kAt]));
        }
    }

    /// A cast's closest hit as the answer a script reads; `hit` says
    /// whether it hit anything.
    [[nodiscard]] RayHit2D hitOf(bool hit, const m2CastHit& result) const {
        if (!hit) {
            return RayHit2D{};
        }
        return RayHit2D{.hit = true,
                        .inside = result.normal.x == 0 && result.normal.y == 0,
                        .entity = ownerOf(result.shapeId),
                        .x = result.point.x,
                        .y = result.point.y,
                        .normalX = result.normal.x,
                        .normalY = result.normal.y,
                        .fraction = result.fraction};
    }

    [[nodiscard]] Contact2D* contactOf(world::World& world, world::EntityHandle entity) const {
        return entity.isNull() ? nullptr : static_cast<Contact2D*>(world.writeErased(entity, *contact));
    }

    /// Every Contact2D of a body, from this step's event streams and what
    /// touches and overlaps now, all in Maul2D's canonical order.
    void report(world::World& world) {
        sensors.clear();
        toldEntered.clear();
        toldExited.clear();
        toldInside.clear();
        lastMet.clear();
        for (const Row& row : rows) {
            Contact2D* const kContact = contactOf(world, row.entity);
            if (kContact != nullptr) {
                *kContact = Contact2D{};
            }
            const Mapped& entry = mapped.find(row.entity)->second;
            if (!entry.refused && entry.made.sensor) {
                sensors.push_back(entry.shape);
            }
            if (!entry.refused && entry.trigger.index1 != 0) {
                sensors.push_back(entry.trigger);
            }
        }
        const m2ContactEvents kContacts = m2World_GetContactEvents(physics);
        for (std::int32_t index = 0; index < kContacts.beginCount; ++index) {
            const m2ContactBeginEvent& event = kContacts.beginEvents[index];
            const world::EntityHandle kA = ownerOf(event.shapeIdA);
            const world::EntityHandle kB = ownerOf(event.shapeIdB);
            ++statistics.contactsBegun;
            for (const auto& [kSelf, kOther, kSign] : {std::tuple{kA, kB, 1.0F}, std::tuple{kB, kA, -1.0F}}) {
                Contact2D* const kContact = contactOf(world, kSelf);
                if (kContact == nullptr) {
                    continue;
                }
                ++kContact->began;
                if (kContact->hit.isNull() || event.approachSpeed > kContact->hitSpeed) {
                    kContact->hit = kOther;
                    kContact->hitSpeed = event.approachSpeed;
                    kContact->hitNormalX = event.normal.x * kSign;
                    kContact->hitNormalY = event.normal.y * kSign;
                }
            }
        }
        for (std::int32_t index = 0; index < kContacts.endCount; ++index) {
            for (const m2ShapeId kShape : {kContacts.endEvents[index].shapeIdA, kContacts.endEvents[index].shapeIdB}) {
                if (Contact2D* const kContact = contactOf(world, ownerOf(kShape))) {
                    ++kContact->ended;
                }
            }
        }
        const m2SensorEvents kOverlaps = m2World_GetSensorEvents(physics);
        for (std::int32_t index = 0; index < kOverlaps.beginCount; ++index) {
            const world::EntityHandle kA = ownerOf(kOverlaps.beginEvents[index].sensorShapeId);
            const world::EntityHandle kB = ownerOf(kOverlaps.beginEvents[index].visitorShapeId);
            if (!firstTelling(toldEntered, kA, kB)) {
                continue;
            }
            ++statistics.overlapsBegun;
            physics::StepOverlaps::add(lastMet.entered, kA, kB);
            for (const auto& [kSelf, kOther] : {std::pair{kA, kB}, std::pair{kB, kA}}) {
                if (Contact2D* const kContact = contactOf(world, kSelf)) {
                    ++kContact->entered;
                    kContact->visitor = kContact->visitor.isNull() ? kOther : kContact->visitor;
                }
            }
        }
        for (std::int32_t index = 0; index < kOverlaps.endCount; ++index) {
            const world::EntityHandle kA = ownerAtEnd(kOverlaps.endEvents[index].sensorShapeId);
            const world::EntityHandle kB = ownerAtEnd(kOverlaps.endEvents[index].visitorShapeId);
            if (!firstTelling(toldExited, kA, kB)) {
                continue;
            }
            // One that is gone from the World has no name any more.
            physics::StepOverlaps::add(lastMet.exited,
                                       world.alive(kA) ? kA : world::EntityHandle{},
                                       world.alive(kB) ? kB : world::EntityHandle{});
            for (const world::EntityHandle kSide : {kA, kB}) {
                if (Contact2D* const kContact = contactOf(world, kSide)) {
                    ++kContact->exited;
                }
            }
        }
        lastMet.sort();
        departed.clear();
        // What touches and overlaps now.
        touching.resize(std::max<std::size_t>(touching.size(), 64));
        std::int32_t total =
            m2World_GetContactData(physics, touching.data(), static_cast<std::int32_t>(touching.size()));
        if (static_cast<std::size_t>(total) > touching.size()) {
            touching.resize(static_cast<std::size_t>(total));
            total = m2World_GetContactData(physics, touching.data(), total);
        }
        for (std::int32_t index = 0; index < total; ++index) {
            for (const m2ShapeId kShape : {touching[static_cast<std::size_t>(index)].shapeIdA,
                                           touching[static_cast<std::size_t>(index)].shapeIdB}) {
                if (Contact2D* const kContact = contactOf(world, ownerOf(kShape))) {
                    ++kContact->touching;
                }
            }
        }
        for (const m2ShapeId kSensor : sensors) {
            overlaps.resize(std::max<std::size_t>(overlaps.size(), 16));
            std::int32_t inside = m2Shape_GetSensorOverlaps(
                physics, kSensor, overlaps.data(), static_cast<std::int32_t>(overlaps.size()));
            if (static_cast<std::size_t>(inside) > overlaps.size()) {
                overlaps.resize(static_cast<std::size_t>(inside));
                inside = m2Shape_GetSensorOverlaps(physics, kSensor, overlaps.data(), inside);
            }
            const world::EntityHandle kSensorEntity = ownerOf(kSensor);
            Contact2D* const kSensorContact = contactOf(world, kSensorEntity);
            for (std::int32_t index = 0; index < inside; ++index) {
                const world::EntityHandle kInside = ownerOf(overlaps[static_cast<std::size_t>(index)]);
                if (!firstTelling(toldInside, kSensorEntity, kInside)) {
                    continue;
                }
                if (kSensorContact != nullptr) {
                    ++kSensorContact->overlapping;
                }
                if (Contact2D* const kContact = contactOf(world, kInside)) {
                    ++kContact->overlapping;
                }
            }
        }
    }

    /// The solids a character of `body` meets: its class's, never a
    /// character's.
    [[nodiscard]] m2QueryFilter characterFilter(const Body2D& body) const {
        return m2QueryFilter{.categoryBits = physics::kCharacterQuery,
                             .maskBits =
                                 filters.filter(*filters.classIndex(body.collisionClass)).solidMask & physics::kSolids};
    }

    /// A character's move this tick, as the velocity its kinematic body
    /// steps with, after its stance changes as far as it may; one that is
    /// not a made kinematic capsule stays Airborne and moves as its body
    /// would.
    void moveCharacter(const Row& row, Mapped& entry, float seconds) {
        Character2D& controlled = *row.character;
        const bool kWasGrounded = controlled.ground == static_cast<std::uint8_t>(physics::Ground::Grounded);
        controlled.ground = static_cast<std::uint8_t>(physics::Ground::Airborne);
        controlled.groundNormalX = 0;
        controlled.groundNormalY = 0;
        entry.riding = {};
        const Body2D& body = entry.made;
        if (entry.refused || body.motion != static_cast<std::uint8_t>(physics::Motion::Kinematic) ||
            body.shape != static_cast<std::uint8_t>(Shape::Capsule) || body.sensor ||
            !finite(controlled.groundNormal) || !finite(controlled.snap) || !finite(controlled.stepHeight) ||
            !finite(controlled.mass) || !finite(controlled.pushRatio) || !finite(controlled.stance) || !(seconds > 0)) {
            return;
        }
        CharacterShape shape{.radius = body.width, .halfHeight = entry.halfHeight, .filter = characterFilter(body)};
        m2Transform from = m2Body_GetTransform(physics, entry.body);

        // The stance it wants, its feet where they are: smaller at once,
        // taller once there is room.
        const float kWanted =
            controlled.stance > 0 && controlled.stance < body.height ? controlled.stance : body.height;
        if (kWanted != entry.halfHeight) {
            CharacterShape resized = shape;
            resized.halfHeight = kWanted;
            m2Transform there = from;
            there.p.y += static_cast<double>(kWanted) - static_cast<double>(entry.halfHeight);
            if (kWanted < entry.halfHeight || characterFits(physics, resized, there)) {
                const m2Capsule kCapsule{.point1 = {0, -kWanted}, .point2 = {0, kWanted}, .radius = body.width};
                m2Shape_SetCapsule(physics, entry.shape, &kCapsule);
                if (entry.trigger.index1 != 0) {
                    m2Shape_SetCapsule(physics, entry.trigger, &kCapsule);
                }
                m2Body_SetTransform(physics, entry.body, there.p, there.q);
                entry.halfHeight = kWanted;
                shape = resized;
                from = there;
            } else {
                ++statistics.stancesWaiting;
            }
        }
        controlled.stanceHeight = entry.halfHeight;

        const m2Vec2 kWish = m2Body_GetLinearVelocity(physics, entry.body);
        const CharacterMove kMove = physics2d::moveCharacter(
            physics, shape, from, m2Vec2{kWish.x * seconds, kWish.y * seconds}, controlled, kWasGrounded, seconds);
        // A step's climb is made at once, so no rise is left in the velocity
        // gameplay reads back.
        if (kMove.lift != 0) {
            m2Body_SetTransform(
                physics, entry.body, m2Pos2{from.p.x, from.p.y + static_cast<double>(kMove.lift)}, from.q);
        }
        m2Body_SetLinearVelocity(
            physics, entry.body, m2Vec2{kMove.translation.x / seconds, (kMove.translation.y - kMove.lift) / seconds});
        m2Body_SetAngularVelocity(physics, entry.body, 0);
        for (std::int32_t index = 0; index < kMove.pushCount; ++index) {
            const CharacterPush& push = kMove.pushes[static_cast<std::size_t>(index)];
            m2Body_ApplyLinearImpulseAtPoint(physics, push.body, push.impulse, push.point);
            ++statistics.characterPushes;
        }
        statistics.stepsClimbed += kMove.climbed ? 1 : 0;
        controlled.ground = static_cast<std::uint8_t>(kMove.ground);
        controlled.groundNormalX = kMove.normal.x;
        controlled.groundNormalY = kMove.normal.y;
        if (kMove.ground == physics::Ground::Grounded) {
            const m2BodyId kUnder = m2Shape_GetBody(physics, kMove.groundShape);
            if (m2Body_GetType(physics, kUnder) != m2_staticBody) {
                entry.riding = kUnder;
                entry.ridden = m2Pos2{from.p.x + static_cast<double>(kMove.translation.x),
                                      from.p.y + static_cast<double>(kMove.translation.y)};
                entry.ridingAt = m2Body_GetLocalPoint(physics, kUnder, entry.ridden);
            }
        }
        ++statistics.characterMoves;
    }

    /// 4b. Characters carried with what they stood on as the step moved
    /// it, in entity order, each swept as its own move is.
    void carryCharacters() {
        for (const Row& row : rows) {
            if (row.character == nullptr) {
                continue;
            }
            Mapped& entry = mapped.find(row.entity)->second;
            if (entry.refused || entry.riding.index1 == 0 || !m2Body_IsValid(physics, entry.riding)) {
                continue;
            }
            const m2Pos2 kNow = m2Body_GetWorldPoint(physics, entry.riding, entry.ridingAt);
            const m2Vec2 kBy{static_cast<float>(kNow.x - entry.ridden.x), static_cast<float>(kNow.y - entry.ridden.y)};
            if (kBy.x == 0 && kBy.y == 0) {
                continue;
            }
            const CharacterShape kShape{
                .radius = entry.made.width, .halfHeight = entry.halfHeight, .filter = characterFilter(entry.made)};
            const m2Transform kAt = m2Body_GetTransform(physics, entry.body);
            const m2Vec2 kSwept = sweepCharacter(physics, kShape, kAt, kBy, entry.riding);
            m2Body_SetTransform(
                physics,
                entry.body,
                m2Pos2{kAt.p.x + static_cast<double>(kSwept.x), kAt.p.y + static_cast<double>(kSwept.y)},
                kAt.q);
            ++statistics.charactersCarried;
        }
    }

    void remove(Mapped& entry) {
        if (!entry.refused) {
            // The library tells the ends of its overlaps after the step.
            const auto kLeave = [this](m2ShapeId shape) {
                departed.insert(owners.extract(shape.index1));
            };
            kLeave(entry.shape);
            kLeave(entry.trigger);
            std::ranges::for_each(entry.pieces, kLeave);
            // Every made body is live until here: only this destroys one.
            static_cast<void>(m2DestroyBody(physics, entry.body));
            ++statistics.bodiesRemoved;
        }
    }

    /// The body an entity has now, or the null body.
    [[nodiscard]] m2BodyId bodyOf(world::EntityHandle entity) const {
        const auto kFound = entity.isNull() ? mapped.end() : mapped.find(entity);
        return kFound == mapped.end() || kFound->second.refused ? m2BodyId{} : kFound->second.body;
    }

    /// 3. Joints follow their entities: what is gone first, then what is
    /// new, changed, or between a body made again.
    void followJoints(world::World& world) {
        jointRows.clear();
        jointQuery->forEach(world, [this](world::EntityHandle entity, Joint2D& joint) {
            jointRows.emplace_back(entity, &joint);
        });
        std::ranges::sort(jointRows, {}, &std::pair<world::EntityHandle, Joint2D*>::first);
        for (auto entry = joints.begin(); entry != joints.end();) {
            if (std::ranges::binary_search(
                    jointRows, entry->first, {}, &std::pair<world::EntityHandle, Joint2D*>::first)) {
                ++entry;
                continue;
            }
            if (m2Joint_IsValid(physics, entry->second.joint)) {
                static_cast<void>(m2DestroyJoint(physics, entry->second.joint));
            }
            ++statistics.jointsRemoved;
            entry = joints.erase(entry);
        }
        // Those refused are tried again in every step that has room: a joint may
        // have gone, or its bodies stand as it needs them. In the order of the
        // entities, among the new ones, until one finds no room.
        bool room = static_cast<std::size_t>(m2World_GetJoints(physics, nullptr, 0)) < settings.jointCapacity;
        for (const auto& [kEntity, kJoint] : jointRows) {
            const auto [kEntry, kNew] = joints.try_emplace(kEntity);
            MappedJoint& entry = kEntry->second;
            const m2BodyId kA = bodyOf(kJoint->a);
            const m2BodyId kB = bodyOf(kJoint->b);
            // A joint whose body was made again went with the body.
            const bool kAsItWas = !kNew && same(entry.made, *kJoint) && sameBody(entry.a, kA) && sameBody(entry.b, kB);
            if (kAsItWas && (entry.refused ? !room || kJoint->broken : m2Joint_IsValid(physics, entry.joint))) {
                continue;
            }
            const bool kTriedBefore = kAsItWas && entry.refused;
            if (!entry.refused && m2Joint_IsValid(physics, entry.joint)) {
                static_cast<void>(m2DestroyJoint(physics, entry.joint));
            }
            entry = MappedJoint{.joint = {}, .made = *kJoint, .a = kA, .b = kB, .refused = true};
            // Broken, it waits for gameplay to mend it.
            if (kJoint->broken) {
                continue;
            }
            if (kA.index1 != 0 && kB.index1 != 0) {
                const auto kMade = makeJoint(physics, *kJoint, kA, kB);
                entry.joint = kMade.value_or(m2JointId{});
                entry.refused = !kMade.has_value();
                room = room && (kMade.has_value() || !kMade.error().noRoom);
                if (entry.refused && !kTriedBefore) {
                    jointRefusals.add(kEntity, kJoint->kind, kMade.error());
                }
            }
            if (!entry.refused && (kJoint->breakForce > 0 || kJoint->breakTorque > 0)) {
                m2Joint_SetBreakLimits(physics, entry.joint, kJoint->breakForce, kJoint->breakTorque);
            }
            statistics.jointsMade += entry.refused ? 0 : 1;
            statistics.jointsRefused += entry.refused && !kTriedBefore ? 1 : 0;
        }
    }

    /// The joints the step broke: each written `broken`, and kept unmade.
    void breakJoints() {
        const m2JointEvents kEvents = m2World_GetJointEvents(physics);
        for (std::int32_t index = 0; index < kEvents.breakCount; ++index) {
            const m2JointId kBroken = kEvents.breakEvents[index].jointId;
            for (auto& [kEntity, entry] : joints) {
                if (entry.refused || entry.joint.index1 != kBroken.index1 ||
                    entry.joint.generation != kBroken.generation) {
                    continue;
                }
                const auto kRow =
                    std::ranges::lower_bound(jointRows, kEntity, {}, &std::pair<world::EntityHandle, Joint2D*>::first);
                kRow->second->broken = true;
                entry.made.broken = true;
                entry.joint = {};
                entry.refused = true;
                ++statistics.jointsBroken;
                break;
            }
        }
    }

    result::Status step(world::World& world, world::TickRate rate, world::TickIndex tick) {
        // The tick's length, which each step and kinematic target is taken
        // over. Maul2D steps 1 microsecond to 10 seconds, so a rate outside
        // that is refused before anything changes.
        const auto kSeconds = static_cast<float>(static_cast<double>(rate.seconds) / static_cast<double>(rate.ticks));
        if (!(kSeconds >= M2_MIN_STEP && kSeconds <= M2_STEP_LIMIT)) {
            return refuse(result::ErrorClass::InvalidArgument,
                          Physics2DError::InvalidSettings,
                          "physics step: a tick of 1 microsecond to 10 seconds");
        }
        rows.clear();
        bodies->forEach(world,
                        [this](world::EntityHandle entity,
                               const Body2D& body,
                               world::Cell<Pose2D> pose,
                               world::Cell<Velocity2D> velocity) {
                            rows.push_back(Row{.entity = entity, .body = &body, .pose = pose, .velocity = velocity});
                        });
        for (Row& row : rows) {
            row.character = static_cast<Character2D*>(world.writeErased(row.entity, *character));
            row.tiles = static_cast<const Tiles2D*>(world.getErased(row.entity, *tilesShape));
        }
        std::sort(rows.begin(), rows.end(), [](const Row& left, const Row& right) {
            return left.entity < right.entity;
        });

        // 1. Bodies follow their entities, in entity order: first what is
        // gone, then what is new or remade.
        auto next = rows.begin();
        for (auto entry = mapped.begin(); entry != mapped.end();) {
            next = std::lower_bound(next, rows.end(), entry->first, [](const Row& row, world::EntityHandle key) {
                return row.entity < key;
            });
            if (next != rows.end() && next->entity == entry->first) {
                ++entry;
                continue;
            }
            remove(entry->second);
            entry = mapped.erase(entry);
            ++reachVersion;
        }
        for (const Row& row : rows) {
            const auto [kEntry, kNew] = mapped.try_emplace(row.entity);
            Mapped& entry = kEntry->second;
            // A character's stance written from outside the step (a state
            // put back) makes it again at that stance.
            if (kNew || !same(entry.made, *row.body) || entry.character != (row.character != nullptr) ||
                entry.tilemap != tilemapOf(row) ||
                (!entry.refused && entry.character && halfHeightOf(row) != entry.halfHeight)) {
                if (!kNew) {
                    remove(entry);
                }
                if (!make(row, entry)) {
                    continue;
                }
            } else if (entry.refused) {
                // Refused until its Body2D changes, or its pose or velocity
                // does and so might now be makeable.
                if (same(entry.pose, *row.pose) && same(entry.velocity, *row.velocity)) {
                    continue;
                }
                if (!make(row, entry)) {
                    continue;
                }
            } else {
                // 2. What gameplay wrote since the last step.
                if (!same(entry.pose, *row.pose)) {
                    // The same body elsewhere: where it was before still
                    // counts for who saw it there.
                    const std::optional<std::uint64_t> kSince = entry.kept.since;
                    remove(entry);
                    ++statistics.teleports;
                    if (!make(row, entry)) {
                        continue;
                    }
                    entry.kept.since = kSince;
                }
                if (!same(entry.velocity, *row.velocity)) {
                    if (finite(row.velocity->x) && finite(row.velocity->y) && finite(row.velocity->angular)) {
                        m2Body_SetLinearVelocity(physics, entry.body, m2Vec2{row.velocity->x, row.velocity->y});
                        m2Body_SetAngularVelocity(physics, entry.body, row.velocity->angular);
                        ++statistics.velocitiesSet;
                    }
                }
            }
            if (impulse) {
                // Read first: one at nought is left at rest.
                const auto* const kImpulse = static_cast<const Impulse2D*>(world.getErased(row.entity, *impulse));
                if (kImpulse != nullptr && !same(*kImpulse, Impulse2D{})) {
                    if (finite(kImpulse->x) && finite(kImpulse->y) && finite(kImpulse->angular)) {
                        m2Body_ApplyLinearImpulse(physics, entry.body, m2Vec2{kImpulse->x, kImpulse->y});
                        m2Body_ApplyAngularImpulse(physics, entry.body, kImpulse->angular);
                        ++statistics.impulses;
                    }
                    *static_cast<Impulse2D*>(world.writeErased(row.entity, *impulse)) = Impulse2D{};
                }
            }
            if (target) {
                const auto* const kTarget = static_cast<const Target2D*>(world.getErased(row.entity, *target));
                if (kTarget != nullptr && kTarget->set) {
                    const Pose2D kGoal{.x = kTarget->x, .y = kTarget->y, .c = kTarget->c, .s = kTarget->s};
                    if (entry.made.motion == static_cast<std::uint8_t>(physics::Motion::Kinematic) &&
                        std::isfinite(kGoal.x) && std::isfinite(kGoal.y) && finite(kGoal.c) && finite(kGoal.s)) {
                        // A pose too far to reach within Maul2D's speed
                        // limit in one tick is refused, and not counted.
                        if (m2Body_SetTargetTransform(
                                physics, entry.body, m2Pos2{kGoal.x, kGoal.y}, rotationOf(kGoal), kSeconds) ==
                            m2_success) {
                            ++statistics.targets;
                        }
                    }
                    static_cast<Target2D*>(world.writeErased(row.entity, *target))->set = false;
                }
            }
        }

        followJoints(world);

        // 3b. Constant forces, the air and align drives, on the dynamic bodies.
        dynamicBodies.clear();
        for (const Row& row : rows) {
            Mapped& entry = mapped.find(row.entity)->second;
            if (!entry.refused && entry.made.motion == static_cast<std::uint8_t>(physics::Motion::Dynamic)) {
                dynamicBodies.push_back({.entity = row.entity, .body = entry.body, .air = &entry.air});
            }
        }
        drives->apply(world, physics, dynamicBodies, settings.air.get(), kSeconds, statistics);

        // 4. Characters find their moves, in entity order and each against
        // the world as the last step left it; then one step of the tick's
        // length.
        for (const Row& row : rows) {
            if (row.character != nullptr) {
                moveCharacter(row, mapped.find(row.entity)->second, kSeconds);
            }
        }
        // The tick's length and the substeps were checked, and no host code
        // of the world's own is running: nothing is left to refuse.
        if (workers->any()) {
            workers->begin(static_cast<std::size_t>(m2World_GetCounters(physics).awakeCount));
        }
        const m2Result kStepped = m2World_Step(physics, kSeconds, static_cast<std::int32_t>(settings.substeps));
        RAWFRAME_CHECK(kStepped == m2_success, "Maul2D refused a step whose length and substeps were checked");
        ++statistics.steps;
        carryCharacters();

        report(world);
        breakJoints();

        // 5. Every body's pose and velocity back into the World, where the
        // step changed them: one at rest is not handed out to be written.
        for (const Row& row : rows) {
            Mapped& entry = mapped.find(row.entity)->second;
            if (entry.refused) {
                continue;
            }
            const m2Transform kTransform = m2Body_GetTransform(physics, entry.body);
            const m2Vec2 kLinear = m2Body_GetLinearVelocity(physics, entry.body);
            entry.pose = Pose2D{.x = kTransform.p.x, .y = kTransform.p.y, .c = kTransform.q.c, .s = kTransform.q.s};
            entry.velocity =
                Velocity2D{.x = kLinear.x, .y = kLinear.y, .angular = m2Body_GetAngularVelocity(physics, entry.body)};
            row.pose.set(entry.pose);
            row.velocity.set(entry.velocity);
            if (settings.historyTicks != 0) {
                const auto* const kJumps =
                    jumps ? static_cast<const world::Jumps*>(std::as_const(world).getErased(row.entity, *jumps))
                          : nullptr;
                entry.kept.tell(tick.value, entry.pose, kJumps != nullptr ? kJumps->count : 0, settings.historyTicks);
            }
        }
        // 6. Attached entities follow their parents where they now are.
        attachments.follow(world, statistics.attachmentsRefused);
        lastTick = tick.value;
        stepped = true;
        return {};
    }
};

namespace {

class Step final : public world::System {
public:
    explicit Step(Physics2D::State& state) noexcept : state_(&state) {
    }
    result::Status run(world::SystemContext& context) noexcept override {
        auto stepped = state_->step(context.world, context.rate, context.tick);
        state_->jointRefusals.tell(context.emitter, kJointRefused);
        return stepped;
    }

private:
    Physics2D::State* state_;
};

} // namespace

Physics2D::Physics2D(std::unique_ptr<State> state) noexcept : state_(std::move(state)) {
}

Physics2D::~Physics2D() = default;

result::Result<std::unique_ptr<Physics2D>> Physics2D::create(const Physics2DSettings& settings,
                                                             const execution::Helpers& helpers) {
    constexpr std::uint32_t kMost = 1U << 20U;
    if (settings.historyTicks > 1024) {
        return refuse(result::ErrorClass::InvalidArgument,
                      Physics2DError::InvalidSettings,
                      "physics settings: at most 1024 ticks of history");
    }
    if (physics::compensationHistoryBytes(settings.bodyCapacity, settings.historyTicks, sizeof(Pose2D)) >
        physics::kMaximumCompensationHistoryBytes) {
        return refuse(result::ErrorClass::InvalidArgument,
                      Physics2DError::InvalidSettings,
                      "physics settings: the history of every body's pose is past 64 MiB; keep fewer ticks or bodies");
    }
    if (!std::isfinite(settings.gravityX) || !std::isfinite(settings.gravityY) || settings.substeps == 0 ||
        settings.substeps > 64 || settings.bodyCapacity == 0 || settings.bodyCapacity > kMost ||
        settings.shapeCapacity == 0 || settings.shapeCapacity > kMost || settings.jointCapacity == 0 ||
        settings.jointCapacity > kMost) {
        return refuse(result::ErrorClass::InvalidArgument,
                      Physics2DError::InvalidSettings,
                      "physics settings: finite gravity, 1 to 64 substeps, and capacities of 1 to 2^20");
    }
    if (!m2IsCpuBackendSupported()) {
        return refuse(result::ErrorClass::Unsupported,
                      Physics2DError::Unsupported,
                      "this processor cannot run the physics build's kernels");
    }
    auto state = std::make_unique<State>();
    state->settings = settings;
    RAWFRAME_TRY_ASSIGN(state->filters, physics::CollisionFilters::make(settings.collision));
    for (const BodyTilemap& each : settings.tilemaps) {
        // Nought is a Tiles2D's name for none.
        if (each.id == 0 || each.map == nullptr || state->tilemaps.contains(each.id)) {
            return refuse(result::ErrorClass::InvalidArgument,
                          Physics2DError::InvalidSettings,
                          "physics settings: every tilemap present, each identity once and not nought");
        }
        state->tilemaps.emplace(each.id, tilemap::solidRuns(*each.map));
    }
    state->settings.tilemaps.clear();
    m2WorldDef definition = m2DefaultWorldDef();
    definition.gravity = m2Vec2{settings.gravityX, settings.gravityY};
    definition.bodyCapacity = static_cast<std::int32_t>(settings.bodyCapacity);
    definition.shapeCapacity = static_cast<std::int32_t>(settings.shapeCapacity);
    definition.jointCapacity = static_cast<std::int32_t>(settings.jointCapacity);
    definition.enableSleep = settings.sleeping;
    state->workers = std::make_unique<execution::StepWorkers>(helpers, kLeastAwake);
    if (state->workers->any()) {
        definition.enqueueTask = &execution::StepWorkers::enqueue;
        definition.finishTask = &execution::StepWorkers::finish;
        definition.userTaskContext = state->workers.get();
    }
    state->madeAs = definition;
    if (m2CreateWorld(&definition, &state->physics) != m2_success) {
        return refuse(result::ErrorClass::ResourceExhausted,
                      Physics2DError::Capacity,
                      "no room for another physics world in this process");
    }
    return std::make_unique<Physics2D>(std::move(state));
}

result::Status Physics2D::declareSystems(const schema::SchemaRegistry& registry,
                                         std::vector<world::SystemDeclaration>& systems) noexcept {
    State& state = *state_;
    for (const schema::ComponentLayout& layout : componentLayouts()) {
        const auto kId = registry.find(layout.id);
        if (!kId.has_value() || registry.descriptor(*kId).size != layout.size || !registry.descriptor(*kId).plainData) {
            return refuse(result::ErrorClass::InvalidArgument,
                          Physics2DError::InvalidSettings,
                          "the World does not hold the engine's physics components");
        }
    }
    RAWFRAME_TRY_ASSIGN(
        state.bodies,
        (world::Query<world::Read<Body2D>, world::Change<Pose2D>, world::Change<Velocity2D>>::resolve(registry)));
    RAWFRAME_TRY_ASSIGN(state.impulse, registry.find(Impulse2D::kComponentTypeId));
    RAWFRAME_TRY_ASSIGN(state.target, registry.find(Target2D::kComponentTypeId));
    RAWFRAME_TRY_ASSIGN(state.contact, registry.find(Contact2D::kComponentTypeId));
    RAWFRAME_TRY_ASSIGN(state.character, registry.find(Character2D::kComponentTypeId));
    // Only a game that says its jumps has the component.
    if (const auto kJumps = registry.find(world::Jumps::kComponentTypeId); kJumps.has_value()) {
        state.jumps = *kJumps;
    }
    RAWFRAME_TRY_ASSIGN(state.tilesShape, registry.find(Tiles2D::kComponentTypeId));
    RAWFRAME_TRY_ASSIGN(state.jointQuery, (world::Query<world::Write<Joint2D>>::resolve(registry)));
    RAWFRAME_TRY(state.attachments.resolve(registry, state.settings.historyTicks));
    state.reads = state.bodies->reads();
    const std::vector<schema::ComponentRuntimeId> kAttachReads = state.attachments.reads();
    state.reads.insert(state.reads.end(), kAttachReads.begin(), kAttachReads.end());
    state.reads.push_back(*state.tilesShape);
    RAWFRAME_TRY_ASSIGN(state.drives, Drives::resolve(registry));
    const std::vector<schema::ComponentRuntimeId> kDriveReads = state.drives->reads();
    state.reads.insert(state.reads.end(), kDriveReads.begin(), kDriveReads.end());
    if (state.jumps) {
        state.reads.push_back(*state.jumps);
    }
    state.writes = state.bodies->writes();
    state.writes.push_back(*state.impulse);
    state.writes.push_back(*state.target);
    state.writes.push_back(*state.contact);
    state.writes.push_back(*state.character);
    const std::vector<schema::ComponentRuntimeId> kJointWrites = state.jointQuery->writes();
    state.writes.insert(state.writes.end(), kJointWrites.begin(), kJointWrites.end());
    state.system = std::make_unique<Step>(state);
    systems.push_back(world::SystemDeclaration{.identity = kStepSystem,
                                               .phase = world::Phase::Simulation,
                                               .reads = state.reads,
                                               .writes = state.writes,
                                               .system = state.system.get()});
    state.attachments.declareSystems(kAttachedBeginSystem, kAttachedSettleSystem, systems);
    return {};
}

RayHit2D
Physics2D::castRay(double originX, double originY, float towardX, float towardY, std::uint64_t among) const noexcept {
    const auto kFilter = state_->amongFilter(among);
    if (!kFilter.has_value()) {
        return RayHit2D{};
    }
    m2CastHit hit{};
    const bool kHit =
        m2World_CastRayClosest(state_->physics, m2Pos2{originX, originY}, m2Vec2{towardX, towardY}, *kFilter, &hit);
    return state_->hitOf(kHit, hit);
}

RayHit2D Physics2D::castCircle(
    double originX, double originY, float radius, float towardX, float towardY, std::uint64_t among) const noexcept {
    return castShape({.width = radius}, {.x = originX, .y = originY}, {towardX, towardY}, among);
}

std::uint64_t Physics2D::reachVersion() const noexcept {
    return state_->reachVersion;
}

double Physics2D::reach(world::EntityHandle entity) const noexcept {
    const auto kFound = state_->mapped.find(entity);
    return kFound != state_->mapped.end() && !kFound->second.refused ? kFound->second.reach : 0;
}

void Physics2D::overlapCircle(
    double x, double y, float radius, std::uint64_t among, std::vector<world::EntityHandle>& into) const {
    overlapShape({.width = radius}, {.x = x, .y = y}, among, into);
}

namespace {

/// A pose as a rotation that is a unit complex number: what presentation
/// shows of a blended one.
[[nodiscard]] m2Transform transformOf(const Pose2D& pose) noexcept {
    const double kLength = std::sqrt((double{pose.c} * pose.c) + (double{pose.s} * pose.s));
    if (!(kLength > 0)) {
        return m2Transform{.p = {pose.x, pose.y}, .q = {1, 0}};
    }
    return m2Transform{.p = {pose.x, pose.y},
                       .q = {static_cast<float>(pose.c / kLength), static_cast<float>(pose.s / kLength)}};
}

/// Whether a probe is of a shape that may be swept, with its sizes.
[[nodiscard]] bool sweeps(const Probe2D& probe) noexcept {
    const auto kSize = [](float value) {
        return value > 0 && std::isfinite(value);
    };
    switch (static_cast<Shape>(probe.shape)) {
    case Shape::Circle:
        return kSize(probe.width);
    case Shape::Box:
    case Shape::Capsule:
        return kSize(probe.width) && kSize(probe.height);
    case Shape::Tiles:
        break;
    }
    return false;
}

/// Calls the one of three functions that is for the probe's shape, and `none`
/// for a shape that is not swept.
template <typename Result, typename ToCircle, typename ToPolygon, typename ToCapsule>
[[nodiscard]] Result
withShape(const Probe2D& probe, Result none, ToCircle toCircle, ToPolygon toPolygon, ToCapsule toCapsule) {
    if (!sweeps(probe)) {
        return none;
    }
    switch (static_cast<Shape>(probe.shape)) {
    case Shape::Circle:
        return toCircle(m2Circle{.center = {0, 0}, .radius = probe.width});
    case Shape::Box:
        return toPolygon(m2MakeBox(probe.width, probe.height));
    case Shape::Capsule:
        return toCapsule(m2Capsule{.point1 = {0, -probe.height}, .point2 = {0, probe.height}, .radius = probe.width});
    case Shape::Tiles:
        break;
    }
    return none;
}

} // namespace

namespace {

/// Every hit of a shape swept, with the bodies in the state's `met`.
std::span<const m2CastHit> sweptBy(const Physics2D::State& state,
                                   const Probe2D& probe,
                                   const Pose2D& from,
                                   const std::array<float, 2>& toward,
                                   std::uint64_t among) {
    return state.everyBody(among, probe.without, [&](m2QueryFilter filter, std::span<m2CastHit> room) {
        const m2World* const kIn = state.physics;
        const m2Transform kFrom = transformOf(from);
        const m2Vec2 kToward{toward[0], toward[1]};
        const auto kRoom = static_cast<std::int32_t>(room.size());
        return withShape(
            probe,
            std::int32_t{0},
            [&](const m2Circle& circle) {
                return m2World_CastCircleAll(kIn, &circle, kFrom, kToward, filter, room.data(), kRoom);
            },
            [&](const m2Polygon& box) {
                return m2World_CastPolygonAll(kIn, &box, kFrom, kToward, filter, room.data(), kRoom);
            },
            [&](const m2Capsule& capsule) {
                return m2World_CastCapsuleAll(kIn, &capsule, kFrom, kToward, filter, room.data(), kRoom);
            });
    });
}

} // namespace

RayHit2D Physics2D::castShape(const Probe2D& probe,
                              const Pose2D& from,
                              const std::array<float, 2>& toward,
                              std::uint64_t among) const noexcept {
    // The physics leaves out by class, not by body.
    if (!probe.without.isNull()) {
        const std::span<const m2CastHit> kHits = sweptBy(*state_, probe, from, toward, among);
        return state_->met.empty() ? RayHit2D{} : state_->hitOf(true, kHits[state_->met.front().second]);
    }
    state_->told = 0;
    const auto kFilter = state_->amongFilter(among);
    if (!kFilter.has_value()) {
        return RayHit2D{};
    }
    const m2World* const kIn = state_->physics;
    const m2Transform kFrom = transformOf(from);
    const m2Vec2 kToward{toward[0], toward[1]};
    m2CastHit at{};
    const bool kHit = withShape(
        probe,
        false,
        [&](const m2Circle& circle) {
            return m2World_CastCircleClosest(kIn, &circle, kFrom, kToward, *kFilter, &at);
        },
        [&](const m2Polygon& box) {
            return m2World_CastPolygonClosest(kIn, &box, kFrom, kToward, *kFilter, &at);
        },
        [&](const m2Capsule& capsule) {
            return m2World_CastCapsuleClosest(kIn, &capsule, kFrom, kToward, *kFilter, &at);
        });
    return state_->hitOf(kHit, at);
}

void Physics2D::castShapeEach(const Probe2D& probe,
                              const Pose2D& from,
                              const std::array<float, 2>& toward,
                              std::uint64_t among,
                              std::vector<RayHit2D>& into) const {
    const std::span<const m2CastHit> kHits = sweptBy(*state_, probe, from, toward, among);
    state_->tellMet(kHits, into);
}

void Physics2D::castRayEach(double originX,
                            double originY,
                            float towardX,
                            float towardY,
                            std::uint64_t among,
                            std::vector<RayHit2D>& into) const {
    const std::span<const m2CastHit> kHits =
        state_->everyBody(among, {}, [&](m2QueryFilter filter, std::span<m2CastHit> room) {
            return m2World_CastRayAll(state_->physics,
                                      m2Pos2{originX, originY},
                                      m2Vec2{towardX, towardY},
                                      filter,
                                      room.data(),
                                      static_cast<std::int32_t>(room.size()));
        });
    state_->tellMet(kHits, into);
}

std::size_t Physics2D::toldLast() const noexcept {
    return state_->told;
}

void Physics2D::overlapShape(const Probe2D& probe,
                             const Pose2D& at,
                             std::uint64_t among,
                             std::vector<world::EntityHandle>& into) const {
    into.clear();
    state_->told = 0;
    const auto kFilter = state_->amongFilter(among);
    if (!kFilter.has_value()) {
        return;
    }
    const m2World* const kIn = state_->physics;
    const m2Transform kAt = transformOf(at);
    std::vector<m2ShapeId>& shapes = state_->overlapShapes;
    const auto kAsk = [&] {
        const auto kRoom = static_cast<std::int32_t>(shapes.size());
        return withShape(
            probe,
            std::int32_t{0},
            [&](const m2Circle& circle) {
                return m2World_OverlapCircle(kIn, &circle, kAt, *kFilter, shapes.data(), kRoom);
            },
            [&](const m2Polygon& box) {
                return m2World_OverlapPolygon(kIn, &box, kAt, *kFilter, shapes.data(), kRoom);
            },
            [&](const m2Capsule& capsule) {
                return m2World_OverlapCapsule(kIn, &capsule, kAt, *kFilter, shapes.data(), kRoom);
            });
    };
    shapes.resize(std::max<std::size_t>(shapes.size(), 16));
    std::int32_t total = kAsk();
    if (static_cast<std::size_t>(total) > shapes.size()) {
        shapes.resize(static_cast<std::size_t>(total));
        total = kAsk();
    }
    state_->told = static_cast<std::size_t>(total);
    for (std::int32_t index = 0; index < total; ++index) {
        const world::EntityHandle kOwner = state_->ownerOf(shapes[static_cast<std::size_t>(index)]);
        if (!kOwner.isNull() && kOwner != probe.without) {
            into.push_back(kOwner);
        }
    }
    // A body met through its sensor twin too is told once.
    std::ranges::sort(into);
    into.erase(std::unique(into.begin(), into.end()), into.end());
}

namespace {

/// Where a pose's frame puts a world point or direction, and back.
[[nodiscard]] m2Pos2 toLocal(const m2Transform& frame, m2Pos2 point) noexcept {
    const double kX = point.x - frame.p.x;
    const double kY = point.y - frame.p.y;
    return m2Pos2{(frame.q.c * kX) + (frame.q.s * kY), (-frame.q.s * kX) + (frame.q.c * kY)};
}
[[nodiscard]] m2Pos2 toWorld(const m2Transform& frame, m2Pos2 local) noexcept {
    return m2Pos2{frame.p.x + (frame.q.c * local.x) - (frame.q.s * local.y),
                  frame.p.y + (frame.q.s * local.x) + (frame.q.c * local.y)};
}
[[nodiscard]] m2Vec2 turnToLocal(const m2Transform& frame, m2Vec2 vector) noexcept {
    return m2Vec2{(frame.q.c * vector.x) + (frame.q.s * vector.y), (-frame.q.s * vector.x) + (frame.q.c * vector.y)};
}
[[nodiscard]] m2Vec2 turnToWorld(const m2Transform& frame, m2Vec2 vector) noexcept {
    return m2Vec2{(frame.q.c * vector.x) - (frame.q.s * vector.y), (frame.q.s * vector.x) + (frame.q.c * vector.y)};
}

} // namespace

RayHit2D Physics2D::castRayAt(double originX,
                              double originY,
                              float towardX,
                              float towardY,
                              const physics::Moment& moment,
                              std::uint64_t among) const noexcept {
    const State& state = *state_;
    const std::uint32_t kKept = state.settings.historyTicks;
    if (!state.stepped || kKept == 0) {
        return castRay(originX, originY, towardX, towardY, among);
    }
    if (among != physics::kEveryClass && !state.filters.classIndex(among).has_value()) {
        return RayHit2D{};
    }
    ++state.raysRewound;
    const physics::Between kBetween = physics::between(moment, state.lastTick, kKept);
    state.rewindsClamped += kBetween.clamped ? 1 : 0;

    RayHit2D closest;
    const m2Vec2 kToward{towardX, towardY};
    for (const auto& [entity, entry] : state.mapped) {
        if (entry.refused || (among != physics::kEveryClass && entry.made.collisionClass != among)) {
            continue;
        }
        const m2Transform kNow = m2Body_GetTransform(state.physics, entry.body);
        const auto kThen = physics::poseThen(entry.kept, entity, moment, kBetween, state.lastTick);
        const m2Transform then = kThen.pose.has_value() ? transformOf(*kThen.pose) : kNow;
        // The ray in the body's frame then is the ray in its frame now.
        const m2Pos2 kOrigin = toWorld(kNow, toLocal(then, m2Pos2{originX, originY}));
        const m2Vec2 kDirection = turnToWorld(kNow, turnToLocal(then, kToward));
        // A tiles body's nearest piece.
        m2CastHit nearest{};
        bool hitAny = m2Shape_CastRay(state.physics, entry.shape, kOrigin, kDirection, &nearest);
        for (const m2ShapeId kPiece : entry.pieces) {
            m2CastHit piece{};
            if (m2Shape_CastRay(state.physics, kPiece, kOrigin, kDirection, &piece) &&
                (!hitAny || piece.fraction < nearest.fraction)) {
                nearest = piece;
                hitAny = true;
            }
        }
        if (!hitAny || (closest.hit && nearest.fraction >= closest.fraction)) {
            continue;
        }
        const m2Pos2 kPoint = toWorld(then, toLocal(kNow, nearest.point));
        const m2Vec2 kNormal = turnToWorld(then, turnToLocal(kNow, nearest.normal));
        closest = RayHit2D{.hit = true,
                           .inside = nearest.normal.x == 0 && nearest.normal.y == 0,
                           .discontinuous = kThen.discontinuous,
                           .entity = entity,
                           .x = kPoint.x,
                           .y = kPoint.y,
                           .normalX = kNormal.x,
                           .normalY = kNormal.y,
                           .fraction = nearest.fraction};
    }
    return closest;
}

world::EntityHandle Physics2D::entered(world::EntityHandle entity, std::uint32_t index) const noexcept {
    return physics::StepOverlaps::at(state_->lastMet.entered, entity, index);
}

world::EntityHandle Physics2D::exited(world::EntityHandle entity, std::uint32_t index) const noexcept {
    return physics::StepOverlaps::at(state_->lastMet.exited, entity, index);
}

Pose2D Physics2D::poseAt(world::EntityHandle entity, const Pose2D& now, const physics::Moment& moment) const noexcept {
    const State& state = *state_;
    return state.attachments.poseAt(entity, now, moment, [&state](world::EntityHandle each) {
        const auto kEntry = state.mapped.find(each);
        return kEntry == state.mapped.end() || kEntry->second.refused ? nullptr : &kEntry->second.kept;
    });
}

Physics2DStatistics Physics2D::statistics() const noexcept {
    Physics2DStatistics statistics = state_->statistics;
    statistics.raysRewound = state_->raysRewound;
    statistics.rewindsClamped = state_->rewindsClamped;
    statistics.callsRefused = m2World_GetCounters(state_->physics).misuseCount;
    return statistics;
}

base::Bits128 Physics2D::partIdentity() const noexcept {
    return base::parseBits128Hex("2f7ac3e81b6d4950a4e7093c5d18b62e").value;
}

std::string_view Physics2D::partName() const noexcept {
    return "rawframe.physics2d";
}

result::Status Physics2D::capturePart(const world::World& world, world_snapshot::PartWriter& into) const {
    const State& kState = *state_;
    // Nothing the components do not say, before the first step.
    if (!kState.stepped) {
        return {};
    }
    if (!kState.setup.has_value()) {
        kState.setup = setupOf(kState.settings, kState.tilemaps);
    }
    return keep(world,
                KeptView{.physics = kState.physics,
                         .mapped = kState.mapped,
                         .joints = kState.joints,
                         .aligned = kState.drives->aligned(),
                         .overlaps = kState.lastMet,
                         .lastTick = kState.lastTick},
                kState.madeAs,
                *kState.setup,
                into);
}

result::Result<bool> Physics2D::restorePart(const world::World& world, world_snapshot::PartReader& from) {
    State& state = *state_;
    if (!state.setup.has_value()) {
        state.setup = setupOf(state.settings, state.tilemaps);
    }
    RAWFRAME_TRY_ASSIGN(std::optional<Kept> kept,
                        takeBack(world, state.madeAs, *state.setup, state.tilemaps, state.filters, from));
    if (!kept.has_value()) {
        return false;
    }
    m2DestroyWorld(state.physics);
    state.physics = kept->physics;
    state.mapped = std::move(kept->mapped);
    state.joints = std::move(kept->joints);
    state.drives->restore(std::move(kept->aligned));
    state.owners = std::move(kept->owners);
    state.departed = std::move(kept->departed);
    state.lastMet = std::move(kept->overlaps);
    state.lastTick = kept->lastTick;
    state.stepped = true;
    ++state.reachVersion;
    return true;
}

std::uint64_t Physics2D::digest() const noexcept {
    return m2World_Hash(state_->physics);
}

} // namespace rawframe::physics2d
