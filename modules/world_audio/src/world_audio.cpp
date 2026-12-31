#include "rawframe/world_audio/world_audio.h"

#include "rawframe/audio/acoustic_scene.h"
#include "rawframe/base/steps.h"
#include "rawframe/physics2d/components.h"
#include "rawframe/physics3d/components.h"
#include "rawframe/world/column_query.h"
#include "rawframe/world/jumps.h"
#include "rawframe/world_audio/errors.h"
#include "rawframe/world_kest/client_statics.h"
#include "rawframe/world_kest/game.h"
#include "rawframe/world_kest/game_files.h"
#include "rawframe/world_kest/layouts.h"
#include "rawframe/world_kest/shown_riders.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <map>
#include <optional>

namespace rawframe::world_audio {

namespace {

/// `vector` turned by the unit quaternion `turn` (x, y, z, w).
std::array<float, 3> rotated(const std::array<float, 4>& turn, const std::array<float, 3>& vector) noexcept {
    const auto& [kX, kY, kZ, kW] = turn;
    // t = 2 (q x v); v + w t + q x t.
    const float kTx = 2 * ((kY * vector[2]) - (kZ * vector[1]));
    const float kTy = 2 * ((kZ * vector[0]) - (kX * vector[2]));
    const float kTz = 2 * ((kX * vector[1]) - (kY * vector[0]));
    return {vector[0] + (kW * kTx) + ((kY * kTz) - (kZ * kTy)),
            vector[1] + (kW * kTy) + ((kZ * kTx) - (kX * kTz)),
            vector[2] + (kW * kTz) + ((kX * kTy) - (kY * kTx))};
}

/// `left` then `right`, as one turn: `left` times `right`.
std::array<float, 4> times(const std::array<float, 4>& left, const std::array<float, 4>& right) noexcept {
    const auto& [kX, kY, kZ, kW] = left;
    const auto& [kU, kV, kS, kT] = right;
    return {(kW * kU) + (kX * kT) + (kY * kS) - (kZ * kV),
            (kW * kV) - (kX * kS) + (kY * kT) + (kZ * kU),
            (kW * kS) + (kX * kV) - (kY * kU) + (kZ * kT),
            (kW * kT) - (kX * kU) - (kY * kV) - (kZ * kS)};
}

std::unexpected<result::Error> refuse(result::ErrorClass errorClass, WorldAudioError error, std::string_view why) {
    return std::unexpected<result::Error>{result::fail(errorClass, kWorldAudioDomain, code(error), why).error()};
}

/// The number at `data`, one of `kind`.
float numberAt(const std::byte* data, kest::FieldKind kind) noexcept {
    const auto kAs = [data]<typename Number>(Number number) {
        std::memcpy(&number, data, sizeof number);
        return static_cast<float>(number);
    };
    switch (kind) {
    case kest::FieldKind::I8:
        return kAs(std::int8_t{});
    case kest::FieldKind::I16:
        return kAs(std::int16_t{});
    case kest::FieldKind::I32:
        return kAs(std::int32_t{});
    case kest::FieldKind::I64:
        return kAs(std::int64_t{});
    case kest::FieldKind::U8:
    case kest::FieldKind::Bool:
        return kAs(std::uint8_t{});
    case kest::FieldKind::U16:
        return kAs(std::uint16_t{});
    case kest::FieldKind::U32:
        return kAs(std::uint32_t{});
    case kest::FieldKind::U64:
        return kAs(std::uint64_t{});
    case kest::FieldKind::F32:
        return kAs(float{});
    case kest::FieldKind::F64:
        return kAs(double{});
    case kest::FieldKind::Tag:
    case kest::FieldKind::Payload:
    case kest::FieldKind::Held:
    case kest::FieldKind::Other:
        break;
    }
    return 0;
}

/// Whether `numberAt` reads it.
bool isNumber(kest::FieldKind kind) noexcept {
    return kind != kest::FieldKind::Tag && kind != kest::FieldKind::Payload && kind != kest::FieldKind::Held &&
           kind != kest::FieldKind::Other;
}

/// The most entities a listener is followed through by what it is attached to.
constexpr int kLongestRide = 8;

/// Where something heard or hearing was at the last update, and how often it
/// had been put somewhere by then.
struct Stood {
    world::EntityHandle entity;
    audio::Position at;
    std::uint32_t jumps = 0;
};

/// An emitter as the owner follows it between updates.
struct Tracked {
    std::optional<Stood> stood;
    std::optional<audio::Instance> continuous;
    /// What its cues began and has not ended.
    std::vector<audio::Instance> cued;
    base::Steps cues;
    std::uint8_t despawn = kStop;
    /// The sound it plays, by index in the Sounds.
    std::size_t sound = 0;
    bool seen = false;
};

} // namespace

struct WorldAudio::State {
    audio::Sounds* sounds = nullptr;
    const world_kest::ShownRiders* riders = nullptr;
    WorldAudioSettings settings;
    WorldAudioStatistics statistics;
    /// One per emitter component, in the settings' order.
    std::vector<world::ColumnQuery> emitters;
    std::optional<world::ColumnQuery> listeners;
    std::optional<schema::ComponentRuntimeId> pose2d;
    std::optional<schema::ComponentRuntimeId> pose3d;
    std::optional<schema::ComponentRuntimeId> jumps;
    /// Where the listener was.
    std::optional<Stood> listened;
    std::vector<schema::ComponentRuntimeId> parameters;
    /// By entity and emitter component, its place in `emitters`.
    std::map<std::pair<world::EntityHandle, std::size_t>, Tracked> followed;
    std::optional<world::EntityHandle> bound;
    /// What it began that no emitter is followed for: a play of its own, and
    /// what an emitter that went away left to its end.
    std::vector<audio::Instance> loose;
    /// The static geometry last read, from which source at which revision,
    /// each shape's material by index in the scene's (nought lets nothing
    /// through), and whether the Sounds have a scene of it.
    physics3d::StaticGeometry statics;
    const physics3d::StaticGeometrySource* staticsFrom = nullptr;
    std::uint64_t staticsRevision = 0;
    std::vector<std::uint32_t> shapeMaterials;
    bool scened = false;
    std::optional<world::ColumnQuery> zones;
    /// One a control field: every entity with its component, and that component;
    /// none where this World has none of its type.
    struct Source {
        std::optional<world::ColumnQuery> holders;
        schema::ComponentRuntimeId component;
    };
    std::vector<Source> sources;
    std::optional<schema::ComponentRuntimeId> attach2d;
    std::optional<schema::ComponentRuntimeId> attach3d;
    /// The snapshot of the zone the listener is heard in, nought for none,
    /// and the seconds it is taken out over.
    std::uint64_t zoned = 0;
    float zonedFade = 0;

