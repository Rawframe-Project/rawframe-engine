#include "playback.h"

#include "effect.h"
#include "seeds.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <set>
#include <utility>

namespace rawframe::particles {

namespace {

constexpr double kTicksPerSecond = MVFX_TICKS_PER_SECOND;

/// The farthest from the World's origin Maul VFX places an instance.
constexpr double kFarthest = 4503599627370496.0;

/// The instances of an effect started over again and again that live out
/// their particles' lives at once.
constexpr std::size_t kMostStages = 4;

/// The frames an effect no one sees takes in one step.
constexpr std::int32_t kUnseenInterval = 4;

/// The seconds a step takes an effect that starts having played a while.
constexpr double kWarmingStep = 1.0 / 16;

/// The seconds effects warm up in one frame, times the particles they may
/// hold: as much as one document may ask for alone.
constexpr double kWarmedInAFrame = 65536;

/// How far away an effect that plays counts as, of how far it is: another
/// takes its place only once it is this much nearer, so two at the border of
/// a limit do not stop and start each other as the eye moves.
constexpr float kPlayingCounts = 0.9F;

/// A pose's turn; none where it is all noughts, as a pose not given one is.
std::array<float, 4> turnOf(const VfxInstance& instance) noexcept {
    const bool kNone = std::ranges::all_of(instance.rotation, [](float part) {
        return part == 0;
    });
    return kNone ? std::array<float, 4>{0, 0, 0, 1} : instance.rotation;
}

/// Whether an effect ends by itself: every emitter that is not born of
/// another has a last loop.
bool ends(const vfx::Vfx& effect) noexcept {
    return std::ranges::all_of(effect.emitters, [](const vfx::Emitter& emitter) {
        return emitter.from.has_value() || emitter.loops > 0;
    });
}

/// Whether a pose is one its effect can be placed at.
bool sound(const VfxInstance& instance) noexcept {
    double size = 0;
    for (const float kPart : turnOf(instance)) {
        size += double{kPart} * kPart;
    }
    return std::abs(size - 1) < 1e-3 && std::ranges::all_of(
                                            instance.position,
                                            [](double value) {
                                                return std::abs(value) <= kFarthest;
                                            });
}

} // namespace

Particles::Playback::Playback(Documents documents) noexcept : documents_(std::move(documents)) {
}

Particles::Playback::~Playback() {
    mvfxDestroyContext(context_);
}

bool Particles::Playback::open(const Limits& limits) {
    if (context_ != nullptr) {
        return true;
    }
    mvfxContextDef def = mvfxDefaultContextDef();
    def.limits.effects = 65536;
    def.limits.instances = 65536;
    def.limits.layouts = 1;
    def.limits.particles = std::max<std::int64_t>(limits.maximumParticles, 1);
    if (mvfxCreateContext(&def, &context_) != mvfx_success) {
        context_ = nullptr;
        return false;
    }
    const auto kField = [](mvfxRecordField field, mvfxFormat format, std::int32_t components, std::size_t offset) {
        return mvfxLayoutField{.field = field,
                               .format = format,
                               .components = static_cast<std::uint8_t>(components),
                               .custom = 0,
                               .srgb = false,
                               .offset = static_cast<std::uint32_t>(offset)};
    };
    const std::array<mvfxLayoutField, 6> kFields = {
        kField(mvfx_recordPosition, mvfx_formatFloat32, 3, offsetof(ParticleRecord, place)),
        kField(mvfx_recordSize, mvfx_formatFloat32, 1, offsetof(ParticleRecord, size)),
        kField(mvfx_recordColor, mvfx_formatFloat32, 4, offsetof(ParticleRecord, color)),
        kField(mvfx_recordVelocity, mvfx_formatFloat32, 3, offsetof(ParticleRecord, velocity)),
        kField(mvfx_recordAge, mvfx_formatFloat32, 1, offsetof(ParticleRecord, through)),
        kField(mvfx_recordFrame, mvfx_formatUint32, 1, offsetof(ParticleRecord, cell))};
    mvfxLayoutDef layout = mvfxDefaultLayoutDef();
    layout.fields = kFields.data();
    layout.fieldCount = static_cast<std::int32_t>(kFields.size());
    layout.stride = sizeof(ParticleRecord);
    if (mvfxCreateLayout(context_, &layout, &layout_) != mvfx_success) {
        mvfxDestroyContext(context_);
        context_ = nullptr;
        return false;
    }
    return true;
}

Particles::Playback::Document Particles::Playback::documentOf(std::uint64_t id) const {
    const auto kFound = documents_.find(id);
    return kFound != documents_.end() ? kFound->second : nullptr;
}

Particles::Playback::Effects::iterator Particles::Playback::effectOf(const Document& document, bool sorted) {
    const auto [kAt, kNew] = effects_.try_emplace(EffectKey{document, sorted});
    if (kNew) {
        mvfxEffectRefusal refusal{};
        kAt->second.made = createEffect(context_, *document, sorted, kAt->second.id, refusal) == mvfx_success;
        for (const vfx::Emitter& kEmitter : document->emitters) {
            kAt->second.capacity += kEmitter.capacity;
        }
    }
    return kAt;
}

void Particles::Playback::end(const Stage& stage) {
    static_cast<void>(mvfxDestroyInstance(context_, stage.instance));
    --stage.effect->second.players;
}

void Particles::Playback::end(Player& player) {
    for (const Stage& kStage : player.stages) {
        end(kStage);
    }
    player.stages.clear();
}

void Particles::Playback::giveParameters(mvfxInstanceId playing, const VfxInstance& instance, const vfx::Vfx& effect) {
    const std::array<float, 4>& kValues = instance.player.values;
    for (std::size_t at = 0; at < std::min(kValues.size(), effect.parameters.size()); ++at) {
        // What the entity does not give is the document's own.
        const float kGiven = at < instance.player.given ? kValues.at(at) : effect.parameters[at].value;
        const std::array<float, 4> kValue = {kGiven, 0, 0, 0};
        if (std::isfinite(kGiven)) {
            static_cast<void>(
                mvfxInstance_SetParameter(context_, playing, static_cast<std::int32_t>(at), kValue.data()));
        }
    }
}

void Particles::Playback::start(Player& player, const VfxInstance& instance, const Document& document, bool sorted) {
    const Effects::iterator kEffect = effectOf(document, sorted);
    if (!kEffect->second.made) {
        return;
    }
    mvfxInstanceDef def = mvfxDefaultInstanceDef();
    def.effect = kEffect->second.id;
    std::ranges::copy(instance.position, def.origin);
    std::ranges::copy(turnOf(instance), def.rotation);
    // Each time it starts it draws numbers of its own.
    const std::uint32_t kSeed =
        instance.player.seed != 0 ? instance.player.seed : seedOf(instance.entity, instance.component);
    def.seed = std::max(hashed(kSeed + player.started), 1U);
    def.offscreen = mvfx_offscreenThrottle;
    def.offscreenInterval = kUnseenInterval;
    mvfxInstanceId made{};
    if (mvfxCreateInstance(context_, &def, &made) != mvfx_success) {
        return;
    }
    // As if it had played a while already.
    if (document->warmup > 0) {
        double left = document->warmup;
        const auto kSteps = static_cast<std::int32_t>(std::ceil(left / kWarmingStep)) + 1;
        giveParameters(made, instance, *document);
        static_cast<void>(mvfxInstance_Prewarm(context_, made, left, kWarmingStep, kSteps, &left));
    }
    ++player.started;
    ++kEffect->second.players;
    player.stages.push_back(Stage{.instance = made, .effect = kEffect});
    player.playing = true;
}

std::uint32_t Particles::Playback::Player::holds() const {
    std::uint32_t all = 0;
    for (const Stage& kStage : stages) {
        all += kStage.effect->second.capacity;
    }
    return all;
}

std::vector<Particles::Playback::Kept> Particles::Playback::choose(Frame& frame,
                                                                   std::span<const VfxInstance> effects,
                                                                   const Viewer& viewer,
                                                                   const Limits& limits) {
    std::vector<Kept> kept;
    for (const VfxInstance& kInstance : effects) {
        const auto kKnown = players_.find(Key{kInstance.entity, kInstance.component});
        Player* const kPlayer = kKnown != players_.end() ? &kKnown->second : nullptr;
        const Document kDocument = documentOf(kInstance.player.vfx);
        const bool kSound = sound(kInstance);
        // One whose pose is not sound for a while plays on where it was.
        const bool kPlayable = kDocument != nullptr && (kSound || kPlayer != nullptr);
        if (!kPlayable) {
            frame.emittersLeftOut += kInstance.player.vfx != 0 ? 1 : 0;
            if (kPlayer == nullptr) {
                continue;
            }
        }
        Kept each{.instance = &kInstance,
                  .position = kSound ? kInstance.position : kPlayer->position,
                  .rotation = kSound ? turnOf(kInstance) : kPlayer->rotation,
                  .player = kPlayer,
                  .document = kDocument};
        each.distance = static_cast<float>(std::hypot(
            each.position[0] - viewer.eye[0], each.position[1] - viewer.eye[1], each.position[2] - viewer.eye[2]));
        if (kPlayer != nullptr) {
            // One that played through does not again until it is told to.
            if (!kInstance.player.playing || kPlayer->restarts != kInstance.player.restarts ||
                kPlayer->spent != kDocument) {
                kPlayer->spent = nullptr;
            }
            each.distance *= kPlayer->playing ? kPlayingCounts : 1;
        }
        each.wanted = kPlayable && kInstance.player.playing && (kPlayer == nullptr || kPlayer->spent == nullptr);
        if (each.wanted) {
            each.capacity = effectOf(kDocument, viewer.forward.has_value())->second.capacity;
        }
        kept.push_back(std::move(each));
    }
    // Those behind the eye count too: an effect does not start over as the
    // eye turns round.
    std::ranges::stable_sort(kept, {}, &Kept::distance);
    std::uint32_t room = limits.maximumParticles;
    std::size_t count = 0;
    for (Kept& each : kept) {
        each.planned = each.wanted && count < limits.maximumEffects && each.capacity <= room;
        if (each.planned) {
            ++count;
            room -= each.capacity;
        }
    }
    return kept;
}

std::vector<Particles::Playback::Kept> Particles::Playback::keep(Frame& frame,
                                                                 std::span<const VfxInstance> effects,
                                                                 const Viewer& viewer,
                                                                 const Limits& limits,
                                                                 double elapsed,
                                                                 std::uint32_t& room) {
    std::vector<Kept> kept = choose(frame, effects, viewer, limits);
    // What no longer plays stops, and what it left in the air keeps its room
    // until it is gone.
    for (Kept& each : kept) {
        if (each.player == nullptr) {
            continue;
        }
        Player& player = *each.player;
        if (player.playing) {
            const Document kPlayed = player.stages.back().effect->first.first;
            const bool kOther = kPlayed != each.document;
            const bool kAgain = player.restarts != each.instance->player.restarts;
            const bool kThrough = mvfxInstance_IsFinished(context_, player.stages.back().instance);
            // One a limit stops halfway does not start anew where it would
            // have ended by now.
            if (!kOther && !kAgain && (kThrough || (each.wanted && !each.planned && ends(*kPlayed)))) {
                player.spent = kPlayed;
                each.wanted = false;
                each.planned = false;
            }
            if (!each.planned || kOther || kAgain) {
                static_cast<void>(mvfxInstance_Stop(context_, player.stages.back().instance, mvfx_stopEmitting));
                player.playing = false;
            }
        }
        player.restarts = each.instance->player.restarts;
        std::erase_if(player.stages, [&](const Stage& stage) {
            const bool kDone = !(player.playing && &stage == &player.stages.back()) &&
                               mvfxInstance_IsFinished(context_, stage.instance);
            if (kDone) {
                end(stage);
            }
            return kDone;
        });
        room -= std::min(room, player.holds());
    }
    // Those that start, nearest first, each once there is room for all it
    // may hold; what waits keeps its room from what comes after it. What
    // warms up past what a frame may waits for the next.
    std::set<Key> present;
    std::vector<Kept> made;
    bool waiting = false;
    double warmed = 0;
    for (Kept& each : kept) {
        const VfxInstance& kInstance = *each.instance;
        const Key kKey{kInstance.entity, kInstance.component};
        if (each.planned && (each.player == nullptr || !each.player->playing)) {
            waiting = waiting || each.capacity > room;
            room -= std::min(room, each.capacity);
            if (each.player == nullptr) {
                each.player = &players_[kKey];
                each.player->restarts = kInstance.player.restarts;
            }
            if (each.player->stages.empty()) {
                each.player->position = each.position;
            }
            const double kWarms = double{each.document->warmup} * each.capacity;
            const bool kPastTheFrame = warmed > 0 && warmed + kWarms > kWarmedInAFrame;
            if (!waiting && !kPastTheFrame && each.player->stages.size() < kMostStages) {
                warmed += kWarms;
                start(*each.player, kInstance, each.document, viewer.forward.has_value());
            }
        }
        if (each.player == nullptr) {
            // Nothing to play is nothing left out.
            frame.emittersLeftOut += each.wanted ? 1 : 0;
            continue;
        }
        Player& player = *each.player;
        frame.emittersLeftOut += each.wanted && !player.playing ? 1 : 0;
        player.rotation = each.rotation;
        // One that waits, or played through, is remembered.
        present.insert(kKey);
        if (player.stages.empty()) {
            player.position = each.position;
            continue;
        }
        const double kWay = std::hypot(each.position[0] - player.position[0],
                                       each.position[1] - player.position[1],
                                       each.position[2] - player.position[2]);
        each.jumped = elapsed > 0 && kWay / elapsed > limits.maximumInheritedSpeed;
        made.push_back(each);
    }
    for (auto each = players_.begin(); each != players_.end();) {
        if (present.contains(each->first)) {
            ++each;
            continue;
        }
        end(each->second);
        each = players_.erase(each);
    }
    // An effect of a document no one plays or names any more goes.
    std::erase_if(effects_, [this](const Effects::value_type& effect) {
        const bool kNamed = std::ranges::any_of(documents_, [&effect](const Documents::value_type& document) {
            return document.second == effect.first.first;
        });
        if (effect.second.players > 0 || kNamed) {
            return false;
        }
        if (effect.second.made) {
            static_cast<void>(mvfxDestroyEffect(context_, effect.second.id));
        }
        return true;
    });
    return made;
}

void Particles::Playback::step(std::span<const Kept> kept, const Viewer& viewer, double through, std::int64_t ticks) {
    // One wind for them all, as it is at the nearest.
    if (viewer.wind) {
        const std::array<float, 3> kWind = viewer.wind(kept.front().position);
        if (std::ranges::all_of(kWind, [](float value) {
                return std::isfinite(value);
            })) {
            static_cast<void>(mvfxContext_SetWind(context_, kWind.data()));
        }
    }
    for (const Kept& kKept : kept) {
        std::array<double, 3> at = kKept.position;
        if (!kKept.jumped) {
            for (std::size_t axis = 0; axis < 3; ++axis) {
                at.at(axis) = std::lerp(kKept.player->position.at(axis), at.at(axis), through);
            }
        }
        const mvfxInstanceId kPlaying = kKept.player->stages.back().instance;
        static_cast<void>(
            mvfxInstance_SetTransform(context_, kPlaying, at.data(), kKept.rotation.data(), 1, kKept.jumped));
    }
    static_cast<void>(mvfxContext_StepTicks(context_, ticks));
}

void Particles::Playback::draw(Frame& frame,
                               std::vector<Placed>& drawn,
                               std::span<const Kept> kept,
                               const Viewer& viewer,
                               const std::map<std::uint64_t, std::uint32_t>& materials) {
    mvfxView view{};
    std::ranges::copy(viewer.eye, view.origin);
    std::ranges::copy(viewer.eye, view.eye);
    const Vector kForward = viewer.forward.value_or(Vector{0, 0, -1});
    std::ranges::copy(kForward, view.forward);
    // Any way across will do: no particle is expanded here.
    view.up[std::abs(kForward[1]) < std::abs(kForward[0]) ? 1 : 0] = 1;
    for (const Kept& kKept : kept) {
        for (const Stage& kStage : kKept.player->stages) {
            const vfx::Vfx& kEffect = *kStage.effect->first.first;
            bool shown = false;
            for (std::size_t at = 0; at < kEffect.emitters.size(); ++at) {
                const auto kPlace = static_cast<std::int32_t>(at);
                mvfxBounds bounds{};
                mvfxEmitterStats stats{};
                if (mvfxInstance_GetBounds(context_, kStage.instance, kPlace, &bounds) != mvfx_success ||
                    bounds.empty ||
                    mvfxInstance_GetEmitterStats(context_, kStage.instance, kPlace, &stats) != mvfx_success ||
                    stats.live <= 0) {
                    continue;
                }
                Vector middle{};
                std::array<double, 3> half{};
                for (std::size_t axis = 0; axis < 3; ++axis) {
                    middle.at(axis) =
                        static_cast<float>(((bounds.min[axis] + bounds.max[axis]) / 2) - viewer.eye.at(axis));
                    half.at(axis) = (bounds.max[axis] - bounds.min[axis]) / 2;
                }
                if (!viewer.sees(middle, static_cast<float>(std::hypot(half[0], half[1], half[2])))) {
                    continue;
                }
                shown = true;
                const vfx::Emitter& kEmitter = kEffect.emitters[at];
                const std::size_t kFirst = frame.records.size();
                const auto kCount = static_cast<std::size_t>(stats.live);
                frame.records.resize(kFirst + kCount);
                scratch_.resize(std::max(scratch_.size(), std::size_t{kEmitter.capacity} * 4));
                std::int64_t written = 0;
                if (mvfxInstance_WriteParticles(context_,
                                                kStage.instance,
                                                kPlace,
                                                layout_,
                                                &view,
                                                scratch_.data(),
                                                static_cast<std::int64_t>(scratch_.size() * sizeof(std::uint32_t)),
                                                frame.records.data() + kFirst,
                                                static_cast<std::int64_t>(kCount),
                                                &written) != mvfx_success) {
                    frame.records.resize(kFirst);
                    continue;
                }
                const auto kMaterial = materials.find(kEmitter.material);
                drawn.push_back(Placed{.distance = std::hypot(middle[0], middle[1], middle[2]),
                                       .draw = {.material = kMaterial != materials.end() ? kMaterial->second : 0,
                                                .first = static_cast<std::uint32_t>(kFirst),
                                                .count = static_cast<std::uint32_t>(kCount),
                                                .columns = kEmitter.columns,
                                                .rows = kEmitter.rows,
                                                .streak = std::min(kEmitter.streak, kEmitter.lifetime.maximum),
                                                .lifetime = kEmitter.lifetime.minimum,
                                                .acceleration = kEmitter.gravity,
                                                .drag = kEmitter.drag}});
            }
            // One that has nothing in the air yet is stepped every frame, so
            // what it starts with is not late.
            mvfxBounds all{};
            const bool kEmpty =
                mvfxInstance_GetBounds(context_, kStage.instance, -1, &all) != mvfx_success || all.empty;
            static_cast<void>(mvfxInstance_SetVisible(context_, kStage.instance, shown || kEmpty));
        }
    }
}

std::uint32_t Particles::Playback::update(Frame& frame,
                                          std::vector<Placed>& drawn,
                                          std::span<const VfxInstance> effects,
                                          const Viewer& viewer,
                                          const std::map<std::uint64_t, std::uint32_t>& materials,
                                          const Limits& limits,
                                          std::uint32_t flying,
                                          double clock,
                                          double elapsed) {
    std::uint32_t room = limits.maximumParticles;
    const auto kNow = static_cast<std::int64_t>(std::llround(clock * kTicksPerSecond));
    const std::int64_t kFrame = std::max<std::int64_t>(kNow - ticks_, 0);
    ticks_ = kNow;
    if (effects.empty() && players_.empty()) {
        return room;
    }
    if (!open(limits)) {
        frame.emittersLeftOut += effects.size();
        return room;
    }
    room -= std::min(room, flying);
    const std::vector<Kept> kKept = keep(frame, effects, viewer, limits, elapsed, room);
    // What the emitters have in the air is theirs.
    room += std::min(flying, limits.maximumParticles);
    if (kKept.empty()) {
        return room;
    }
    for (const Kept& kEach : kKept) {
        // The values are for the document the entity names, not for one that
        // only lives out.
        const Stage& kStage = kEach.player->stages.back();
        if (kStage.effect->first.first == kEach.document) {
            giveParameters(kStage.instance, *kEach.instance, *kEach.document);
        }
    }
    // A longer frame than its particles are ever drawn for shows this much.
    const auto kMost = static_cast<std::int64_t>((2 * double{limits.maximumParticleLifetime} + 1) * kTicksPerSecond);
    const std::int64_t kTicks = std::min(kFrame, kMost);
    constexpr auto kLongest = static_cast<std::int64_t>(MVFX_MAX_STEP_SECONDS * kTicksPerSecond);
    for (std::int64_t done = 0; done < kTicks;) {
        const std::int64_t kStep = std::min(kTicks - done, kLongest);
        done += kStep;
        step(kKept, viewer, static_cast<double>(done) / static_cast<double>(kTicks), kStep);
    }
    if (kTicks > 0) {
        for (const Kept& kEach : kKept) {
            kEach.player->position = kEach.position;
        }
    }
    draw(frame, drawn, kKept, viewer, materials);
    return room;
}

} // namespace rawframe::particles
