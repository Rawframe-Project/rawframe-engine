#include "rawframe/particles/particles.h"

#include "body.h"
#include "playback.h"
#include "simulation.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <functional>
#include <iterator>
#include <limits>
#include <map>
#include <memory>
#include <numbers>
#include <numeric>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace rawframe::particles {
namespace {

/// Whether it is a part of a lit body: a surface is none, nor a streak.
bool isHaze(const EmitterDraw& draw) noexcept {
    return draw.lit && !draw.surface && draw.streak <= 0;
}

/// Tells each surface how thick the smoke of its body is, on the mean of all that it
/// hides: a puff counts by its opacity and its area, so that much fine dust among few
/// large puffs changes little.
void tellSurfaces(const Frame& frame, std::span<Placed> drawn) {
    struct Smoke {
        double thick = 0;
        double hides = 0;
    };
    std::map<std::uint64_t, Smoke> bodies;
    for (const Placed& kEach : drawn) {
        // One with wear has a thickness of its own.
        if (kEach.draw.surface && !kEach.draw.wear.has_value()) {
            bodies.try_emplace(kEach.body);
        }
    }
    for (const Placed& kEach : drawn) {
        const auto kFound = bodies.find(kEach.body);
        if (kFound == bodies.end() || !isHaze(kEach.draw) || kEach.draw.glows) {
            continue;
        }
        for (const ParticleRecord& kRecord : std::span{frame.records}.subspan(kEach.draw.first, kEach.draw.count)) {
            const double kHides =
                std::clamp(double{kRecord.color[3]}, 0.0, 1.0) * double{kRecord.size} * double{kRecord.size};
            kFound->second.thick += kHides * kEach.draw.thickness;
            kFound->second.hides += kHides;
        }
    }
    for (Placed& each : drawn) {
        if (const auto kFound = bodies.find(each.body);
            kFound != bodies.end() && each.draw.surface && !each.draw.wear.has_value() && kFound->second.hides > 0) {
            each.draw.thickness = static_cast<float>(kFound->second.thick / kFound->second.hides);
        }
    }
}

} // namespace

std::span<const Field> emitterFields() noexcept {
    static constexpr std::array<Field, 22> kFields = {{{"material", offsetof(ParticleEmitter, material)},
                                                       {"rate", offsetof(ParticleEmitter, rate)},
                                                       {"lifetime", offsetof(ParticleEmitter, lifetime)},
                                                       {"speed", offsetof(ParticleEmitter, speed)},
                                                       {"spread", offsetof(ParticleEmitter, spread)},
                                                       {"radius", offsetof(ParticleEmitter, radius)},
                                                       {"sizeStart", offsetof(ParticleEmitter, sizeStart)},
                                                       {"sizeEnd", offsetof(ParticleEmitter, sizeEnd)},
                                                       {"colorStart", offsetof(ParticleEmitter, colorStart)},
                                                       {"colorEnd", offsetof(ParticleEmitter, colorEnd)},
                                                       {"accelerationX", offsetof(ParticleEmitter, accelerationX)},
                                                       {"accelerationY", offsetof(ParticleEmitter, accelerationY)},
                                                       {"accelerationZ", offsetof(ParticleEmitter, accelerationZ)},
                                                       {"drag", offsetof(ParticleEmitter, drag)},
                                                       {"variation", offsetof(ParticleEmitter, variation)},
                                                       {"bursts", offsetof(ParticleEmitter, bursts)},
                                                       {"burstCount", offsetof(ParticleEmitter, burstCount)},
                                                       {"seed", offsetof(ParticleEmitter, seed)},
                                                       {"inherit", offsetof(ParticleEmitter, inherit)},
                                                       {"columns", offsetof(ParticleEmitter, columns)},
                                                       {"rows", offsetof(ParticleEmitter, rows)},
                                                       {"streak", offsetof(ParticleEmitter, streak)}}};
    return kFields;
}

std::span<const Field> trailFields() noexcept {
    static constexpr std::array<Field, 7> kFields = {{{"material", offsetof(Trail, material)},
                                                      {"lifetime", offsetof(Trail, lifetime)},
                                                      {"spacing", offsetof(Trail, spacing)},
                                                      {"widthStart", offsetof(Trail, widthStart)},
                                                      {"widthEnd", offsetof(Trail, widthEnd)},
                                                      {"colorStart", offsetof(Trail, colorStart)},
                                                      {"colorEnd", offsetof(Trail, colorEnd)}}};
    return kFields;
}