    /// A surface's material by index in the scene's: one past its place in
    /// the declared materials, or nought for none.
    [[nodiscard]] std::uint32_t materialOf(std::uint64_t id) const noexcept {
        if (id == 0) {
            return 0;
        }
        const auto kFound = std::ranges::find(settings.materials, id, &audio::DeclaredMaterial::id);
        return kFound == settings.materials.end() ? 0
                                                  : static_cast<std::uint32_t>(kFound - settings.materials.begin()) + 1;
    }

    void hearStatics(const world_kest::StaticsView& view) {
        if (view.geometry == nullptr || view.world == nullptr) {
            if (scened) {
                sounds->setScene(nullptr);
                scened = false;
            }
            staticsFrom = nullptr;
            return;
        }
        const std::uint64_t kRevision = view.geometry->staticRevision();
        const bool kFetched = view.geometry != staticsFrom || kRevision != staticsRevision;
        if (kFetched) {
            view.geometry->staticGeometry(statics);
            staticsFrom = view.geometry;
            staticsRevision = kRevision;
        }
        std::optional<schema::ComponentRuntimeId> surface;
        // The predictor's World is the game's too; a surface not laid out as
        // rawframe.sound's is read as none.
        if (settings.surface) {
            if (const auto kFound = view.world->registry().find(*settings.surface);
                kFound && view.world->registry().descriptor(*kFound).size == sizeof(Surface)) {
                surface = *kFound;
            }
        }
        std::vector<std::uint32_t> materials(statics.shapes.size(), 0);
        for (std::size_t shape = 0; shape < statics.shapes.size(); ++shape) {
            const world::EntityHandle kEntity = statics.shapes[shape].entity;
            if (surface && view.world->alive(kEntity)) {
                if (const auto* made = static_cast<const Surface*>(view.world->getErased(kEntity, *surface))) {
                    materials[shape] = materialOf(made->material);
                }
            }
        }
        if (!kFetched && scened && materials == shapeMaterials) {
            return;
        }
        shapeMaterials = std::move(materials);
        // The scene's materials: nought lets nothing through, then the
        // declared ones in their order.
        std::vector<audio::AcousticMaterial> table{audio::AcousticMaterial{}};
        for (const audio::DeclaredMaterial& declared : settings.materials) {
            table.push_back(declared.material);
        }
        std::vector<audio::Position> vertices;
        vertices.reserve(statics.vertices.size());
        for (const std::array<double, 3>& vertex : statics.vertices) {
            vertices.push_back(audio::Position{.x = static_cast<float>(vertex[0]),
                                               .y = static_cast<float>(vertex[1]),
                                               .z = static_cast<float>(vertex[2])});
        }
        std::vector<std::uint32_t> indices;
        indices.reserve(statics.indices.size());
        for (const std::int32_t kIndex : statics.indices) {
            indices.push_back(static_cast<std::uint32_t>(kIndex));
        }
        std::vector<std::uint32_t> triangleMaterials(indices.size() / 3, 0);
        for (std::size_t shape = 0; shape < statics.shapes.size(); ++shape) {
            const physics3d::StaticShape& kShape = statics.shapes[shape];
            const std::size_t kEnd = std::min<std::size_t>(
                (static_cast<std::size_t>(kShape.firstIndex) + kShape.indexCount) / 3, triangleMaterials.size());
            for (std::size_t triangle = kShape.firstIndex / 3; triangle < kEnd; ++triangle) {
                triangleMaterials[triangle] = shapeMaterials[shape];
            }
        }
        const audio::AcousticMesh kMesh{.vertices = vertices, .indices = indices, .materials = triangleMaterials};
        auto scene = audio::AcousticScene::create(std::span{&kMesh, 1}, table);
        if (!scene.has_value()) {
            ++statistics.scenesRefused;
            sounds->setScene(nullptr);
            scened = true;
            return;
        }
        ++statistics.scenes;
        sounds->setScene(std::move(*scene));
        scened = true;
    }

    [[nodiscard]] std::optional<std::size_t> soundOf(std::uint64_t id) const noexcept {
        const auto kFound = std::ranges::find(settings.sounds, id, &std::pair<std::uint64_t, std::size_t>::first);
        return kFound == settings.sounds.end() ? std::nullopt : std::optional{kFound->second};
    }

