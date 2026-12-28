// What hangs on another entity, over loopback: the server leaves its pose out,
// and the client works out just what the server has, through chains, losses,
// carriers that come and go, and scripts that write a pose of their own.

#include "replication_scenario.h"

#include <algorithm>
#include <array>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string_view>
#include <utility>
#include <vector>

using namespace rawframe;
using namespace rawframe::scenario;

namespace {

/// A World in which some hang on others, placed as the physics would after
/// every step, and where each was in the ticks before.
struct Yard {
    Scenario scenario;
    schema::ComponentKey<Position> position = *scenario.schema->key<Position>();
    schema::ComponentKey<Aim> aim = *scenario.schema->key<Aim>();
    std::vector<world::EntityHandle> trains;
    /// Carriers before what hangs on them.
    std::vector<world::EntityHandle> hung;
    /// Those a script writes elsewhere than their attachment has them: how far.
    std::map<world::EntityHandle, float> scripted;
    std::map<world::EntityHandle, std::vector<Position>> was;
    /// Each is known on the client by a number of its own.
    std::map<float, world::EntityHandle> numbered;

    Yard(network::LinkConditions conditions, Options options) : scenario(conditions, std::move(options)) {
    }

    world::EntityHandle stand(Position at) {
        const world::EntityHandle kMade = *scenario.serverWorld.create();
        const auto kNumber = static_cast<float>(numbered.size() + 1);
        numbered[kNumber] = kMade;
        RAWFRAME_EXPECT(scenario.serverWorld.insert(kMade, position, at).has_value());
        RAWFRAME_EXPECT(scenario.serverWorld.insert(kMade, *scenario.schema->key<Haste>(), Haste{kNumber}).has_value());
        return kMade;
    }
    world::EntityHandle hang(world::EntityHandle carrier, float range) {
        const world::EntityHandle kMade = stand(*scenario.serverWorld.get(carrier, position));
        RAWFRAME_EXPECT(scenario.serverWorld.insert(kMade, aim, Aim{.target = carrier, .range = range}).has_value());
        hung.push_back(kMade);
        return kMade;
    }
    void step(float speed) {
        world::World& world = scenario.serverWorld;
        for (const world::EntityHandle kTrain : trains) {
            if (Position* const kAt = speed != 0 ? world.get(kTrain, position) : nullptr; kAt != nullptr) {
                kAt->x += speed;
            }
        }
        for (const world::EntityHandle kEach : hung) {
            const Aim* const kAim = std::as_const(world).get(kEach, aim);
            const Position* const kCarrier =
                kAim == nullptr ? nullptr : std::as_const(world).get(kAim->target, position);
            if (kCarrier != nullptr) {
                const auto kAside = scripted.find(kEach);
                *world.get(kEach, position) = {.x = kCarrier->x + kAim->range,
                                               .y = kCarrier->y + (kAside == scripted.end() ? 0 : kAside->second)};
            }
        }
        for (const auto& [number, entity] : numbered) {
            if (const Position* const kAt = std::as_const(world).get(entity, position); kAt != nullptr) {
                was[entity].push_back(*kAt);
            }
        }
        scenario.step(Steer{0, 0});
    }
    /// Where the client has each entity, by the server's.
    std::map<world::EntityHandle, Position> seen() {
        std::map<world::EntityHandle, Position> found;
        auto query = world::Query<world::Read<Haste>, world::Read<Position>>::resolve(*scenario.schema);
        query->forEach(scenario.clientWorld, [&](world::EntityHandle, const Haste& number, const Position& at) {
            if (const auto kNumbered = numbered.find(number.more); kNumbered != numbered.end()) {
                found[kNumbered->second] = at;
            }
        });
        return found;
    }
    /// How many are shown where the server did not have them lately.
    std::ptrdiff_t astray() {
        return std::ranges::count_if(seen(), [&](const auto& each) {
            const std::vector<Position>& ticks = was[each.first];
            const auto kLately =
                std::ranges::subrange(ticks.end() - std::min<std::ptrdiff_t>(std::ssize(ticks), 24), ticks.end());
            return std::ranges::none_of(kLately, [&](const Position& at) {
                return at.x == each.second.x && at.y == each.second.y;
            });
        });
    }
    /// Whether the client holds just what the server does, once all stands.
    bool settles() {
        for (int step = 0; step < 90; ++step) {
            this->step(0);
        }
        return agrees();
    }
    /// Whether it does now.
    bool agrees() {
        std::size_t alive = 0;
        for (const auto& [entity, ticks] : was) {
            alive += scenario.serverWorld.alive(entity) ? 1 : 0;
        }
        const auto kSeen = seen();
        return std::ranges::count_if(kSeen,
                                     [this](const auto& each) {
                                         const Position* const kAt =
                                             std::as_const(scenario.serverWorld).get(each.first, position);
                                         return kAt != nullptr && kAt->x == each.second.x && kAt->y == each.second.y;
                                     }) == std::ssize(kSeen) &&
               kSeen.size() == alive;
    }
};

} // namespace