std::span<const Field> beamFields() noexcept {
    static constexpr std::array<Field, 14> kFields = {{{"material", offsetof(Beam, material)},
                                                       {"toX", offsetof(Beam, toX)},
                                                       {"toY", offsetof(Beam, toY)},
                                                       {"toZ", offsetof(Beam, toZ)},
                                                       {"bendX", offsetof(Beam, bendX)},
                                                       {"bendY", offsetof(Beam, bendY)},
                                                       {"bendZ", offsetof(Beam, bendZ)},
                                                       {"segments", offsetof(Beam, segments)},
                                                       {"widthStart", offsetof(Beam, widthStart)},
                                                       {"widthEnd", offsetof(Beam, widthEnd)},
                                                       {"colorStart", offsetof(Beam, colorStart)},
                                                       {"colorEnd", offsetof(Beam, colorEnd)},
                                                       {"textureLength", offsetof(Beam, textureLength)},
                                                       {"textureSpeed", offsetof(Beam, textureSpeed)}}};
    return kFields;
}

std::span<const Field> vfxFields() noexcept {
    constexpr std::size_t kValues = offsetof(VfxPlayer, values);
    static constexpr std::array<Field, 9> kFields{{{"vfx", offsetof(VfxPlayer, vfx)},
                                                   {"playing", offsetof(VfxPlayer, playing)},
                                                   {"restarts", offsetof(VfxPlayer, restarts)},
                                                   {"seed", offsetof(VfxPlayer, seed)},
                                                   {"given", offsetof(VfxPlayer, given)},
                                                   {"first", kValues},
                                                   {"second", kValues + sizeof(float)},
                                                   {"third", kValues + (2 * sizeof(float))},
                                                   {"fourth", kValues + (3 * sizeof(float))}}};
    return kFields;
}

std::string_view textOf(LeftOut why) noexcept {
    switch (why) {
    case LeftOut::WarmsLater:
        return "waits to warm up in one of the next frames";
    case LeftOut::Unsound:
        return "what it is told, or where it is, is not sound, or its document is not there";
    case LeftOut::WaitsForRoom:
        return "waits for its room: particles still in the air are in it";
    case LeftOut::NoRoom:
        return "others have all the particles that the view may hold";
    case LeftOut::PastTheLimit:
        return "more play nearer to the eye than the view may play";
    case LeftOut::NotStarted:
        return "its simulation could not be started";
    }
    return "";
}

void Tally::add(const Frame& frame, const diagnostics::Emitter& emitter) noexcept {
    static constexpr diagnostics::EventIdentity kHeld{"particles", "particles_held"};
    emittersDrawn_ += frame.emitters.size();
    emittersLeftOut_ += frame.emittersLeftOut;
    emittersHeld_ += frame.emittersHeld;
    particlesLeftOut_ += frame.particlesLeftOut;
    ribbonsDrawn_ += frame.ribbons.size();
    ribbonsLeftOut_ += frame.ribbonsLeftOut;
    ribbonsHeld_ += frame.ribbonsHeld;
    bodiesUncovered_ += frame.bodiesUncovered;
    if (frame.bodiesUncovered > 0 && !uncoveredTold_) {
        uncoveredTold_ = true;
        emitter.log(diagnostics::Severity::Info,
                    diagnostics::EventIdentity{"particles", "particles_unshaded"},
                    "a view's lit effects ask for more shade than a frame may work out: the smallest "
                    "as seen are lit without their particles hiding the light from one another",
                    {diagnostics::field("effects", static_cast<std::uint64_t>(frame.bodiesUncovered))});
    }
    const std::size_t kLost = frame.emittersLeftOut - frame.emittersWarmLater;
    if (kLost + frame.emittersHeld + frame.particlesLeftOut + frame.ribbonsLeftOut + frame.ribbonsHeld > 0) {
        const std::optional<Frame::NotDrawn>& first = frame.firstLeftOut;
        emitter.log(diagnostics::Severity::Warning,
                    kHeld,
                    "a frame left out or held particles at a limit point",
                    {diagnostics::field("emittersLeftOut", static_cast<std::uint64_t>(frame.emittersLeftOut)),
                     diagnostics::field("firstEntity", std::uint64_t{first.has_value() ? first->entity.slot : 0}),
                     diagnostics::field("firstComponent", std::uint64_t{first.has_value() ? first->component : 0}),
                     diagnostics::field("firstKind",
                                        !first.has_value() ? std::string_view{}
                                        : first->effect    ? std::string_view{"effect"}
                                                           : std::string_view{"emitter"}),
                     diagnostics::field("firstWhy", first.has_value() ? textOf(first->why) : std::string_view{}),
                     diagnostics::field("emittersHeld", static_cast<std::uint64_t>(frame.emittersHeld)),
                     diagnostics::field("particlesLeftOut", static_cast<std::uint64_t>(frame.particlesLeftOut)),
                     diagnostics::field("ribbonsLeftOut", static_cast<std::uint64_t>(frame.ribbonsLeftOut)),
                     diagnostics::field("ribbonsHeld", static_cast<std::uint64_t>(frame.ribbonsHeld))});
    }
}

