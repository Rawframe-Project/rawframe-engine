#include "playback.h"

#include "effect.h"
#include "rawframe/base/pcg.h"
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

/// The cubes of its own the smaller billows of what the air eats go on by in
/// a second, over the great ones: a tear opens and closes, and is not only
/// carried along.
constexpr double kBillowsGo = 0.05;

/// The cubes of the billows' noise after which it is all the same again: its
/// smaller ones are asked one and a half times as finely.
constexpr double kBillowsRepeat = 2;

/// How large the cube of the billows' noise is, in its largest billows.
constexpr double kBillowsAcross = 4;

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

/// The seconds a frame is played for at the most: past twice the longest life
/// every particle is one born since.
double mostSeconds(const Limits& limits) noexcept {
    return (2 * double{limits.maximumParticleLifetime}) + 1;
}

} // namespace

Particles::Playback::Playback(Documents documents) noexcept : documents_(std::move(documents)) {
}

Particles::Playback::~Playback() {
    mvfxDestroyContext(context_);
}

void moveEye(Frame& frame, const std::array<double, 3>& offset) noexcept {
    const auto kMove = [&offset](auto& place) {
        for (std::size_t axis = 0; axis < 3; ++axis) {
            place.at(axis) = static_cast<float>(double{place.at(axis)} - offset.at(axis));
        }
    };
    for (ParticleRecord& record : frame.records) {
        kMove(record.place);
    }
    for (RibbonPoint& point : frame.ribbonPoints) {
        kMove(point.place);
    }
    for (BodyShadow& shadow : frame.shadows) {
        kMove(shadow.corner);
    }
    for (std::vector<EmitterDraw>* const kList : {&frame.emitters, &frame.unseen}) {
        for (EmitterDraw& emitter : *kList) {
            kMove(emitter.sun.middle);
        }
    }
    for (EmitterDraw& emitter : frame.emitters) {
        for (std::size_t axis = 0; emitter.wear.has_value() && axis < 3; ++axis) {
            const double kCubes = double{emitter.wear->eye.at(axis)} + (offset.at(axis) / emitter.wear->across);
            emitter.wear->eye.at(axis) =
                static_cast<float>(kCubes - (std::floor(kCubes / kBillowsRepeat) * kBillowsRepeat));
        }
    }
}

