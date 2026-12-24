#include "rawframe/render_scene/air.h"

#include "gusts.h"
#include "rawframe/render_scene/wind.h"
#include "space.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <utility>

namespace rawframe::render_scene {

namespace {

using Vec = std::array<float, 3>;

/// A cell of the grid is this many meters a side, and the grid reaches this
/// far from the eye.
constexpr float kCell = 8;
constexpr double kGridReach = 256;
/// The rows of a piece; a cell has one, and its list a quarter of one a piece.
constexpr std::size_t kPieceRows = 5;
/// The points of its life a wake is kept by.
constexpr std::size_t kWakePoints = 7;
/// Faster than any train, and slower than what a wake of this kind is of.
constexpr float kMostSpeed = 150;

float held(float value, float least, float most) noexcept {
    return std::isfinite(value) ? std::clamp(value, least, most) : least;
}

/// A source held to what one may be.
WindSource heldTo(const WindSource& named) noexcept {
    return {.radius = held(named.radius, 0.01F, 100),
            .length = held(named.length, 0, 1000),
            .reach = held(named.reach, 0.1F, 100),
            .along = std::isfinite(named.along) ? std::clamp(named.along, -kMostSpeed, kMostSpeed) : 0,
            .outward = std::isfinite(named.outward) ? std::clamp(named.outward, -kMostSpeed, kMostSpeed) : 0,
            .around = std::isfinite(named.around) ? std::clamp(named.around, -kMostSpeed, kMostSpeed) : 0,
            .carry = held(named.carry, 0, 1),
            .settle = held(named.settle, 0.05F, 30),
            .spread = held(named.spread, 0, 100),
            .rough = held(named.rough, 0, 1)};
}

/// The seconds a source's air takes until it is still: down to a third within
/// `settle`, and to nothing after this.
float lifeOf(const WindSource& source) noexcept {
    return source.settle * 2.5F;
}

float dotOf(const Vec& a, const Vec& b) noexcept {
    return (a[0] * b[0]) + (a[1] * b[1]) + (a[2] * b[2]);
}

float lengthOf(const Vec& a) noexcept {
    return std::sqrt(dotOf(a, a));
}

Vec plus(const Vec& a, const Vec& b, float by) noexcept {
    return {a[0] + (b[0] * by), a[1] + (b[1] * by), a[2] + (b[2] * by)};
}

std::array<double, 3> moved(const std::array<double, 3>& from, const Vec& way, float by) noexcept {
    return {from[0] + (way[0] * by), from[1] + (way[1] * by), from[2] + (way[2] * by)};
}

/// The most a piece gives the air anywhere.
float strengthOf(const AirPiece& piece) noexcept {
    const float kLeft = 1 - std::min(piece.age[0], piece.age[1]);
    return (lengthOf(piece.flow) + std::abs(piece.outward) + std::abs(piece.around) + std::abs(piece.ends)) * kLeft *
           kLeft * piece.share;
}

float cubed(float value) noexcept {
    return value * value * value;
}

} // namespace

void MovedAir::follow(Known& known, const PlacedSource& placed, double seconds) {
    const auto kPast = static_cast<float>(seconds - known.now.last.seconds);
    if (kPast > 0) {
        // Eased over some frames, so one that came late does not show.
        const float kStill = std::exp(-kPast / 0.05F);
        for (std::size_t axis = 0; axis < 3; ++axis) {
            // Past the fastest by far, so what is no number of a float is none
            // here.
            const auto kNow =
                static_cast<float>(std::clamp((placed.position.at(axis) - known.position.at(axis)) / kPast, -1e4, 1e4));
            known.velocity.at(axis) = kNow + ((known.velocity.at(axis) - kNow) * kStill);
        }
    }
    known.position = placed.position;
    known.there = true;
    const WindSource kSource = heldTo(placed.source);
    const std::array<Vector, 3> kTurn = turnOf(placed.rotation);
    const Vec kForward = {-kTurn[2][0], -kTurn[2][1], -kTurn[2][2]};
    const float kGoes = lengthOf(known.velocity);
    const float kSpeed = std::min(kGoes, kMostSpeed);
    const Vec kDragged = kGoes > 0 ? plus({}, known.velocity, kSource.carry * kSpeed / kGoes) : Vec{};
    const float kHalf = std::max(kSource.length / 2, 0.01F);
    known.now.source = kSource;
    known.now.last = {.at = placed.position, .flow = kDragged, .seconds = seconds};
    known.now.own = {.from = moved(placed.position, kForward, -kHalf),
                     .to = moved(placed.position, kForward, kHalf),
                     .radius = kSource.radius,
                     .reach = {kSource.reach, kSource.reach},
                     .life = lifeOf(kSource),
                     .flow = plus(kDragged, kForward, kSource.along),
                     .outward = kSource.outward,
                     .around = kSource.around,
                     // By how fast it goes along itself: nothing changes ends
                     // as it turns back or goes sideways.
                     .ends = dotOf(kDragged, kForward),
                     .rough = kSource.rough};
    // By the time and not by the way, so where it stands its wake ends too.
    constexpr float kStill = 1e-3F;
    std::vector<Passed>& wake = known.now.wake;
    const bool kDrags = lengthOf(kDragged) > kStill || (!wake.empty() && lengthOf(wake.back().flow) > kStill);
    if (kDrags && (wake.empty() || seconds - wake.back().seconds >= lifeOf(kSource) / kWakePoints)) {
        wake.push_back(known.now.last);
    }
}

void MovedAir::lay(Left& left, double seconds) {
    const float kLife = lifeOf(left.source);
    const auto kAge = [&](double since) {
        return static_cast<float>((seconds - since) / kLife);
    };
    const auto kLaid = [&](AirPiece piece) {
        for (std::size_t end = 0; end < 2; ++end) {
            piece.reach.at(end) = left.source.reach + (left.source.spread * kLife * piece.age.at(end));
        }
        pieces_.push_back(piece);
    };
    const float kOwn = kAge(left.last.seconds);
    if (kOwn < 1) {
        AirPiece own = left.own;
        own.age = {kOwn, kOwn};
        kLaid(own);
    }
    // The oldest point goes when the next one is still too.
    std::vector<Passed>& wake = left.wake;
    while (!wake.empty() && kAge(wake.size() > 1 ? wake[1].seconds : left.last.seconds) >= 1) {
        wake.erase(wake.begin());
    }
    for (std::size_t at = 0; at < wake.size(); ++at) {
        // The last stretch runs to where the source is.
        const Passed& kOlder = wake[at];
        const Passed& kNewer = at + 1 < wake.size() ? wake[at + 1] : left.last;
        AirPiece piece{.from = kOlder.at,
                       .to = kNewer.at,
                       .radius = left.source.radius,
                       .age = {kAge(kOlder.seconds), kAge(kNewer.seconds)},
                       .life = kLife,
                       .flow = plus(plus({}, kOlder.flow, 0.5F), kNewer.flow, 0.5F),
                       .rough = left.source.rough};
        // It counts as it grows, whole when the next begins.
        piece.share = std::min((piece.age[0] - piece.age[1]) * static_cast<float>(kWakePoints), 1.0F);
        if (piece.age[0] > 1) {
            // Cut where it is still, so it dies away and never snaps.
            const double kShare = (piece.age[0] - 1) / (piece.age[0] - piece.age[1]);
            for (std::size_t axis = 0; axis < 3; ++axis) {
                piece.from.at(axis) += (piece.to.at(axis) - piece.from.at(axis)) * kShare;
            }
            piece.age[0] = 1;
        }
        kLaid(piece);
    }
}

const std::vector<AirPiece>& MovedAir::at(std::span<const PlacedSource> sources, double seconds, bool edited) {
    pieces_.clear();
    // A presented time may step back by this much as its clock is set right.
    constexpr double kWoundBack = 1;
    if (edited || !begun_ || seconds < at_ - kWoundBack) {
        known_.clear();
        left_.clear();
    }
    begun_ = true;
    // The furthest reached, so a step back ages nothing twice.
    at_ = edited ? seconds : std::max(at_, seconds);
    for (auto& [entity, known] : known_) {
        known.there = false;
    }
    for (const PlacedSource& kPlaced : sources) {
        if (!std::ranges::all_of(kPlaced.position, [](double at) {
                return std::isfinite(at);
            })) {
            continue;
        }
        const auto [found, fresh] = known_.try_emplace(kPlaced.entity);
        Known& known = found->second;
        if (!fresh && known.jumps != kPlaced.jumps) {
            left_.push_back(std::exchange(known, {}).now);
        }
        if (fresh || known.jumps != kPlaced.jumps) {
            known.jumps = kPlaced.jumps;
            known.position = kPlaced.position;
            known.now.last.seconds = at_;
        }
        follow(known, kPlaced, at_);
    }
    for (auto entry = known_.begin(); entry != known_.end();) {
        if (entry->second.there) {
            lay(entry->second.now, at_);
            ++entry;
        } else {
            left_.push_back(std::move(entry->second.now));
            entry = known_.erase(entry);
        }
    }
    std::erase_if(left_, [this](const Left& left) {
        return at_ - left.last.seconds >= lifeOf(left.source);
    });
    for (Left& left : left_) {
        lay(left, at_);
    }
    return pieces_;
}

std::vector<AirRow>
packedAir(std::span<const AirPiece> pieces, const std::array<double, 3>& eye, std::size_t& leftOut) {
    // What reaches into the grid, the strongest and nearest first.
    struct Ranked {
        const AirPiece* piece = nullptr;
        float rank = 0;
        std::array<double, 4> over{};
    };
    std::vector<Ranked> ranked;
    for (const AirPiece& kPiece : pieces) {
        const float kStrength = strengthOf(kPiece);
        const double kWide = kPiece.radius + std::max(kPiece.reach[0], kPiece.reach[1]);
        const std::array<double, 4> kOver = {std::min(kPiece.from[0], kPiece.to[0]) - kWide,
                                             std::min(kPiece.from[2], kPiece.to[2]) - kWide,
                                             std::max(kPiece.from[0], kPiece.to[0]) + kWide,
                                             std::max(kPiece.from[2], kPiece.to[2]) + kWide};
        // Asked so that a place that is no number is not within reach.
        const bool kWithin = kOver[0] <= eye[0] + kGridReach && kOver[1] <= eye[2] + kGridReach &&
                             kOver[2] >= eye[0] - kGridReach && kOver[3] >= eye[2] - kGridReach;
        if (!(kStrength > 1e-3F) || !kWithin) {
            continue;
        }
        const double kAway = std::hypot(std::max({kOver[0] - eye[0], eye[0] - kOver[2], 0.0}),
                                        std::max({kOver[1] - eye[2], eye[2] - kOver[3], 0.0}));
        ranked.push_back({.piece = &kPiece, .rank = kStrength / static_cast<float>(1 + (kAway / 32)), .over = kOver});
    }
    if (ranked.empty()) {
        return {};
    }
    std::ranges::stable_sort(ranked, std::greater{}, &Ranked::rank);
    if (ranked.size() > kMostPieces) {
        leftOut += ranked.size() - kMostPieces;
        ranked.resize(kMostPieces);
    }
    std::array<double, 4> over = ranked.front().over;
    for (const Ranked& kEach : ranked) {
        over = {std::min(over[0], kEach.over[0]),
                std::min(over[1], kEach.over[1]),
                std::max(over[2], kEach.over[2]),
                std::max(over[3], kEach.over[3])};
    }
    // Laid on the World's own meters, so a cell stays where it is as the eye
    // moves.
    std::array<std::int64_t, 4> cells{};
    for (std::size_t side = 0; side < 4; ++side) {
        const double kEye = eye.at(side % 2 == 0 ? 0 : 2);
        cells.at(side) = static_cast<std::int64_t>(
            std::floor(std::clamp(over.at(side), kEye - kGridReach, kEye + kGridReach) / kCell));
    }
    const auto kAcross = static_cast<std::size_t>(cells[2] - cells[0] + 1);
    const auto kDeep = static_cast<std::size_t>(cells[3] - cells[1] + 1);
    struct Asked {
        std::uint32_t piece = 0;
        float bound = 0;
    };
    std::vector<std::vector<Asked>> lists(kAcross * kDeep);
    for (std::size_t at = 0; at < ranked.size(); ++at) {
        const AirPiece& kPiece = *ranked[at].piece;
        const float kStrength = strengthOf(kPiece);
        const float kReach = std::max(kPiece.reach[0], kPiece.reach[1]);
        const auto kCellOf = [&](double value, std::int64_t first, std::size_t count) {
            const auto kAt = static_cast<std::int64_t>(std::floor(value / kCell)) - first;
            return static_cast<std::size_t>(std::clamp<std::int64_t>(kAt, 0, static_cast<std::int64_t>(count) - 1));
        };
        const std::size_t kLastX = kCellOf(ranked[at].over[2], cells[0], kAcross);
        const std::size_t kLastZ = kCellOf(ranked[at].over[3], cells[1], kDeep);
        for (std::size_t z = kCellOf(ranked[at].over[1], cells[1], kDeep); z <= kLastZ; ++z) {
            for (std::size_t x = kCellOf(ranked[at].over[0], cells[0], kAcross); x <= kLastX; ++x) {
                // How near the capsule comes to the cell, from its middle.
                const double kX = ((static_cast<double>(cells[0]) + static_cast<double>(x)) + 0.5) * kCell;
                const double kZ = ((static_cast<double>(cells[1]) + static_cast<double>(z)) + 0.5) * kCell;
                const double kWayX = kPiece.to[0] - kPiece.from[0];
                const double kWayZ = kPiece.to[2] - kPiece.from[2];
                const double kShare = std::clamp((((kX - kPiece.from[0]) * kWayX) + ((kZ - kPiece.from[2]) * kWayZ)) /
                                                     std::max((kWayX * kWayX) + (kWayZ * kWayZ), 1e-4),
                                                 0.0,
                                                 1.0);
                const double kAway =
                    std::hypot(kX - (kPiece.from[0] + (kWayX * kShare)), kZ - (kPiece.from[2] + (kWayZ * kShare)));
                const auto kPast = static_cast<float>(std::max(kAway - (kCell * 0.7072) - kPiece.radius, 0.0));
                const float kBound = kStrength * cubed(std::max(1 - (kPast / kReach), 0.0F));
                if (kBound > 0) {
                    lists[(z * kAcross) + x].push_back({.piece = static_cast<std::uint32_t>(at), .bound = kBound});
                }
            }
        }
    }
    std::size_t entries = 0;
    for (std::vector<Asked>& list : lists) {
        // Among equals by the pieces' own order, which no eye has a part in.
        std::ranges::sort(list, [&](const Asked& left, const Asked& right) {
            return left.bound != right.bound ? left.bound > right.bound
                                             : ranked[left.piece].piece < ranked[right.piece].piece;
        });
        entries += (std::min(list.size(), kPiecesAPlace) + 3) / 4;
    }
    std::vector<AirRow> packed(1 + lists.size() + entries + (ranked.size() * kPieceRows));
    packed[0] = {static_cast<float>(static_cast<double>(cells[0]) * kCell),
                 static_cast<float>(static_cast<double>(cells[1]) * kCell),
                 static_cast<float>(kAcross),
                 static_cast<float>(kDeep)};
    const std::size_t kPiecesAt = 1 + lists.size() + entries;
    std::size_t entriesAt = 1 + lists.size();
    for (std::size_t cell = 0; cell < lists.size(); ++cell) {
        std::vector<Asked>& list = lists[cell];
        // One that is about to fall out has faded by then: it counts by how
        // far it is over the strongest left out. The strongest always counts
        // whole, so of many alike there is still one's wind.
        float next = 0;
        if (list.size() > kPiecesAPlace) {
            next = list[kPiecesAPlace].bound;
            leftOut += list.size() - kPiecesAPlace;
            list.resize(kPiecesAPlace);
        }
        const auto kOver = [next](const Asked& asked) {
            return std::min((asked.bound - next) / (0.3F * asked.bound), 1.0F);
        };
        const float kMissing = list.empty() ? 0 : 1 - kOver(list.front());
        // Where its list begins, how long it is, and where the pieces begin.
        packed[1 + cell] = {
            static_cast<float>(entriesAt), static_cast<float>(list.size()), static_cast<float>(kPiecesAt), 0};
        for (std::size_t at = 0; at < list.size(); ++at) {
            packed[entriesAt + (at / 4)].at(at % 4) =
                static_cast<float>(list[at].piece) +
                ((kOver(list[at]) + kMissing) * ranked[list[at].piece].piece->share * 0.5F);
        }
        entriesAt += (list.size() + 3) / 4;
    }
    AirRow* row = packed.data() + kPiecesAt;
    for (const Ranked& kEach : ranked) {
        const AirPiece& kPiece = *kEach.piece;
        const auto kEnd = [&](const std::array<double, 3>& place, float reach) {
            return AirRow{
                static_cast<float>(place[0]), static_cast<float>(place[1]), static_cast<float>(place[2]), reach};
        };
        *row++ = kEnd(kPiece.from, kPiece.reach[0]);
        *row++ = kEnd(kPiece.to, kPiece.reach[1]);
        *row++ = {kPiece.flow[0], kPiece.flow[1], kPiece.flow[2], kPiece.radius};
        *row++ = {kPiece.age[0], kPiece.age[1], kPiece.outward, kPiece.around};
        *row++ = {kPiece.ends, kPiece.rough, kPiece.life, 0};
    }
    return packed;
}

std::array<float, 3> airAt(std::span<const AirRow> packed, const std::array<double, 3>& place) noexcept {
    if (packed.empty()) {
        return {};
    }
    const Vec kPlace = {static_cast<float>(place[0]), static_cast<float>(place[1]), static_cast<float>(place[2])};
    const AirRow& kHead = packed[0];
    const float kX = std::floor((kPlace[0] - kHead[0]) / kCell);
    const float kZ = std::floor((kPlace[2] - kHead[1]) / kCell);
    if (!(kX >= 0 && kZ >= 0 && kX < kHead[2] && kZ < kHead[3])) {
        return {};
    }
    const AirRow& kList = packed[1 + static_cast<std::size_t>((kZ * kHead[2]) + kX)];
    const auto kEntries = static_cast<std::size_t>(kList[0]);
    const auto kPieces = static_cast<std::size_t>(kList[2]);
    Vec total{};
    float strongest = 0;
    for (std::size_t at = 0; at < static_cast<std::size_t>(kList[1]); ++at) {
        const float kEntry = packed[kEntries + (at / 4)].at(at % 4);
        const float kWhich = std::floor(kEntry);
        const std::span<const AirRow> kPiece =
            packed.subspan(kPieces + (static_cast<std::size_t>(kWhich) * kPieceRows), kPieceRows);
        const Vec kFrom = {kPiece[0][0], kPiece[0][1], kPiece[0][2]};
        const Vec kTo = {kPiece[1][0], kPiece[1][1], kPiece[1][2]};
        const Vec kFlow = {kPiece[2][0], kPiece[2][1], kPiece[2][2]};
        const float kRadius = kPiece[2][3];
        const Vec kWay = plus(kTo, kFrom, -1);
        const float kShare =
            std::clamp(dotOf(plus(kPlace, kFrom, -1), kWay) / std::max(dotOf(kWay, kWay), 1e-6F), 0.0F, 1.0F);
        const Vec kOff = plus(kPlace, plus(kFrom, kWay, kShare), -1);
        const float kAway = lengthOf(kOff);
        const float kReach = std::lerp(kPiece[0][3], kPiece[1][3], kShare);
        const float kAge = std::lerp(kPiece[3][0], kPiece[3][1], kShare);
        const float kLeft = (1 - kAge) * (1 - kAge) * (kEntry - kWhich) * 2;
        const auto kFelt = [&](float away) {
            return cubed(std::max(1 - (std::max(away - kRadius, 0.0F) / kReach), 0.0F)) * kLeft;
        };
        const float kNear = kFelt(kAway);
        const Vec kOut = plus({}, kOff, 1 / std::max(kAway, kRadius));
        const Vec kAxis = plus({}, kWay, 1 / std::max(lengthOf(kWay), 1e-3F));
        const Vec kRound = {(kAxis[1] * kOut[2]) - (kAxis[2] * kOut[1]),
                            (kAxis[2] * kOut[0]) - (kAxis[0] * kOut[2]),
                            (kAxis[0] * kOut[1]) - (kAxis[1] * kOut[0])};
        Vec given = plus({}, kFlow, kNear);
        given = plus(given, kOut, kPiece[3][2] * kNear);
        given = plus(given, kRound, kPiece[3][3] * kNear);
        // Pushed away before one end, and drawn in behind the other.
        const Vec kBefore = plus(kPlace, kTo, -1);
        const float kToNose = lengthOf(kBefore);
        given = plus(given, kBefore, kPiece[4][0] * kFelt(kToNose) / std::max(kToNose, kRadius));
        const Vec kBehind = plus(kFrom, kPlace, -1);
        const float kToTail = lengthOf(kBehind);
        given = plus(given, kBehind, kPiece[4][0] * kFelt(kToTail) / std::max(kToTail, kRadius));
        // Its eddies go as far as its air has gone since, and stop with it.
        const float kGone = kPiece[4][2] * kAge * (1 - kAge + (kAge * kAge / 3));
        const float kSize = std::max(kRadius, 0.5F);
        const auto kCells = static_cast<std::uint32_t>(std::max(std::round(kWindWrap / kSize), 1.0F));
        const float kSwing =
            kPiece[4][1] *
            pattern((kPlace[0] - (kFlow[0] * kGone)) / kSize, (kPlace[2] - (kFlow[2] * kGone)) / kSize, kCells);
        given = {(given[0] * (1 + (0.5F * kSwing))) - (given[2] * kSwing),
                 given[1] * (1 + (0.5F * kSwing)),
                 (given[2] * (1 + (0.5F * kSwing))) + (given[0] * kSwing)};
        total = plus(total, given, 1);
        strongest = std::max(strongest, lengthOf(given));
    }
    // Pieces that lie over one another blow as the strongest and not as all.
    const float kAll = lengthOf(total);
    return kAll > strongest ? plus({}, total, strongest / kAll) : total;
}

} // namespace rawframe::render_scene