std::array<diagnostics::Field, 8> Tally::fields() const noexcept {
    return {diagnostics::field("particleEmitters", emittersDrawn_),
            diagnostics::field("particleEmittersLeftOut", emittersLeftOut_),
            diagnostics::field("particleEmittersHeld", emittersHeld_),
            diagnostics::field("particlesLeftOut", particlesLeftOut_),
            diagnostics::field("ribbons", ribbonsDrawn_),
            diagnostics::field("ribbonsLeftOut", ribbonsLeftOut_),
            diagnostics::field("ribbonsHeld", ribbonsHeld_),
            diagnostics::field("particleEffectsUnshaded", bodiesUncovered_)};
}

Particles::Particles(Documents documents)
    : simulation_(std::make_unique<Simulation>()), playback_(std::make_unique<Playback>(std::move(documents))) {
}

Particles::Particles(Particles&&) noexcept = default;
Particles& Particles::operator=(Particles&&) noexcept = default;
Particles::~Particles() = default;

void Particles::lightBodies(Frame& frame, std::span<Placed> drawn, const Viewer& viewer) {
    if (!viewer.sun.has_value() || !viewer.lit) {
        return;
    }
    std::vector<bool> done(drawn.size());
    std::vector<std::size_t> parts;
    std::vector<BodyPoint> points;
    std::vector<Across> made;
    // What makes a body; a surface is lit too, and part of none.
    std::vector<bool> haze(drawn.size());
    for (std::size_t at = 0; at < drawn.size(); ++at) {
        EmitterDraw& draw = drawn[at].draw;
        const Falls kFalls = viewer.lit(draw.material);
        draw.lit = kFalls != Falls::Nothing;
        draw.surface = kFalls == Falls::Surface;
        draw.glows = kFalls == Falls::Glow;
        haze[at] = kFalls == Falls::Haze || draw.glows;
    }
    for (std::size_t first = 0; first < drawn.size(); ++first) {
        // Every such emitter of the same body.
        parts.clear();
        points.clear();
        for (std::size_t at = first; at < drawn.size() && !done[first]; ++at) {
            const EmitterDraw& kDraw = drawn[at].draw;
            if (drawn[at].body != drawn[first].body || !haze[at]) {
                continue;
            }
            parts.push_back(at);
            for (const ParticleRecord& kRecord : std::span{frame.records}.subspan(kDraw.first, kDraw.count)) {
                points.push_back({.place = kRecord.place,
                                  .radius = kRecord.size / 2,
                                  .opacity = std::clamp(kRecord.color[3], 0.0F, 1.0F),
                                  .age = kRecord.through * kDraw.lifetime});
            }
        }
        placeInBody(points, made);
        auto across = made.cbegin();
        for (const std::size_t kPart : parts) {
            done[kPart] = true;
            const EmitterDraw& kDraw = drawn[kPart].draw;
            for (ParticleRecord& record : std::span{frame.records}.subspan(kDraw.first, kDraw.count)) {
                for (std::size_t axis = 0; axis < 3; ++axis) {
                    record.body.at(axis) = static_cast<std::int8_t>(
                        std::lround(std::clamp(across->place.at(axis) / kFarthestAcross, -1.0F, 1.0F) * 127));
                }
                record.body[3] =
                    static_cast<std::int8_t>(std::lround(std::clamp(across->radius / kWidestAcross, 0.0F, 1.0F) * 127));
                ++across;
            }
        }
    }
}