WearDraw Particles::Playback::wearOf(const vfx::Wear& wear, const Player& player, const Viewer& viewer) const {
    const double kAcross = kBillowsAcross * wear.scale;
    WearDraw made{.wear = wear, .across = static_cast<float>(kAcross)};
    // In doubles, and only the rest a float: it is the same far from the
    // World's middle.
    for (std::size_t axis = 0; axis < 3; ++axis) {
        const double kCubes = (viewer.eye.at(axis) - player.carried.at(axis)) / (kAcross * kBillowsRepeat);
        made.eye.at(axis) = static_cast<float>((kCubes - std::floor(kCubes)) * kBillowsRepeat);
    }
    const double kGone = static_cast<double>(ticks_) / kTicksPerSecond * kBillowsGo;
    made.gone = static_cast<float>(kGone - std::floor(kGone));
    return made;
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
    const std::array<mvfxLayoutField, 8> kFields = {
        kField(mvfx_recordPosition, mvfx_formatFloat32, 3, offsetof(ParticleRecord, place)),
        kField(mvfx_recordSize, mvfx_formatFloat32, 1, offsetof(ParticleRecord, size)),
        kField(mvfx_recordColor, mvfx_formatFloat32, 4, offsetof(ParticleRecord, color)),
        kField(mvfx_recordVelocity, mvfx_formatFloat32, 3, offsetof(ParticleRecord, velocity)),
        kField(mvfx_recordAge, mvfx_formatFloat32, 1, offsetof(ParticleRecord, through)),
        kField(mvfx_recordFrame, mvfx_formatUint32, 1, offsetof(ParticleRecord, cell)),
        kField(mvfx_recordAngle, mvfx_formatFloat16, 1, offsetof(ParticleRecord, angle)),
        kField(mvfx_recordCover, mvfx_formatFloat16, 3, offsetof(ParticleRecord, cover))};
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

Seen Particles::Playback::seenOf(const vfx::Vfx& document) const {
    Seen seen{.sorted = viewer_->forward.has_value()};
    if (viewer_->sun.has_value() && viewer_->lit) {
        for (std::size_t at = 0; at < document.emitters.size(); ++at) {
            const auto kMaterial = materials_->find(document.emitters[at].material);
            const Falls kFalls = viewer_->lit(kMaterial != materials_->end() ? kMaterial->second : 0);
            const bool kHaze = kFalls == Falls::Haze || kFalls == Falls::Glow;
            seen.lit |= std::uint64_t{kHaze ? 1U : 0U} << at;
        }
    }
    return seen;
}

Particles::Playback::Effects::iterator Particles::Playback::effectOf(const Document& document) {
    const Seen kSeen = seenOf(*document);
    const auto [kAt, kNew] = effects_.try_emplace(EffectKey{document, kSeen});
    if (kNew) {
        mvfxEffectRefusal refusal{};
        kAt->second.made = createEffect(context_, *document, kSeen, kAt->second.id, refusal) == mvfx_success;
        for (const vfx::Emitter& kEmitter : document->emitters) {
            kAt->second.capacity += kEmitter.capacity;
        }
        for (const Shading kShading : {Shading::Coarse, Shading::Fine}) {
            kAt->second.cells.at(static_cast<std::size_t>(kShading)) = cellsOf(*document, kSeen, kShading);
        }
        kAt->second.reach = reachOf(*document, kSeen);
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
        // A size takes one for each of its axes, a color one for each of its
        // three, and its opacity is left as it is.
        const std::array<float, 4> kValue = {kGiven, kGiven, kGiven, 1};
        // No light is below nought: the value before stays, as it does for
        // one that is no number.
        const bool kDark = kGiven < 0 && std::ranges::contains(effect.emitters, at, &vfx::Emitter::brightnessParameter);
        if (std::isfinite(kGiven) && !kDark) {
            static_cast<void>(
                mvfxInstance_SetParameter(context_, playing, static_cast<std::int32_t>(at), kValue.data()));
        }
    }
}

void Particles::Playback::start(Player& player, const VfxInstance& instance, const Document& document, float fastest) {
    const Effects::iterator kEffect = effectOf(document);
    if (!kEffect->second.made) {
        return;
    }
    mvfxInstanceDef def = mvfxDefaultInstanceDef();
    def.effect = kEffect->second.id;
    // Where it was, that long ago, by how it goes now. One that goes faster than
    // an emitter may has jumped, as a playing one has, and came no way.
    const double kSpeed =
        std::hypot(double{instance.velocity[0]}, double{instance.velocity[1]}, double{instance.velocity[2]});
    const double kWay = kSpeed * document->warmup;
    const bool kGoes = kWay > 0 && kSpeed <= fastest && std::ranges::all_of(instance.position, [kWay](double each) {
                           return std::abs(each) + kWay <= kFarthest;
                       });
    const auto kWas = [&instance, kGoes](double ago) {
        std::array<double, 3> at = instance.position;
        for (std::size_t axis = 0; axis < 3 && kGoes; ++axis) {
            at.at(axis) -= ago * instance.velocity.at(axis);
        }
        return at;
    };
    std::ranges::copy(kWas(document->warmup), def.origin);
    std::ranges::copy(turnOf(instance), def.rotation);
    // Each time it starts it draws numbers of its own.
    const std::uint32_t kSeed =
        instance.player.seed != 0 ? instance.player.seed : seedOf(instance.entity, instance.component);
    def.seed = std::max(base::pcg(kSeed + player.started), 1U);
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
        // A step at a time where it goes, each with the way of its own.
        for (std::int32_t step = 0; step < (kGoes ? kSteps : 1) && left > 0; ++step) {
            if (kGoes) {
                static_cast<void>(mvfxInstance_SetTransform(
                    context_, made, kWas(std::max(left - kWarmingStep, 0.0)).data(), def.rotation, 1, false));
            }
            static_cast<void>(mvfxInstance_Prewarm(context_, made, left, kWarmingStep, kGoes ? 1 : kSteps, &left));
        }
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

std::vector<Particles::Playback::Kept> Particles::Playback::choose(
    Frame& frame, std::span<const VfxInstance> effects, const Viewer& viewer, const Limits& limits, double elapsed) {
    std::vector<Kept> kept;
    for (const VfxInstance& kInstance : effects) {
        const auto kKnown = players_.find(Key{kInstance.entity, kInstance.component});
        Player* const kPlayer = kKnown != players_.end() ? &kKnown->second : nullptr;
        const Document kDocument = documentOf(kInstance.player.vfx);
        const bool kSound = sound(kInstance);
        // One whose pose is not sound for a while plays on where it was.
        const bool kPlayable = kDocument != nullptr && (kSound || kPlayer != nullptr);
        if (!kPlayable) {
            if (kInstance.player.vfx != 0) {
                frame.leaveOut({.entity = kInstance.entity,
                                .component = kInstance.component,
                                .effect = true,
                                .why = LeftOut::Unsound});
            }
            if (kPlayer == nullptr) {
                continue;
            }
        }
        Kept each{.instance = &kInstance,
                  .position = kSound ? kInstance.position : kPlayer->position,
                  .rotation = kSound ? turnOf(kInstance) : kPlayer->rotation,
                  .player = kPlayer,
                  .document = kDocument};
        each.away = std::hypot(
            each.position[0] - viewer.eye[0], each.position[1] - viewer.eye[1], each.position[2] - viewer.eye[2]);
        each.distance = static_cast<float>(each.away);
        if (kPlayer != nullptr) {
            if (rested_) {
                kPlayer->restarts = base::Steps{kInstance.player.restarts};
            }
            // One that played through does not again until it is told to.
            if (!kInstance.player.playing || kPlayer->restarts.to(kInstance.player.restarts, elapsed) > 0 ||
                kPlayer->spent != kDocument) {
                kPlayer->spent = nullptr;
            }
            each.distance *= kPlayer->playing ? kPlayingCounts : 1;
        }
        each.wanted = kPlayable && kInstance.player.playing && (kPlayer == nullptr || kPlayer->spent == nullptr);
        if (each.wanted) {
            each.capacity = effectOf(kDocument)->second.capacity;
        }
        kept.push_back(std::move(each));
    }
    rested_ = false;
    // Those behind the eye count too: an effect does not start over as the
    // eye turns round.
    std::ranges::stable_sort(kept, {}, &Kept::distance);
    std::uint32_t room = limits.maximumParticles;
    std::size_t count = 0;
    for (Kept& each : kept) {
        each.planned = each.wanted && count < limits.maximumEffects && each.capacity <= room;
        each.why = count < limits.maximumEffects ? LeftOut::NoRoom : LeftOut::PastTheLimit;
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
    std::vector<Kept> kept = choose(frame, effects, viewer, limits, elapsed);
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
            const bool kAgain = player.restarts.to(each.instance->player.restarts, elapsed) > 0;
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
        player.restarts.take(each.instance->player.restarts, elapsed);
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
        LeftOut why = each.why;
        if (each.planned && (each.player == nullptr || !each.player->playing)) {
            waiting = waiting || each.capacity > room;
            room -= std::min(room, each.capacity);
            if (each.player == nullptr) {
                each.player = &players_[kKey];
                each.player->restarts = base::Steps{kInstance.player.restarts};
            }
            if (each.player->stages.empty()) {
                each.player->position = each.position;
            }
            const double kWarms = double{each.document->warmup} * each.capacity;
            const bool kPastTheFrame = warmed > 0 && warmed + kWarms > kWarmedInAFrame;
            if (!sound(kInstance)) {
                // One told to begin anew in a frame whose pose is not whole, as a
                // blend over a jump is not, begins with the next that is.
                why = LeftOut::Unsound;
            } else if (!waiting && !kPastTheFrame && each.player->stages.size() < kMostStages) {
                warmed += kWarms;
                start(*each.player, kInstance, each.document, limits.maximumInheritedSpeed);
                why = LeftOut::NotStarted;
            } else {
                why = !waiting && kPastTheFrame ? LeftOut::WarmsLater : LeftOut::WaitsForRoom;
            }
        }
        if (each.player == nullptr) {
            // Nothing to play is nothing left out.
            if (each.wanted) {
                frame.leaveOut(
                    {.entity = kInstance.entity, .component = kInstance.component, .effect = true, .why = why});
            }
            continue;
        }
        Player& player = *each.player;
        if (each.wanted && !player.playing) {
            frame.leaveOut({.entity = kInstance.entity, .component = kInstance.component, .effect = true, .why = why});
        }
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
        // Of a frame longer than it is played for, it goes the end of the way.
        const double kPlayed = mostSeconds(limits);
        if (elapsed > kPlayed) {
            for (std::size_t axis = 0; axis < 3; ++axis) {
                player.position.at(axis) =
                    std::lerp(each.position.at(axis), player.position.at(axis), kPlayed / elapsed);
            }
        }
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

bool Particles::Playback::shade(
    Frame& frame, std::span<const Kept> kept, const Viewer& viewer, const Limits& limits, double elapsed) {
    std::vector<ShadeAsk> asks;
    std::vector<Stage*> asking;
    for (const Kept& kKept : kept) {
        for (Stage& stage : kKept.player->stages) {
            const auto& [kKey, kEffect] = *stage.effect;
            if (kKey.second.lit != 0) {
                asks.push_back({.away = kKept.away / kEffect.reach,
                                .coarse = kEffect.cells.at(static_cast<std::size_t>(Shading::Coarse)),
                                .fine = kEffect.cells.at(static_cast<std::size_t>(Shading::Fine)),
                                .shade = stage.shade});
                asking.push_back(&stage);
            }
            // One no one sees takes few steps: not where it comes into view,
            // jumps, or starts, whose picture is of this frame; nor in a frame
            // of several steps, the last of which alone works covers out.
            mvfxBounds all{};
            bool steps = kKept.jumped || elapsed > MVFX_MAX_STEP_SECONDS ||
                         mvfxInstance_GetBounds(context_, stage.instance, -1, &all) != mvfx_success || all.empty;
            if (!steps) {
                Vector middle{};
                std::array<double, 3> half{};
                for (std::size_t axis = 0; axis < 3; ++axis) {
                    middle.at(axis) = static_cast<float>(((all.min[axis] + all.max[axis]) / 2) - viewer.eye.at(axis));
                    half.at(axis) = (all.max[axis] - all.min[axis]) / 2;
                }
                steps = viewer.sees(middle, static_cast<float>(std::hypot(half[0], half[1], half[2])));
            }
            static_cast<void>(mvfxInstance_SetVisible(context_, stage.instance, steps));
        }
    }
    frame.bodiesUncovered = giveShades(asks, limits.maximumCoverCells, kMostBodyShadows, static_cast<float>(elapsed));
    for (std::size_t at = 0; at < asks.size(); ++at) {
        Stage& stage = *asking[at];
        // What it has now is worked out as it steps, seen or not.
        if (asks[at].shade.shading != stage.shade.shading || (asks[at].shade.casts && !stage.shade.casts)) {
            static_cast<void>(mvfxInstance_SetVisible(context_, stage.instance, true));
        }
        stage.shade = asks[at].shade;
    }
    return !asks.empty();
}

void Particles::Playback::step(
    std::span<const Kept> kept, const Viewer& viewer, double through, std::int64_t ticks, bool last) {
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
        for (const Stage& kStage : kKept.player->stages) {
            const auto& [kDocument, kSeen] = kStage.effect->first;
            if (kSeen.lit == 0) {
                continue;
            }
            const Shading kShading = last ? kStage.shade.shading : Shading::None;
            const Vector kSun = viewer.sun.value_or(Vector{});
            std::array<std::array<float, 4>, kCoverCount> ways{};
            if (kShading != Shading::None) {
                // The sun's is for the shadow the body casts, and for nothing else.
                if (kStage.shade.casts) {
                    ways.at(kShading == Shading::Fine ? kSunsCover : kSunsCoarseCover) = {kSun[0], kSun[1], kSun[2], 0};
                }
                ways.at(kSkysCover) = {0, 1, 0, 0};
            }
            for (std::size_t way = 0; way < ways.size(); ++way) {
                static_cast<void>(
                    mvfxInstance_SetParameter(context_,
                                              kStage.instance,
                                              coversParameterOf(*kDocument) + static_cast<std::int32_t>(way),
                                              ways.at(way).data()));
            }
        }
    }
    static_cast<void>(mvfxContext_StepTicks(context_, ticks));
}

void Particles::Playback::cast(Frame& frame, std::span<const Kept> kept, const Viewer& viewer) const {
    for (const Kept& kKept : kept) {
        for (const Stage& kStage : kKept.player->stages) {
            mvfxCoverInfo info{};
            const std::int32_t kCover = kStage.shade.shading == Shading::Fine ? kSunsCover : kSunsCoarseCover;
            if (!kStage.shade.casts ||
                mvfxInstance_GetCoverInfo(context_, kStage.instance, kCover, &info) != mvfx_success || !info.filled) {
                continue;
            }
            const std::size_t kFirst = frame.shadowCells.size();
            const std::size_t kCells = static_cast<std::size_t>(info.size) * static_cast<std::size_t>(info.size);
            frame.shadowCells.resize(kFirst + kCells);
            const mvfxCoverRead kRead{.format = mvfx_formatFloat16, .rowBytes = 0};
            if (mvfxInstance_ReadCover(context_,
                                       kStage.instance,
                                       kCover,
                                       &kRead,
                                       frame.shadowCells.data() + kFirst,
                                       static_cast<std::int64_t>(kCells * sizeof(ShadowCell))) != mvfx_success) {
                frame.shadowCells.resize(kFirst);
                continue;
            }
            BodyShadow& made = frame.shadows.emplace_back();
            for (std::size_t axis = 0; axis < 3; ++axis) {
                made.corner.at(axis) = static_cast<float>(info.corner[axis] - viewer.eye.at(axis));
            }
            std::ranges::copy(info.edgeX, made.edgeX.begin());
            std::ranges::copy(info.edgeY, made.edgeY.begin());
            std::ranges::copy(info.away, made.away.begin());
            made.first = static_cast<std::uint32_t>(kFirst);
            made.size = static_cast<std::uint32_t>(info.size);
        }
    }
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
    // Where an emitter's particles are, as the eye sees it: the middle of
    // their bounds; nothing where it has none in the air.
    struct Lies {
        Vector middle{};
        std::size_t live = 0;
        bool seen = false;
    };
    const auto kLies = [this, &viewer](const Stage& stage, std::size_t emitter) -> std::optional<Lies> {
        const auto kPlace = static_cast<std::int32_t>(emitter);
        mvfxBounds bounds{};
        mvfxEmitterStats stats{};
        if (mvfxInstance_GetBounds(context_, stage.instance, kPlace, &bounds) != mvfx_success || bounds.empty ||
            mvfxInstance_GetEmitterStats(context_, stage.instance, kPlace, &stats) != mvfx_success || stats.live <= 0) {
            return std::nullopt;
        }
        Lies made{.live = static_cast<std::size_t>(stats.live)};
        std::array<double, 3> half{};
        for (std::size_t axis = 0; axis < 3; ++axis) {
            made.middle.at(axis) =
                static_cast<float>(((bounds.min[axis] + bounds.max[axis]) / 2) - viewer.eye.at(axis));
            half.at(axis) = (bounds.max[axis] - bounds.min[axis]) / 2;
        }
        made.seen = viewer.sees(made.middle, static_cast<float>(std::hypot(half[0], half[1], half[2])));
        return made;
    };
    const auto kLit = [](const Stage& stage, std::size_t emitter) {
        return (stage.effect->first.second.lit >> emitter & 1U) != 0;
    };
    for (const Kept& kKept : kept) {
        // Of a lit body that reaches the view all is written: what of it does
        // not still shades the rest.
        const bool kBody = std::ranges::any_of(kKept.player->stages, [&](const Stage& stage) {
            for (std::size_t at = 0; at < stage.effect->first.first->emitters.size(); ++at) {
                const std::optional<Lies> kThere = kLit(stage, at) ? kLies(stage, at) : std::nullopt;
                if (kThere.has_value() && kThere->seen) {
                    return true;
                }
            }
            return false;
        });
        std::array<double, 4> goes{};
        for (const Stage& kStage : kKept.player->stages) {
            const vfx::Vfx& kEffect = *kStage.effect->first.first;
            for (std::size_t at = 0; at < kEffect.emitters.size(); ++at) {
                const auto kPlace = static_cast<std::int32_t>(at);
                const std::optional<Lies> kThere = kLies(kStage, at);
                if (!kThere.has_value()) {
                    continue;
                }
                const vfx::Emitter& kEmitter = kEffect.emitters[at];
                // One that wears moves the effect's noise, seen or not, so
                // that every view of the effect has the noise at one place.
                const bool kShades = kBody && kLit(kStage, at);
                if (!kThere->seen && !kShades && !kEmitter.wear.has_value()) {
                    continue;
                }
                const std::size_t kFirst = frame.records.size();
                const std::size_t kCount = kThere->live;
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
                std::optional<WearDraw> wear;
                if (kEmitter.wear.has_value()) {
                    wear = wearOf(*kEmitter.wear, *kKept.player, viewer);
                    const bool kApart = wearsApart(kEffect, at);
                    for (ParticleRecord& record : std::span{frame.records}.subspan(kFirst)) {
                        const float kEaten = kEmitter.wear->at(record.through);
                        for (std::size_t axis = 0; axis < 3; ++axis) {
                            goes.at(axis) += double{kEaten} * record.velocity.at(axis);
                        }
                        goes[3] += kEaten;
                        record.color[3] *= kApart ? wornTo(kEaten) : 1;
                    }
                }
                if (!kThere->seen && !kShades) {
                    frame.records.resize(kFirst);
                    continue;
                }
                const auto kMaterial = materials.find(kEmitter.material);
                drawn.push_back(Placed{.distance = std::hypot(kThere->middle[0], kThere->middle[1], kThere->middle[2]),
                                       .body = bodyOf(kKept.instance->entity, kKept.instance->component, true),
                                       .unseen = !kThere->seen,
                                       .draw = {.material = kMaterial != materials.end() ? kMaterial->second : 0,
                                                .first = static_cast<std::uint32_t>(kFirst),
                                                .count = static_cast<std::uint32_t>(kCount),
                                                .columns = kEmitter.columns,
                                                .rows = kEmitter.rows,
                                                .streak = std::min(kEmitter.streak, kEmitter.lifetime.maximum),
                                                .lifetime = kEmitter.lifetime.minimum,
                                                .acceleration = kEmitter.gravity,
                                                .drag = kEmitter.drag,
                                                .subsurfaceWeight = kEmitter.subsurfaceWeight,
                                                .thickness = kEmitter.thickness,
                                                .wear = wear}});
            }
        }
        // While nothing is worn, it goes on as it did.
        if (goes[3] > 0) {
            kKept.player->goes = {goes[0] / goes[3], goes[1] / goes[3], goes[2] / goes[3]};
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
    viewer_ = &viewer;
    materials_ = &materials;
    if (!open(limits)) {
        for (const VfxInstance& each : effects) {
            frame.leaveOut(
                {.entity = each.entity, .component = each.component, .effect = true, .why = LeftOut::NotStarted});
        }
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
    const auto kMost = static_cast<std::int64_t>(mostSeconds(limits) * kTicksPerSecond);
    const std::int64_t kTicks = std::min(kFrame, kMost);
    constexpr auto kLongest = static_cast<std::int64_t>(MVFX_MAX_STEP_SECONDS * kTicksPerSecond);
    // Whose shade is given out has it worked out in the same frame. Where no
    // time goes by, a step of none does that: it moves nothing and nothing is
    // born, but the eye and the sun may be elsewhere.
    const bool kLit = shade(frame, kKept, viewer, limits, elapsed);
    if (kTicks == 0 && kLit) {
        step(kKept, viewer, 0, 0, true);
    }
    for (std::int64_t done = 0; done < kTicks;) {
        const std::int64_t kStep = std::min(kTicks - done, kLongest);
        done += kStep;
        step(kKept, viewer, static_cast<double>(done) / static_cast<double>(kTicks), kStep, done == kTicks);
    }
    if (kTicks > 0) {
        for (const Kept& kEach : kKept) {
            kEach.player->position = kEach.position;
            for (std::size_t axis = 0; axis < 3; ++axis) {
                kEach.player->carried.at(axis) +=
                    kEach.player->goes.at(axis) * static_cast<double>(kTicks) / kTicksPerSecond;
            }
        }
    }
    draw(frame, drawn, kKept, viewer, materials);
    cast(frame, kKept, viewer);
    return room;
}

} // namespace rawframe::particles