    [[nodiscard]] audio::Position shiftedIn(const world::World& world, world::EntityHandle entity) const noexcept {
        const std::array<float, 3> kBy =
            riders != nullptr ? world_kest::shiftOf(*riders, world, entity) : std::array<float, 3>{};
        return audio::Position{.x = kBy[0], .y = kBy[1], .z = kBy[2]};
    }

    /// Has `place`, where `entity` is now, say that it did not go there from
    /// `stood` where it was put: by `world.jumped`, or as another took its
    /// turn. The whole way is a shift then, so no pitch bends by it.
    void settle(const world::World& world,
                world::EntityHandle entity,
                std::optional<audio::Listener>& place,
                std::optional<Stood>& stood) const {
        if (!place) {
            stood.reset();
            return;
        }
        std::uint32_t count = 0;
        if (jumps) {
            if (const auto* kJumps = static_cast<const world::Jumps*>(world.getErased(entity, *jumps))) {
                count = kJumps->count;
            }
        }
        if (stood && (stood->entity != entity || stood->jumps != count)) {
            place->shifted = {.x = place->position.x - stood->at.x,
                              .y = place->position.y - stood->at.y,
                              .z = place->position.z - stood->at.z};
        }
        stood = Stood{.entity = entity, .at = place->position, .jumps = count};
    }

    /// Where an entity is, which way is its right, and which way it faces
    /// (-Z turned by a 3D pose, +X by a 2D one), from its pose; a 3D pose
    /// moved and turned by a headset's `head` in it.
    [[nodiscard]] std::optional<audio::Listener> placeOf(const world::World& world,
                                                         world::EntityHandle entity,
                                                         const std::optional<HeadPose>& head = std::nullopt) const {
        if (pose3d) {
            if (const auto* pose = static_cast<const physics3d::Pose3D*>(world.getErased(entity, *pose3d))) {
                const bool kTurned = pose->qx != 0 || pose->qy != 0 || pose->qz != 0 || pose->qw != 0;
                const std::array<float, 4> kPose{pose->qx, pose->qy, pose->qz, kTurned ? pose->qw : 1.0F};
                std::array<float, 3> at{};
                std::array<float, 4> turn = kPose;
                if (head.has_value()) {
                    at = rotated(kPose, head->position);
                    turn = times(kPose, head->orientation);
                }
                const std::array<float, 3> kRight = rotated(turn, {1, 0, 0});
                const std::array<float, 3> kForward = rotated(turn, {0, 0, -1});
                return audio::Listener{.position = {.x = static_cast<float>(pose->x) + at[0],
                                                    .y = static_cast<float>(pose->y) + at[1],
                                                    .z = static_cast<float>(pose->z) + at[2]},
                                       .right = {.x = kRight[0], .y = kRight[1], .z = kRight[2]},
                                       .forward = {.x = kForward[0], .y = kForward[1], .z = kForward[2]},
                                       .shifted = shiftedIn(world, entity)};
            }
        }
        if (pose2d) {
            if (const auto* pose = static_cast<const physics2d::Pose2D*>(world.getErased(entity, *pose2d))) {
                const bool kTurned = pose->c != 0 || pose->s != 0;
                const audio::Position kAlong{.x = kTurned ? pose->c : 1.0F, .y = kTurned ? pose->s : 0.0F, .z = 0};
                return audio::Listener{
                    .position = {.x = static_cast<float>(pose->x), .y = static_cast<float>(pose->y), .z = 0},
                    .right = kAlong,
                    .forward = kAlong,
                    .shifted = shiftedIn(world, entity)};
            }
        }
        return std::nullopt;
    }

    /// Whether `at` lies in the zone of `entity`, about its pose.
    [[nodiscard]] bool
    inside(const world::World& world, world::EntityHandle entity, const Zone& zone, const audio::Position& at) const {
        if (pose3d) {
            if (const auto* pose = static_cast<const physics3d::Pose3D*>(world.getErased(entity, *pose3d))) {
                const bool kTurned = pose->qx != 0 || pose->qy != 0 || pose->qz != 0 || pose->qw != 0;
                // Into the zone's own frame: turned back by its turn.
                const std::array<float, 4> kBack{-pose->qx, -pose->qy, -pose->qz, kTurned ? pose->qw : 1.0F};
                const std::array<float, 3> kLocal = rotated(kBack,
                                                            {static_cast<float>(at.x - pose->x),
                                                             static_cast<float>(at.y - pose->y),
                                                             static_cast<float>(at.z - pose->z)});
                return std::abs(kLocal[0]) <= zone.halfX && std::abs(kLocal[1]) <= zone.halfY &&
                       std::abs(kLocal[2]) <= zone.halfZ;
            }
        }
        if (pose2d) {
            if (const auto* pose = static_cast<const physics2d::Pose2D*>(world.getErased(entity, *pose2d))) {
                const bool kTurned = pose->c != 0 || pose->s != 0;
                const float kC = kTurned ? pose->c : 1.0F;
                const float kS = kTurned ? pose->s : 0.0F;
                const auto kX = static_cast<float>(at.x - pose->x);
                const auto kY = static_cast<float>(at.y - pose->y);
                return std::abs((kC * kX) + (kS * kY)) <= zone.halfX && std::abs((kC * kY) - (kS * kX)) <= zone.halfY;
            }
        }
        // A zone without a pose is the whole World.
        return true;
    }