void Particles::giveChannels(std::span<Placed> drawn) {
    std::map<std::uint64_t, std::uint32_t> kept;
    std::array<std::size_t, kBodyChannels> have{};
    for (const Placed& kEach : drawn) {
        if (const auto kFound = channels_.find(kEach.body);
            kEach.draw.lit && !kEach.draw.surface && kFound != channels_.end() && kept.insert(*kFound).second) {
            ++have.at(kFound->second);
        }
    }
    for (Placed& each : drawn) {
        if (!each.draw.lit || each.draw.surface) {
            continue;
        }
        const auto kFewest = static_cast<std::uint32_t>(std::ranges::min_element(have) - have.begin());
        const auto [kFound, kNew] = kept.try_emplace(each.body, kFewest);
        have.at(kFewest) += kNew ? 1 : 0;
        each.draw.channel = kFound->second;
    }
    // A surface reads its body's.
    for (Placed& each : drawn) {
        if (const auto kFound = kept.find(each.body); each.draw.surface && kFound != kept.end()) {
            each.draw.channel = kFound->second;
        }
    }
    channels_ = std::move(kept);
}

void Particles::faceSun(const Frame& frame, std::span<Placed> drawn, const Viewer& viewer) {
    if (!viewer.sun.has_value() || !viewer.sunShines) {
        sunSteps_ = {};
        return;
    }
    // Two ways across the one to the sun, as sunAcross() in particle.slang has
    // them, and that way.
    const Vector& kSun = *viewer.sun;
    const std::array<double, 3> kTo = {kSun[0], kSun[1], kSun[2]};
    const std::array<double, 3> kUp =
        std::abs(kTo[1]) < 0.9 ? std::array<double, 3>{0, 1, 0} : std::array<double, 3>{1, 0, 0};
    const auto kCross = [](const std::array<double, 3>& a, const std::array<double, 3>& b) {
        return std::array<double, 3>{
            (a[1] * b[2]) - (a[2] * b[1]), (a[2] * b[0]) - (a[0] * b[2]), (a[0] * b[1]) - (a[1] * b[0])};
    };
    std::array<double, 3> beside = kCross(kTo, kUp);
    const double kLong = std::hypot(beside[0], beside[1], beside[2]);
    if (!(kLong > 0)) {
        return;
    }
    for (double& each : beside) {
        each /= kLong;
    }
    const std::array<std::array<double, 3>, 3> kAxes = {beside, kCross(beside, kTo), kTo};
    for (std::uint32_t channel = 0; channel < kBodyChannels; ++channel) {
        constexpr float kFar = std::numeric_limits<float>::max();
        std::array<std::array<float, 2>, 3> ends{};
        ends.fill({kFar, -kFar});
        for (const Placed& kEach : drawn) {
            if (kEach.draw.channel != channel || !isHaze(kEach.draw)) {
                continue;
            }
            for (std::size_t axis = 0; axis < 3; ++axis) {
                const Vector kAxis = {static_cast<float>(kAxes.at(axis)[0]),
                                      static_cast<float>(kAxes.at(axis)[1]),
                                      static_cast<float>(kAxes.at(axis)[2])};
                std::array<float, 2>& reach = ends.at(axis);
                for (const ParticleRecord& kRecord :
                     std::span{frame.records}.subspan(kEach.draw.first, kEach.draw.count)) {
                    const float kAt =
                        (kAxis[0] * kRecord.place[0]) + (kAxis[1] * kRecord.place[1]) + (kAxis[2] * kRecord.place[2]);
                    reach[0] = std::min(reach[0], kAt - (kRecord.size / 2));
                    reach[1] = std::max(reach[1], kAt + (kRecord.size / 2));
                }
            }
        }
        std::optional<int>& step = sunSteps_.at(channel);
        if (!(ends[0][1] >= ends[0][0])) {
            step.reset();
            continue;
        }
        // Two texels to spare on every side, and one that the middle moves by.
        // Four steps are twice the width. It widens at once and narrows only
        // by two, so a body that breathes about a step stays with one.
        // Past the most, which no sound game reaches, a texel tells nothing.
        constexpr double kMost = 1e9;
        const double kWide =
            std::clamp(std::max(double{ends[0][1]} - ends[0][0], double{ends[1][1]} - ends[1][0]), 0.01, kMost);
        const int kWants = static_cast<int>(std::ceil(std::log2(kWide / (kSunTexels - 5)) * 4));
        step = step.has_value() && kWants <= *step && kWants > *step - 2 ? *step : kWants;
        const double kTexel = std::exp2(*step / 4.0);
        SunSquare square{.width = static_cast<float>(kTexel * kSunTexels)};
        for (std::size_t axis = 0; axis < 3; ++axis) {
            double middle = (double{ends.at(axis)[0]} + ends.at(axis)[1]) / 2;
            if (axis < 2) {
                const std::array<double, 3>& kAxis = kAxes.at(axis);
                const double kEye =
                    (kAxis[0] * viewer.eye[0]) + (kAxis[1] * viewer.eye[1]) + (kAxis[2] * viewer.eye[2]);
                middle = (std::round((middle + kEye) / kTexel) * kTexel) - kEye;
            }
            for (std::size_t each = 0; each < 3; ++each) {
                square.middle.at(each) += static_cast<float>(middle * kAxes.at(axis).at(each));
            }
        }
        for (Placed& each : drawn) {
            const bool kShaded = each.draw.surface && channels_.contains(each.body);
            if (each.draw.channel == channel && (kShaded || isHaze(each.draw))) {
                each.draw.sun = square;
            }
        }
    }
}