RAWFRAME_TEST(WhatHangsIsWhereTheServerHasItAndIsNotSent) {
    const network::LinkConditions kClean{.latency = MonotonicDuration::fromMilliseconds(30)};
    const network::LinkConditions kLossy{.latency = MonotonicDuration::fromMilliseconds(30),
                                         .jitter = MonotonicDuration::fromMilliseconds(40),
                                         .datagramLossPerMillion = 200'000,
                                         .seed = 11};
    for (const int kLine : {0, 1, 2, 3}) {
        // With interpolation what is shown lies between two states: there only
        // where it comes to rest is asked.
        const bool kLoses = kLine == 1 || kLine == 2;
        Yard yard{kLoses ? kLossy : kClean,
                  {.stateBytesPerPublish = 4'000, .hasty = true, .hanging = true, .interpolating = kLine >= 2}};
        world::World& world = yard.scenario.serverWorld;
        const world::EntityHandle kTrain = yard.trains.emplace_back(yard.stand({0, 1}));
        const world::EntityHandle kOther = yard.trains.emplace_back(yard.stand({-500, 2}));
        const world::EntityHandle kCoach = yard.hang(kTrain, -10);
        const world::EntityHandle kLamp = yard.hang(kCoach, 0.5F);
        std::vector<world::EntityHandle> parts;
        for (int part = 0; part < 160; ++part) {
            parts.push_back(yard.hang(kCoach, static_cast<float>(part) * 0.25F));
        }
        const auto kRun = [&](int steps) {
            bool there = true;
            for (int step = 0; step < steps; ++step) {
                yard.step(0.3F);
                there = yard.astray() == 0 && there;
            }
            // On a line that loses, an attachment may come after the train went on.
            RAWFRAME_EXPECT(there || kLine > 0);
        };
        kRun(120);
        // Two trains and nothing of what hangs on them; what was lost, again.
        const std::uint64_t kSent = yard.scenario.server->statistics().recordsSent;
        kRun(120);
        RAWFRAME_EXPECT(yard.scenario.server->statistics().recordsSent - kSent < 420);
        RAWFRAME_EXPECT(yard.scenario.client->statistics().posesWorkedOut > 160 * 100);

        // A script's own pose goes out each tick, and the seat's again after.
        yard.scripted[parts[0]] = 3;
        kRun(30);
        yard.scripted[parts[0]] = 0;
        kRun(30);
        // One that hangs on what came later than itself, and hangs too, has a new
        // place there in the last tick that moves.
        const world::EntityHandle kLater = yard.trains.emplace_back(yard.stand({-900, 4}));
        const world::EntityHandle kWagon = yard.hang(kLater, 7);
        *world.get(parts[6], yard.aim) = {.target = kWagon, .range = 1};
        yard.hung.push_back(parts[6]);
        kRun(30);
        world.get(parts[6], yard.aim)->range = 2;
        yard.step(0.3F);
        RAWFRAME_EXPECT(yard.settles());
        kRun(30);
        // In the last tick that moves all go elsewhere, more than the datagram
        // that brings the train holds.
        for (const world::EntityHandle kPart : parts) {
            yard.scripted[kPart] = 3;
        }
        yard.step(0.3F);
        RAWFRAME_EXPECT(yard.settles());
        for (const world::EntityHandle kPart : parts) {
            yard.scripted[kPart] = 0;
        }
        kRun(30);
        // Given to the other train and let go, each in the tick it goes elsewhere.
        *world.get(kLamp, yard.aim) = {.target = kOther, .range = 2};
        RAWFRAME_EXPECT(world.remove(parts[1], yard.aim).has_value());
        *world.get(parts[1], yard.position) = {-3, -3};
        kRun(30);
        // What it hangs on is gone, and it lives on.
        RAWFRAME_EXPECT(world.destroy(kCoach).has_value());
        *world.get(parts[2], yard.position) = {-4, -4};
        kRun(30);
        // Each hangs on the other: neither is worked out.
        *world.get(parts[3], yard.aim) = {.target = parts[4], .range = 0};
        *world.get(parts[4], yard.aim) = {.target = parts[3], .range = 0};
        kRun(30);
        *world.get(parts[4], yard.position) = {-5, -5};
        RAWFRAME_EXPECT(yard.settles());
    }
}

RAWFRAME_TEST(WhatHangsOnACarrierOutOfInterestIsSent) {
    // The carrier passes a hundred before what hangs on it, and out of reach.
    Yard yard{{.latency = MonotonicDuration::fromMilliseconds(30)},
              {.hasty = true,
               .interest = world_replication::InterestSettings{.position = Position::kComponentTypeId,
                                                               .axes = {{offsetof(Position, x), WireKind::F32},
                                                                        {offsetof(Position, y), WireKind::F32}},
                                                               .radius = 60,
                                                               .leaveRadius = 70},
               .hanging = true}};
    const world::EntityHandle kTrain = yard.trains.emplace_back(yard.stand({-80, 0}));
    const world::EntityHandle kPart = yard.hang(kTrain, -100);
    std::set<std::pair<bool, bool>> met;
    for (int step = 0; step < 300; ++step) {
        yard.step(1);
        RAWFRAME_EXPECT(yard.astray() == 0);
        const auto kSeen = yard.seen();
        met.emplace(kSeen.contains(kTrain), kSeen.contains(kPart));
    }
    // The train alone, and the part alone.
    RAWFRAME_EXPECT(met.contains({true, false}) && met.contains({false, true}));
}

RAWFRAME_TEST(ThePoseIsLeftOutOnceTheNewAttachmentWasAnsweredFor) {
    // Room for a third of the parts a publish.
    constexpr std::uint64_t kParts = 60;
    Yard yard{{.latency = MonotonicDuration::fromMilliseconds(30)},
              {.stateBytesPerPublish = 700, .hasty = true, .hanging = true}};
    world::World& world = yard.scenario.serverWorld;
    const world::EntityHandle kTrain = yard.trains.emplace_back(yard.stand({0, 1}));
    const world::EntityHandle kOther = yard.trains.emplace_back(yard.stand({-500, 2}));
    std::vector<world::EntityHandle> parts;
    for (std::uint64_t part = 0; part < kParts; ++part) {
        parts.push_back(yard.hang(kTrain, static_cast<float>(part)));
    }
    const auto kSentIn = [&yard](int ticks) {
        const std::uint64_t kBefore = yard.scenario.server->statistics().recordsSent;
        for (int step = 0; step < ticks; ++step) {
            yard.step(0.3F);
        }
        return yard.scenario.server->statistics().recordsSent - kBefore;
    };
    static_cast<void>(kSentIn(120));
    // The trains' two poses and the player's.
    const std::uint64_t kQuiet = kSentIn(60);
    // To the other and back, before most of them were told so.
    const auto kGive = [&](world::EntityHandle carrier) {
        for (const world::EntityHandle kPart : parts) {
            world.get(kPart, yard.aim)->target = carrier;
        }
    };
    kGive(kOther);
    static_cast<void>(kSentIn(1));
    kGive(kTrain);
    static_cast<void>(kSentIn(120));
    RAWFRAME_EXPECT(kSentIn(60) == kQuiet);
    // Off and on again: its pose goes for a round trip, until it was answered
    // for, and then no more.
    RAWFRAME_EXPECT(world.remove(parts[0], yard.aim).has_value());
    static_cast<void>(kSentIn(1));
    RAWFRAME_EXPECT(world.insert(parts[0], yard.aim, Aim{.target = kTrain, .range = 0}).has_value());
    const std::uint64_t kAgain = kSentIn(30) - (kQuiet / 2);
    // And one handed over whose pose hung all along.
    world.get(parts[1], yard.aim)->target = kOther;
    const std::uint64_t kHanded = kSentIn(30) - (kQuiet / 2);
    // And one a script lets go, whose attachment is the same all along.
    yard.scripted[parts[2]] = 3;
    static_cast<void>(kSentIn(60));
    yard.scripted[parts[2]] = 0;
    const std::uint64_t kLetGo = kSentIn(30) - (kQuiet / 2);
    for (const std::uint64_t kWaited : {kAgain, kHanded, kLetGo}) {
        RAWFRAME_EXPECT(kWaited >= 4 && kWaited <= 12);
    }
    RAWFRAME_EXPECT(kSentIn(60) == kQuiet);
}

namespace {

/// What becomes of a datagram.
enum class Fate : std::uint8_t {
    Arrives,
    Lost,
    /// The next one, or the next two, arrive before it.
    OvertakenByOne,
    OvertakenByTwo,
    /// It arrives, and once more after the next.
    Twice
};
constexpr std::size_t kFates = 5;

/// The fates of the server's next datagrams, and what waits to arrive late.
struct Fates {
    std::vector<Fate> next;
    std::size_t taken = 0;
    struct Late {
        int after = 0;
        network::ConnectionId connection;
        std::vector<std::byte> bytes;
    };
    std::vector<Late> late;
};

class Fated final : public Through {
public:
    Fated(std::unique_ptr<network::Provider> beneath, Fates& fates) noexcept
        : Through(std::move(beneath)), fates_(&fates) {
    }
    result::Status sendDatagram(network::ConnectionId connection, std::span<const std::byte> bytes) override {
        const Fate kFate = fates_->taken < fates_->next.size() ? fates_->next[fates_->taken++] : Fate::Arrives;
        const bool kNow = kFate == Fate::Arrives || kFate == Fate::Twice;
        if (kNow) {
            RAWFRAME_EXPECT(Through::sendDatagram(connection, bytes).has_value());
        }
        std::vector<Fates::Late> still;
        for (Fates::Late& each : fates_->late) {
            if (--each.after == 0) {
                RAWFRAME_EXPECT(Through::sendDatagram(each.connection, each.bytes).has_value());
            } else {
                still.push_back(std::move(each));
            }
        }
        fates_->late = std::move(still);
        if (kFate != Fate::Arrives && kFate != Fate::Lost) {
            fates_->late.push_back({.after = kFate == Fate::OvertakenByTwo ? 2 : 1,
                                    .connection = connection,
                                    .bytes = {bytes.begin(), bytes.end()}});
        }
        return {};
    }

private:
    Fates* fates_;
};

/// What the server does in each tick: `a` and `b` move the trains, `A` and `B`
/// give the part to one, `-` lets go of it, and `s` has a script write it
/// elsewhere from then on, `S` no longer.
using Play = std::vector<std::string_view>;

struct Outcome {
    /// How many plays ended with the two sides apart.
    int apart = 0;
    /// For how many ticks on end one was shown where the server never had it.
    int longest = 0;
};

/// Plays it once for each way in which its first `count` datagrams can fare.
Outcome everyWay(const Play& play, std::size_t count) {
    Fates fates;
    Yard yard{{},
              {.stateBytesPerPublish = 4'000,
               .between =
                   [&fates](std::unique_ptr<network::Provider> beneath) {
                       return std::make_unique<Fated>(std::move(beneath), fates);
                   },
               .hasty = true,
               .hanging = true}};
    world::World& world = yard.scenario.serverWorld;
    const world::EntityHandle kFirst = yard.stand({0, 1});
    const world::EntityHandle kSecond = yard.stand({-500, 2});
    const world::EntityHandle kPart = yard.hang(kFirst, 3);
    static_cast<void>(yard.hang(kPart, 0.5F));
    const auto kDo = [&](std::string_view all) {
        for (const char kEach : all) {
            if (kEach == 'a' || kEach == 'b') {
                world.get(kEach == 'a' ? kFirst : kSecond, yard.position)->x += 1;
            } else if (kEach == 's' || kEach == 'S') {
                yard.scripted[kPart] = kEach == 's' ? 7 : 0;
            } else if (kEach == '-') {
                RAWFRAME_EXPECT(world.remove(kPart, yard.aim).has_value());
            } else {
                RAWFRAME_EXPECT(
                    world.insert(kPart, yard.aim, Aim{.target = kEach == 'A' ? kFirst : kSecond, .range = 3})
                        .has_value());
            }
        }
        yard.step(0);
    };
    Outcome outcome;
    std::size_t ways = 1;
    for (std::size_t each = 0; each < count; ++each) {
        ways *= kFates;
    }
    for (std::size_t way = 0; way < ways; ++way) {
        yard.scripted[kPart] = 0;
        kDo("A");
        for (int step = 0; step < 20; ++step) {
            kDo("");
        }
        fates.taken = 0;
        fates.next.clear();
        for (std::size_t each = 0, rest = way; each < count; ++each, rest /= kFates) {
            fates.next.push_back(static_cast<Fate>(rest % kFates));
        }
        int since = 0;
        for (std::size_t step = 0; step < play.size() + 24; ++step) {
            kDo(step < play.size() ? play[step] : std::string_view{});
            since = yard.astray() == 0 ? 0 : since + 1;
            outcome.longest = std::max(outcome.longest, since);
        }
        outcome.apart += yard.agrees() ? 0 : 1;
    }
    return outcome;
}

} // namespace

RAWFRAME_TEST(EveryOrderOfTheDatagramsEndsWhereTheServerHasIt) {
    // On the way the part may be by a carrier it left, for as long as a value
    // that was lost takes to come again; not where its new carrier moves, since
    // the server then says in every tick where it is.
    constexpr int kAgain = 8;
    const std::vector<std::pair<Play, int>> kPlays = {
        {{"Bab", "ab", "ab", "ab", "ab", "ab"}, 1},
        // The new carrier soon rests, and the old one goes on.
        {{"Bab", "ab", "a", "a", "a", "a"}, kAgain},
        // Away and back.
        {{"Bab", "ab", "Aab", "ab", "ab", "a"}, kAgain},
        // Written by a script, and handed over as that ends.
        {{"sab", "ab", "Sab", "Bab", "ab", "a"}, kAgain},
    };
    for (const auto& [play, most] : kPlays) {
        const Outcome kOutcome = everyWay(play, 5);
        RAWFRAME_EXPECT(kOutcome.apart == 0 && kOutcome.longest <= most);
    }
}