    [[nodiscard]] const std::string* snapshotNamed(std::uint64_t id) const noexcept {
        const auto kFound =
            std::ranges::find(settings.snapshotNames, id, &std::pair<std::uint64_t, std::string>::first);
        return kFound == settings.snapshotNames.end() ? nullptr : &kFound->second;
    }

    /// Brings in the snapshot of the zone the listener at `heard` is in, of
    /// the highest priority and, of those alike, the least entity; and takes
    /// out the one it was in before.
    void hearZones(world::World& world, const std::optional<audio::Listener>& heard) {
        if (!zones || settings.snapshots == nullptr) {
            return;
        }
        struct Chosen {
            std::int32_t priority = 0;
            world::EntityHandle entity;
            std::uint64_t snapshot = 0;
            float fade = 0;
        };
        std::optional<Chosen> chosen;
        if (heard) {
            zones->forEachChunk(world, [&](const world::ColumnChunk& chunk) {
                for (std::size_t row = 0; row < chunk.entities.size(); ++row) {
                    Zone zone;
                    std::memcpy(&zone, chunk.columns[0] + (row * sizeof(Zone)), sizeof zone);
                    const world::EntityHandle kEntity = chunk.entities[row];
                    if (!inside(world, kEntity, zone, heard->position)) {
                        continue;
                    }
                    if (zone.snapshot != 0 && snapshotNamed(zone.snapshot) == nullptr) {
                        ++statistics.unknownZoneSnapshots;
                        continue;
                    }
                    if (!chosen || zone.priority > chosen->priority ||
                        (zone.priority == chosen->priority && kEntity < chosen->entity)) {
                        const bool kFade = std::isfinite(zone.fade) && zone.fade > 0;
                        chosen = Chosen{.priority = zone.priority,
                                        .entity = kEntity,
                                        .snapshot = zone.snapshot,
                                        .fade = kFade ? zone.fade : 0.0F};
                    }
                }
            });
        }
        const std::uint64_t kWanted = chosen ? chosen->snapshot : 0;
        if (kWanted != zoned) {
            ++statistics.zoneChanges;
            // Each zone's snapshot goes out over its own fade and the next
            // comes in over its.
            if (const std::string* kOut = snapshotNamed(zoned)) {
                static_cast<void>(settings.snapshots->release(*kOut, zonedFade));
            }
            if (const std::string* kIn = snapshotNamed(kWanted)) {
                static_cast<void>(settings.snapshots->activate(*kIn, chosen->fade));
            }
            zoned = kWanted;
        }
        if (chosen) {
            zonedFade = chosen->fade;
        }
    }

    /// What `entity` is attached to, null for nothing.
    [[nodiscard]] world::EntityHandle carrierOf(const world::World& world, world::EntityHandle entity) const {
        if (attach3d) {
            if (const void* const kAttach = world.getErased(entity, *attach3d); kAttach != nullptr) {
                return static_cast<const physics3d::Attach3D*>(kAttach)->parent;
            }
        }
        if (attach2d) {
            if (const void* const kAttach = world.getErased(entity, *attach2d); kAttach != nullptr) {
                return static_cast<const physics2d::Attach2D*>(kAttach)->parent;
            }
        }
        return {};
    }

    /// Gives each control with a source what the World says: the listener's own, or of
    /// what it rides, or of the one entity there is with that component.
    void hearControls(world::World& world, world::EntityHandle hears) {
        if (settings.controls == nullptr) {
            return;
        }
        for (std::size_t index = 0; index < sources.size(); ++index) {
            Source& source = sources[index];
            const ControlField& kField = settings.controlFields[index];
            const void* said = nullptr;
            std::size_t holders = 0;
            if (source.holders.has_value()) {
                world::EntityHandle at = hears;
                for (int step = 0; step < kLongestRide && said == nullptr && !at.isNull() && world.alive(at); ++step) {
                    said = world.getErased(at, source.component);
                    at = carrierOf(world, at);
                }
                if (said == nullptr) {
                    source.holders->forEachChunk(world, [&said, &holders](const world::ColumnChunk& chunk) {
                        holders += chunk.entities.size();
                        said = chunk.entities.empty() ? said : chunk.columns[0];
                    });
                    said = holders == 1 ? said : nullptr;
                }
            }
            statistics.undecidedControls += !source.holders.has_value() || holders > 1 ? 1 : 0;
            settings.controls->follow(
                kField.control,
                said != nullptr
                    ? std::optional{numberAt(static_cast<const std::byte*>(said) + kField.offset, kField.kind)}
                    : std::nullopt);
        }
    }

    void play(Tracked& follow,
              std::size_t sound,
              std::optional<audio::Position> at,
              std::optional<audio::Position> facing,
              const Parameters& given,
              bool continuous) {
        auto instance = sounds->play(sound, at, facing, given, {.waits = continuous});
        if (!instance.has_value()) {
            ++statistics.refused;
            return;
        }
        if (continuous) {
            follow.continuous = *instance;
        } else {
            follow.cued.push_back(*instance);
        }
    }