void Particles::giveTurns(Frame& frame, const Viewer& viewer, std::size_t most) {
    if (!viewer.forward.has_value() || frame.emitters.size() < 2) {
        return;
    }
    const Vector& kForward = *viewer.forward;
    std::vector<Turn>& turns = frame.order;
    // Each emitter's are in order; where each one's end.
    std::vector<std::size_t> ends = {0};
    std::vector<Turn> gathered;
    std::vector<std::uint32_t> bodies;
    const auto kTake = [&](std::uint32_t at, std::vector<Turn>& into) {
        const EmitterDraw& kDraw = frame.emitters[at];
        for (std::uint32_t record = kDraw.first; record < kDraw.first + kDraw.count; ++record) {
            const std::array<float, 3>& kPlace = frame.records[record].place;
            into.push_back(
                {.record = record,
                 .emitter = at,
                 .ahead = (kPlace[0] * kForward[0]) + (kPlace[1] * kForward[1]) + (kPlace[2] * kForward[2])});
        }
    };
    for (std::uint32_t at = 0; at < frame.emitters.size(); ++at) {
        if (gathers(frame.emitters[at])) {
            bodies.push_back(at);
            continue;
        }
        kTake(at, turns);
        ends.push_back(turns.size());
    }
    const auto kAt = [&turns](std::size_t place) {
        return turns.begin() + static_cast<std::ptrdiff_t>(place);
    };
    // Two and two made one, until one is left.
    while (ends.size() > 2) {
        std::vector<std::size_t> fewer = {0};
        for (std::size_t at = 2; at < ends.size(); at += 2) {
            std::ranges::inplace_merge(
                kAt(ends[at - 2]), kAt(ends[at - 1]), kAt(ends[at]), std::ranges::greater{}, &Turn::ahead);
            fewer.push_back(ends[at]);
        }
        if (fewer.back() != ends.back()) {
            fewer.push_back(ends.back());
        }
        ends = std::move(fewer);
    }
    // A lit one is drawn into both pictures of its body as the eye sees it too, and
    // into that of half the side where it is large; and one of a body that the sun
    // shines on into both as the sun sees it. Those
    // of one material in two bodies are two pictures: a draw tells one body's.
    std::vector<Drawn> drawn;
    std::ranges::transform(frame.emitters, std::back_inserter(drawn), [](const EmitterDraw& each) {
        const bool kHaze = isHaze(each);
        const std::uint32_t kAlike = (each.material * 2) + (each.streak > 0 ? 1 : 0);
        return Drawn{.picture = (kAlike * kBodyChannels) + (kHaze ? each.channel : 0),
                     .draws = 1U + (kHaze ? 3U : 0U) + (kHaze && each.sun.width > 0 ? 2U : 0U)};
    });
    // The bodies' take a run a material in each, whatever lies among them. Each
    // is then laid over the picture, and cuts one run of the others in two: or more
    // where those were joined, a few draws past the most, which has the room.
    std::ranges::stable_sort(bodies, {}, [&frame](std::uint32_t at) {
        return std::pair{frame.emitters[at].channel, frame.emitters[at].material};
    });
    constexpr std::size_t kMostOfOne = 6;
    std::size_t spent = 0;
    for (std::size_t at = 0; at < bodies.size(); ++at) {
        const EmitterDraw& kDraw = frame.emitters[bodies[at]];
        const EmitterDraw* const kLast = at > 0 ? &frame.emitters[bodies[at - 1]] : nullptr;
        const bool kSameBody = kLast != nullptr && kLast->channel == kDraw.channel;
        spent += kSameBody ? 0 : 1 + kMostOfOne;
        spent += kSameBody && kLast->material == kDraw.material ? 0 : kMostOfOne;
        kTake(bodies[at], gathered);
    }
    // What only shades is drawn into the last two, a run a material in each body.
    std::vector<std::pair<std::uint32_t, std::uint32_t>> shading;
    std::ranges::transform(frame.unseen, std::back_inserter(shading), [](const EmitterDraw& each) {
        return std::pair{each.material, each.channel};
    });
    std::ranges::sort(shading);
    const auto kTwice = std::ranges::unique(shading);
    shading.erase(kTwice.begin(), kTwice.end());
    joinTurns(turns, drawn, most - std::min(most, (2 * shading.size()) + spent));
    turns.insert(turns.end(), gathered.begin(), gathered.end());
}

std::size_t joinTurns(std::vector<Turn>& turns, std::span<const Drawn> emitters, std::size_t most) {
    // Those alike that follow one another already.
    struct Run {
        std::size_t first = 0;
        std::uint32_t picture = 0;
        std::uint32_t draws = 0;
        float far = 0;
        float near = 0;
    };
    // Nearer than this all are as near: shares of nought tell nothing apart.
    constexpr float kNearest = 0.1F;
    std::vector<Run> runs;
    std::uint32_t pictures = 0;
    std::size_t draws = 0;
    for (std::size_t at = 0; at < turns.size(); ++at) {
        const Drawn& kDrawn = emitters[turns[at].emitter];
        const float kAhead = std::max(turns[at].ahead, kNearest);
        if (runs.empty() || runs.back().picture != kDrawn.picture) {
            runs.push_back({.first = at, .picture = kDrawn.picture, .far = kAhead});
        }
        Run& run = runs.back();
        draws += kDrawn.draws - std::min(run.draws, kDrawn.draws);
        run.draws = std::max(run.draws, kDrawn.draws);
        run.near = kAhead;
        pictures = std::max(pictures, kDrawn.picture + 1);
    }
    if (draws <= most) {
        return draws;
    }
    // What each picture's run in the stretch at hand is drawn, and which
    // stretch that was.
    struct Last {
        std::size_t stretch = 0;
        std::uint32_t draws = 0;
    };
    std::vector<Last> last(pictures);
    // The draws of stretches whose near end is at least `share` of their far
    // one, and where they begin among the runs.
    std::vector<std::size_t> begins;
    const auto kCut = [&](float share) {
        std::ranges::fill(last, Last{});
        begins.clear();
        std::size_t made = 0;
        float far = 0;
        for (std::size_t at = 0; at < runs.size(); ++at) {
            const Run& kRun = runs[at];
            if (begins.empty() || kRun.near < share * far) {
                begins.push_back(at);
                far = kRun.far;
            }
            Last& its = last[kRun.picture];
            if (its.stretch != begins.size()) {
                its = {.stretch = begins.size()};
            }
            made += kRun.draws - std::min(its.draws, kRun.draws);
            its.draws = std::max(its.draws, kRun.draws);
        }
        return made;
    };
    // The shortest stretches that are few enough: one of all of them is.
    float enough = 0;
    float tooMany = 1;
    for (int step = 0; step < 12; ++step) {
        const float kShare = (enough + tooMany) / 2;
        (kCut(kShare) <= most ? enough : tooMany) = kShare;
    }
    draws = kCut(enough);
    begins.push_back(runs.size());
    // Each stretch written over by picture, in the order they have.
    const std::vector<Turn> kGiven = turns;
    std::vector<std::size_t> places(pictures + 1);
    for (std::size_t at = 1; at < begins.size(); ++at) {
        const std::size_t kFirst = runs[begins[at - 1]].first;
        const std::size_t kEnd = begins[at] < runs.size() ? runs[begins[at]].first : turns.size();
        const std::span kStretch = std::span{kGiven}.subspan(kFirst, kEnd - kFirst);
        std::ranges::fill(places, 0);
        for (const Turn& kTurn : kStretch) {
            ++places[emitters[kTurn.emitter].picture + 1];
        }
        std::partial_sum(places.begin(), places.end(), places.begin());
        for (const Turn& kTurn : kStretch) {
            turns[kFirst + places[emitters[kTurn.emitter].picture]++] = kTurn;
        }
    }
    return draws;
}