    void update(world::World& world, float seconds, double shown, const std::optional<HeadPose>& head) {
        // The bound listener, or the one active listener, or none.
        std::optional<audio::Listener> heard;
        world::EntityHandle hears = bound.value_or(world::EntityHandle{});
        std::size_t active = 0;
        if (bound) {
            heard = world.alive(*bound) ? placeOf(world, *bound, head) : std::nullopt;
        } else if (listeners) {
            listeners->forEachChunk(world, [&](const world::ColumnChunk& chunk) {
                const auto* values = reinterpret_cast<const Listener*>(chunk.columns[0]);
                for (std::size_t row = 0; row < chunk.entities.size(); ++row) {
                    if (values[row].active) {
                        ++active;
                        hears = chunk.entities[row];
                        heard = placeOf(world, hears, head).value_or(audio::Listener{});
                    }
                }
            });
        }
        if (active > 1) {
            ++statistics.listenerConflicts;
            heard.reset();
        }
        settle(world, hears, heard, listened);
        sounds->setListener(heard);
        hearZones(world, heard);
        hearControls(world, hears);

        for (auto& [entity, follow] : followed) {
            follow.seen = false;
        }
        std::erase_if(loose, [this](audio::Instance each) {
            return sounds->state(each) == audio::InstanceState::Finished;
        });
        std::vector<std::pair<std::pair<world::EntityHandle, std::size_t>, Emitter>> present;
        for (std::size_t component = 0; component < emitters.size(); ++component) {
            emitters[component].forEachChunk(world, [&](const world::ColumnChunk& chunk) {
                for (std::size_t row = 0; row < chunk.entities.size(); ++row) {
                    Emitter value;
                    std::memcpy(&value, chunk.columns[0] + (row * sizeof(Emitter)), sizeof value);
                    present.emplace_back(std::pair{chunk.entities[row], component}, value);
                }
            });
        }
        for (const auto& [kKey, kEmitter] : present) {
            const world::EntityHandle kEntity = kKey.first;
            const auto [kFound, kNew] = followed.try_emplace(kKey);
            Tracked& follow = kFound->second;
            follow.seen = true;
            follow.despawn = kEmitter.despawn;
            // What the cue counted before it was first seen is history, and
            // it counts whether or not the emitter names a sound yet.
            if (kNew) {
                follow.cues = base::Steps{kEmitter.cue};
            }
            const std::uint32_t kCues = follow.cues.to(kEmitter.cue, shown);
            follow.cues.take(kEmitter.cue, shown);
            // An emitter without a pose sounds where the listener is.
            std::optional<audio::Listener> place = placeOf(world, kEntity);
            settle(world, kEntity, place, follow.stood);
            const std::optional<audio::Listener>& kPlace = place;
            const std::optional<audio::Position> kAt =
                kPlace ? std::optional{kPlace->position} : (heard ? std::optional{heard->position} : std::nullopt);
            const std::optional<audio::Position> kFacing = kPlace ? std::optional{kPlace->forward} : std::nullopt;
            const audio::Position kShifted = kPlace ? kPlace->shifted : audio::Position{};
            // What it was cued to play goes with it, whatever it plays next.
            std::erase_if(follow.cued, [this](audio::Instance each) {
                return sounds->state(each) == audio::InstanceState::Finished;
            });
            for (const audio::Instance kEach : follow.cued) {
                if (kAt) {
                    sounds->move(kEach, *kAt, kFacing, kShifted);
                }
            }
            // Sound nought is none: an emitter that is quiet for now.
            if (kEmitter.sound == 0) {
                continue;
            }
            const auto kSound = soundOf(kEmitter.sound);
            if (!kSound) {
                ++statistics.unknownSounds;
                continue;
            }
            follow.sound = *kSound;
            Parameters given;
            for (const schema::ComponentRuntimeId kEach : parameters) {
                if (const void* const kSaid = world.getErased(kEntity, kEach); kSaid != nullptr) {
                    given = *static_cast<const Parameters*>(kSaid);
                    break;
                }
            }
            if (kCues != 0) {
                if (sounds->declaration(*kSound)->loop) {
                    statistics.loopingCues += kCues;
                } else {
                    for (std::uint32_t cue = 0; cue < std::min(kCues, kMaximumCuesPerUpdate); ++cue) {
                        ++statistics.cues;
                        ++statistics.emitterCues[kKey.second];
                        play(follow, *kSound, kAt, kFacing, given, false);
                    }
                }
            }
            if (follow.continuous && sounds->state(*follow.continuous) == audio::InstanceState::Finished) {
                follow.continuous.reset();
            }
            if (kEmitter.playing && !follow.continuous) {
                play(follow, *kSound, kAt, kFacing, given, true);
                if (follow.continuous) {
                    ++statistics.continuous;
                }
            } else if (!kEmitter.playing && follow.continuous) {
                sounds->stop(*follow.continuous, 0.05F);
                follow.continuous.reset();
            } else if (follow.continuous) {
                if (kAt) {
                    sounds->move(*follow.continuous, *kAt, kFacing, kShifted);
                }
                sounds->give(*follow.continuous, given);
            }
        }

        // What went away goes as its policy says.
        for (auto at = followed.begin(); at != followed.end();) {
            if (at->second.seen) {
                ++at;
                continue;
            }
            if (const auto kContinuous = at->second.continuous) {
                switch (at->second.despawn) {
                case kDetachToCompletion:
                    // It plays to its end; a loop, which has none, fades as
                    // `fade_out` would.
                    if (!sounds->declaration(at->second.sound)->loop) {
                        loose.push_back(*kContinuous);
                        break;
                    }
                    [[fallthrough]];
                case kFadeOut:
                    sounds->stop(*kContinuous, 0.25F);
                    break;
                default:
                    sounds->stop(*kContinuous);
                    break;
                }
            }
            loose.insert(loose.end(), at->second.cued.begin(), at->second.cued.end());
            at = followed.erase(at);
        }
        sounds->update(seconds);
    }

    /// Fades out all it began, and forgets the World it was heard in.
    void leave(float fade) {
        for (const auto& [key, follow] : followed) {
            loose.insert(loose.end(), follow.cued.begin(), follow.cued.end());
            if (follow.continuous) {
                loose.push_back(*follow.continuous);
            }
        }
        for (const audio::Instance kEach : loose) {
            sounds->stop(kEach, fade);
        }
        followed.clear();
        loose.clear();
        bound.reset();
        if (listened) {
            // Whoever listens next did not go there from here.
            listened->entity = world::EntityHandle{};
        }
        if (const std::string* kOut = snapshotNamed(zoned); kOut != nullptr && settings.snapshots != nullptr) {
            static_cast<void>(settings.snapshots->release(*kOut, zonedFade));
        }
        zoned = 0;
    }
};

WorldAudio::WorldAudio(std::unique_ptr<State> state) noexcept : state_(std::move(state)) {
}

WorldAudio::~WorldAudio() = default;

result::Result<std::unique_ptr<WorldAudio>>
WorldAudio::create(const schema::SchemaRegistry& registry, audio::Sounds& sounds, WorldAudioSettings settings) {
    std::vector<schema::ComponentRuntimeId> emitters;
    for (const schema::ComponentTypeId kId : settings.emitters) {
        RAWFRAME_TRY_ASSIGN(const schema::ComponentRuntimeId kEmitter, registry.find(kId));
        if (registry.descriptor(kEmitter).size != sizeof(Emitter)) {
            return refuse(result::ErrorClass::InvalidArgument,
                          WorldAudioError::BadComponents,
                          "an emitter component is not rawframe.sound's size");
        }
        emitters.push_back(kEmitter);
    }
    std::optional<schema::ComponentRuntimeId> listener;
    if (settings.listener) {
        RAWFRAME_TRY_ASSIGN(listener, registry.find(*settings.listener));
    }
    if (emitters.empty() || (listener && registry.descriptor(*listener).size != sizeof(Listener))) {
        return refuse(result::ErrorClass::InvalidArgument,
                      WorldAudioError::BadComponents,
                      "a World is heard through an emitter component, and a listener of rawframe.sound's size");
    }
    if (settings.surface) {
        if (const auto kSurface = registry.find(*settings.surface);
            kSurface && registry.descriptor(*kSurface).size != sizeof(Surface)) {
            return refuse(result::ErrorClass::InvalidArgument,
                          WorldAudioError::BadComponents,
                          "a surface component is not rawframe.sound's size");
        }
    }
    std::optional<schema::ComponentRuntimeId> zone;
    if (settings.zone) {
        if (const auto kZone = registry.find(*settings.zone)) {
            if (registry.descriptor(*kZone).size != sizeof(Zone)) {
                return refuse(result::ErrorClass::InvalidArgument,
                              WorldAudioError::BadComponents,
                              "a zone component is not rawframe.sound's size");
            }
            zone = *kZone;
        }
    }
    std::vector<schema::ComponentRuntimeId> parameters;
    for (const schema::ComponentTypeId kId : settings.parameters) {
        if (const auto kParameters = registry.find(kId)) {
            if (registry.descriptor(*kParameters).size != sizeof(Parameters)) {
                return refuse(result::ErrorClass::InvalidArgument,
                              WorldAudioError::BadComponents,
                              "a parameters component is not rawframe.sound's size");
            }
            parameters.push_back(*kParameters);
        }
    }
    if (settings.materials.size() > audio::kMaximumDeclaredMaterials) {
        return refuse(
            result::ErrorClass::InvalidArgument, WorldAudioError::BadComponents, "more materials than a scene holds");
    }
    for (const auto& [kId, kIndex] : settings.sounds) {
        if (sounds.declaration(kIndex) == nullptr) {
            return refuse(
                result::ErrorClass::InvalidArgument, WorldAudioError::BadComponents, "a sound index the Sounds lack");
        }
    }
    auto state = std::make_unique<State>();
    state->sounds = &sounds;
    state->settings = std::move(settings);
    state->parameters = std::move(parameters);
    state->statistics.emitterCues.assign(emitters.size(), 0);
    for (const schema::ComponentRuntimeId kEmitter : emitters) {
        const std::array<world::ColumnTerm, 1> kEmitters = {world::ColumnTerm{kEmitter, world::Access::Read}};
        RAWFRAME_TRY_ASSIGN(world::ColumnQuery query, world::ColumnQuery::resolve(kEmitters, registry));
        state->emitters.push_back(std::move(query));
    }
    if (listener) {
        const std::array<world::ColumnTerm, 1> kListeners = {world::ColumnTerm{*listener, world::Access::Read}};
        RAWFRAME_TRY_ASSIGN(state->listeners, world::ColumnQuery::resolve(kListeners, registry));
    }
    if (zone) {
        const std::array<world::ColumnTerm, 1> kZones = {world::ColumnTerm{*zone, world::Access::Read}};
        RAWFRAME_TRY_ASSIGN(state->zones, world::ColumnQuery::resolve(kZones, registry));
    }
    for (const ControlField& field : state->settings.controlFields) {
        State::Source& source = state->sources.emplace_back();
        if (const auto kComponent = registry.find(field.component)) {
            source.component = *kComponent;
            const std::array<world::ColumnTerm, 1> kHolders = {world::ColumnTerm{*kComponent, world::Access::Read}};
            RAWFRAME_TRY_ASSIGN(source.holders, world::ColumnQuery::resolve(kHolders, registry));
        }
    }
    if (const auto kAttach = registry.find(physics2d::Attach2D::kComponentTypeId)) {
        state->attach2d = *kAttach;
    }
    if (const auto kAttach = registry.find(physics3d::Attach3D::kComponentTypeId)) {
        state->attach3d = *kAttach;
    }
    if (const auto kPose = registry.find(physics2d::Pose2D::kComponentTypeId)) {
        state->pose2d = *kPose;
    }
    if (const auto kPose = registry.find(physics3d::Pose3D::kComponentTypeId)) {
        state->pose3d = *kPose;
    }
    if (const auto kJumps = registry.find(world::Jumps::kComponentTypeId)) {
        state->jumps = *kJumps;
    }
    return std::unique_ptr<WorldAudio>{new WorldAudio{std::move(state)}};
}

void WorldAudio::bindListener(std::optional<world::EntityHandle> entity) {
    state_->bound = entity;
}

void WorldAudio::setRiders(const world_kest::ShownRiders* riders) noexcept {
    state_->riders = riders;
}

void WorldAudio::update(world::World& world, float seconds, double shown, const std::optional<HeadPose>& head) {
    state_->update(world, seconds, shown, head);
    const audio::SoundsStatistics& kSounds = state_->sounds->statistics();
    state_->statistics.lostForVoice = kSounds.unvoiced;
    state_->statistics.lostWithPriority = kSounds.unvoicedPriority;
    state_->statistics.waitedForVoice = kSounds.waited;
    state_->statistics.yieldedVoice = kSounds.yielded;
    state_->statistics.crowded = kSounds.crowded;
}

void WorldAudio::hearStatics(const world_kest::StaticsView& statics) {
    state_->hearStatics(statics);
}

void WorldAudio::playOnce(const world::World& world, std::uint64_t sound, world::EntityHandle from) {
    const auto kSound = state_->soundOf(sound);
    if (!kSound) {
        ++state_->statistics.unknownSounds;
        return;
    }
    const auto kPlace = world.alive(from) ? state_->placeOf(world, from) : std::nullopt;
    Tracked unfollowed;
    ++state_->statistics.once;
    state_->play(unfollowed,
                 *kSound,
                 kPlace ? std::optional{kPlace->position} : std::nullopt,
                 kPlace ? std::optional{kPlace->forward} : std::nullopt,
                 {},
                 false);
    state_->loose.insert(state_->loose.end(), unfollowed.cued.begin(), unfollowed.cued.end());
}

void WorldAudio::leave(float fade) {
    state_->leave(fade);
}

const WorldAudioStatistics& WorldAudio::statistics() const noexcept {
    return state_->statistics;
}

result::Result<GameAudio> loadGameAudio(const world_kest::GameFiles& game, const kest::Program& program) {
    const world_kest::GameDescription& kDescription = game.description();
    if (!kDescription.audio) {
        return refuse(result::ErrorClass::NotFound, WorldAudioError::NoAudio, "the game declares no mixer");
    }
    GameAudio loaded;
    std::optional<schema::ComponentTypeId> listener;
    // One named `Listener` alone is the engine's only where no other is: it may
    // be a type of the game's own.
    std::optional<schema::ComponentTypeId> shortListener;
    const auto kOne = [](std::optional<schema::ComponentTypeId>& slot,
                         schema::ComponentTypeId id,
                         std::string_view why) -> result::Status {
        if (slot.has_value()) {
            return refuse(result::ErrorClass::InvalidArgument, WorldAudioError::BadComponents, why);
        }
        slot = id;
        return {};
    };
    for (const world_kest::GameComponent& component : kDescription.components) {
        if (world_kest::ofEngineType(component, "rawframe.sound.Emitter")) {
            loaded.emitters.push_back(component.id);
        } else if (component.kestType == "rawframe.sound.Listener") {
            RAWFRAME_TRY(kOne(listener, component.id, "a game declares its listeners as one component"));
        } else if (world_kest::ofEngineType(component, "rawframe.sound.Listener")) {
            shortListener = component.id;
        } else if (component.kestType == "rawframe.sound.Surface") {
            // This and the next two by their full names only: a navigating
            // game's ground surfaces are a Surface too, and a game may well
            // have a Zone or Parameters of its own.
            RAWFRAME_TRY(kOne(loaded.surface, component.id, "a game declares its sound surfaces as one component"));
        } else if (component.kestType == "rawframe.sound.Zone") {
            RAWFRAME_TRY(kOne(loaded.zone, component.id, "a game declares its sound zones as one component"));
        } else if (component.kestType == "rawframe.sound.Parameters") {
            loaded.parameters.push_back(component.id);
        }
    }
    if (!listener.has_value()) {
        listener = shortListener;
    }
    if (loaded.emitters.empty()) {
        return refuse(result::ErrorClass::InvalidArgument,
                      WorldAudioError::BadComponents,
                      "a game with a mixer declares an emitter component");
    }
    if (!world_kest::laidOutAs(program,
                               "rawframe.sound.Emitter",
                               sizeof(Emitter),
                               {{"sound", offsetof(Emitter, sound)},
                                {"cue", offsetof(Emitter, cue)},
                                {"playing", offsetof(Emitter, playing)},
                                {"despawn", offsetof(Emitter, despawn)}}) ||
        (listener &&
         !world_kest::laidOutAs(
             program, "rawframe.sound.Listener", sizeof(Listener), {{"active", offsetof(Listener, active)}})) ||
        (loaded.surface &&
         !world_kest::laidOutAs(
             program, "rawframe.sound.Surface", sizeof(Surface), {{"material", offsetof(Surface, material)}})) ||
        (loaded.zone && !world_kest::laidOutAs(program,
                                               "rawframe.sound.Zone",
                                               sizeof(Zone),
                                               {{"snapshot", offsetof(Zone, snapshot)},
                                                {"halfX", offsetof(Zone, halfX)},
                                                {"halfY", offsetof(Zone, halfY)},
                                                {"halfZ", offsetof(Zone, halfZ)},
                                                {"fade", offsetof(Zone, fade)},
                                                {"priority", offsetof(Zone, priority)}})) ||
        (!loaded.parameters.empty() &&
         !world_kest::laidOutAs(program,
                                "rawframe.sound.Parameters",
                                sizeof(Parameters),
                                {{"given", offsetof(Parameters, given)},
                                 {"first", offsetof(Parameters, values)},
                                 {"second", offsetof(Parameters, values) + sizeof(float)},
                                 {"third", offsetof(Parameters, values) + (2 * sizeof(float))},
                                 {"fourth", offsetof(Parameters, values) + (3 * sizeof(float))}}))) {
        return refuse(result::ErrorClass::InvalidArgument,
                      WorldAudioError::BadComponents,
                      "the program lays out rawframe.sound's types otherwise than this engine reads them");
    }
    loaded.listener = listener;
    RAWFRAME_TRY_ASSIGN(const std::string_view kMixer, game.document(kDescription.audio->mixer));
    auto layout = audio::readLayout(kMixer);
    if (!layout.has_value()) {
        return std::unexpected<result::Error>{std::move(layout).error().withContext("name", kDescription.audio->mixer)};
    }
    loaded.layout = std::move(*layout);
    for (std::size_t index = 0; index < loaded.layout.controls.size(); ++index) {
        const std::optional<audio::ControlSource>& kSource = loaded.layout.controls[index].source;
        if (!kSource.has_value()) {
            continue;
        }
        const auto kComponent = std::ranges::find(
            kDescription.components, schema::ComponentTypeId{kSource->component}, &world_kest::GameComponent::id);
        std::optional<kest::Field> read;
        if (kComponent != kDescription.components.end()) {
            RAWFRAME_TRY_ASSIGN(const kest::TypeLayout kLaidOut,
                                world_kest::componentLayout(kDescription, program, *kComponent));
            const auto kField = std::ranges::find(kLaidOut.fields, kSource->field, &kest::Field::name);
            if (kField != kLaidOut.fields.end() && isNumber(kField->kind)) {
                read = *kField;
            }
        }
        if (!read.has_value()) {
            return std::unexpected<result::Error>{
                refuse(result::ErrorClass::InvalidArgument,
                       WorldAudioError::BadComponents,
                       "a control's source is a number of a component the game declares")
                    .error()
                    .withContext("name", kDescription.audio->mixer)
                    .withContext("control", loaded.layout.controls[index].name)
                    .withContext("field", kSource->field)};
        }
        loaded.controlFields.push_back(
            ControlField{.control = index, .component = kComponent->id, .offset = read->offset, .kind = read->kind});
    }
    for (const world_kest::GameSound& sound : kDescription.audio->sounds) {
        RAWFRAME_TRY_ASSIGN(const std::string_view kDeclared, game.document(sound.path));
        auto declaration = audio::readSound(kDeclared, loaded.layout);
        if (!declaration.has_value()) {
            return std::unexpected<result::Error>{std::move(declaration).error().withContext("name", sound.path)};
        }
        loaded.sounds.emplace_back(sound.id, std::move(*declaration));
    }
    if (!kDescription.audio->acoustics.empty()) {
        RAWFRAME_TRY_ASSIGN(const std::string_view kAcoustics, game.document(kDescription.audio->acoustics));
        auto materials = audio::readAcoustics(kAcoustics);
        if (!materials.has_value()) {
            return std::unexpected<result::Error>{
                std::move(materials).error().withContext("name", kDescription.audio->acoustics)};
        }
        loaded.materials = std::move(*materials);
    }
    if (!kDescription.audio->music.empty()) {
        RAWFRAME_TRY_ASSIGN(const std::string_view kMusic, game.document(kDescription.audio->music));
        auto music = audio::readMusic(kMusic);
        if (!music.has_value()) {
            return std::unexpected<result::Error>{
                std::move(music).error().withContext("name", kDescription.audio->music)};
        }
        for (const audio::MusicClip& clip : music->clips) {
            for (const audio::MusicStem& stem : clip.stems) {
                const auto kSound = std::ranges::find(
                    loaded.sounds, stem.sound, &std::pair<std::uint64_t, audio::SoundDeclaration>::first);
                const std::string_view kWhy = kSound == loaded.sounds.end()
                                                  ? "a music stem names a sound the game does not declare"
                                                  : audio::whyNoStem(kSound->second);
                if (!kWhy.empty()) {
                    return refuse(result::ErrorClass::InvalidArgument, WorldAudioError::BadComponents, kWhy);
                }
            }
        }
        loaded.music = std::move(*music);
    }
    return loaded;
}

} // namespace rawframe::world_audio