void Particles::update(Frame& frame,
                       std::span<const EmitterInstance> emitters,
                       std::span<const TrailInstance> trails,
                       std::span<const BeamInstance> beams,
                       std::span<const VfxInstance> effects,
                       const Viewer& viewer,
                       const std::map<std::uint64_t, std::uint32_t>& materials,
                       const Limits& limits,
                       float elapsed) {
    const double kElapsed = std::isfinite(elapsed) ? std::max(elapsed, 0.0F) : 0.0F;
    clock_ += kElapsed;
    frame.emitters.clear();
    frame.unseen.clear();
    frame.records.clear();
    frame.order.clear();
    frame.shadows.clear();
    frame.shadowCells.clear();
    frame.emittersLeftOut = 0;
    frame.emittersWarmLater = 0;
    frame.firstLeftOut.reset();
    frame.emittersHeld = 0;
    frame.particlesLeftOut = 0;
    frame.bodiesUncovered = 0;
    // The effects first, and the emitters in the room they leave.
    std::vector<Placed> drawn;
    Limits left = limits;
    left.maximumParticles =
        playback_->update(frame, drawn, effects, viewer, materials, limits, simulation_->flying(), clock_, kElapsed);
    simulation_->update(frame, drawn, emitters, viewer, materials, left, clock_, kElapsed);
    lightBodies(frame, drawn, viewer);
    // What is out of the view matters to what lies in its shade alone.
    std::erase_if(drawn, [&drawn](const Placed& each) {
        return each.unseen && !(isHaze(each.draw) && std::ranges::any_of(drawn, [&each](const Placed& other) {
                                    return other.body == each.body && !other.unseen &&
                                           (isHaze(other.draw) || other.draw.surface);
                                }));
    });
    giveChannels(drawn);
    tellSurfaces(frame, drawn);
    faceSun(frame, drawn, viewer);
    std::ranges::stable_sort(drawn, std::ranges::greater{}, &Placed::distance);
    for (const Placed& kEach : drawn) {
        (kEach.unseen ? frame.unseen : frame.emitters).push_back(kEach.draw);
    }
    giveTurns(frame, viewer, limits.maximumDraws);
    makeRibbons(frame, trails, beams, viewer, materials, limits);
}

void Particles::rested() noexcept {
    playback_->rested();
    simulation_->rested();
    trails_.clear();
}

float asksAbout(const ParticleRecord& record) noexcept {
    // As in particle.slang: how far light goes along a body before it comes out.
    constexpr float kSpreads = 1.4F;
    // Its own radius in its body's, two of 127ths.
    const float kShare = 2 * static_cast<float>(record.body[3]) / 127;
    const float kDisc = kShare > 0 ? 0.5F * kSpreads * record.size / kShare : 0.5F * record.size;
    // A last point that is there in part lies up to that much past the disc.
    constexpr float kLast = 1.12F;
    return (record.size * std::numbers::sqrt2_v<float> / 2) + (kLast * kDisc);
}

} // namespace rawframe::particles
